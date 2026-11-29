/*
 * Copyright (c) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

// swinglab_run — the SwingLab offline runner (swinglab_impl.md, stage L1).
//
// Reads a recorded PinPointStudio swing's RECORDING through the domain's RecordingReader (its store
// adapter, SwingStoreRecordingReader), builds the job with the one builder (SwingDiskLoader), and runs
// it through the analysis service (src/Analysis/analysis_service.h) — the same run, and the same
// integrity verdicts, as the app's live capture and re-analysis (refactor step 1.5). The window
// STREAMS frames from disk rather than rebuilding a full EventBuffer in RAM. Tuning params are
// injectable from JSON; --trace re-runs the shaft stages with the trace sinks.
//
//   swinglab_run <swing_dir> --out <run_dir> [--params p.json] [--trace]
//                [--session-type 1] [--face-on Face] [--impact-us N] [--pose p.json]
//                [--bind <index>=<role> ...] [--ignore-role <role[,role...]>]
//                [--trunk-calib-from <standTallSwingDir | sessionDir | trunk_ceremony.json>] [--dtl [--dtl-pose p.json]]
//                [--bands <csv mm>] [--club-length-mm N] [--hosel-mm N]
//                [--shaft-length-mm N] [--hands-end-mm N] [--height-m N]
//                [--tone-curve <exponent>]   (#183's A/B: the display tone curve on every decoded frame)
//   swinglab_run <swing_dir> --write-back [--allow-in-progress]
//                  (a session whose session.json says it is in progress is refused: D11, DEC-158)
//
// Outputs in <run_dir>:
//   result.json    swing.json-shaped document with the re-run analysis block
//   runmeta.json   provenance: source kind, wall times, params echo, and the `tone` block (every run: the
//                  exponent, 1.0 when off; per camera its frames, whether they were curved, and the byte
//                  histogram of its first window frame as the stages saw it)
//   (--doc-blocks) result.json also carries `summary`, `imuIntegrity`, `captureIntegrity` as a
//                  write-back of this analysis would store them (see the option's help)
//   trace.jsonl    (--trace) one line per emitted frame with the decide internals
//                  (phase, tier, theta_dp/theta_out, psi residual, phi/phi_trail,
//                  theta_ball, head tier/radii, raw/dif p97, support at the DP θ,
//                  seg_*/band_* lock fields, wedge rows/edges); final line: the
//                  swing summary (landmarks, span, ladder rung, onset rule, ball
//                  trust, P1/length checks, refusal)
//   pose_dtl.json  (--dtl) the down-the-line pose pass, in the pose2d shape
//   club_dtl.json, trace_dtl.jsonl  (--dtl) the DTL track and its per-frame trace
//
// Frames come from the raw sidecars (bit-faithful) when present, else the MP4s
// (decoded to BGR24) — both streamed one frame at a time by SwingDiskSource.

#include "../../../src/Skeleton3d/skeleton3d_pool.h"

#include <QCommandLineParser>
#include <QDir>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QThreadPool>
#include <opencv2/imgproc.hpp>
#include <thread>
#include <atomic>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSysInfo>
#include <QVariantMap>

#include <QHash>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <variant>
#include <vector>

#include "swing_window.h"
#include "imu_sample.h"
#include "format_descriptor.h"

#include "../../../src/Core/PpMessageLog.h"   // echo the pipeline's own log to stderr
#include "../../../src/Core/pp_debug.h"      // ppInfo / ppWarn
#include "../../../src/IMU/imu_calibration.h" // solveTrunkSegment (--trunk-calib-from)
#include "../../../src/IMU/trunk_stand_tall.h" // the window summary the live solve uses too
#include "../../../src/IMU/trunk_ceremony_file.h" // --trunk-calib-from <trunk_ceremony.json>
#include "../../../src/Analysis/shot_analyzer.h"
#include "../../../src/Analysis/analysis_pipeline.h"   // analysisGraphJson (--dag)
#include "../../../src/Analysis/swing_reanalyzer.h"
#include "../../../src/Ball/ball_runner.h"
#include "../../../src/IMU/imu_vision_fuser.h"
#include "../../../src/Timeline/phase_segmenter.h"
#include "../../../src/Pose/pose_runner.h"
#include "../../../src/Club/shaft_tracker.h"
#include "../../../src/Club/dtl_shaft_tracker.h"        // DTL shaft track
#include "../../../src/Club/dtl_face_on_witness.h"      // buildFaceOnWitness — the app's witness
#include "../../../src/Club/dtl_shaft_json.h"           // dtlShaftTrackToJson — club_dtl.json == analysis.clubDtl
#include "../../../src/Club/dtl_shaft_config.h"         // the resolved scalars echoed into club_dtl.json
#include "../../../src/Analysis/reanalyse_and_persist.h"     // the one re-analysis write-back
#include "../../../src/Analysis/swing_analysis_detail.h"     // applyImuIntegrity, applyCaptureIntegrity (pure JSON)
#include "../../../src/DomainModel/session.h"
#include "../../../src/DomainModel/shot.h"                   // the swing, opened through its Shot (phase 3)
#include "../../../src/DomainModel/tool_files_port.h"        // the tool's own inputs and outputs (no file I/O here)
#include "../../entry/tool_entry.h"                          // the tools' one entry to the library
#include "../../../src/Analysis/analysis_service.h"          // the run + the integrity verdicts (step 1.5)
#include "../../../src/IMU/orientation_filter.h"     // MadgwickFilter (header-only)
#include "../../../src/IMU/orientation_refuser.h"    // refuseOrientation / refuseOrientationAdaptive / parity
#include "../../../src/Vocabulary/Analysis/analysis_tuning.h"   // tuning::apply (filter.* keys)
#include "../../../src/Video/display_tone.h"                    // --tone-curve: which streams are raw Bayer

using namespace pinpoint;
using namespace pinpoint::analysis;

namespace {

// An injected track file (--pose, --dtl-pose, --ball), read by the tool that names it: the stages take its
// content (P11, refactor step 7.2). nullopt = it could not be opened, which gives an empty track, as before.
// THE TOOL'S OWN FILES (src/DomainModel/tool_files_port.h; the shot-ownership plan's phase 3): its inputs and its outputs,
// through the entry's port — this file does no file I/O. Set in main().
const pinpoint::ToolFilesPort *g_files = nullptr;
std::unique_ptr<pinpoint::ToolOutputPort> g_out;   // the --out folder (refused when it is a swing folder or inside one)

std::optional<QByteArray> readInput(const QString &path)
{
    return g_files ? g_files->readInput(path) : std::nullopt;
}

std::optional<QJsonObject> readInjectedTrack(const QString &path)
{
    const auto bytes = readInput(path);
    if (!bytes)
        return std::nullopt;
    return QJsonDocument::fromJson(*bytes).object();
}

// Flatten {"shaft": {"ridgeKernelPx": 11}} and/or {"shaft.ridgeKernelPx": 11}
// into the dotted-key map the tuning hooks consume.
QVariantMap flattenParams(const QJsonObject &o, const QString &prefix = {})
{
    QVariantMap out;
    for (auto it = o.begin(); it != o.end(); ++it) {
        const QString key = prefix.isEmpty() ? it.key() : prefix + "." + it.key();
        if (it->isObject())
            out.insert(flattenParams(it->toObject(), key));
        else
            out.insert(key, it->toVariant());
    }
    return out;
}

int fail(const QString &msg)
{
    std::fprintf(stderr, "swinglab_run: %s\n", msg.toUtf8().constData());
    return 1;
}

// Offline orientation RE-FUSION parity — the corpus-1 pre-collection gate E1
// (docs/validation/pipeline_validation_and_tuning.md §5.2, §5.3.1). For each
// bound IMU, re-runs the MADGWICK filter from the recorded raw accel+gyro,
// warm-started from the stored quaternion at the window's first sample
// (RefuseSample carries the same imu_sample_v2 fields the live filter saw), and
// reports the per-binding geodesic disagreement vs the stored live quaternion.
// Writes refusion.json + a stderr summary; returns 0 on PASS.
//
// Madgwick only: it is the ship default and the only filter that warm-starts
// EXACTLY (ESKF's vendored reference quaternion is not settable). The parity gate
// therefore assumes the swing was captured with the Madgwick default; a wholesale
// disagreement means an ESKF capture OR a schema gap — which is exactly what E1
// must catch before bulk capture. --refuse-beta perturbs the gain on purpose, to
// confirm the tool can see a parameter change (parity should then diverge).
// Build a RefuseConfig from `filter.*` tuning keys (validation §5.3.1). `fixedBeta` is the CLI
// --refuse-beta value (or the production default); `filter.beta`/`filter.betaStatic` override it.
// `filter.adaptive` switches on the phase-adaptive schedule (continuous gate + saturation + impact
// blanking); the blanking window is armed only then, anchored on the recorded impact.
RefuseConfig refuseConfigFor(const QVariantMap &ov, float fixedBeta, int64_t impactUs)
{
    namespace tn = pinpoint::analysis::tuning;
    RefuseConfig cfg;
    cfg.warmStart  = true;
    cfg.betaStatic = fixedBeta;
    tn::apply(ov, "filter.adaptive",          cfg.adaptive);
    tn::apply(ov, "filter.beta",              cfg.betaStatic);   // alias for the static gain
    tn::apply(ov, "filter.betaStatic",        cfg.betaStatic);
    tn::apply(ov, "filter.betaDynamic",       cfg.betaDynamic);
    tn::apply(ov, "filter.accelErrGateG",     cfg.accelErrGateG);
    tn::apply(ov, "filter.gyroGateDps",       cfg.gyroGateDps);
    tn::apply(ov, "filter.accelSatG",         cfg.accelSatG);
    tn::apply(ov, "filter.impactBlankPreMs",  cfg.impactBlankPreMs);
    tn::apply(ov, "filter.impactBlankPostMs", cfg.impactBlankPostMs);
    if (cfg.adaptive)
        cfg.impactUs = impactUs;   // impact-blanking window (offline-known)
    return cfg;
}

// The four instants the re-fusion tilt is read at (trunk design §16 step 2, "live vs re-fused
// tilt"), window-relative µs like every IndexEntry. "phases": the recorded Address/Top/Impact/
// Finish events of analysis.phases, all four present. "fallback": impact from the job (the
// loader's resolution — capture.impactUs, else the Impact phase, else the thumbnail) with
// address = impact − 1.0 s, top = impact − 0.3 s, finish = impact + 1.0 s. "none": no impact at
// all, so no tilt is read.
struct RefusionInstants {
    QString source = QStringLiteral("none");
    int64_t addressUs = -1, topUs = -1, impactUs = -1, finishUs = -1;
};

RefusionInstants refusionInstants(const QJsonObject &analysisIn, qint64 t0Us, int64_t jobImpactUs)
{
    // analysis.phases t_us: absolute on older documents, window-relative on newer ones. The one
    // rule (windowTimeUs, swing_analysis.h) against the document's analysis origin
    // (documentAnalysisOriginUs: 0 when stamped, else clock.t0_us).
    int64_t at[8];
    std::fill(std::begin(at), std::end(at), int64_t(-1));
    for (const QJsonValue &pv : analysisIn[QStringLiteral("phases")].toArray()) {
        const QJsonObject p = pv.toObject();
        const int ph = p[QStringLiteral("phase")].toInt(-1);
        if (ph < 0 || ph > int(Phase::Finish))
            continue;
        const qint64 t = qint64(p[QStringLiteral("t_us")].toDouble(-1));
        at[ph] = windowTimeUs(t, t0Us);
    }
    RefusionInstants in;
    const int64_t a = at[int(Phase::Address)], tp = at[int(Phase::Top)],
                  im = at[int(Phase::Impact)], fi = at[int(Phase::Finish)];
    if (a >= 0 && tp >= 0 && im >= 0 && fi >= 0) {
        in.source = QStringLiteral("phases");
        in.addressUs = a; in.topUs = tp; in.impactUs = im; in.finishUs = fi;
    } else if (jobImpactUs > 0) {
        in.source = QStringLiteral("fallback");
        in.impactUs  = jobImpactUs;
        in.addressUs = jobImpactUs - 1000000;
        in.topUs     = jobImpactUs -  300000;
        in.finishUs  = jobImpactUs + 1000000;
    }
    return in;
}

// World-up seen from the sensor: q⁻¹·ẑ for a sensor→world quaternion (wxyz). Madgwick's world
// is Z-up, so this is the filter's estimate of the up direction in the raw sensor frame.
QVector3D upInSensor(float w, float x, float y, float z)
{
    return QQuaternion(w, x, y, z).normalized().conjugated().rotatedVector(QVector3D(0.0f, 0.0f, 1.0f));
}

// Angle between two directions (deg), via atan2 so a sub-degree angle keeps its precision.
double angleBetweenDeg(const QVector3D &a, const QVector3D &b)
{
    const double c = QVector3D::dotProduct(a, b);
    const double s = QVector3D::crossProduct(a, b).length();
    if (c == 0.0 && s == 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    return std::atan2(s, c) * 57.29577951308232087;
}

int runRefusionParity(const SwingWindow &window,
                      const std::vector<ImuSegmentBinding> &bindings,
                      const QString &outDir, double betaOverride,
                      const QVariantMap &tuning, int64_t impactUs,
                      const RefusionInstants &instants)
{
    constexpr double kThreshDeg = 0.5;
    const float beta = betaOverride > 0.0 ? float(betaOverride) : MadgwickFilter().beta();
    const RefuseConfig baseCfg = refuseConfigFor(tuning, beta, impactUs);

    QJsonArray perSource;
    int nChecked = 0, nPass = 0;
    double worst = 0.0;

    // Re-fusion is binding-INDEPENDENT — it needs each IMU's raw samples, not the
    // A/M. Enumerate IMU sources straight from the window so a swing with
    // bindings=0 (the existing-recordings failure mode) is still parity-checkable;
    // the role is looked up from bindings only as a label when present.
    std::vector<SourceId> imuIds;
    for (const IndexEntry &e : window.entries())
        if (std::holds_alternative<ImuFormat>(window.formatOf(e.source_id).format)
            && std::find(imuIds.begin(), imuIds.end(), e.source_id) == imuIds.end())
            imuIds.push_back(e.source_id);
    const auto roleOf = [&](SourceId id) -> int {
        for (const ImuSegmentBinding &b : bindings)
            if (b.source == id) return int(b.role);
        return -1;   // unbound source (re-fusion still valid)
    };

    for (const SourceId sid : imuIds) {
        const std::vector<IndexEntry> entries = window.entriesFor(sid);
        if (entries.size() < 2)
            continue;

        // Nominal cadence from the IMU format descriptor -> dt = 1/rate, matching
        // ImuBase::fuseRawImu (burst-immune; NOT per-sample timestamp deltas).
        float rate = 200.0f;
        const FormatDescriptor &fd = window.formatOf(sid);
        const QString serial = QString::fromStdString(fd.device_serial);
        if (const auto *imf = std::get_if<ImuFormat>(&fd.format)) {
            if (imf->sample_rate_hz > 0)
                rate = float(imf->sample_rate_hz);
        }

        std::vector<RefuseSample> samples;
        samples.reserve(entries.size());
        for (const IndexEntry &e : entries) {
            const SourceRing::ReadHandle h = window.payloadOf(e);
            if (!h.data || h.bytes < sizeof(ImuSample))
                continue;
            ImuSample s;
            std::memcpy(&s, h.data, sizeof(ImuSample));   // alignment-safe
            samples.push_back(RefuseSample{ e.timestamp_us,
                                            s.accel_x, s.accel_y, s.accel_z,
                                            s.gyro_x,  s.gyro_y,  s.gyro_z,
                                            s.quat_w,  s.quat_x,  s.quat_y, s.quat_z });
        }
        if (samples.size() < 2)
            continue;

        RefuseConfig cfg = baseCfg;
        cfg.outputRateHz = rate;
        MadgwickFilter filt(cfg.betaStatic);
        // Adaptive re-fusion intentionally DEPARTS from the live fixed-beta quat, so parity is not a
        // gate there (it is the exploration signal); the fixed-beta path keeps the strict E1 parity gate.
        const RefuseResult r = cfg.adaptive ? refuseOrientationAdaptive(filt, samples, cfg)
                                            : refuseOrientation(filt, samples, cfg);
        const ParityStats  p = parity(samples, r);
        const bool pass = cfg.adaptive ? r.warmStarted : (r.warmStarted && p.maxDeg < kThreshDeg);
        ++nChecked;
        if (pass) ++nPass;
        worst = std::max(worst, p.maxDeg);

        // ── Tilt: live vs re-fused estimate of up (trunk design §16 step 2) ──────────────────
        // Tilt error at an instant = the angle between the live and the re-fused estimate of
        // world-up expressed in the sensor frame (q⁻¹·ẑ for each), at the sample nearest the
        // instant; null when no sample lies within 100 ms of it. Yaw is invisible to it by
        // construction — this is the tilt the accelerometer correction is there to hold.
        //
        // finishVsAddressGravityDeg is the quantity §7.2 asks to measure before the trunk
        // estimator is built: the LIVE filter's gravity residual at the finish stillness — the
        // angle between the live estimate of up (q_live⁻¹·ẑ) and the measured accel direction
        // (accel normalised; at stillness the accelerometer reads +1 g along up), taken between
        // the MEAN of each over the 200 ms nearest the finish instant (a window centred on it,
        // shifted to stay inside the recording). The address hold is where the live filter was
        // last anchored by a still body, so this residual is how much tilt the live filter lost
        // across the swing. finishWindowMaxGyroDps says whether the "finish" really was still:
        // a large value means the residual includes motion, not just lost tilt. Meaningful only
        // for a Z-up (Madgwick) capture — the same assumption as the parity gate above.
        QJsonObject tilt{ { "instants", instants.source } };
        if (instants.source != QLatin1String("none") && r.quat.size() == samples.size()) {
            constexpr int64_t kNearestTolUs = 100000;
            const auto nearest = [&](int64_t t) -> long {
                long best = -1;
                int64_t bestD = std::numeric_limits<int64_t>::max();
                for (size_t i = 0; i < samples.size(); ++i) {
                    const int64_t d = std::llabs(samples[i].t_us - t);
                    if (d < bestD) { bestD = d; best = long(i); }
                }
                return bestD <= kNearestTolUs ? best : -1;
            };
            const auto tiltAt = [&](int64_t t) -> QJsonValue {
                const long i = nearest(t);
                if (i < 0) return QJsonValue(QJsonValue::Null);
                const RefuseSample &s = samples[size_t(i)];
                const auto &q = r.quat[size_t(i)];
                const double deg = angleBetweenDeg(upInSensor(s.qw, s.qx, s.qy, s.qz),
                                                   upInSensor(q[0], q[1], q[2], q[3]));
                return std::isfinite(deg) ? QJsonValue(deg) : QJsonValue(QJsonValue::Null);
            };
            tilt.insert("addressUs", double(instants.addressUs));
            tilt.insert("topUs",     double(instants.topUs));
            tilt.insert("impactUs",  double(instants.impactUs));
            tilt.insert("finishUs",  double(instants.finishUs));
            tilt.insert("addressDeg", tiltAt(instants.addressUs));
            tilt.insert("topDeg",     tiltAt(instants.topUs));
            tilt.insert("impactDeg",  tiltAt(instants.impactUs));
            tilt.insert("finishDeg",  tiltAt(instants.finishUs));

            constexpr int64_t kFinishHalfUs = 100000;   // 200 ms window
            int64_t lo = instants.finishUs - kFinishHalfUs, hi = instants.finishUs + kFinishHalfUs;
            const int64_t tFirst = samples.front().t_us, tLast = samples.back().t_us;
            if (hi > tLast)  { lo -= hi - tLast;  hi = tLast; }
            if (lo < tFirst) { hi = std::min(tLast, hi + (tFirst - lo)); lo = tFirst; }
            QVector3D upSum, accSum;
            int nWin = 0;
            float maxGyro = 0.0f;
            for (const RefuseSample &s : samples) {
                if (s.t_us < lo || s.t_us > hi) continue;
                const QVector3D a(s.ax, s.ay, s.az);
                if (a.length() < 0.1f) continue;   // a zeroed row is no gravity reading
                accSum += a.normalized();
                upSum  += upInSensor(s.qw, s.qx, s.qy, s.qz);
                maxGyro = std::max(maxGyro, QVector3D(s.gx, s.gy, s.gz).length());
                ++nWin;
            }
            const double resid = nWin > 0 ? angleBetweenDeg(upSum, accSum)
                                          : std::numeric_limits<double>::quiet_NaN();
            tilt.insert("finishVsAddressGravityDeg",
                        std::isfinite(resid) ? QJsonValue(resid) : QJsonValue(QJsonValue::Null));
            tilt.insert("finishWindowMs", 200);
            tilt.insert("finishWindowLoUs", double(lo));   // where the window landed after
            tilt.insert("finishWindowHiUs", double(hi));   // clamping to the recording
            tilt.insert("finishWindowSamples", nWin);
            tilt.insert("finishWindowMaxGyroDps", double(maxGyro));
            const auto num = [](const QJsonValue &v) {
                return v.isDouble() ? QString::number(v.toDouble(), 'f', 3) : QStringLiteral("-");
            };
            ppInfo() << qPrintable(QStringLiteral("[refuse] %1 tilt (%2) addr %3 top %4 impact %5 finish %6 deg; "
                                                  "live gravity residual at finish %7 deg (%8 samples, max %9 dps)")
                                       .arg(serial.isEmpty() ? QStringLiteral("(imu)") : serial, instants.source,
                                            num(tilt["addressDeg"]), num(tilt["topDeg"]),
                                            num(tilt["impactDeg"]), num(tilt["finishDeg"]),
                                            num(tilt["finishVsAddressGravityDeg"]))
                                       .arg(nWin).arg(double(maxGyro), 0, 'f', 1));
        }

        perSource.append(QJsonObject{
            { "serial", serial }, { "role", roleOf(sid) },
            { "samples", int(samples.size()) }, { "rateHz", rate },
            { "warmStarted", r.warmStarted },
            { "meanDeg", p.meanDeg }, { "rmsDeg", p.rmsDeg },
            { "maxDeg", p.maxDeg }, { "p95Deg", p.p95Deg },
            { "maxAtSample", int(p.maxAt) }, { "pass", pass },
            { "tilt", tilt } });

        std::fprintf(stderr,
            "[refuse] %-12s role=%d n=%zu rate=%.0fHz warm=%d  max=%.5f mean=%.5f p95=%.5f deg  %s\n",
            serial.isEmpty() ? "(imu)" : serial.toUtf8().constData(),
            roleOf(sid), samples.size(), double(rate), int(r.warmStarted),
            p.maxDeg, p.meanDeg, p.p95Deg, pass ? "PASS" : "FAIL");
    }

    const bool ok = nChecked > 0 && nPass == nChecked;
    const QJsonObject doc{
        { "schema", "pinpoint.refusion/1" }, { "filter", "madgwick" }, { "beta", double(beta) },
        { "thresholdDeg", kThreshDeg },
        { "sourcesChecked", nChecked }, { "sourcesPassed", nPass },
        { "worstMaxDeg", worst }, { "pass", ok }, { "sources", perSource },
        { "tiltInstants", instants.source },
        { "note", "Warm-start parity reproduces the live Madgwick fusion exactly when the "
                  "swing was captured with the Madgwick default filter; a large disagreement "
                  "means an ESKF capture or a schema gap (the corpus-1 E1 gate catches the "
                  "latter before bulk capture)." } };
    Q_UNUSED(outDir)
    QString werr;
    if (!g_out || !g_out->write(QStringLiteral("refusion.json"), QJsonDocument(doc).toJson(), &werr))
        std::fprintf(stderr, "[refuse] cannot write refusion.json: %s\n", werr.toUtf8().constData());

    if (nChecked == 0) {
        std::fprintf(stderr, "[refuse] no IMU sources in the window to re-fuse (check capture)\n");
        return 1;
    }
    std::fprintf(stderr, "[refuse] %d/%d IMU sources pass (worst max %.5f deg, threshold %.2f) -> %s\n",
                 nPass, nChecked, worst, kThreshDeg, ok ? "PASS" : "FAIL");
    return ok ? 0 : 3;
}

// The role vocabulary of --bind and --ignore-role (the settings spelling, segment_role.h).
bool segmentRoleFromCliName(const QString &name, SegmentRole *out)
{
    static const struct { const char *name; SegmentRole role; } kRoles[] = {
        { "pelvis",       SegmentRole::Pelvis },
        { "thorax",       SegmentRole::Thorax },
        { "t12",          SegmentRole::T12 },
        { "leadUpperArm", SegmentRole::LeadUpperArm },
        { "leadForearm",  SegmentRole::LeadForearm },
        { "leadHand",     SegmentRole::LeadHand },
        { "trailThigh",   SegmentRole::TrailThigh },
        { "leadThigh",    SegmentRole::LeadThigh },
        { "club",         SegmentRole::Club },
    };
    for (const auto &r : kRoles)
        if (name == QLatin1String(r.name)) { *out = r.role; return true; }
    return false;
}

// ── --trunk-calib-from: the stand-tall solve, replayed offline ───────────────────────────────
// trunk_imu_sequence_grf_design.md §16 steps 1–2; imu_frame_contract.md §5 "Trunk segments".
// Two sources, both matched to this swing's trunk bindings by sensor serial (the source may have
// been recorded under different roles, or before the session knew trunk slots at all):
//   * a session's trunk_ceremony.json (W2.1c, trunk_ceremony_file.h): the standTall step the live
//     solve applied, its window ending where the live one did — the live A/M, replayed exactly;
//   * a shot recorded while the golfer stood tall: its stillest 2 s, searched for below.

constexpr double kStandTallSpanS = trunk_stand_tall::kSpanS;   // the still window the ceremony holds

struct StandTallLane {
    QString serial;
    int     role   = 0;                   // SegmentRole as the stand-tall document recorded it
    int     rateHz = 200;                 // nominal device.outputRateHz
    std::vector<int64_t>   tUs;
    std::vector<ImuSample> rows;
};

// Every host-fused IMU lane of a swing document. The role comes from analysis.bindings[] by
// serial when the shot was analysed, else the stream's own device.role. HackMotion lanes are
// skipped: a wG3 is never a trunk sensor, and its accel/quaternion conventions differ.
std::vector<StandTallLane> standTallLanes(const QJsonObject &root)
{
    QHash<QString, int> boundRole;
    for (const QJsonValue &bv : root[QStringLiteral("analysis")].toObject()[QStringLiteral("bindings")].toArray()) {
        const QJsonObject b = bv.toObject();
        boundRole.insert(b[QStringLiteral("serial")].toString(), b[QStringLiteral("role")].toInt());
    }
    std::vector<StandTallLane> out;
    for (const QJsonValue &sv : root[QStringLiteral("streams")].toArray()) {
        const QJsonObject s = sv.toObject();
        if (s[QStringLiteral("kind")].toString() != QLatin1String("imu")
            || s[QStringLiteral("instrument")].toString() == QLatin1String("hackmotion"))
            continue;
        const QJsonObject samples = s[QStringLiteral("samples")].toObject();
        const QJsonArray  tArr    = samples[QStringLiteral("t_us")].toArray();
        const QJsonArray  dArr    = samples[QStringLiteral("data")].toArray();
        if (tArr.isEmpty() || tArr.size() != dArr.size())
            continue;
        StandTallLane L;
        L.serial = s[QStringLiteral("source")].toObject()[QStringLiteral("serial")].toString();
        const QJsonObject dev = s[QStringLiteral("device")].toObject();
        if (dev[QStringLiteral("outputRateHz")].toInt() > 0)
            L.rateHz = dev[QStringLiteral("outputRateHz")].toInt();
        L.role = boundRole.value(L.serial, dev[QStringLiteral("role")].toInt(0));
        L.tUs.reserve(size_t(tArr.size()));
        L.rows.reserve(size_t(dArr.size()));
        for (int i = 0; i < tArr.size(); ++i) {
            const QJsonArray d = dArr.at(i).toArray();
            float a[10] = {};
            for (int k = 0; k < 10 && k < d.size(); ++k)
                a[k] = float(d.at(k).toDouble());
            L.tUs.push_back(int64_t(tArr.at(i).toDouble()));
            L.rows.push_back(makeImuSample(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]));
        }
        out.push_back(std::move(L));
    }
    return out;
}

struct StillestWindow {
    bool    found = false;
    bool    shorterThanSpan = false;      // the whole lane, which is shorter than the span
    size_t  lo = 0, hi = 0;               // sample range [lo, hi)
    float   peakGyroDps = 0.0f;           // max |ω| inside it — the quantity minimised
    imu_calibration::StandTallWindow w;
};

// The stillest kStandTallSpanS window of a lane: the window minimising the peak gyro magnitude
// |ω| over its samples (a sliding max over every start sample whose span fits inside the
// recording), summarised exactly as the live ceremony is — trunk_stand_tall::summarise, the
// one implementation (ImuInstance::calibrateTrunk calls it on its last 2 s): mean accel, mean
// gyro, and the sign-aligned mean quaternion. samplesExpected is span × the NOMINAL rate, so a
// lane that dropped samples in its stillest stretch fails the solve's sample gate rather than
// passing on fewer samples.
StillestWindow stillestWindow(const StandTallLane &L, double spanS)
{
    StillestWindow out;
    const size_t n = L.tUs.size();
    if (n == 0)
        return out;
    const int64_t spanUs = int64_t(std::llround(spanS * 1e6));
    const int64_t dtUs   = L.rateHz > 0 ? int64_t(1000000 / L.rateHz) : 5000;
    std::vector<float> g(n);
    for (size_t i = 0; i < n; ++i)
        g[i] = QVector3D(L.rows[i].gyro_x, L.rows[i].gyro_y, L.rows[i].gyro_z).length();

    std::deque<size_t> dq;   // indices of [i, j) with decreasing |ω| — front = window max
    size_t j = 0;
    float best = std::numeric_limits<float>::max();
    for (size_t i = 0; i < n; ++i) {
        if (L.tUs[i] + spanUs > L.tUs[n - 1] + dtUs)
            break;           // this window would run past the end of the recording
        while (j < n && L.tUs[j] < L.tUs[i] + spanUs) {
            while (!dq.empty() && g[dq.back()] <= g[j]) dq.pop_back();
            dq.push_back(j++);
        }
        while (!dq.empty() && dq.front() < i) dq.pop_front();
        if (dq.empty()) continue;
        if (g[dq.front()] < best) {
            best = g[dq.front()];
            out.found = true; out.lo = i; out.hi = j;
        }
    }
    if (!out.found) {        // shorter than the span: the whole lane, and the sample gate decides
        out.found = true; out.shorterThanSpan = true; out.lo = 0; out.hi = n;
        best = *std::max_element(g.begin(), g.end());
    }
    out.peakGyroDps = best;
    out.w = trunk_stand_tall::summarise(L.rows, out.lo, out.hi, spanS, L.rateHz);
    return out;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    // The pipeline explains itself through ppInfo/ppWarn/ppError, and those go to
    // PpMessageLog — which only the GUI drains. Unset, this tool discards every
    // reason the analysis had for doing what it did, including the ONNX Runtime
    // callback in ort_log.h. That is not a preference: it is how a swing with no
    // pose track at all came back reporting "write-back ok" and a plausible score.
    // Always on, never behind a flag — a diagnostic tool that has to be asked to
    // say what went wrong will be run without the flag on the day it matters.
    PpMessageLog::instance()->setEchoToStderr(true);

    QCommandLineParser cli;
    cli.addPositionalArgument("swing_dir", "Recorded swing directory");
    QCommandLineOption optOut({ "o", "out" }, "Output run directory", "dir");
    QCommandLineOption optPooled(QStringLiteral("pooled"), QStringLiteral("write-back on a QThreadPool thread, as the app does"));
    cli.addOption(optPooled);
    QCommandLineOption optParams("params", "Tuning-override JSON", "file");
    QCommandLineOption optTrace("trace", "Dump per-frame shaft internals");
    QCommandLineOption optSession("session-type", "SessionController::Type", "int", "1");
    QCommandLineOption optFaceOn("face-on", "Face-on stream alias substring", "str", "Face");
    QCommandLineOption optImpact("impact-us", "Impact instant override", "us");
    QCommandLineOption optPose("pose", "Inject PoseTrack2D JSON (skip ViTPose)", "file");
    QCommandLineOption optBall("ball", "Inject BallTrack2D JSON (skip the offline ball replay)", "file");
    QCommandLineOption optRefuse("refuse-orientation",
        "Offline orientation re-fusion parity (corpus-1 gate E1): re-run Madgwick "
        "from the recorded raw accel+gyro and report disagreement vs the stored "
        "quaternion. Writes refusion.json and exits (no pose/shaft pipeline). Each source "
        "also carries `tilt`: the angle between the live and re-fused estimate of up in the "
        "sensor frame at address, top, impact and finish (the recorded phases when all four "
        "exist, else impact -1.0/-0.3/+1.0 s; `instants` says which), and "
        "finishVsAddressGravityDeg, the live filter's gravity residual over the 200 ms nearest "
        "the finish (trunk design section 7.2).");
    QCommandLineOption optRefuseBeta("refuse-beta",
        "Madgwick gain for re-fusion (default = production 0.05; perturb to confirm "
        "the tool detects a parameter change).", "float");
    QCommandLineOption optFullWindow("full-window", "Analyse the whole captured window (the in-app re-analyse convention) instead of the swing span");
    QCommandLineOption optForce("force-rerun", "Re-run pose/ball even when the recorded analysis versions match (analysis_versions.h)");
    QCommandLineOption optBind("bind",
        "Remap the role of recorded IMU binding <index> (0-based, in analysis.bindings[] "
        "order) to <role>: pelvis|thorax|t12|leadUpperArm|leadForearm|leadHand|trailThigh|"
        "leadThigh|club. For the kinematic-sequence truth capture "
        "(kinematic_sequence_design.md section 9): a belt and a chest Witmotion recorded in a "
        "session whose placement UX has no such slot. Repeatable.", "index=role");
    QCommandLineOption optIgnoreRole("ignore-role",
        "Drop the recorded IMU bindings with these roles before analysis (same names as --bind, "
        "comma-separated, repeatable; applied AFTER --bind), e.g. pelvis,thorax for the unbound "
        "half of the truth session's bound-vs-unbound comparison (trunk design section 13). Every "
        "binding on a dropped binding's sensor goes with it, so the stream is not analysed under "
        "another role. Echoed into runmeta.json as `ignoredRoles`.", "role[,role...]");
    QCommandLineOption optTrunkCalib("trunk-calib-from",
        "Replay the trunk stand-tall solve (imu_frame_contract.md section 5, solveTrunkSegment) "
        "from a session's trunk_ceremony.json, read through its Session (give the session folder, or the "
        "ceremony file in it; a loose copy outside any session is read as it is) (the standTall step's last 2.0 s per sensor, ending "
        "where the live solve's window ended, so the replay equals the live A/M) or from another "
        "recorded shot in which the golfer stood tall (in each of its IMU lanes the stillest 2.0 s "
        "window, least peak |gyro|). Either window is summarised and solved, and the result "
        "replaces alignA/mountM (and sets calibrated) on this swing's pelvis/thorax bindings, "
        "matched by sensor serial — applied after --bind and --ignore-role, before analysis. A "
        "failed solve or an unmatched serial warns and leaves the binding as recorded. The "
        "per-sensor record goes to result.json and runmeta.json as `trunkCalibration`.",
        "standTallSwingDir|sessionDir|trunk_ceremony.json");
    QCommandLineOption optDtl("dtl",
        "Run the down-the-line shaft tracker (dtl_shaft_tracker_design.md) beside the "
        "production analysis: pose the DTL stream, build the face-on witness from this "
        "run's own shaft track, and hand both to DtlShaftTracker. Writes pose_dtl.json, "
        "club_dtl.json and a `dtl` block in runmeta.json; result.json is untouched by the "
        "flag (it already carries the analysis's own analysis.poseDtl / clubDtl on any "
        "two-camera swing — the same tracker, see DtlShaftStage). Ignored on a swing "
        "with no DTL stream, and when --face-on names the DTL stream itself.");
    QCommandLineOption optDtlPose("dtl-pose",
        "Inject the DTL PoseTrack2D from JSON instead of running ViTPose on that stream "
        "(the pose-cache reuse --pose is for the face-on side). Pins it for BOTH consumers: "
        "the --dtl shaft block, and DtlPoseStage inside the analysis, which feeds the "
        "kinematic sequence's paired trunk route. Works without --dtl.", "file");
    QCommandLineOption optDtlCalib("dtl-calib",
        "The DTL camera's pose relative to the face-on camera, MEASURED: a JSON "
        "{calibrated, yawDeg, pitchDeg, rollDeg, offset:[x,y,z]} as camera_pose_sticks.h / "
        "tools/shaftlab/dtl_calib_solve.py write it from the two-camera protocol's stick "
        "clips. The shaft fusion and the 3-D synthetic shaft read it instead of assuming a "
        "level camera on the target line (dtl_continuous_track_design_update.md §4). An "
        "explicit shaft.fusion.* override still wins.", "file");
    // ── the club record, injected ────────────────────────────────────────────
    // A swing recorded before the app persisted capture.club carries no club
    // geometry at all, so job.bandCentersMm is empty and the E1 band matcher —
    // the one measurement that pins scale and butt offset — never runs. These
    // five say what club it was, from the tape measure, for swings the document
    // cannot answer for. Applied after the loader and before analysis, echoed
    // into runmeta.json under `clubOverride`; unset, nothing changes.
    QCommandLineOption optBands("bands",
        "Retro-band centres from the butt (mm), comma-separated, for a swing whose "
        "swing.json has no capture.club block: e.g. 308,362,560,758,808,854. Fills "
        "job.bandCentersMm so the E1 band matcher can lock.", "csv");
    QCommandLineOption optClubLen("club-length-mm",
        "Club length butt→sole (mm) for a swing with no capture.club block.", "mm");
    QCommandLineOption optHosel("hosel-mm",
        "Hosel offset from the butt (mm) for a swing with no capture.club block.", "mm");
    QCommandLineOption optShaftLen("shaft-length-mm",
        "Exposed shaft length (mm; grip end = hosel − this) for a swing with no "
        "capture.club block.", "mm");
    QCommandLineOption optHandsEnd("hands-end-mm",
        "Butt → bottom of the trail hand (mm) for a swing with no capture.club block.", "mm");
    QCommandLineOption optHeight("height-m",
        "The athlete's standing height (m) — the skeleton3d fit's scale prior — for a swing whose "
        "athlete block records none.", "m");
    QCommandLineOption optDag("dag",
        "Write the analysis's declared stage graph (pinpoint.analysisDag/1: every stage's "
        "reads/writes, the edges they imply, the serial groups) with THIS run's stage timeline "
        "to <file> — the input tools/analysis/analysis_dag.py draws (analysis_dag_design.md "
        "step A). Too big for every document, so only on request; result.json is untouched.",
        "file");
    QCommandLineOption optWriteBack("write-back",
        "Re-analyse the swing exactly as the in-app ReanalysisController does "
        "(reanalyzeShot, production defaults, no overrides) and write the fresh "
        "analysis back into the SOURCE swing.json, preserving capture/streams/review. "
        "Exclusive: every other option except the positional swing dir is ignored "
        "(and --force, --full-window, --session-type, --params, --pooled).");
    QCommandLineOption optLive("allow-in-progress",
        "--write-back only: also write back into a session whose session.json says it is in progress (one a crash "
        "left open). Without it such a session is refused, never written (D11): it is being recorded here or on "
        "another computer.");
    // skeleton3d session pool (swing_3d_viz_design.md §13.2 (C)): pass 2 holds a pool's values for
    // this swing fixed; --pool builds a pool from pass-1 result.json files.
    QCommandLineOption optCalib("skeleton-calib",
        "A skeleton3d session pool (skeleton3d_session.json): this swing's values (by its directory name) are held fixed.", "file");
    QCommandLineOption optPool("pool",
        "Pool mode: build a skeleton3d session pool from <dir>/*/result.json (see --pool-prefix, --pool-out).", "dir");
    QCommandLineOption optPoolPrefix("pool-prefix", "Pool mode: only the result directories whose name starts with this.", "str");
    QCommandLineOption optPoolOut("pool-out", "Pool mode: where to write the pool JSON.", "file");
    // #183's analysis A/B: a TEST switch, never product behaviour.
    QCommandLineOption optTone("tone-curve",
        "--out only: apply the display tone curve out = in^<exponent> (Video/display_tone.h; the Design Lead's "
        "0.80) to every decoded MP4 frame of a raw-Bayer camera before any stage sees it, so pose, the shaft "
        "trackers and the ball tracker all read curved frames. Exponent in [0.3, 3.0]; 1.0 is off. Off by default. "
        "Passed to the MP4 readers as the decode.toneExponent key. A stream that would read its raw sidecar fails "
        "the load (copy the swing without its .raw), and --write-back with it, or with --params carrying the key, "
        "is refused: a curved analysis never reaches a swing document. Recorded in runmeta.json's `tone` block and "
        "as result.json's source.toneExponent.", "exponent");
    QCommandLineOption optDocBlocks("doc-blocks",
        "--out only: also put into result.json the `summary` block and this pass's `imuIntegrity` / "
        "`captureIntegrity` verdicts, as a write-back of this analysis would store them. The verdicts "
        "are reached as reanalyzeShot reaches them; the source document, carrying them and this "
        "analysis, goes through the production writer into a scratch folder of <run> (no pose) and the three "
        "blocks are read back from it; the scratch is then removed. Unset, result.json is unchanged. "
        "For the refactor's parity baseline (tools/parity/).");
    cli.addOptions({ optOut, optParams, optTrace, optSession, optFaceOn, optImpact, optPose, optForce, optFullWindow,
                     optBall, optRefuse, optRefuseBeta, optWriteBack, optBind, optIgnoreRole, optTrunkCalib,
                     optDtl, optDtlPose, optDtlCalib,
                     optBands, optClubLen, optHosel, optShaftLen, optHandsEnd, optHeight,
                     optCalib, optPool, optPoolPrefix, optPoolOut, optDag, optDocBlocks, optLive, optTone });
    cli.process(app);

    // THE TOOLS' ONE ENTRY (tools/entry/tool_entry.h; the shot-ownership plan's phase 3): the swing is opened through its
    // Athlete, Session and Shot, and every read and write is the Shot's; the tool's own files go through its port. --out
    // READS ONLY (every store refuses every write); --write-back writes through Shot::applyAnalysis. A session in progress
    // is refused, to read and to write, unless --allow-in-progress (D11: DEC-158).
    pinpoint::tools::ToolEntryOptions entryOptions;
    entryOptions.write           = cli.isSet(optWriteBack);
    entryOptions.allowInProgress = cli.isSet(optLive);
    entryOptions.normFiles       = true;   // the norm slot reads the shipped and user norms (no RuleData; step 7.1)
    pinpoint::tools::ToolEntry entry(entryOptions);
    g_files = &entry.files();

    // ── Pool mode ────────────────────────────────────────────────────────────
    if (cli.isSet(optPool)) {
        const QString prefix = cli.value(optPoolPrefix);
        std::vector<std::pair<QString, QJsonObject>> swings;
        for (const QString &dir : g_files->inputFolders(cli.value(optPool))) {   // a run tree: one result.json per swing
            if (!prefix.isEmpty() && !QFileInfo(dir).fileName().startsWith(prefix)) continue;
            const auto bytes = readInput(dir + QStringLiteral("/result.json"));
            if (!bytes) continue;
            const QJsonObject res = QJsonDocument::fromJson(*bytes).object();
            const QString src = res.value(QStringLiteral("source")).toObject().value(QStringLiteral("swingDir")).toString();
            swings.push_back({ QFileInfo(src).fileName(),
                               res.value(QStringLiteral("analysis")).toObject().value(QStringLiteral("skeleton3d")).toObject() });
        }
        auto pool = pinpoint::skeleton3d::poolSkeletons(swings);
        pool.stageVersion = pinpoint::analysis::kSkeleton3DStageVersion;
        QString werr;
        if (!g_files->writeOutputFile(cli.value(optPoolOut), QJsonDocument(pinpoint::skeleton3d::sessionPoolToJson(pool)).toJson(), &werr))
            return fail(QStringLiteral("--pool-out: cannot write (%1)").arg(werr));
        std::fprintf(stderr, "[swinglab] pool: %d swings, %zu camera epoch(s), valid %d %s\n", pool.nSwings, pool.epochs.size(),
                     int(pool.valid), qPrintable(pool.reason));
        return pool.valid ? 0 : 1;
    }

    if (cli.positionalArguments().isEmpty() || (!cli.isSet(optOut) && !cli.isSet(optWriteBack)))
        return fail("usage: swinglab_run <swing_dir> --out <run_dir> [--params f] [--trace]\n"
                    "                    [--bind <index>=<role> ...] [--ignore-role <role[,role...]>]\n"
                    "                    [--trunk-calib-from <standTallSwingDir | sessionDir | trunk_ceremony.json>]\n"
                    "       swinglab_run <swing_dir> --write-back");
    const QString swingDir = cli.positionalArguments().first();

    // THE TOOL'S EDGE (DEC-90): the folder it was given becomes the swing's Shot here, once, through the entry (its
    // Athlete, its Session: a corpus or library session without a session file included); every read and write below
    // is the Shot's. A session in progress is refused here (D11), unless --allow-in-progress.
    QString openWhy;
    pinpoint::Shot *shot = entry.shot(swingDir, &openWhy);
    if (!shot)
        return fail(openWhy);
    // How the shot is read (refactor step 3.4b-ii): the RecordingSource its Shot hands out.
    const pinpoint::RecordingSource source = shot->recordingSource();
    // The swing's document, read once through its Shot when a provenance echo needs it (nothing else reads it).
    QJsonObject docRootCache;
    bool        docRootRead = false;
    const auto docRoot = [&]() -> const QJsonObject & {
        if (!docRootRead) {
            docRootCache = QJsonDocument::fromJson(shot->documentText()).object();
            docRootRead  = true;
        }
        return docRootCache;
    };

    // ── Write-back mode: the in-app re-analysis, headless ────────────────────
    // The in-app ReanalysisController's ONE write-back (reanalyse_and_persist.h):
    // reanalyzeShot (the shot read by its ShotRef through the RecordingReader) with DEFAULT
    // options (sessionType from the doc, span-bounded like a live shot, no tuning overrides),
    // then RecordingRepository::writeAnalysis into the shot — "analysis" and both integrity verdicts are replaced,
    // capture/streams/review ride through untouched, and the repository's empty-document
    // guard never replaces a document it could not read back. A launch-monitor-only swing
    // has nothing to re-analyse: its launch monitor rows are rebuilt from the reading it holds.
    // The pose tracks are always written back (#379 step 15: the app's "Save pose keypoints" setting is removed).
    if (cli.isSet(optWriteBack)) {
        using namespace pinpoint::analysis;
        // A CURVED ANALYSIS NEVER REACHES A SWING DOCUMENT (#183): the tone curve is the A/B's test input only.
        if (cli.isSet(optTone))
            return fail(QStringLiteral("--tone-curve with --write-back is refused: a curved analysis is never written "
                                       "into a swing document (use --out)"));
        // A SESSION IN PROGRESS IS NOT WRITTEN BY A TOOL (D11: DEC-158; H-14): the entry refused it above.
        pinpoint::PersistOptions persist;
        ReanalyzeOptions ropts;
        ropts.forceRerun = cli.isSet(optForce);
        ropts.fullWindow = cli.isSet(optFullWindow);
        // An EXPLICIT --session-type becomes the override (the option's default "1"
        // does not count) — the escape hatch for pre-reanalysis-era recordings that
        // never noted their session type. Everything else stays production-default.
        if (cli.isSet(optSession))
            ropts.sessionTypeOverride = cli.value(optSession).toInt();
        // --params with --write-back: a REVIEW write-back, the one way a swing's document can be
        // made by something other than the production defaults. For putting a candidate change in
        // front of the app on one swing (back the document up first); never for a library pass.
        if (cli.isSet(optParams)) {
            const auto pf = readInput(cli.value(optParams));
            if (!pf)
                return fail("cannot open params file");
            ropts.tuningOverrides = flattenParams(QJsonDocument::fromJson(*pf).object());
            if (ropts.tuningOverrides.contains(QStringLiteral("decode.toneExponent")))
                return fail(QStringLiteral("--params carrying decode.toneExponent with --write-back is refused: a curved "
                                           "analysis is never written into a swing document (use --out)"));
            std::fprintf(stderr, "[swinglab] write-back with %d tuning override(s) — NOT the production defaults\n",
                         int(ropts.tuningOverrides.size()));
        }
        // --pooled: run on a QThreadPool thread as the app's ReanalysisController does
        // (QtConcurrent::run), not the main thread — the pool's threads have the platform
        // default stack (512 KiB on macOS against the main thread's 8 MiB).
        // The write-back is the Shot's own (Shot::applyAnalysis, EVT-02), as in the app (R-REC-3; phase 3).
        const AnalysisWrite writeBack = [shot](const pinpoint::AnalysisOutcome &o, const pinpoint::PersistOptions &opt) {
            return shot->applyAnalysis(o, opt);
        };
        const bool deviceOnly = shot->documentIsDeviceOnly();
        PersistedReanalysis r;
        if (cli.isSet(optPooled)) {
            // PINPOINT_SWINGLAB_CVBUSY=1: another thread keeps OpenCV's parallel_for_ busy
            // (what the replay does in the app) while the analysis starts.
            std::atomic<bool> busyStop{ false };
            std::thread busy;
            if (qEnvironmentVariableIsSet("PINPOINT_SWINGLAB_CVBUSY"))
                busy = std::thread([&] {
                    cv::Mat big(1024, 1024, CV_8UC3, cv::Scalar(10, 20, 30)), out;
                    while (!busyStop.load()) cv::GaussianBlur(big, out, cv::Size(31, 31), 0);
                });
            QThreadPool::globalInstance()->start([&] { r = reanalyseAndPersist(writeBack, source, deviceOnly, persist, ropts); });
            QThreadPool::globalInstance()->waitForDone();
            busyStop = true;
            if (busy.joinable()) busy.join();
        } else {
            r = reanalyseAndPersist(writeBack, source, deviceOnly, persist, ropts);
        }
        if (r.deviceOnly) {
            if (!r.write.ok())
                return fail(QStringLiteral("launch monitor refresh failed: ") + r.write.error);
            std::fprintf(stderr, "[swinglab] write-back ok — launch monitor only, rows %s\n",
                         r.write.changed() ? "rebuilt" : "already current");
            return 0;
        }
        if (!r.analysed)
            return fail(QStringLiteral("re-analysis failed: ")
                        + (r.analysisError.isEmpty() ? QStringLiteral("no analysis detail") : r.analysisError));
        if (r.write.status == pinpoint::WriteResult::Status::NoDocument)
            return fail(QStringLiteral("swing document missing/unreadable (%1) — not overwriting").arg(r.write.error));
        if (!r.write.ok())
            return fail(QStringLiteral("write-back failed: ") + r.write.error);
        std::fprintf(stderr, "[swinglab] write-back ok — score %d\n", r.score);
        return 0;
    }
    const QString outDir   = cli.value(optOut);
    // THE --out GUARD (the shot-ownership plan's phase 3): an output folder that is a swing folder, or inside one, is
    // refused before anything runs. Before, --out <the swing's own folder> rewrote its document and then removed it.
    QString outWhy;
    g_out = g_files->openOutput(outDir, &outWhy);
    if (!g_out)
        return fail(QStringLiteral("refused: --out %1: %2").arg(outDir, outWhy));

    QElapsedTimer wall;
    wall.start();

    QVariantMap tuning;
    if (cli.isSet(optParams)) {
        const auto pf = readInput(cli.value(optParams));
        if (!pf)
            return fail("cannot open params file");
        tuning = flattenParams(QJsonDocument::fromJson(*pf).object());
    }
    // --tone-curve: the decode.toneExponent key the MP4 readers read (recording_loader.cpp). It wins over the
    // same key in --params. The loader refuses a value it can't use; this refuses one early, with the flag's name.
    if (cli.isSet(optTone)) {
        bool ok = false;
        const double e = cli.value(optTone).toDouble(&ok);
        if (!ok || !std::isfinite(e) || e < 0.3 || e > 3.0)
            return fail(QStringLiteral("--tone-curve %1: give an exponent in [0.3, 3.0] (1.0 is off)").arg(cli.value(optTone)));
        tuning.insert(QStringLiteral("decode.toneExponent"), e);
    }
    double toneExponent = 1.0;
    if (const auto it = tuning.constFind(QStringLiteral("decode.toneExponent")); it != tuning.cend())
        toneExponent = it->toDouble();   // an unusable value: the loader refuses it below, before any stage runs
    if (toneExponent != 1.0 && (cli.isSet(optPose) || cli.isSet(optDtlPose) || cli.isSet(optBall)))
        std::fprintf(stderr, "[swinglab] tone curve with injected tracks: --pose / --dtl-pose / --ball were made from "
                             "UNCURVED frames, so only the stages that still decode see the curve (runmeta tone.injected)\n");
    if (toneExponent != 1.0)
        std::fprintf(stderr, "[swinglab] TONE CURVE ON: every decoded MP4 frame of a raw-Bayer camera is curved "
                             "out = in^%.4g before analysis (#183's A/B; not the production input)\n", toneExponent);

    // ── Reconstruct (streaming) + resolve the job from swing.json ─────────────
    // The composition root of this run: the Recording is read through the domain's RecordingReader
    // (its store adapter), the job made by the one builder, and run — and judged — by the analysis
    // service, as the app's live capture and re-analysis are (step 1.5).
    const AnalysisService analysisService{};
    SwingLoadOptions lopts;
    lopts.faceOnExplicit  = cli.isSet(optFaceOn);
    lopts.faceOnSubstring = cli.value(optFaceOn);
    lopts.tuningOverrides = tuning;   // decode.* (the MP4 readers)
    LoadedSwing ls = SwingDiskLoader::load(source, lopts);
    if (!ls.ok)
        return fail(ls.error);
    SwingWindow     &window = *ls.window;
    ShotAnalysisJob &job    = ls.job;

    // ── --bind: remap a recorded binding's anatomical role ────────────────────
    // The kinematic-sequence truth capture (kinematic_sequence_design.md §9) straps
    // a Witmotion to the belt and one to the sternum in a session whose placement
    // UX knows no such slot, so the document records them with whatever role the
    // wizard assigned. The remap happens HERE, before anything reads the job, so
    // every downstream stage (ImuResample, BodyRotation, KinematicSequence) sees
    // the corrected role exactly as if the wizard had known it. Nothing is
    // written back to the source swing.json.
    for (const QString &spec : cli.values(optBind)) {
        const int eq = spec.indexOf(QLatin1Char('='));
        bool okIdx = false;
        const int idx = eq > 0 ? spec.left(eq).trimmed().toInt(&okIdx) : -1;
        const QString roleName = eq > 0 ? spec.mid(eq + 1).trimmed() : QString();
        if (!okIdx || idx < 0 || idx >= int(job.imuBindings.size()))
            return fail(QStringLiteral("--bind %1: no recorded binding at index %2 (%3 bindings)")
                            .arg(spec).arg(idx).arg(int(job.imuBindings.size())));
        SegmentRole found = SegmentRole::Unknown;
        if (!segmentRoleFromCliName(roleName, &found))
            return fail(QStringLiteral("--bind %1: unknown role '%2' (pelvis|thorax|t12|leadUpperArm|"
                                       "leadForearm|leadHand|trailThigh|leadThigh|club)")
                            .arg(spec, roleName));
        std::fprintf(stderr, "[swinglab] bind %d: role %d -> %s\n", idx,
                     int(job.imuBindings[size_t(idx)].role), roleName.toUtf8().constData());
        job.imuBindings[size_t(idx)].role = found;
    }

    // ── --ignore-role: the unbound half of the bound-vs-unbound comparison ───
    // Trunk design §13: every truth-session swing is analysed twice, bound and with the trunk
    // roles ignored. After --bind (so a remapped role is dropped by its NEW name) and before
    // anything reads the job. Dropping is by SENSOR, not only by binding: should the document
    // carry a second binding on the same source under another role, it goes too — an ignored
    // sensor must not come back into the analysis by a side door.
    QJsonObject ignoredRoles;
    if (cli.isSet(optIgnoreRole)) {
        QSet<int> dropRoles;
        QJsonArray roleNames;
        for (const QString &arg : cli.values(optIgnoreRole))
            for (const QString &part : arg.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                SegmentRole r = SegmentRole::Unknown;
                if (!segmentRoleFromCliName(part.trimmed(), &r))
                    return fail(QStringLiteral("--ignore-role: unknown role '%1' (pelvis|thorax|t12|"
                                               "leadUpperArm|leadForearm|leadHand|trailThigh|leadThigh|club)")
                                    .arg(part.trimmed()));
                dropRoles.insert(int(r));
                roleNames.append(part.trimmed());
            }
        QSet<SourceId> dropSources;
        for (const ImuSegmentBinding &b : job.imuBindings)
            if (dropRoles.contains(int(b.role)))
                dropSources.insert(b.source);
        std::vector<ImuSegmentBinding> kept;
        QJsonArray dropped;
        for (size_t i = 0; i < job.imuBindings.size(); ++i) {
            const ImuSegmentBinding &b = job.imuBindings[i];
            if (!dropSources.contains(b.source)) {
                kept.push_back(b);
                continue;
            }
            const QString serial = QString::fromStdString(window.formatOf(b.source).device_serial);
            const bool byRole = dropRoles.contains(int(b.role));
            dropped.append(QJsonObject{ { "index", int(i) }, { "serial", serial },
                                        { "role", segmentRoleName(b.role) },
                                        { "reason", byRole ? "role" : "sameSensor" } });
            ppInfo() << qPrintable(QStringLiteral("[swinglab] ignore-role: binding %1 (%2, sensor %3) dropped%4")
                                       .arg(int(i)).arg(segmentRoleName(b.role), serial,
                                            byRole ? QString() : QStringLiteral(" — its sensor carries an ignored role")));
        }
        if (dropped.isEmpty())
            ppWarn() << qPrintable(QStringLiteral("[swinglab] ignore-role: no recorded binding has any of the "
                                                  "roles %1 — nothing dropped")
                                       .arg(cli.values(optIgnoreRole).join(QLatin1Char(','))));
        job.imuBindings = std::move(kept);
        ignoredRoles = QJsonObject{ { "roles", roleNames }, { "dropped", dropped } };
    }

    // ── --trunk-calib-from: the stand-tall solve, on this swing's trunk bindings ──
    // Same place as --bind and for the same reason: before anything reads the job, so every
    // stage (ImuResample, BodyRotation, KinematicSequence, the phase segmenter's trunk axis)
    // sees the replayed A/M exactly as if the live ceremony had produced it. A failed solve is
    // never applied — the binding keeps what was recorded, and the run says so.
    QJsonObject trunkCalib;
    if (cli.isSet(optTrunkCalib)) {
        const QString stDir = cli.value(optTrunkCalib);
        // A stand-tall SHOT (a swing folder): its document through its Shot. Otherwise a CEREMONY: a session folder (its
        // trunk_ceremony.json) or a session's own ceremony file (trunk_ceremony.json, or trunk_ceremony_<n>.json kept
        // aside), each through its Session (Session::readTrunkCeremony); or a loose copy outside any session, the tool's
        // own input.
        const bool fromCeremony = !g_files->insideShotFolder(stDir);
        std::vector<StandTallLane> lanes;
        trunk_ceremony_file::Ceremony ceremony;
        if (fromCeremony) {
            QString cErr, rErr;
            std::optional<QByteArray> bytes;
            const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(stDir));
            const bool sessionFolder = g_files->inputExists(stDir, /*folder=*/true);
            if (sessionFolder || g_files->isSessionFile(stDir)) {
                const QString sessionDir = sessionFolder ? clean : clean.section(QLatin1Char('/'), 0, -2);
                const QString fileName   = sessionFolder ? QString() : clean.section(QLatin1Char('/'), -1, -1);
                pinpoint::Session *ses = entry.session(sessionDir, &rErr);
                if (ses) {
                    const QByteArray b = ses->readTrunkCeremony(fileName, &rErr);
                    if (!b.isEmpty()) bytes = b;
                    entry.release(ses);
                }
            } else {
                bytes = g_files->readInput(stDir, &rErr);
            }
            if (!bytes)
                return fail(QStringLiteral("--trunk-calib-from %1: cannot open (%2)").arg(stDir, rErr));
            if (!trunk_ceremony_file::fromJson(*bytes, &ceremony, &cErr))
                return fail(QStringLiteral("--trunk-calib-from %1: not a trunk ceremony (%2)").arg(stDir, cErr));
            if (!trunk_ceremony_file::lastStep(ceremony, trunk_ceremony_file::stepStandTall()))
                ppWarn() << qPrintable(QStringLiteral("[swinglab] trunk-calib: %1 has no standTall step").arg(stDir));
        } else {
            // The stand-tall shot through its own Shot (the entry), never by its folder.
            QString stErr;
            pinpoint::Shot *standTall = entry.shot(stDir, &stErr);
            const QJsonObject stRoot = standTall ? QJsonDocument::fromJson(standTall->documentText(&stErr)).object() : QJsonObject();
            if (stRoot.isEmpty())
                return fail(QStringLiteral("--trunk-calib-from %1: cannot read the swing document (%2)")
                                .arg(stDir, stErr));
            lanes = standTallLanes(stRoot);
            if (lanes.empty())
                ppWarn() << qPrintable(QStringLiteral("[swinglab] trunk-calib: %1 has no IMU lanes").arg(stDir));
        }

        QJsonObject sensors;
        QSet<QString> usedSerials;
        int nTrunk = 0, nApplied = 0;
        for (ImuSegmentBinding &b : job.imuBindings) {
            if (b.role != SegmentRole::Pelvis && b.role != SegmentRole::Thorax)
                continue;
            ++nTrunk;
            const QString serial = QString::fromStdString(window.formatOf(b.source).device_serial);
            const QString key = serial.isEmpty() ? QStringLiteral("(source %1)").arg(int(b.source)) : serial;
            const imu_calibration::TrunkSensor sensor = b.role == SegmentRole::Pelvis
                ? imu_calibration::TrunkSensor::Pelvis : imu_calibration::TrunkSensor::Thorax;
            QJsonObject rec{ { "role", segmentRoleName(b.role) }, { "matched", false }, { "applied", false } };
            imu_calibration::TrunkAlignment al;
            if (fromCeremony) {
                const trunk_ceremony_file::Lane *cl = trunk_ceremony_file::laneBySerial(ceremony, serial);
                trunk_ceremony_file::StandTallReplay rp;
                if (cl && cl->instrument == trunk_ceremony_file::instrumentWitmotion())
                    rp = trunk_ceremony_file::replayStandTall(ceremony, *cl, sensor);
                if (!rp.found) {
                    ppWarn() << qPrintable(QStringLiteral("[swinglab] trunk-calib: %1 binding on sensor %2 has %3 "
                                                          "in the ceremony — left as recorded")
                                               .arg(segmentRoleName(b.role), key,
                                                    cl ? QStringLiteral("no standTall step") : QStringLiteral("no lane")));
                    sensors.insert(key, rec);
                    continue;
                }
                usedSerials.insert(serial);
                al = rp.solve.alignment;
                const trunk_stand_tall::Slice &sl = rp.solve.slice;
                rec["standTallRole"] = cl->role;
                rec["window"] = QJsonObject{
                    { "step", rp.stepIndex }, { "windowEndUs", double(rp.windowEndUs) },
                    { "t0Us", sl.hi > sl.lo ? double(cl->tUs[sl.lo]) : 0.0 },
                    { "t1Us", sl.hi > sl.lo ? double(cl->tUs[sl.hi - 1]) : 0.0 },
                    { "samplesReceived", sl.w.samplesReceived }, { "samplesExpected", sl.w.samplesExpected },
                    { "shorterThanSpan", sl.shorterThanSpan }, { "rateHz", cl->configuredRateHz } };
                // The live record, beside the replay's: they should agree exactly.
                const QVariantMap live = ceremony.steps[size_t(rp.stepIndex)].result
                                             .value(sensor == imu_calibration::TrunkSensor::Pelvis
                                                        ? QStringLiteral("pelvis") : QStringLiteral("thorax")).toMap();
                if (!live.isEmpty())
                    rec["live"] = QJsonObject{ { "valid", live.value(QStringLiteral("valid")).toBool() },
                                               { "alignA", QJsonArray::fromVariantList(live.value(QStringLiteral("alignA")).toList()) },
                                               { "mountM", QJsonArray::fromVariantList(live.value(QStringLiteral("mountM")).toList()) } };
            } else {
                const auto lane = std::find_if(lanes.begin(), lanes.end(), [&](const StandTallLane &L) {
                    return !serial.isEmpty() && L.serial == serial;
                });
                if (lane == lanes.end()) {
                    ppWarn() << qPrintable(QStringLiteral("[swinglab] trunk-calib: %1 binding on sensor %2 has no lane "
                                                          "in the stand-tall shot — left as recorded")
                                               .arg(segmentRoleName(b.role), key));
                    sensors.insert(key, rec);
                    continue;
                }
                usedSerials.insert(serial);
                const StillestWindow sw = stillestWindow(*lane, kStandTallSpanS);
                if (sw.shorterThanSpan)
                    ppWarn() << qPrintable(QStringLiteral("[swinglab] trunk-calib: sensor %1's stand-tall lane is shorter "
                                                          "than %2 s — the whole lane is used").arg(key).arg(kStandTallSpanS));
                al = imu_calibration::solveTrunkSegment(sw.w, sensor);
                rec["standTallRole"] = segmentRoleName(SegmentRole(lane->role));
                rec["window"] = QJsonObject{
                    { "t0Us", double(lane->tUs[sw.lo]) }, { "t1Us", double(lane->tUs[sw.hi - 1]) },
                    { "samplesReceived", sw.w.samplesReceived }, { "samplesExpected", sw.w.samplesExpected },
                    { "peakGyroDps", double(sw.peakGyroDps) }, { "rateHz", lane->rateHz } };
            }
            const imu_calibration::TrunkSolveRecord &r = al.record;
            rec["matched"]       = true;
            rec["valid"]         = al.valid;
            rec["failure"]       = r.failure;
            rec["deltaTier"]     = r.deltaTier;
            rec["sigmaDeltaDeg"] = double(r.sigmaDeltaDeg);
            rec["alignA"]        = QJsonArray::fromVariantList(trunk_stand_tall::quatList(al.A));
            rec["mountM"]        = QJsonArray::fromVariantList(trunk_stand_tall::quatList(al.M));
            rec["residuals"] = QJsonObject{
                { "sampleFraction",        double(r.sampleFraction) },
                { "maxAbsGyroDps",         double(r.maxAbsGyroDps) },
                { "gravityErrPct",         double(r.gravityErrPct) },
                { "longAxisFromUpDeg",     double(r.longAxisFromUpDeg) },
                { "faceFromHorizontalDeg", double(r.faceFromHorizontalDeg) },
                { "samplesOk", r.samplesOk }, { "stillOk", r.stillOk }, { "gravityOk", r.gravityOk },
                { "longAxisOk", r.longAxisOk }, { "faceOk", r.faceOk } };
            const QString line = QStringLiteral(
                "[swinglab] trunk-calib: %1 %2 %3%4 — samples %5 gyro %6 dps gravity %7 % long axis %8 deg "
                "face %9 deg, %10 (sigma %11 deg)")
                .arg(segmentRoleName(b.role), key, al.valid ? QStringLiteral("VALID") : QStringLiteral("INVALID"),
                     r.failure.isEmpty() ? QString() : QStringLiteral(" (") + r.failure + QStringLiteral(")"))
                .arg(double(r.sampleFraction), 0, 'f', 3).arg(double(r.maxAbsGyroDps), 0, 'f', 2)
                .arg(double(r.gravityErrPct), 0, 'f', 2).arg(double(r.longAxisFromUpDeg), 0, 'f', 1)
                .arg(double(r.faceFromHorizontalDeg), 0, 'f', 1).arg(r.deltaTier)
                .arg(double(r.sigmaDeltaDeg), 0, 'f', 1);
            if (al.valid) {
                b.alignA = al.A;
                b.mountM = al.M;
                b.anatCalibrated = true;
                b.calibrated     = true;
                b.trunkCalib     = trunk_stand_tall::provenanceFrom(al);   // §6.8, as the live solve records it
                rec["applied"] = true;
                ++nApplied;
                ppInfo() << qPrintable(line);
            } else {
                ppWarn() << qPrintable(line + QStringLiteral(" — NOT applied, binding left as recorded"));
            }
            sensors.insert(key, rec);
        }
        if (nTrunk == 0)
            ppWarn() << qPrintable(QStringLiteral("[swinglab] trunk-calib: this swing has no pelvis/thorax binding — "
                                                  "nothing to calibrate (use --bind to name them)"));
        // Trunk lanes in the source that no trunk binding here asked for — usually a sensor swap
        // between the source and this swing, worth seeing in the record.
        QJsonArray unmatched;
        if (fromCeremony) {
            for (const trunk_ceremony_file::Lane &L : ceremony.lanes)
                if (!usedSerials.contains(L.serial)
                    && (L.role == QLatin1String("pelvis") || L.role == QLatin1String("thorax")))
                    unmatched.append(QJsonObject{ { "serial", L.serial }, { "role", L.role } });
        } else {
            for (const StandTallLane &L : lanes)
                if (!usedSerials.contains(L.serial)
                    && (L.role == int(SegmentRole::Pelvis) || L.role == int(SegmentRole::Thorax)))
                    unmatched.append(QJsonObject{ { "serial", L.serial },
                                                  { "role", segmentRoleName(SegmentRole(L.role)) } });
        }
        trunkCalib = QJsonObject{ { "source", stDir },
                                  { "sourceKind", fromCeremony ? QStringLiteral("trunkCeremony") : QStringLiteral("standTallShot") },
                                  { "windowS", kStandTallSpanS },
                                  { "trunkBindings", nTrunk }, { "applied", nApplied },
                                  { "sensors", sensors }, { "unmatchedStandTallLanes", unmatched } };
    }

    // ── Orientation re-fusion parity (corpus-1 gate E1) ──────────────────────
    // Independent of impact / pose / shaft: re-fuse the IMU offline and compare to
    // the stored quaternion, then exit. Run this on pilot swings BEFORE bulk
    // capture to prove the corpus is post-hoc-tunable (the raw data is persisted
    // but the live filter must reproduce from it). bindings=0 here is the same
    // fatal capture gap the Tier-0 gate guards against.
    if (cli.isSet(optRefuse)) {
        std::fprintf(stderr, "[swinglab] window rebuilt: %zu entries (%s)\n",
                     window.entries().size(), ls.usedRaw ? "raw" : "mp4");
        const double beta = cli.isSet(optRefuseBeta) ? cli.value(optRefuseBeta).toDouble() : -1.0;
        const qint64 t0Us = qint64(documentAnalysisOriginUs(docRoot()));
        const RefusionInstants inst = refusionInstants(ls.analysisIn, t0Us, job.impactUs);
        return runRefusionParity(window, job.imuBindings, outDir, beta, tuning, job.impactUs, inst);
    }

    // CLI overrides on the resolved job. Session type: explicit option wins; else
    // the recorded capture.sessionType (load()); else the option default (1).
    job.tuningOverrides = tuning;
    // --full-window on the --out path too: the whole captured window, one pass, every frame
    // posed (no two-pass coarse/dense schedule). The trunk hop analysis needs the dense pose.
    job.fullWindow      = cli.isSet(optFullWindow);
    if (cli.isSet(optPose)) {
        job.poseTrackPath = cli.value(optPose);
        job.poseTrackJson = readInjectedTrack(job.poseTrackPath);
    }
    // --dtl-pose pins the DOWN-THE-LINE pose for the analyzer too, not only for the --dtl shaft
    // block below. DtlPoseStage (analysis_pipeline.cpp) runs inside analyze() on any swing with a
    // down-the-line stream, and pose inference is not deterministic — so a corpus pass over the
    // paired trunk route is only reproducible if the same cached track goes in every time. Set
    // BEFORE analyze(), and independent of --dtl: pinning the pose for the sequence does not
    // imply running the DTL shaft tracker.
    if (cli.isSet(optDtlPose)) {
        job.poseDtlTrackPath = cli.value(optDtlPose);
        job.poseDtlTrackJson = readInjectedTrack(job.poseDtlTrackPath);
    }
    if (cli.isSet(optDtlCalib)) {
        const auto cf = readInput(cli.value(optDtlCalib));
        if (!cf)
            return fail("cannot open --dtl-calib file");
        const QJsonObject o = QJsonDocument::fromJson(*cf).object();
        auto &cal = job.dtlCameraCalib;
        cal.calibrated = o.value("calibrated").toBool(true);
        cal.yawDeg   = o.value("yawDeg").toDouble();
        cal.pitchDeg = o.value("pitchDeg").toDouble();
        cal.rollDeg  = o.value("rollDeg").toDouble();
        const QJsonArray off = o.value("offset").toArray();
        for (int k = 0; k < 3 && k < off.size(); ++k) cal.offsetM[k] = off.at(k).toDouble();
        cal.source = cli.value(optDtlCalib);
        std::fprintf(stderr, "[swinglab] dtl-calib: %s yaw %.2f pitch %.2f roll %.2f offset (%.3f, %.3f, %.3f) m\n",
                     cal.calibrated ? "calibrated" : "NOT calibrated", cal.yawDeg, cal.pitchDeg, cal.rollDeg,
                     cal.offsetM[0], cal.offsetM[1], cal.offsetM[2]);
    }
    if (cli.isSet(optBall)) {
        job.ballTrackPath = cli.value(optBall);
        job.ballTrackJson = readInjectedTrack(job.ballTrackPath);
    }
    if (cli.isSet(optSession) || job.sessionType < 0)
        job.sessionType = cli.value(optSession).toInt();
    if (cli.isSet(optImpact)) {
        job.impactUs = cli.value(optImpact).toLongLong();
        // The run's impact, on the Recording too: the integrity verdicts are judged against it.
        ls.recording.capture.impactUs = job.impactUs - ls.recording.t0Us;
    }
    if (job.impactUs <= 0)
        return fail("no impact instant (no recorded Impact phase; pass --impact-us)");

    // ── the club record, injected (--bands / --club-length-mm / …) ───────────
    // The six 2026-07-04 dev swings predate capture.club, so the loader leaves
    // job.bandCentersMm empty and the E1 band matcher never gets a chance. These
    // put the tape-measured club back on the job exactly where SwingDiskLoader
    // would have, one field at a time — only the ones given, so a run with none
    // of them is bit-identical to the run before they existed. Nothing is written
    // back to the source swing.json.
    QJsonObject clubOverride;
    {
        const auto mm = [&](const QCommandLineOption &opt, const QString &name,
                            double *dst, double scale) -> QString {
            if (!cli.isSet(opt)) return {};
            bool ok = false;
            const double v = cli.value(opt).toDouble(&ok);
            if (!ok || v <= 0.0)
                return QStringLiteral("--%1 %2: not a positive number")
                           .arg(name, cli.value(opt));
            *dst = v * scale;
            clubOverride[name] = v;
            return {};
        };
        QString err = mm(optClubLen,  "club-length-mm",  &job.clubLengthM,     0.001);
        if (err.isEmpty() && cli.isSet(optClubLen)) job.clubLengthKnown = true;
        if (err.isEmpty()) err = mm(optHosel,    "hosel-mm",         &job.hoselFromButtMm, 1.0);
        if (err.isEmpty()) err = mm(optShaftLen, "shaft-length-mm",  &job.shaftLengthMm,   1.0);
        if (err.isEmpty()) err = mm(optHandsEnd, "hands-end-mm",     &job.handsEndMm,      1.0);
        if (err.isEmpty()) err = mm(optHeight,   "height-m",         &job.athleteHeightM,  1.0);
        if (!err.isEmpty())
            return fail(err);
        if (cli.isSet(optCalib)) {
            const auto pf = readInput(cli.value(optCalib));
            if (!pf) return fail(QStringLiteral("--skeleton-calib: cannot read"));
            const auto pool = pinpoint::skeleton3d::sessionPoolFromJson(QJsonDocument::fromJson(*pf).object());
            pinpoint::skeleton3d::SkeletonCalib c;
            if (!pinpoint::skeleton3d::calibFor(pool, QFileInfo(swingDir).fileName(), c))
                return fail(QStringLiteral("--skeleton-calib: %1 is not in the pool").arg(QFileInfo(swingDir).fileName()));
            job.skeletonCalib = c;
        }
        if (cli.isSet(optBands)) {
            std::vector<double> bands;
            QJsonArray echo;
            const QStringList parts = cli.value(optBands).split(QLatin1Char(','), Qt::SkipEmptyParts);
            if (parts.isEmpty())
                return fail("--bands: no band centres in the list");
            for (const QString &p : parts) {
                bool ok = false;
                const double v = p.trimmed().toDouble(&ok);
                if (!ok || v <= 0.0)
                    return fail(QStringLiteral("--bands '%1': not a positive number (mm from the butt)")
                                    .arg(p.trimmed()));
                bands.push_back(v);
                echo.append(v);
            }
            // Ascending from the butt is the E1 matcher's contract, not a nicety —
            // an out-of-order list would lock to the wrong band and say nothing.
            if (!std::is_sorted(bands.begin(), bands.end()))
                return fail("--bands: centres must ascend from the butt");
            job.bandCentersMm = bands;
            clubOverride[QStringLiteral("bands")] = echo;
        }
        if (!clubOverride.isEmpty())
            std::fprintf(stderr, "[swinglab] club override: %s\n",
                         QJsonDocument(clubOverride).toJson(QJsonDocument::Compact).constData());
    }

    std::fprintf(stderr, "[swinglab] window rebuilt: %zu entries (%s)\n",
                 window.entries().size(), ls.usedRaw ? "raw" : "mp4");

    // Provenance for runmeta — re-read the document for the capture echo and the
    // corpus calibration verdict (independent of the reconstruction).
    const QJsonObject root = docRoot();
    const QJsonObject captureIn = root["capture"].toObject();
    int calibKnown = 0, calibTrue = 0;
    for (const QJsonValue &bv : root["analysis"].toObject()["bindings"].toArray()) {
        const QJsonObject b = bv.toObject();
        if (b.contains("calibrated")) {
            ++calibKnown;
            if (b["calibrated"].toBool()) ++calibTrue;
        }
    }

    // ── Run the production pipeline ──────────────────────────────────────────
    const qint64 buildMs = wall.elapsed();
    // The analysis service: the production analyzer on the (edited) job, and the Recording's two
    // integrity verdicts by the one rule — what a write-back of this analysis would store.
    AnalysedRecording analysed = analysisService.analyseJob(ls.recording, job);
    ShotAnalysisResult result = std::move(analysed.analysis);
    // gates decided while LOADING the swing (a HackMotion lane that would not bind) belong to its
    // analysis too — reanalyzeSwingDir appends them the same way (trust stage 6)
    if (result.detail && !ls.loadGates.empty())
        result.detail->gates.insert(result.detail->gates.end(), ls.loadGates.begin(), ls.loadGates.end());
    const qint64 analyzeMs = wall.elapsed() - buildMs;
    std::fprintf(stderr, "[swinglab] analysis %s in %lld ms (score %d)%s%s\n",
                 result.ok ? "ok" : "FAILED", (long long)analyzeMs, result.score,
                 result.ok ? "" : ": ", result.ok ? "" : result.error.toUtf8().constData());

    // ── Outputs ──────────────────────────────────────────────────────────────
    QJsonObject manifest;
    manifest["schema"]  = "pinpoint.swinglab/1";
    manifest["source"]  = QJsonObject{ { "swingDir", swingDir },
                                       { "frames", ls.usedRaw ? "raw" : "mp4" } };
    if (toneExponent != 1.0) {   // only when on: a run without --tone-curve writes the result it always did
        QJsonObject src = manifest["source"].toObject();
        src["toneExponent"] = toneExponent;
        manifest["source"] = src;
    }
    QString werr;

    // --doc-blocks: the summary and the two data-integrity verdicts AS A WRITE-BACK WOULD STORE
    // THEM. The verdicts are the analysis service's (integrityFor, the one rule every path uses: the
    // IMU re-fusion only when the recording says Madgwick, the capture check against the recorded
    // window with the impact camera and off-clock lanes exempt from coverage). The summary is built by
    // the production writer from the whole source document (its capture, streams, review and launch
    // monitor), so it is written through RecordingRepository::create into a scratch folder and read
    // back; nothing here re-derives a field.
    QJsonObject docBlocks;
    if (cli.isSet(optDocBlocks) && result.detail) {
        const std::optional<pinpoint::ImuRefusionVerdict>      &imuV = analysed.integrity.imu;
        const std::optional<pinpoint::CaptureIntegrityVerdict> &capV = analysed.integrity.capture;
        QJsonObject full = root;
        pinpoint::applyImuIntegrity(full, imuV ? &*imuV : nullptr);
        pinpoint::applyCaptureIntegrity(full, capV ? &*capV : nullptr);
        QString derr;
        pinpoint::NewRecording scratch;
        scratch.header   = full;
        scratch.analysis = result.detail.get();
        pinpoint::PersistOptions noPose;
        // Not a shot: the document as the store writes it, made in a scratch of this run's own output folder.
        const QJsonObject written = g_out->analysisDocument(scratch, noPose, &derr);
        if (!written.isEmpty()) {
            for (const char *k : { "summary", "imuIntegrity", "captureIntegrity" })
                if (written.contains(QLatin1String(k)))
                    docBlocks.insert(QLatin1String(k), written.value(QLatin1String(k)));
        } else {
            std::fprintf(stderr, "[swinglab] --doc-blocks: document write failed: %s\n",
                         derr.toUtf8().constData());
        }
    }

    if (result.detail) {
        // result.json stays JSON — it is a research output read by the Python rigs, not a library
        // document. The production writer builds it (so it is exactly what write-back would store),
        // into the run dir as swing.ppsw; it is then re-emitted as JSON and the .ppsw dropped.
        // Written atomically (src/Core/atomic_write.h), so a reused --out dir gets the NEW result — the old
        // rename-onto-an-existing-file failed silently and left the previous run's result behind.
        pinpoint::NewRecording resultDoc;
        resultDoc.header   = manifest;
        resultDoc.analysis = result.detail.get();
        QJsonObject doc = g_out->analysisDocument(resultDoc, {}, &werr);
        if (doc.isEmpty()) {
            std::fprintf(stderr, "[swinglab] result write failed: %s\n",
                         werr.toUtf8().constData());
        } else {
            doc.remove(QStringLiteral("summary"));   // the library's list index; not analysis
            if (cli.isSet(optDocBlocks))
                for (auto it = docBlocks.constBegin(); it != docBlocks.constEnd(); ++it)
                    doc.insert(it.key(), it.value());
            if (!trunkCalib.isEmpty())                // --trunk-calib-from: what was solved and applied
                doc.insert(QStringLiteral("trunkCalibration"), trunkCalib);
            if (!g_out->write(QStringLiteral("result.json"), QJsonDocument(doc).toJson(QJsonDocument::Compact), &werr))
                std::fprintf(stderr, "[swinglab] result.json write failed %s\n",
                             werr.toUtf8().constData());
        }
    }

    QJsonObject meta;
    meta["swingDir"]    = swingDir;
    meta["frames"]      = ls.usedRaw ? "raw" : "mp4";
    meta["ok"]          = result.ok;
    meta["error"]       = result.error;
    meta["score"]       = result.score;
    meta["buildMs"]     = buildMs;
    meta["analyzeMs"]   = analyzeMs;
    // Per-stage analyzer wall times (plan §2 telemetry) — self-reported by the
    // analyzer, echoed next to the harness-measured analyzeMs. -1 when a stage
    // did not run (no camera / no pose frames).
    if (result.detail) {
        meta["poseMs"]  = result.detail->timings.poseMs;
        meta["ballMs"]  = result.detail->timings.ballMs;
        meta["shaftMs"] = result.detail->timings.shaftMs;
        meta["totalMs"] = result.detail->timings.totalMs;
        meta["poseDtlMs"] = result.detail->timings.poseDtlMs;
        // The step-0 pose split, same shape as swing.json analysis.timings.pose
        // (pose_inference_performance_plan.md) — only for cameras posed this run.
        QJsonObject pose;
        if (result.detail->timings.poseFaceOn.measured())
            pose["faceOn"] = result.detail->timings.poseFaceOn.toJson();
        if (result.detail->timings.poseDtl.measured())
            pose["dtl"] = result.detail->timings.poseDtl.toJson();
        if (!pose.isEmpty())
            meta["pose"] = pose;
        // Every stage as it ran — the same list as result.json analysis.timings.stages
        // (analysis_dag_design.md step A), here so a sweep can read the timeline without
        // opening the result.
        if (!result.detail->timings.stages.empty()) {
            QJsonArray stages;
            for (const auto &st : result.detail->timings.stages) {
                QJsonObject so{ { "name", st.name }, { "ran", st.ran }, { "ms", st.ms },
                                { "startMs", st.startMs }, { "endMs", st.endMs }, { "thread", st.thread } };
                if (!st.source.isEmpty()) so["source"] = st.source;
                if (!st.skipReason.isEmpty()) so["skipReason"] = st.skipReason;
                stages.append(so);
            }
            meta["stages"] = stages;
        }
    }
    if (cli.isSet(optDag)) {
        const QJsonObject dag = pinpoint::analysis::analysisGraphJson(
            result.detail ? &result.detail->timings.stages : nullptr, &job);
        if (!g_files->writeOutputFile(cli.value(optDag), QJsonDocument(dag).toJson()))
            std::fprintf(stderr, "[swinglab] cannot write --dag %s\n", cli.value(optDag).toUtf8().constData());
        else
            std::fprintf(stderr, "[swinglab] dag: %s\n", cli.value(optDag).toUtf8().constData());
    }
    meta["params"]      = QJsonObject::fromVariantMap(tuning);
    meta["impactUs"]    = job.impactUs;
    meta["bindings"]    = int(job.imuBindings.size());
    meta["host"]        = QSysInfo::machineHostName();
    meta["platform"]    = QSysInfo::prettyProductName();
    meta["sessionType"] = job.sessionType;
    // Verbatim capture echo (empty object for legacy swings) + the corpus
    // calibration verdict: true/false when recorded, null when unknown.
    meta["capture"]    = captureIn;
    meta["calibrated"] = calibKnown == 0 ? QJsonValue(QJsonValue::Null)
                                         : QJsonValue(calibTrue == calibKnown);
    // The tone curve (--tone-curve, #183's A/B), in every run so a run says whether it was curved: the exponent
    // (1.0 = off) and, per camera, whether its frames came from the MP4 or the raw sidecar (the loader's rule: the
    // sidecar when its file exists), whether they were curved (the loader's rule: MP4 frames of a raw-Bayer
    // source), and the byte histogram (B, G and R together) of its first window frame, read back through the
    // window as every stage reads it. Curved, that histogram is the uncurved run's mapped through the table: the
    // proof it was applied, and applied once. Read after the analysis, so the analysis stages' decode order is
    // untouched (--trace and --dtl run after it: the decoder is frame-accurate, so their frames are the same).
    // `injected` names the tracks this run loaded instead of computing (--pose, --dtl-pose, --ball): made from
    // uncurved frames, they are not curved by this run.
    {
        QJsonObject tone;
        tone["exponent"] = toneExponent;
        QJsonArray injected;
        if (cli.isSet(optPose))    injected.append("pose");
        if (cli.isSet(optDtlPose)) injected.append("dtlPose");
        if (cli.isSet(optBall))    injected.append("ball");
        tone["injected"] = injected;
        QJsonArray cams;
        for (const QJsonValue &sv : root["streams"].toArray()) {
            const QJsonObject s = sv.toObject();
            if (s["kind"].toString() != QLatin1String("video"))
                continue;
            const QString serial = s["source"].toObject()["serial"].toString();
            const QString pf     = s["source"].toObject()["pixelFormat"].toString();
            // Raw when the stream has a raw sidecar and the loader read frames from one (LoadedSwing::usedRaw).
            const bool    raw    = s.contains("raw") && ls.usedRaw;
            QJsonObject c;
            c["alias"]       = s["alias"].toString();
            c["serial"]      = serial;
            c["pixelFormat"] = pf;
            c["frames"]      = raw ? "raw" : "mp4";
            c["toned"]       = toneExponent != 1.0 && !raw
                            && pinpoint::isRawBayerFormat(pinpoint::pixelFormatFromName(pf.toStdString()));
            for (const IndexEntry &e : window.entries()) {
                const FormatDescriptor &fd = window.formatOf(e.source_id);
                if (!std::holds_alternative<CameraFormat>(fd.format) || fd.device_serial != serial.toStdString())
                    continue;
                const SourceRing::ReadHandle h = window.payloadOf(e);
                if (h.data && h.bytes > 0) {
                    std::array<qint64, 256> hist{};
                    const auto *b = reinterpret_cast<const std::uint8_t *>(h.data);
                    for (size_t i = 0; i < h.bytes; ++i) ++hist[b[i]];
                    QJsonArray ha;
                    for (qint64 n : hist) ha.append(n);
                    c["firstFrameUs"]    = qint64(e.timestamp_us);
                    c["firstFrameBytes"] = qint64(h.bytes);
                    c["firstFrameHist"]  = ha;
                }
                break;
            }
            cams.append(c);
        }
        tone["cameras"] = cams;
        meta["tone"] = tone;
    }
    // Only when something was injected — a run without the club flags writes the
    // same runmeta.json it always did.
    if (!clubOverride.isEmpty())
        meta["clubOverride"] = clubOverride;
    // Same rule for the binding edits: only when asked for.
    if (!ignoredRoles.isEmpty())
        meta["ignoredRoles"] = ignoredRoles;
    if (!trunkCalib.isEmpty())
        meta["trunkCalibration"] = trunkCalib;
    // Written here as always, and AGAIN at the end of a --dtl run once the `dtl`
    // block exists — so a run without --dtl produces exactly the file it did before.
    const auto writeRunmeta = [&]() {
        QString merr;
        if (!g_out->write(QStringLiteral("runmeta.json"), QJsonDocument(meta).toJson(), &merr))
            std::fprintf(stderr, "[swinglab] cannot write runmeta.json: %s\n", merr.toUtf8().constData());
    };
    writeRunmeta();

    // ── Trace / DTL (both re-run the shaft stages with the sinks) ────────────
    // --trace and --dtl want the same thing from the face-on side: this swing's
    // decide trace. It is produced once here; --trace then writes trace.jsonl from
    // it exactly as it always did, and --dtl reads the tier/phase/chirality columns
    // into the face-on witness (dtl_shaft_tracker_design.md §5.3).
    const bool dtlAsked = cli.isSet(optDtl);
    const bool wantDtl  = dtlAsked && job.dtlSource != kInvalidSourceId;
    if (dtlAsked && !wantDtl) {
        // Name the streams that WERE there. "No down-the-line stream" on a swing
        // that plainly has two cameras is an accusation without evidence — the
        // alias and the recorded perspective are what the resolver read, so print
        // them and the reason is on the line rather than in a debugger.
        std::fprintf(stderr, "[swinglab] dtl: no down-the-line stream on this swing "
                             "(or --face-on named it) — ignoring --dtl\n");
        for (const QJsonValue &sv : root[QStringLiteral("streams")].toArray()) {
            const QJsonObject s = sv.toObject();
            if (s[QStringLiteral("kind")].toString() != QLatin1String("video"))
                continue;
            const QJsonObject setup = s[QStringLiteral("setup")].toObject();
            std::fprintf(stderr, "[swinglab] dtl:   stream alias='%s' file='%s' perspective=%s\n",
                         s[QStringLiteral("alias")].toString().toUtf8().constData(),
                         s[QStringLiteral("file")].toString().toUtf8().constData(),
                         s.contains(QStringLiteral("setup"))
                             ? QByteArray::number(setup[QStringLiteral("perspective")].toInt()).constData()
                             : "(none)");
        }
    }
    // The witness is the face-on side of the DTL pass; with no face-on camera
    // there is nothing to witness with, and the block below would not run anyway.
    if (dtlAsked && job.faceOnCameraCount == 0)
        std::fprintf(stderr, "[swinglab] dtl: no face-on camera on this swing — no witness "
                             "is possible, ignoring --dtl\n");
    if ((cli.isSet(optTrace) || wantDtl) && job.faceOnCameraCount > 0) {
        // Same data-driven grid as the live PhaseSegmenter fuse in
        // shot_processor.cpp — the default 200 here silently diverged from the
        // app the moment the live side started asking gridHzForWindow(), so a
        // trace re-run of a high-rate capture segmented differently offline
        // than it did live, which is the one thing a trace must never do.
        const FusedStreams streams = ImuVisionFuser::fuse(
            window, job.imuBindings,
            ImuVisionFuser::gridHzForWindow(window, job.imuBindings));
        const Segmentation seg = PhaseSegmenter::segment(streams, job.impactUs);
        ShotAnalysisRunnerOptions opt;
        opt.impactUs   = job.impactUs;
        opt.handedness = job.handedness;
        // The trace is the PRODUCTION run's shaft stages re-run with sinks — it
        // must see the analyzer's own pose, not a second independent one. The
        // analyzer poses two-pass/span-bounded on a camera-only swing while a
        // fresh run here is a plain full-window pass; the two grip tracks build
        // DIFFERENT hands-only phase models, and on 2026-09-10 the trace's sane
        // model masked a collapsed production one (unmarked 6-iron 0004/0005:
        // no Backswing phase, 150–160° at P2 in result.json, 4° in the trace).
        // Fresh run only when production produced no pose at all.
        const bool reuseProd = result.detail && !result.detail->pose2d.frames.empty();
        const PoseTrack2D pose = reuseProd ? result.detail->pose2d
            : job.poseTrackPath.isEmpty()
                ? PoseRunner::run(window, job.cameraSources.front(), opt)
                : PoseRunner::fromInjectedJson(job.poseTrackJson, job.cameraSources.front());
        // v3.4 (plan §3): same 3-way ball resolution as PipelineAnalyzer::analyze()
        // — explicit --ball injection wins, else whatever the swing.json/job
        // already carries, else replay the production ball detector offline.
        const BallTrack2D ball = reuseProd ? result.detail->ball
            : !job.ballTrackPath.isEmpty()
            ? BallRunner::fromInjectedJson(job.ballTrackJson, job.cameraSources.front())
            : (!job.ballTrack.frames.empty()
                   ? job.ballTrack
                   : BallRunner::run(window, job.cameraSources.front(), pose, opt,
                                     job.ballSearchRoi, job.ballBaseline));
        // ONE traced run, and its track is KEPT. Everything the face-on witness
        // publishes — θ, θ̇, visible length, flags, tier, phase, chirality — comes
        // from this one object pair, because a witness assembled from two runs is
        // registered against neither: the θ of run A carrying the tiers of run B
        // is wrong on exactly the frames where the runs disagree, and a count
        // comparison cannot see that.
        ShaftTracker::ShaftTrace trace;
        const ShaftTrack2D tracedFo =
            ShaftTracker::track(window, pose, ball, streams, seg, job, &trace);

        if (cli.isSet(optTrace)) {
            QString terr;
            const std::unique_ptr<QIODevice> tf = g_out->openStream(QStringLiteral("trace.jsonl"), &terr);
            if (!tf) {
                std::fprintf(stderr, "[swinglab] cannot write trace.jsonl: %s\n", terr.toUtf8().constData());
                return result.ok ? 0 : 2;
            }
            // v3.0-r1 per-emitted-frame diagnostics: DP θ, reconciled θ, ψ residual,
            // tier (0 pred/1 ray/2 band/3 recon/4 wedge), phase.
            static const char *kTierName[] = { "pred", "ray", "band", "recon", "wedge", "seg" };
            // Stage-2 head tiers (clubhead_track HeadTier): off/pred/meas.
            static const char *kHeadTierName[] = { "off", "pred", "meas" };
            for (size_t i = 0; i < trace.frameIdx.size(); ++i) {
                const int f = trace.frameIdx[i];
                const double psi = (f < int(trace.recon.psiResid.size())) ? trace.recon.psiResid[f]
                                                                          : std::numeric_limits<double>::quiet_NaN();
                QJsonObject line{
                    { "frame", f },
                    { "phase", int(trace.phases.phase[size_t(f)]) },
                    { "tier", (trace.tier[i] >= 0 && trace.tier[i] < 6) ? kTierName[trace.tier[i]] : "?" },
                    { "theta_dp", trace.dp.thetaDeg[size_t(f)] },
                    { "theta_out", trace.thetaDeg[i] },
                    { "conf", trace.conf[i] },
                    { "psi_err", std::isnan(psi) ? QJsonValue() : QJsonValue(psi) },
                    { "recon", f < int(trace.recon.recon.size()) ? bool(trace.recon.recon[size_t(f)]) : false } };
                // 2026-10-01 (tracker_robustness): the frame's own time and grip (from the
                // kept track's samples, one per coverage frame), both forearm angles and
                // the ball direction where the address well applied — so a claim about
                // the address can be checked from the trace alone.
                if (f < int(tracedFo.samples.size())) {
                    const ShaftSample2D &sm = tracedFo.samples[size_t(f)];
                    line.insert("t_us", double(sm.t_us));
                    line.insert("grip", QJsonArray{ sm.gripPx.x(), sm.gripPx.y() });
                    line.insert("theta_final", sm.thetaRad * 180.0 / 3.14159265358979323846);
                    line.insert("flags", int(sm.flags));
                    // Shaft uncertainty (shaft_uncertainty_propagation_design.md): the published σθ
                    // and gross risk, only when the pass assessed them.
                    if (sm.sigmaThetaDeg >= 0.f) line.insert("sig_theta", double(sm.sigmaThetaDeg));
                    if (sm.pGross >= 0.f)        line.insert("p_gross", double(sm.pGross));
                }
                // U5 forward–backward summary at every traced temperature: fb_sigma / fb_palt are
                // arrays parallel to the summary line's fbTemps.
                if (!trace.fbTemps.empty()) {
                    QJsonArray fs, fa;
                    for (size_t ti = 0; ti < trace.fbTemps.size(); ++ti) {
                        const double sv = f < int(trace.fbSigma[ti].size()) ? trace.fbSigma[ti][size_t(f)] : std::numeric_limits<double>::quiet_NaN();
                        const double av = f < int(trace.fbPAlt[ti].size())  ? trace.fbPAlt[ti][size_t(f)]  : std::numeric_limits<double>::quiet_NaN();
                        fs.append(std::isfinite(sv) ? QJsonValue(sv) : QJsonValue());
                        fa.append(std::isfinite(av) ? QJsonValue(av) : QJsonValue());
                    }
                    line.insert("fb_sigma", fs);
                    line.insert("fb_palt", fa);
                }
                if (f < int(trace.phiSmoothed.size())) line.insert("phi", trace.phiSmoothed[size_t(f)]);
                if (f < int(trace.phiTrailSmoothed.size()) && std::isfinite(trace.phiTrailSmoothed[size_t(f)]))
                    line.insert("phi_trail", trace.phiTrailSmoothed[size_t(f)]);
                if (f < int(trace.thetaBallDeg.size()) && std::isfinite(trace.thetaBallDeg[size_t(f)]))
                    line.insert("theta_ball", trace.thetaBallDeg[size_t(f)]);
                // Additive Phase-B head columns (guarded on the vectors being filled —
                // empty unless the head pass ran). headR = temporal estimate (px),
                // headZ = raw per-frame measured radius (px).
                if (f < int(trace.headTier.size())) {
                    const int ht = trace.headTier[size_t(f)];
                    line.insert("head_tier", (ht >= 0 && ht < 3) ? kHeadTierName[ht] : "?");
                }
                if (f < int(trace.headR.size()) && std::isfinite(trace.headR[size_t(f)]))
                    line.insert("head_r", trace.headR[size_t(f)]);
                if (f < int(trace.headZ.size()) && std::isfinite(trace.headZ[size_t(f)]))
                    line.insert("head_z", trace.headZ[size_t(f)]);
                // S1 evidence-honesty calibration columns (raw pre-normalisation
                // p97 per channel + absolute ridge support at the DP θ); −1 =
                // channel/frame never ran, omitted like the head columns.
                if (f < int(trace.rawP97.size()) && trace.rawP97[size_t(f)] >= 0.0)
                    line.insert("raw_p97", trace.rawP97[size_t(f)]);
                if (f < int(trace.difP97.size()) && trace.difP97[size_t(f)] >= 0.0)
                    line.insert("dif_p97", trace.difP97[size_t(f)]);
                if (f < int(trace.supAtDp.size()) && trace.supAtDp[size_t(f)] >= 0.0)
                    line.insert("sup_dp", trace.supAtDp[size_t(f)]);
                // S2 wedge columns (empty unless shaft.wedge.enabled): the R6
                // predicted club rate, and the measured fan centroid/width where a
                // candidate was found.
                if (f < int(trace.segMode.size())) {   // E4 vs E1, same frame
                    line.insert("seg_mode", trace.segMode[size_t(f)]);
                    line.insert("seg_stage", trace.segStage[size_t(f)]);
                    if (trace.segMode[size_t(f)] > 0) {
                        line.insert("seg_pass",   trace.segPass[size_t(f)]);
                        line.insert("seg_theta",  trace.segTheta[size_t(f)]);
                        line.insert("seg_s",      trace.segS[size_t(f)]);
                        line.insert("seg_r0",     trace.segR0[size_t(f)]);
                        line.insert("seg_rg",     trace.segRG[size_t(f)]);
                        line.insert("seg_rf",     trace.segRF[size_t(f)]);
                        line.insert("seg_n",      trace.segN[size_t(f)]);
                        line.insert("seg_sup",    trace.segSup[size_t(f)]);
                        line.insert("seg_distal", trace.segDistal[size_t(f)]);
                        line.insert("seg_onset",  trace.segOnset[size_t(f)]);
                    }
                    if (trace.bandN[size_t(f)] > 0) {
                        line.insert("band_theta", trace.bandTheta[size_t(f)]);
                        line.insert("band_s",     trace.bandS[size_t(f)]);
                        line.insert("band_r0",    trace.bandR0[size_t(f)]);
                        line.insert("band_n",     trace.bandN[size_t(f)]);
                    }
                }
                if (f < int(trace.wedgeOmegaDegS.size()))
                    line.insert("omega_pred", trace.wedgeOmegaDegS[size_t(f)]);
                if (f < int(trace.wedgeCentroidDeg.size())
                    && std::isfinite(trace.wedgeCentroidDeg[size_t(f)])) {
                    line.insert("wedge_cen", trace.wedgeCentroidDeg[size_t(f)]);
                    line.insert("wedge_w",   trace.wedgeWidthDeg[size_t(f)]);
                }
                // The rows behind the wedge (ShaftTrackTrace::wedgeRow*), on every TRIGGERED frame
                // whether or not a candidate came out of them — a rejected frame is evidence too.
                if (f < int(trace.wedgeRowDeg.size()) && !trace.wedgeRowDeg[size_t(f)].empty()) {
                    auto arr = [](const std::vector<float> &v) {
                        QJsonArray a;
                        for (float x : v) a.append(double(std::lround(double(x) * 1000.0)) / 1000.0);
                        return a;
                    };
                    line.insert("wrow_deg", arr(trace.wedgeRowDeg[size_t(f)]));
                    line.insert("wrow_raw", arr(trace.wedgeRowRaw[size_t(f)]));
                    if (!trace.wedgeRowDif[size_t(f)].empty())
                        line.insert("wrow_dif", arr(trace.wedgeRowDif[size_t(f)]));
                    line.insert("env_c", trace.wedgeEnvCenterDeg[size_t(f)]);
                    line.insert("env_h", trace.wedgeEnvHalfDeg[size_t(f)]);
                    if (f < int(trace.wedgeLeadDeg.size()) && std::isfinite(trace.wedgeLeadDeg[size_t(f)]))
                        line.insert("wedge_lead", trace.wedgeLeadDeg[size_t(f)]);
                    if (f < int(trace.wedgeTrailDeg.size()) && std::isfinite(trace.wedgeTrailDeg[size_t(f)]))
                        line.insert("wedge_trail", trace.wedgeTrailDeg[size_t(f)]);
                }
                tf->write(QJsonDocument(line).toJson(QJsonDocument::Compact) + "\n");
            }
            QJsonObject summary{
                { "summary", QJsonObject{
                    { "chir", trace.chir },
                    { "seg_s_prior", trace.segSPrior },
                    { "bs0", trace.phases.bs0 }, { "top", trace.phases.top },
                    { "impact", trace.phases.impact }, { "fin0", trace.phases.fin0 },
                    { "spanLo", trace.spanLo }, { "spanHi", trace.spanHi },
                    { "heavyFrames", trace.heavyFrames },
                    // v3.4 (plan §5 gate): tk0 is compute-and-log only — never
                    // consumed by the phase model/DP above.
                    { "ballTk0Frame", trace.ballTk0Frame },
                    { "ballFrames", int(ball.frames.size()) },
                    // Stage-2 head-pass wall-clock (ms; 0 = not run). Perf gate.
                    { "headMs", trace.headMs },
                    // Length-ladder diagnostics (Phase A): which rung supplied the
                    // projected grip→head length, and the px value it chose.
                    { "projLenRung", trace.projLenRung },
                    { "projLenPx", trace.projLenPx },
                    // A1 golf-prior gate on the ball length measurement:
                    // 0 accepted/not gated, 1 ankle line, 2 feet corridor.
                    { "lPxRejected", trace.lPxRejected },
                    // S2 wedge: calibrated exposure estimate (s; −1 = wedge dark).
                    { "wedgeTExpS", trace.wedgeTExpS },
                    // P7 impact geometry (shaft.impactGeom.*): the located
                    // θ==θ_ball crossing and what the decision did (0 kept, 1
                    // override, 2 no-anchor adopt, 3 sub-frame retime). NB this
                    // trace comes from a SECOND tracker run — for anchor-derived
                    // claims read result.json's events, not `impact` above.
                    { "impactGeomTUs", double(trace.impactGeomTUs) },
                    { "impactGeomFrame", trace.impactGeomFrame },
                    { "impactGeomApplied", trace.impactGeomApplied },
                    // Top-collapse repair (shaft.topRepair.*): pre-repair top
                    // frame (-1 = dark / did not fire) and the emitted top.
                    { "topRepairApplied", trace.phases.topPreRepair >= 0 ? 1 : 0 },
                    { "topPreRepairFrame", trace.phases.topPreRepair },
                    { "topFrame", trace.phases.top },
                    // 2026-10-01 robustness self-checks (shaft_track_assembly.h
                    // PhaseModel / ShaftDecideTrace): which rule set the onset, the
                    // suspect mask, how many swSpd retries the model took, the ball A1
                    // accepted, the P1 frame and the two witness checks, the refusal.
                    { "onset", trace.phases.onset },
                    { "onsetRule", trace.phases.onsetRule },
                    { "phaseSuspect", trace.phases.suspect },
                    { "phaseSuspectMask", trace.phases.suspectMask },
                    { "phaseRetries", trace.phases.retries },
                    { "swSpdUsed", trace.phases.swSpdUsed },
                    { "haveAddrBall", trace.haveAddrBall },
                    { "addrBallPx", QJsonArray{ trace.addrBallX, trace.addrBallY } },
                    { "p1Frame", trace.p1Frame },
                    { "p1BallDeltaDeg", trace.p1BallDeltaDeg },
                    { "lenBallRatio", trace.lenBallRatio },
                    { "refused", shaftRefusedReasonName(uint8_t(trace.refusedReason)) },
                    { "handPairFixed", trace.handPairFixed },
                    { "handGlitchFixed", trace.handGlitchFixed },
                    { "decoyVotes", trace.decoyVotes },
                    { "ballVotes", trace.ballVotes },
                    { "ballTrusted", trace.ballTrusted },
                    { "handsRetried", trace.handsRetried } } },
                { "poseFrames", int(pose.frames.size()) },
                { "segConf", seg.conf } };
            // U5 temperatures, only when the uncertainty pass traced any (keeps a dark run's
            // trace byte-identical).
            if (!trace.fbTemps.empty()) {
                QJsonObject inner = summary.value("summary").toObject();
                QJsonArray a;
                for (double t : trace.fbTemps) a.append(t);
                inner.insert("fbTemps", a);
                summary.insert("summary", inner);
            }
            tf->write(QJsonDocument(summary).toJson(QJsonDocument::Compact) + "\n");
            std::fprintf(stderr, "[swinglab] v3 trace: %zu emitted frames, heavy=%d chir=%d\n",
                         trace.frameIdx.size(), trace.heavyFrames, trace.chir);
        }   // --trace

        // ── --dtl: the down-the-line pass ────────────────────────────────────
        // Strictly additive. It runs AFTER result.json is written and touches
        // nothing the production analysis produced — the face-on output is a gate
        // (dtl_shaft_tracker_design.md §5.1), so --dtl on a swing must be
        // byte-identical to the same swing without it.
        //
        // That gate is why nothing here returns a failure. Every DTL trouble warns
        // and abandons the block; the process still exits on the face-on result
        // alone, because a DTL problem that turned a passing face-on run into a
        // non-zero exit would fail the parity gate for a reason parity is not
        // about.
        if (wantDtl) {
            const auto dtlSkip = [](const QString &why) {
                std::fprintf(stderr, "[swinglab] dtl: %s — skipping the DTL block\n",
                             why.toUtf8().constData());
            };
            const auto runDtl = [&] {
                QElapsedTimer dwall;
                dwall.start();

                // Scan bounds, EXPLICIT. The DTL stream has no segmentation of its
                // own and never will (§5.3: time is inherited) — so the pose pass is
                // bounded by the FACE-ON swing span, widened back a second to cover
                // the address hold (the tracker's address band lives there) and
                // forward 0.3 s past the finish. Without bounds this is a full-ring
                // ViTPose pass; with the production two-pass span-finder it would be
                // a SECOND, independent opinion about when the swing was, which is
                // the thing §5.3 forbids.
                const Segmentation &foSeg =
                    (result.detail && result.detail->segmentation.swingEndUs
                                          > result.detail->segmentation.swingStartUs)
                        ? result.detail->segmentation : seg;
                int64_t scanLo, scanHi;
                if (foSeg.swingEndUs > foSeg.swingStartUs) {
                    scanLo = foSeg.swingStartUs - 1000000;
                    scanHi = foSeg.swingEndUs   +  300000;
                } else {
                    scanLo = job.impactUs - 2500000;   // no face-on span: impact ± the design's fallback
                    scanHi = job.impactUs +  800000;
                }
                const std::vector<IndexEntry> dtlEntries = window.entriesFor(job.dtlSource);
                if (!dtlEntries.empty()) {
                    scanLo = std::max(scanLo, dtlEntries.front().timestamp_us);
                    scanHi = std::min(scanHi, dtlEntries.back().timestamp_us);
                }
                // An empty intersection is a real condition — a DTL camera that
                // started after the swing, or a clock the two streams do not share.
                // Left alone it would hand PoseRunner an inverted range, which reads
                // as "no bounds" and silently becomes the full-ring stride-1 pass
                // §5.3 forbids: hours of ViTPose producing an answer nobody asked
                // for. Say so and stop.
                if (scanHi <= scanLo) {
                    dtlSkip(QStringLiteral("the DTL stream and the face-on swing span do not "
                                           "overlap (scan window %1..%2 us is empty)")
                                .arg(qlonglong(scanLo)).arg(qlonglong(scanHi)));
                    return;
                }

                ShotAnalysisRunnerOptions dopt;
                dopt.impactUs             = job.impactUs;
                dopt.handedness           = job.handedness;
                dopt.motionCaptureQuality = job.motionCaptureQuality;
                dopt.tuningOverrides      = job.tuningOverrides;
                dopt.twoPass              = false;   // the span is inherited, not discovered
                dopt.scanStartUs          = scanLo;
                dopt.scanEndUs            = scanHi;
                // EVERY frame in the bound. The DTL bands are short and the tracker
                // solves inside them frame by frame; a stride-4 sparse zone would turn
                // a two-frame band edge into no band at all.
                dopt.denseStride          = 1;
                dopt.sparseStride         = 1;

                // The analysis already posed the DTL stream (DtlPoseStage, same span and
                // density as the bounds above) — use ITS track, so this block and the
                // app's DtlShaftStage stand on one pose. With --dtl-pose the two are the
                // same file. Re-pose only when the stage did not run.
                const bool poseInjected = cli.isSet(optDtlPose);
                const bool poseFromAnalysis = result.detail && !result.detail->poseDtl.frames.empty();
                const PoseTrack2D dtlPose =
                    poseFromAnalysis ? result.detail->poseDtl
                    : poseInjected   ? PoseRunner::fromInjectedJson(readInjectedTrack(cli.value(optDtlPose)), job.dtlSource)
                                     : PoseRunner::run(window, job.dtlSource, dopt);
                const qint64 dtlPoseMs = dwall.elapsed();
                if (poseInjected)
                    std::fprintf(stderr, "[swinglab] dtl: pose LOADED from %s\n",
                                 cli.value(optDtlPose).toUtf8().constData());
                else if (poseFromAnalysis)
                    std::fprintf(stderr, "[swinglab] dtl: pose from the analysis (DtlPoseStage)\n");

                // ── pose_dtl.json, written then READ BACK ────────────────────
                // Exactly the shape PoseRunner::fromJsonObject reads. The round-trip
                // check is not ceremony: the next package's whole cost model assumes
                // a cached DTL pose can be re-injected with --dtl-pose, and a writer
                // that silently drops the wholebody tail (or a channel's precision)
                // would make every later run a different experiment from this one.
                const QString posePath = outDir + "/pose_dtl.json";
                {
                    QJsonArray frames;
                    for (const PoseFrame2D &pf : dtlPose.frames) {
                        QJsonArray kp;
                        for (int j = 0; j < kWholeBodyJoints; ++j) {
                            kp.append(pf.kp[size_t(j)].x());
                            kp.append(pf.kp[size_t(j)].y());
                            kp.append(double(pf.conf[size_t(j)]));
                        }
                        frames.append(QJsonObject{
                            { "t_us", double(pf.t_us) },
                            { "kp", kp },
                            { "lead",  QJsonArray{ pf.leadHand.x(),  pf.leadHand.y() } },
                            { "trail", QJsonArray{ pf.trailHand.x(), pf.trailHand.y() } },
                            { "handConf", double(pf.handConf) } });
                    }
                    QString perr;
                    if (!g_out->write(QStringLiteral("pose_dtl.json"), QJsonDocument(QJsonObject{ { "frames", frames } }).toJson(), &perr)) {
                        dtlSkip(QStringLiteral("cannot write pose_dtl.json: ") + perr);
                        return;
                    }
                }
                {
                    const PoseTrack2D rt = PoseRunner::fromInjectedJson(readInjectedTrack(posePath), job.dtlSource);
                    if (rt.frames.size() != dtlPose.frames.size()) {
                        dtlSkip(QStringLiteral("pose_dtl.json round-trip: %1 frames written, "
                                               "%2 read back")
                                    .arg(dtlPose.frames.size()).arg(rt.frames.size()));
                        return;
                    }
                    for (size_t i = 0; i < rt.frames.size(); ++i) {
                        const PoseFrame2D &a = dtlPose.frames[i], &b = rt.frames[i];
                        bool same = a.t_us == b.t_us && a.leadHand == b.leadHand
                                 && a.trailHand == b.trailHand && a.handConf == b.handConf;
                        for (int j = 0; same && j < kWholeBodyJoints; ++j)
                            same = a.kp[size_t(j)] == b.kp[size_t(j)]
                                && a.conf[size_t(j)] == b.conf[size_t(j)];
                        if (!same) {
                            dtlSkip(QStringLiteral("pose_dtl.json round-trip: frame %1 (t_us %2) "
                                                   "does not read back identically")
                                        .arg(i).arg(qlonglong(a.t_us)));
                            return;
                        }
                    }
                }

                // ── the face-on witness (§5.3, §5.7) ─────────────────────────
                // READ-ONLY, and one-directional: it carries face-on's schedule into
                // the DTL search and nothing comes back (§5.10).
                //
                // Every column is read off `tracedFo` and `trace` — the ONE traced
                // ShaftTracker::track run above. It used to take θ/ρ from the
                // production result and tier/phase from the trace's separate run,
                // checking only that the two had the same number of samples. Equal
                // counts do not make two runs the same run: the frame where they
                // diverge is exactly the frame where a mis-registered tier matters,
                // and the count check cannot see it.
                //
                // Built by the one builder the app's DtlShaftStage uses
                // (dtl_face_on_witness.h), from this run's traced track and ITS trace.
                if (trace.frameIdx.size() != tracedFo.samples.size()
                    || trace.tier.size() != tracedFo.samples.size())
                    std::fprintf(stderr, "[swinglab] dtl: trace/sample counts differ (%zu vs %zu) "
                                         "— witness tiers from the sample flags\n",
                                 trace.frameIdx.size(), tracedFo.samples.size());
                const FaceOnWitness wit = buildFaceOnWitness(tracedFo, &trace, job.impactUs);
                // The traced run replays the production shaft stages on the
                // production pose, so its sample TIMES must be the production ones.
                // Element-wise, not by count — same length with different times is
                // the divergence a count check was built to miss. A warning, not a
                // failure: the witness is this run's and remains self-consistent;
                // what is in doubt is whether the trace still mirrors production.
                if (result.detail) {
                    const std::vector<ShaftSample2D> &ps = result.detail->shaft.samples;
                    if (ps.size() != wit.tUs.size()) {
                        std::fprintf(stderr, "[swinglab] dtl: WARNING traced shaft track has %zu "
                                             "samples, production has %zu — the trace is no longer "
                                             "a replay of the production run\n",
                                     wit.tUs.size(), ps.size());
                    } else {
                        size_t bad = 0; size_t firstBad = 0;
                        for (size_t i = 0; i < ps.size(); ++i)
                            if (ps[i].t_us != wit.tUs[i]) { if (!bad) firstBad = i; ++bad; }
                        if (bad)
                            std::fprintf(stderr, "[swinglab] dtl: WARNING traced and production shaft "
                                                 "sample times differ at %zu/%zu samples (first at "
                                                 "index %zu: traced %lld vs production %lld) — the "
                                                 "witness is the TRACED run's\n",
                                         bad, ps.size(), firstBad,
                                         (long long)wit.tUs[firstBad], (long long)ps[firstBad].t_us);
                    }
                }

                // The DTL trace is asked for by the same --trace the face-on one
                // is, and it is the SAME RUN's internals: one solve, one post
                // pass, one set of numbers. A diagnostic that re-executes the
                // pipeline is not observing it (§3).
                DtlDecideTrace dtrace;
                const DtlShaftTrack2D dtlTrack =
                    DtlShaftTracker::track(window, dtlPose, wit.tUs.empty() ? nullptr : &wit, job,
                                           cli.isSet(optTrace) ? &dtrace : nullptr);
                std::fprintf(stderr,
                             "[swinglab] dtl: pose %zu frames, witness %zu samples, track valid=%d\n",
                             dtlPose.frames.size(), wit.tUs.size(), int(dtlTrack.valid));

                // ── club_dtl.json (schema pinpoint.clubDtl/1) ────────────────
                // Strictly additive: result.json and the exit code are untouched
                // whatever happens here. DETERMINISTIC by construction — nothing
                // time-measured goes in the file, so two runs of one swing must
                // produce byte-identical bytes, and that is a gate.
                //
                // NaN is written as JSON null, never as a NaN/inf token: those are
                // not JSON, half the readers accept them silently, and "absent"
                // has to survive the round trip as absent rather than as a number
                // whose meaning depends on the parser.
                {
                    // The one rule (windowTimeUs, swing_analysis.h), as the document
                    // writer applies it: the analysis times go out window-relative,
                    // and an already-relative value passes through. t0 is the
                    // manifest's clock.t0_us exactly as the writer reads it (a write,
                    // not a read of a stored document), so club_dtl.json and
                    // result.json cannot end up in different time domains.
                    const qint64 t0 = qint64(manifest.value(QStringLiteral("clock")).toObject()
                                                     .value(QStringLiteral("t0_us")).toDouble());
                    const auto rel = [t0](int64_t t) -> qint64 { return qint64(windowTimeUs(t, t0)); };
                    const auto jnum = [](double v) -> QJsonValue {
                        return std::isfinite(v) ? QJsonValue(v) : QJsonValue(QJsonValue::Null);
                    };

                    // The stream this track is OF, named the way the montage tool
                    // names it: matched on the recorded serial the loader keyed the
                    // source by, so the alias cannot drift from the SourceId.
                    QString dtlAlias, dtlFile;
                    dtlStreamName(root, QString::fromStdString(window.formatOf(job.dtlSource).device_serial),
                                  &dtlAlias, &dtlFile);

                    // The one builder (dtl_shaft_json.h) — the same bytes the app
                    // persists as analysis.clubDtl.
                    const DtlShaftConfig dcfg = DtlShaftConfig::fromOverrides(job.tuningOverrides);
                    // The 3-D synthetic shaft is a product of the ANALYSIS (DtlSynth3DStage
                    // needs the fused planes and the skeleton), so club_dtl.json carries the
                    // analysis's copy when the two tracks are the same frames — which they are
                    // on a pinned pose — so club_dtl.json == analysis.clubDtl still holds.
                    DtlShaftTrack2D dtlDoc = dtlTrack;
                    if (result.detail && !result.detail->shaftDtl.synth3d.empty()
                        && result.detail->shaftDtl.samples.size() == dtlTrack.samples.size()) {
                        dtlDoc.synth3d         = result.detail->shaftDtl.synth3d;
                        dtlDoc.synth3dPreview  = result.detail->shaftDtl.synth3dPreview;
                        dtlDoc.synth3dYawDeg   = result.detail->shaftDtl.synth3dYawDeg;
                        dtlDoc.synth3dPitchDeg = result.detail->shaftDtl.synth3dPitchDeg;
                        dtlDoc.synth3dRollDeg  = result.detail->shaftDtl.synth3dRollDeg;
                    }
                    const QJsonObject doc = dtlShaftTrackToJson(dtlDoc, t0, dcfg, dtlAlias, dtlFile);
                    QString cerr;
                    if (!g_out->write(QStringLiteral("club_dtl.json"), QJsonDocument(doc).toJson(), &cerr))
                        std::fprintf(stderr, "[swinglab] dtl: cannot write club_dtl.json: %s\n", cerr.toUtf8().constData());

                    // ── trace_dtl.jsonl ──────────────────────────────────────
                    // One compact object per DTL frame, then one summary line.
                    // DETERMINISTIC: nothing time-measured goes in it, so two runs
                    // of one swing must produce byte-identical bytes, and that is a
                    // gate. It carries the SOLVED θ beside the PUBLISHED one and
                    // the snap's own numbers, because a bad frame that was
                    // mis-solved and a bad frame that was mis-registered need
                    // different fixes and a trace with one column cannot say which.
                    if (cli.isSet(optTrace)) {
                        QString terr;
                        const std::unique_ptr<QIODevice> tf = g_out->openStream(QStringLiteral("trace_dtl.jsonl"), &terr);
                        if (!tf) {
                            std::fprintf(stderr, "[swinglab] dtl: cannot write trace_dtl.jsonl: %s\n", terr.toUtf8().constData());
                        } else {
                            const auto col = [](const auto &v, int i) {
                                return i >= 0 && i < int(v.size());
                            };
                            for (int i = 0; i < int(dtlTrack.samples.size()); ++i) {
                                const DtlSample &s = dtlTrack.samples[size_t(i)];
                                QJsonObject L{
                                    { "t_us",         rel(s.t_us) },
                                    { "tier",         QString::fromLatin1(dtlTierName(s.tier)) },
                                    { "reason",       s.reason },
                                    { "theta_solved", col(dtrace.thetaSolvedDeg, i)
                                                          ? jnum(dtrace.thetaSolvedDeg[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "theta_out",    col(dtrace.thetaOutDeg, i)
                                                          ? jnum(dtrace.thetaOutDeg[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "rhoPred",      jnum(s.rhoPred) },
                                    { "rhoSrc",       QString::fromLatin1(dtlRhoSrcName(s.rhoSrc)) },
                                    { "corrCentreA",  jnum(s.corrCentreDeg[0]) },
                                    { "corrCentreB",  jnum(s.corrCentreDeg[1]) },
                                    { "corrHalf",     jnum(s.corrHalfDeg) },
                                    { "corridorOn",   s.corridorOn },
                                    { "escape",       s.corridorEscape },
                                    { "signTaken",    col(dtrace.corrSignTaken, i)
                                                          ? dtrace.corrSignTaken[size_t(i)] : 0 },
                                    { "evAtTheta",    col(dtrace.evAtTheta, i)
                                                          ? jnum(dtrace.evAtTheta[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "supAtTheta",   col(dtrace.supAtTheta, i)
                                                          ? jnum(dtrace.supAtTheta[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "rEnd",         col(dtrace.rEnd, i)
                                                          ? jnum(dtrace.rEnd[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    // The run the minimum-length rule was actually
                                    // asked about, beside rEnd rather than instead
                                    // of it: "the DP's argmax sat at its floor" and
                                    // "the club really is short here" are different
                                    // findings and one column cannot tell them apart.
                                    { "lenPx",        col(dtrace.lenPx, i)
                                                          ? jnum(dtrace.lenPx[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "lenSrc",       col(dtrace.lenSrc, i)
                                                          ? QJsonValue(QString::fromLatin1(
                                                                dtlLenSrcName(dtrace.lenSrc[size_t(i)])))
                                                          : QJsonValue(QString()) },
                                    { "lenLatOffsetPx", col(dtrace.lenLatOffsetPx, i)
                                                          ? jnum(dtrace.lenLatOffsetPx[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "ballGate",     col(dtrace.ballGate, i)
                                                          ? bool(dtrace.ballGate[size_t(i)]) : false },
                                    { "thetaBall",    col(dtrace.thetaBall, i)
                                                          ? jnum(dtrace.thetaBall[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "limbVetoJoint", col(dtrace.limbVetoJoint, i)
                                                          ? QJsonValue(QString::fromLatin1(
                                                                dtlLimbName(dtrace.limbVetoJoint[size_t(i)])))
                                                          : QJsonValue(QString()) },
                                    { "d3LenCost",    col(dtrace.d3LenCost, i)
                                                          ? jnum(dtrace.d3LenCost[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "rowResid",     col(dtrace.rowResid, i)
                                                          ? jnum(dtrace.rowResid[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "quarantined",  col(dtrace.quarantine, i)
                                                          ? bool(dtrace.quarantine[size_t(i)]) : false },
                                    { "snapOffsetPx", col(dtrace.snapOffsetPx, i)
                                                          ? jnum(dtrace.snapOffsetPx[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "snapDThetaDeg", col(dtrace.snapDThetaDeg, i)
                                                          ? jnum(dtrace.snapDThetaDeg[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "snapAccepted", col(dtrace.snapAccepted, i)
                                                          ? bool(dtrace.snapAccepted[size_t(i)]) : false },
                                    // The snap's own support numbers and the
                                    // extent its objective was averaged over.
                                    // cfg.lineConfRay was set from the first of
                                    // them, and the address direction error was
                                    // the third, so a trace without them cannot
                                    // be used to argue about either.
                                    { "snapBestConf", col(dtrace.snapBestConf, i)
                                                          ? jnum(dtrace.snapBestConf[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "snapOriginConf", col(dtrace.snapOriginConf, i)
                                                          ? jnum(dtrace.snapOriginConf[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    { "snapDrawnPx",  col(dtrace.snapDrawnPx, i)
                                                          ? jnum(dtrace.snapDrawnPx[size_t(i)])
                                                          : QJsonValue(QJsonValue::Null) },
                                    // Which gate published the frame, and — where
                                    // the reverse-ray test was not held against it
                                    // — why. "the test passed" and "the test was
                                    // waived" are different statements.
                                    { "evSrc",        col(dtrace.evSrc, i)
                                                          ? QJsonValue(QString::fromLatin1(
                                                                dtlEvSrcName(dtrace.evSrc[size_t(i)])))
                                                          : QJsonValue(QString()) },
                                    { "revWaived",    col(dtrace.revWaived, i)
                                                          ? QJsonValue(QString::fromLatin1(
                                                                dtlRevWaiverName(dtrace.revWaived[size_t(i)])))
                                                          : QJsonValue(QString()) },
                                    { "band",         s.band } };
                                tf->write(QJsonDocument(L).toJson(QJsonDocument::Compact));
                                tf->write("\n");
                            }
                            QJsonArray tbands;
                            for (const DtlBand &d : dtlTrack.bands)
                                tbands.append(QJsonObject{ { "lo_us", rel(d.loUs) },
                                                           { "hi_us", rel(d.hiUs) },
                                                           { "name",  d.name } });
                            const QJsonObject sum{
                                { "summary", QJsonObject{
                                    { "bands",   tbands },
                                    { "ball",    QJsonObject{ { "found",  dtlTrack.ball.found },
                                                              { "x",      jnum(dtlTrack.ball.x) },
                                                              { "y",      jnum(dtlTrack.ball.y) },
                                                              { "reason", dtlTrack.ball.reason },
                                                              { "source", dtlTrack.ball.source },
                                                              { "shadowX",     jnum(dtlTrack.ball.shadowX) },
                                                              { "shadowY",     jnum(dtlTrack.ball.shadowY) },
                                                              { "launchRise",  jnum(dtlTrack.ball.launchRise) },
                                                              { "radiusPx",    jnum(dtlTrack.ball.radiusPx) },
                                                              { "nCandidates", dtlTrack.ball.nCandidates } } },
                                    { "lFullPx",     jnum(dtlTrack.lFullPx) },
                                    { "lFullSource", dtlTrack.lFullSource },
                                    { "clubAwayWindow", dtlTrack.clubAwayWindow },
                                    { "rowFitA",     jnum(dtrace.rowFitA) },
                                    { "rowFitB",     jnum(dtrace.rowFitB) },
                                    { "configHash",  dtlConfigHash(dcfg) } } } };
                            tf->write(QJsonDocument(sum).toJson(QJsonDocument::Compact));
                            tf->write("\n");
                        }
                    }
                }

                // poseMs used to be dwall here — which, once DtlPoseStage existed, timed a
                // copy of ITS track (a few ms) and read as a near-free DTL pose. Now it is
                // the stage's own poseDtlMs when the track came from the analysis, and
                // the local wall only when this block posed (or loaded) it itself;
                // poseSource says which.
                meta["dtl"] = QJsonObject{
                    { "poseFrames", int(dtlPose.frames.size()) },
                    { "poseMs",     poseFromAnalysis ? qint64(result.detail->timings.poseDtlMs)
                                                     : dtlPoseMs },
                    { "poseSource", poseFromAnalysis ? "analysis"
                                    : poseInjected   ? "injected" : "swinglab" },
                    { "source",     int(job.dtlSource) },
                    { "posePath",   posePath } };
                writeRunmeta();
            };
            runDtl();
        }
    }

    return result.ok ? 0 : 2;
}
