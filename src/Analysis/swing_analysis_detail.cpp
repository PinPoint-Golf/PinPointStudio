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

// swing_analysis_detail.cpp — the `analysis` block of a swing document, COMPOSED from the per-block
// serialisers that live beside their producers (refactor step 1.3a; information_model.md §8 "One
// serialiser per analysis block"):
//
//   block                     writer / typed reader                       where
//   score, metrics,           scoreToJson / scoreFromJson, metrics…,      Analysis/swing_analysis_json.h
//   versions, filter          analysisVersions…, filter…
//   path                      analysisPathToJson / analysisPathFromJson   Vocabulary/Analysis/analysis_path_json.h
//   assessment, timings,      writer only (nothing reads them back typed)  Analysis/swing_analysis_json.h
//   bindings
//   phases, segmentation,     phasesToJson / phasesFromJson,              Vocabulary/Analysis/recorded_products.h
//   club                      segmentation…, shaftTrack…AnalysisJson
//   pose2d, poseDtl           poseTrackToAnalysisJson / …FromAnalysisJson Pose/pose_track_json.h
//   ball                      ballTrackToAnalysisJson / …FromAnalysisJson Ball/ball_track_json.h
//   impact                    impactTrackToAnalysisJson / …FromAnalysisJson Ball/impact_track_json.h
//   kinematicSequence         kinematicSequenceToJson / …FromJson         Kinematics/kinematic_sequence_json.h
//   gates                     gateRecordsToJson / gateRecordsFromJson     Vocabulary/Analysis/gate_record.h
//   dtlRuler                  dtlRulerToJson / dtlRulerFromJson           Body/dtl_ruler_json.h
//   clubDtl, club3d,          writer only (their readers build other      Club/dtl_shaft_json.h,
//   skeleton3d, addressMarks  shapes: the replay payloads, Skeleton3DTrack) Club/shaft_fusion_json.h, …
//
// serializeAnalysis (called through analysisBlockFor by SwingDocWriter::writeDocument in swing_doc_writer.cpp) writes the
// whole block; analysisFromDocument reads it back typed. ONE TIME BASE: the document is window
// time and says so (`analysis.timeBase: "window"`, IM-2); every time goes through windowTimeUs.
// The writer is swing_doc_writer.cpp, the reader swing_doc_reader.cpp; the public API is swing_doc.h.

#include "swing_analysis_detail.h"

#include <QJsonArray>
#include <QVariantList>

#include <algorithm>
#include <cmath>
#include <functional>

#include "../Vocabulary/Analysis/swing_analysis.h"
#include "swing_analysis_json.h"       // score, metrics, versions, filter, assessment, timings, bindings
#include "../Vocabulary/Analysis/analysis_path_json.h"                 // path
#include "../Vocabulary/Analysis/recorded_products.h"         // phases, segmentation, club
#include "../Vocabulary/Analysis/gate_record.h"               // gates
#include "manifest_gates.h"            // the integrity blocks → analysis.gates (shot.*)
#include "../Pose/pose_track_json.h"               // pose2d, poseDtl
#include "../Ball/ball_track_json.h"               // ball
#include "../Ball/impact_track_json.h"             // impact
#include "../Kinematics/kinematic_sequence_json.h" // kinematicSequence
#include "../Club/shaft_fusion_json.h"             // club3d
#include "../Skeleton3d/skeleton3d_json.h"         // skeleton3d
#include "../Club/dtl_shaft_json.h"                // clubDtl == club_dtl.json
#include "../Body/address_marks_json.h"            // addressMarks
#include "../Body/dtl_ruler_json.h"                // dtlRuler
#include "../IMU/imu_refusion_check.h"             // the imuIntegrity block
#include "capture_integrity_check.h"               // the captureIntegrity block
#include "dtl_overlay_payload.h"                   // dtlOverlayDetail — the DTL tile's overlay (header-only)

namespace pinpoint {

namespace swingdoc_detail {

// Serialise the analyzed swing into the additive "analysis" object (schema
// pinpoint.analysis/3 — versions the embedded block, distinct from the document's
// pinpoint.swing/2). /3 promotes "score" from a bare int to the ScoreBreakdown object
// (design §B.0a/§B.7).
QJsonObject serializeAnalysis(const analysis::SwingAnalysis &a, qint64 windowT0,
                              const QString &dtlAlias, const QString &dtlFile)
{
    using namespace analysis;
    // ONE TIME BASE (A-03). The document is window time. An analysis already in window time is
    // written as it is; one on its window's own clock (TimeBase::Clock — what the stages produce:
    // the ring clock live, already relative for a window loaded from disk) is taken there by the
    // one rule, windowTimeUs, with the document's clock.t0_us.
    const int64_t t0 = a.timeBase == TimeBase::Window ? 0 : int64_t(windowT0);
    QJsonObject o;
    o[QStringLiteral("schema")]   = QStringLiteral("pinpoint.analysis/3");
    o[QStringLiteral("timeBase")] = QString::fromLatin1(kAnalysisTimeBaseWindow);
    if (analysisPathIsWritten(a.path))
        o[QStringLiteral("path")] = analysisPathToJson(a.path);
    if (a.versions.stamped() || a.versions.inputs.stamped())   // the input stamp too (step 1.6)
        o[QStringLiteral("versions")] = analysisVersionsToJson(a.versions);
    o[QStringLiteral("tier")]    = a.tier;
    o[QStringLiteral("score")]   = scoreToJson(a.score);
    o[QStringLiteral("metrics")] = metricsToJson(a.series, t0);

    // The kinematic sequence — the ordered peaks over the four segment angular-speed series.
    // ABSENT when nothing produced a node, so a swing with no downswing ladder serialises exactly
    // as before the object existed (schema history 2026-09-17).
    if (a.kinematicSequence.valid)
        o[QStringLiteral("kinematicSequence")] =
            kinematicSequenceToJson(a.kinematicSequence, [t0](int64_t t) { return qint64(windowTimeUs(t, t0)); });

    // Gate records (gate_record.h; trust_and_gates_design.md §6) — why readings were refused,
    // bounded or withheld. Written whenever an emitting stage ran, even with no record, so a reader
    // can tell "no gate fired" (empty array) from "analysed before records existed" (both absent).
    // Evidence times are ms from impact and need no re-timing. Additive (schema history 2026-10-16).
    if (a.gatesVersion > 0) {
        o[QStringLiteral("gatesVersion")] = a.gatesVersion;
        o[QStringLiteral("gates")]        = gateRecordsToJson(a.gates);
    }

    o[QStringLiteral("phases")] = phasesToJson(a.phases, a.segmentation.version >= 5, t0);

    if (a.assessmentScore >= 0)
        o[QStringLiteral("assessment")] = assessmentToJson(a.findings, a.assessmentScore);
    if (a.filterImpactStepDeg >= 0.0)
        o[QStringLiteral("filter")] = filterToJson(a.filterImpactStepDeg);
    if (a.timings.totalMs >= 0)
        o[QStringLiteral("timings")] = timingsToJson(a.timings);
    if (segmentationIsWritten(a.segmentation))
        o[QStringLiteral("segmentation")] = segmentationToJson(a.segmentation, t0);
    if (!a.bindings.empty())
        o[QStringLiteral("bindings")] = bindingsToJson(a.bindings);

    if (!a.pose2d.frames.empty())
        o[QStringLiteral("pose2d")] = poseTrackToAnalysisJson(a.pose2d, t0);
    // The DOWN-THE-LINE pose (DtlPoseStage) in the same shape, for the DTL replay tile and
    // for re-analysis reuse (swing_reanalyzer.cpp). Absent when no DTL pose ran.
    if (!a.poseDtl.frames.empty())
        o[QStringLiteral("poseDtl")] = poseTrackToAnalysisJson(a.poseDtl, t0);
    if (shaftTrackIsWritten(a.shaft))
        o[QStringLiteral("club")] = shaftTrackToAnalysisJson(a.shaft, t0);
    if (!a.ball.frames.empty())
        o[QStringLiteral("ball")] = ballTrackToAnalysisJson(a.ball, t0);
    // The impact camera's track (impact_camera_design.md §7) — absent when no impact camera ran.
    if (a.impact.valid)
        o[QStringLiteral("impact")] = impactTrackToAnalysisJson(a.impact, t0);
    // The down-the-line club track (DtlShaftStage) — pinpoint.clubDtl/1, the very bytes
    // SwingLab writes to club_dtl.json (dtl_shaft_json.h). Written whenever the stage RAN
    // (versions.shaftDtl), valid or not: an invalid track's `summary` and per-frame `reason`
    // are the record of why the DTL tile shows no shaft. Absent when it did not run.
    if (a.versions.shaftDtl > 0)
        o[QStringLiteral("clubDtl")] = dtlShaftTrackToJson(
            a.shaftDtl, t0, a.shaftDtl.configJson, a.shaftDtl.configHash, dtlAlias, dtlFile);
    // The fused 3-D shaft (ShaftFusionStage) — pinpoint.club3d/1. Written whenever the stage
    // RAN, valid or not, for clubDtl's reason: the counts are the record of why there is none.
    if (a.versions.shaftFusion > 0)
        o[QStringLiteral("club3d")] = shaftTrack3dToJson(a.shaft3d, a.shaft3dCfg, t0, a.versions.shaftFusion);
    // The fitted 3-D skeleton (Skeleton3DStage) — pinpoint.skeleton3d/1, the 3-D swing panel's
    // input. Written whenever the stage RAN, valid or not: `reason` says why there is none.
    if (a.versions.skeleton3d > 0)
        o[QStringLiteral("skeleton3d")] = pinpoint::skeleton3d::skeleton3dToJson(a.skeleton3d, t0, a.versions.skeleton3d);
    // The body's outer edges at hip height at address (AddressMarksStage) — pinpoint.addressMarks/2
    // (the DTL P-frames since stage version 3), the coach lines' input. Written whenever the stage
    // RAN: `found` false per view is the record.
    if (a.versions.addressMarks > 0)
        o[QStringLiteral("addressMarks")] = addressMarksToJson(a.addressMarks, t0, a.versions.addressMarks);
    // The DTL ruler (DtlPostureStage) — pinpoint.dtlRuler/1: the cm per DTL pixel pelvisThrust,
    // headRise and hipDepthButt were measured in. Written whenever the stage RAN; `cmPerPx` null
    // and `source` "none" is the record of no ruler.
    if (a.dtlRuler.ran)
        o[QStringLiteral("dtlRuler")] = dtlRulerToJson(a.dtlRuler, a.versions.dtlPosture);
    return o;
}

QJsonObject analysisBlockFor(const analysis::SwingAnalysis &a, qint64 windowT0, const QJsonObject &manifest)
{
    // The DTL club block names its stream as SwingLab's club_dtl.json does — matched on the recorded
    // serial against the manifest's own streams[]. No serial ⇒ no name (the document writer's rule).
    QString dtlAlias, dtlFile;
    if (a.versions.shaftDtl > 0 && !a.shaftDtl.streamSerial.isEmpty())
        analysis::dtlStreamName(manifest, a.shaftDtl.streamSerial, &dtlAlias, &dtlFile);
    QJsonObject an = serializeAnalysis(a, windowT0, dtlAlias, dtlFile);
    // The whole-shot records (manifest_gates.h), re-derived from the manifest's captureIntegrity /
    // imuIntegrity blocks: serializeAnalysis rebuilt analysis.gates from the stages alone, so appending
    // cannot accumulate.
    if (an.contains(QStringLiteral("gatesVersion"))) {
        QJsonArray g = an.value(QStringLiteral("gates")).toArray();
        for (const QJsonValue &v : analysis::gateRecordsToJson(analysis::manifestGatesOf(manifest)))
            g.append(v);
        an[QStringLiteral("gates")] = g;
    }
    return an;
}

} // namespace swingdoc_detail

qint64 analysisReadOriginUs(const QJsonObject &root)
{
    // THE ONE PLACE a document without `analysis.timeBase` is guessed (the legacy path, IM-2) — the
    // rule itself is inline beside windowTimeUs (swing_analysis.h), so the readers that do not link
    // this file read the same origin.
    return qint64(analysis::documentAnalysisOriginUs(root));
}

analysis::SwingAnalysis analysisFromDocument(const QJsonObject &root)
{
    using namespace analysis;
    const int64_t t0 = analysisReadOriginUs(root);
    const QJsonObject an = root.value(QStringLiteral("analysis")).toObject();
    SwingAnalysis a;
    a.timeBase = TimeBase::Window;
    if (an.isEmpty()) return a;
    a.tier     = an.value(QStringLiteral("tier")).toInt(a.tier);
    a.score    = scoreFromJson(an.value(QStringLiteral("score")));
    a.series   = metricsFromJson(an.value(QStringLiteral("metrics")).toArray(), t0);
    if (an.contains(QStringLiteral("path")))
        a.path = analysisPathFromJson(an.value(QStringLiteral("path")).toObject());
    a.versions = analysisVersionsFromJson(an.value(QStringLiteral("versions")).toObject());
    a.phases   = phasesFromJson(an.value(QStringLiteral("phases")).toArray(), t0);
    a.segmentation        = segmentationFromJson(an.value(QStringLiteral("segmentation")).toObject(), t0);
    a.segmentation.events = a.phases;   // "phases IS segmentation.events" (SwingAnalysis)
    a.kinematicSequence = kinematicSequenceFromJson(an.value(QStringLiteral("kinematicSequence")).toObject(), t0);
    if (an.contains(QStringLiteral("gatesVersion"))) {
        a.gatesVersion = an.value(QStringLiteral("gatesVersion")).toInt();
        a.gates        = gateRecordsFromJson(an.value(QStringLiteral("gates")).toArray());
    }
    if (an.contains(QStringLiteral("filter")))
        a.filterImpactStepDeg = filterFromJson(an.value(QStringLiteral("filter")).toObject());
    if (an.contains(QStringLiteral("pose2d")))
        a.pose2d = poseTrackFromAnalysisJson(an.value(QStringLiteral("pose2d")).toObject(), t0);
    if (an.contains(QStringLiteral("poseDtl")))
        a.poseDtl = poseTrackFromAnalysisJson(an.value(QStringLiteral("poseDtl")).toObject(), t0);
    {
        const QJsonObject club = an.value(QStringLiteral("club")).toObject();
        a.shaft = shaftTrackFromAnalysisJson(
            club, pinpoint::SourceId(club.value(QStringLiteral("camera")).toInt(int(pinpoint::kInvalidSourceId))), t0);
    }
    if (an.contains(QStringLiteral("ball")))
        a.ball = ballTrackFromAnalysisJson(an.value(QStringLiteral("ball")).toObject(), t0);
    a.impact   = impactTrackFromAnalysisJson(an.value(QStringLiteral("impact")).toObject(), t0);
    a.dtlRuler = dtlRulerFromJson(an.value(QStringLiteral("dtlRuler")).toObject());
    return a;
}

QJsonObject poseTrackToJson(const analysis::PoseTrack2D &t, qint64 windowT0)
{
    return analysis::poseTrackToAnalysisJson(t, windowT0);
}


// ── Moved from swing_doc_writer.cpp and swing_doc_reader.cpp, word for word (#379 step 15) ──────────────────────

QJsonObject imuIntegrityJson(const ImuRefusionVerdict &v)
{
    return QJsonObject{
        { QStringLiteral("refusionOk"),     v.ok },
        { QStringLiteral("worstMaxDeg"),    v.worstMaxDeg },
        { QStringLiteral("sourcesChecked"), v.sourcesChecked },
        { QStringLiteral("thresholdDeg"),   v.thresholdDeg },
        // ⚠ "madgwick" describes the sources that WERE checked, not every IMU lane
        // in the window. checkImuRefusion skips HackMotion lanes per-source (they
        // stream their own orientation and cannot be re-fused), so a mixed window
        // reports on the checkable half only. `sourcesChecked` is the field that
        // says how many that was, and the block is omitted when it is zero.
        { QStringLiteral("filter"),         QStringLiteral("madgwick") } };
}

void applyImuIntegrity(QJsonObject &manifest, const ImuRefusionVerdict *v)
{
    // sourcesChecked == 0 is "nothing checkable was present" — a wG3-only window,
    // say — which is a no-claim outcome exactly as nullptr is, not a pass.
    if (v && v->sourcesChecked > 0)
        manifest[QStringLiteral("imuIntegrity")] = imuIntegrityJson(*v);
    else
        manifest.remove(QStringLiteral("imuIntegrity"));
}

QJsonObject captureIntegrityJson(const CaptureIntegrityVerdict &v)
{
    QJsonObject o{
        { QStringLiteral("ok"),             v.ok },
        { QStringLiteral("camerasChecked"), v.camerasChecked },
        { QStringLiteral("holes"),          v.holes },
        { QStringLiteral("framesLost"),     v.framesLost },
        { QStringLiteral("worstHoleMs"),    v.worstHoleMs },
        { QStringLiteral("firstHoleUs"),    v.firstHoleUs },
        { QStringLiteral("preImpact"),      v.preImpact },
        { QStringLiteral("postImpact"),     v.postImpact },
        { QStringLiteral("holePeriods"),    v.holePeriods } };
    // The first hole in ms from impact (+ after): only when there is a hole and impact was known.
    // Additive (trust stage 6) — the shot.captureHoles record quotes it (manifest_gates.h).
    if (std::isfinite(v.firstHoleMs))
        o.insert(QStringLiteral("firstHoleMs"), v.firstHoleMs);
    // Coverage (issue #53): how far each camera's video falls short of the capture window, and how
    // many of its frames came before impact. Additive — a block written before it has none of these
    // keys, and every reader takes their absence as "not judged". Unknowns are left out, never 0.
    if (v.coverageJudged) {
        const auto putIfKnown = [](QJsonObject &obj, const char *key, double ms) {
            if (std::isfinite(ms)) obj.insert(QLatin1String(key), ms);
        };
        o.insert(QStringLiteral("edgeToleranceMs"),   v.edgeToleranceMs);
        o.insert(QStringLiteral("lateStart"),         v.lateStart);
        o.insert(QStringLiteral("earlyEnd"),          v.earlyEnd);
        o.insert(QStringLiteral("startsAfterImpact"), v.startsAfterImpact);
        putIfKnown(o, "windowMs",       v.windowMs);
        putIfKnown(o, "missingStartMs", v.missingStartMs);
        putIfKnown(o, "missingEndMs",   v.missingEndMs);
        if (v.framesBeforeImpact >= 0)
            o.insert(QStringLiteral("framesBeforeImpact"), v.framesBeforeImpact);
        QJsonArray cams;
        for (const CaptureLaneCoverage &c : v.cameras) {
            QJsonObject co;
            if (!c.serial.empty()) co.insert(QStringLiteral("serial"), QString::fromStdString(c.serial));
            putIfKnown(co, "firstFrameMs",   c.firstFrameMs);
            putIfKnown(co, "lastFrameMs",    c.lastFrameMs);
            putIfKnown(co, "missingStartMs", c.missingStartMs);
            putIfKnown(co, "missingEndMs",   c.missingEndMs);
            if (c.framesBeforeImpact >= 0)
                co.insert(QStringLiteral("framesBeforeImpact"), c.framesBeforeImpact);
            cams.append(co);
        }
        o.insert(QStringLiteral("cameras"), cams);
    }
    return o;
}

void applyCaptureIntegrity(QJsonObject &manifest, const CaptureIntegrityVerdict *v)
{
    // camerasChecked == 0 (no camera lane, or none with enough frames to judge) is a
    // no-claim outcome exactly as nullptr is — never persisted as "checked and passed".
    if (v && v->camerasChecked > 0)
        manifest[QStringLiteral("captureIntegrity")] = captureIntegrityJson(*v);
    else
        manifest.remove(QStringLiteral("captureIntegrity"));
}

void insertDtlTopOutOfView(QVariantMap &detail, double handsFromTopPx, double clubPx)
{
    detail.insert(QStringLiteral("dtlTopOutOfView"),   true);
    detail.insert(QStringLiteral("dtlHandsFromTopPx"), int(std::lround(handsFromTopPx)));
    detail.insert(QStringLiteral("dtlClubPx"),         int(std::lround(clubPx)));
}

CardDetailOfCapture cardDetailOfCapture(const QJsonObject &manifest, const analysis::SwingAnalysis *a, qint64 windowT0Us)
{
    CardDetailOfCapture out;
    out.dataWarningDetail = dataWarningDetailFrom(manifest);
    if (!a)
        return out;
    if (a->shaft.refusedReason)
        out.dataWarningDetail.insert(QStringLiteral("clubRefused"),
                                     QString::fromLatin1(analysis::shaftRefusedReasonName(a->shaft.refusedReason)));
    if (a->shaftDtl.topOutOfView)
        insertDtlTopOutOfView(out.dataWarningDetail, a->shaftDtl.handsFromTopPx, a->shaftDtl.topClubPx);
    out.analysisDetail = liveAnalysisDetail(*a, windowT0Us, manifest);
    return out;
}

QVariantMap dataWarningDetailFrom(const QJsonObject &manifest)
{
    QVariantMap d;
    bool capture = false, imu = false;
    // A camera whose video failed (#379 step 15): its data is kept (a raw sidecar, a partial video) and the shot says so,
    // as a fact WITHOUT `capture` (like clubRefused below): the shot's other data still counts.
    {
        QVariantList failed;
        for (const QJsonValue &v : manifest.value(QStringLiteral("streams")).toArray()) {
            const QJsonObject st = v.toObject();
            if (st.value(QStringLiteral("kind")).toString() == QLatin1String("videoFailed"))
                failed.append(QVariantMap{ { QStringLiteral("alias"),  st.value(QStringLiteral("alias")).toString() },
                                           { QStringLiteral("reason"), st.value(QStringLiteral("failed")).toObject()
                                                                           .value(QStringLiteral("reason")).toString() } });
        }
        if (!failed.isEmpty())
            d.insert(QStringLiteral("videoFailed"), failed);
    }
    if (manifest.contains(QStringLiteral("captureIntegrity"))) {
        const QJsonObject ci = manifest[QStringLiteral("captureIntegrity")].toObject();
        const bool checked = ci.value(QStringLiteral("camerasChecked")).toInt() > 0;
        if (checked && !ci.value(QStringLiteral("ok")).toBool(true)) {
            capture = true;
            d.insert(QStringLiteral("holes"),       ci.value(QStringLiteral("holes")).toInt());
            d.insert(QStringLiteral("framesLost"),  ci.value(QStringLiteral("framesLost")).toInt());
            d.insert(QStringLiteral("worstHoleMs"), ci.value(QStringLiteral("worstHoleMs")).toDouble());
            d.insert(QStringLiteral("preImpact"),   ci.value(QStringLiteral("preImpact")).toBool());
            d.insert(QStringLiteral("postImpact"),  ci.value(QStringLiteral("postImpact")).toBool());
        }
        // A clip cut short of the capture window (issue #53). Only the facts that are true are
        // added, so a holes-only warning reads exactly as it always has. A late start or an early
        // end with frames before impact leaves `ok` true: its facts carry the ⚠ WITHOUT `capture`,
        // so — like clubRefused below — the shot stays in the session assessment. No frame before
        // impact fails the block (`capture` above) and withholds it.
        if (checked) {
            if (ci.value(QStringLiteral("startsAfterImpact")).toBool())
                d.insert(QStringLiteral("startsAfterImpact"), true);
            if (ci.value(QStringLiteral("lateStart")).toBool()) {
                d.insert(QStringLiteral("lateStart"),      true);
                d.insert(QStringLiteral("missingStartMs"), ci.value(QStringLiteral("missingStartMs")).toDouble());
            }
            if (ci.value(QStringLiteral("earlyEnd")).toBool()) {
                d.insert(QStringLiteral("earlyEnd"),     true);
                d.insert(QStringLiteral("missingEndMs"), ci.value(QStringLiteral("missingEndMs")).toDouble());
            }
        }
    }
    if (manifest.contains(QStringLiteral("imuIntegrity"))) {
        const QJsonObject ii = manifest[QStringLiteral("imuIntegrity")].toObject();
        if (ii.value(QStringLiteral("sourcesChecked")).toInt() > 0
            && !ii.value(QStringLiteral("refusionOk")).toBool(true)) {
            imu = true;
            d.insert(QStringLiteral("worstMaxDeg"), ii.value(QStringLiteral("worstMaxDeg")).toDouble());
        }
    }
    // A REFUSED club track (2026-10-01, analysis.club.refused): the tracker's own
    // witnesses contradicted it, so nothing from the face-on club is a measurement
    // on this shot. Unlike the two integrity blocks this does NOT withhold the
    // shot's body/wrist rows from the session assessment — the club rows are
    // simply absent (valid=false ⇒ every club-derived stage skipped) — so the
    // consumers that key the all-rows exclusion on `capture`/`imu` keep doing so.
    // The down-the-line camera could not see the top of the swing (2026-10-06,
    // analysis.clubDtl.summary.topOutOfView): the hands at P4 sat less than a club
    // length below the frame's top edge and nothing was measured there — 44–113 px
    // on a 988 px frame on 5 Oct 2026, every swing. A framing fact, not a broken
    // recording: like clubRefused it carries the ⚠ and never sets `capture`/`imu`,
    // so the shot stays in the session assessment.
    QString clubRefused;
    bool dtlTop = false;
    double dtlHandsFromTop = 0.0, dtlClub = 0.0;
    if (manifest.contains(QStringLiteral("analysis"))) {
        const QJsonObject an = manifest[QStringLiteral("analysis")].toObject();
        const QJsonObject club = an.value(QStringLiteral("club")).toObject();
        clubRefused = club.value(QStringLiteral("refused")).toString();
        const QJsonObject top = an.value(QStringLiteral("clubDtl")).toObject()
                                    .value(QStringLiteral("summary")).toObject()
                                    .value(QStringLiteral("topOutOfView")).toObject();
        if (top.value(QStringLiteral("flag")).toBool(false)) {
            dtlTop          = true;
            dtlHandsFromTop = top.value(QStringLiteral("handsFromTopPx")).toDouble();
            dtlClub         = top.value(QStringLiteral("clubPx")).toDouble();
        }
    }
    const bool videoShort = d.contains(QStringLiteral("lateStart")) || d.contains(QStringLiteral("earlyEnd"));
    if (!capture && !imu && clubRefused.isEmpty() && !dtlTop && !videoShort && !d.contains(QStringLiteral("videoFailed")))
        return {};
    if (capture || imu) {
        d.insert(QStringLiteral("capture"), capture);
        d.insert(QStringLiteral("imu"),     imu);
    }
    if (!clubRefused.isEmpty()) d.insert(QStringLiteral("clubRefused"), clubRefused);
    if (dtlTop) insertDtlTopOutOfView(d, dtlHandsFromTop, dtlClub);
    return d;
}

// "score" is a bare int in /2 docs, a ScoreBreakdown object in /3+ (design §B.0a). See the header.
int overallScoreFromAnalysis(const QJsonObject &analysis)
{
    const QJsonValue scoreVal = analysis[QStringLiteral("score")];
    return scoreVal.isObject() ? scoreVal.toObject()[QStringLiteral("overall")].toInt()
                               : scoreVal.toInt();
}


// ── The one projection (refactor step 1.3b; information_model.md §8 "One serialiser per analysis
//    block", audit H-01) ─────────────────────────────────────────────────────────────────────────
//
// The QML map a shot's analysis is shown from, built from the DISK FORM of the `analysis` block, and
// from nothing else. Before this there were three hand-kept converters — ShotProcessor's
// toAnalysisDetail (live, from the in-memory analysis, ring-clock times), DiskReplaySource's walk
// (replay, re-timed) and readSwingJson's (reload, verbatim) — and the same shot carried different
// keys, σ and times on each path. Where they disagreed the disk form wins: it is the superset (the σ,
// timing and fusion keys), and it is what survives a restart.
//
// ONE TIME BASE. Every instant in the map is window time. `originUs` is analysisReadOriginUs(root): 0
// for a stamped document — every block is read as written, so the fast path below copies it — and the
// document's clock.t0_us for one written before step 1.3a, through which each instant goes by the one
// rule, windowTimeUs. The fields re-timed are the ones the per-block writers take through that rule.
namespace {

using Retime = std::function<qint64(const QJsonValue &)>;

// The list's objects, each `t_us` re-timed. Identity (a straight copy) at origin 0.
QVariantList timedList(const QJsonArray &a, qint64 originUs, const Retime &rt)
{
    if (originUs == 0)
        return a.toVariantList();
    QVariantList out;
    out.reserve(a.size());
    for (const QJsonValue &v : a) {
        QVariantMap m = v.toObject().toVariantMap();
        if (m.contains(QStringLiteral("t_us")))
            m.insert(QStringLiteral("t_us"), rt(v.toObject().value(QStringLiteral("t_us"))));
        out.append(m);
    }
    return out;
}

// A block as a map, with the named object lists and scalar instants re-timed.
QVariantMap timedBlock(const QJsonObject &o, qint64 originUs, const Retime &rt,
                       std::initializer_list<const char *> lists, std::initializer_list<const char *> instants)
{
    QVariantMap m = o.toVariantMap();
    if (originUs == 0)
        return m;
    for (const char *k : lists) {
        const QString key = QString::fromLatin1(k);
        if (o.contains(key))
            m.insert(key, timedList(o.value(key).toArray(), originUs, rt));
    }
    for (const char *k : instants) {
        const QString key = QString::fromLatin1(k);
        if (o.contains(key))
            m.insert(key, rt(o.value(key)));
    }
    return m;
}

// analysis.metrics → the map's `series`: each entry as stored, its t_us[] and phaseSamples[].t_us
// re-timed. `valid` is index-parallel to t_us, not a time, and passes through.
QVariantList seriesDetail(const QJsonArray &metrics, qint64 originUs, const Retime &rt)
{
    if (originUs == 0)
        return metrics.toVariantList();
    QVariantList out;
    out.reserve(metrics.size());
    for (const QJsonValue &mv : metrics) {
        const QJsonObject mo = mv.toObject();
        QVariantMap m = mo.toVariantMap();
        QVariantList ts;
        for (const QJsonValue &t : mo.value(QStringLiteral("t_us")).toArray())
            ts.append(rt(t));
        if (mo.contains(QStringLiteral("t_us")))
            m.insert(QStringLiteral("t_us"), ts);
        if (mo.contains(QStringLiteral("phaseSamples")))
            m.insert(QStringLiteral("phaseSamples"),
                     timedList(mo.value(QStringLiteral("phaseSamples")).toArray(), originUs, rt));
        out.append(m);
    }
    return out;
}

// analysis.pose2d / analysis.poseDtl (one shape, poseTrackToAnalysisJson).
QVariantMap poseDetail(const QJsonObject &p, qint64 originUs, const Retime &rt)
{
    return timedBlock(p, originUs, rt, { "frames", "smoothed", "synth" }, {});
}

// analysis.club (shaftTrackToAnalysisJson): the sample series and P-positions, the diagnostic's two
// instants, and each wedge observation's leading time.
QVariantMap clubDetail(const QJsonObject &c, qint64 originUs, const Retime &rt)
{
    QVariantMap m = timedBlock(c, originUs, rt, { "samples", "predicted", "synth", "positions" }, {});
    if (originUs == 0)
        return m;
    if (c.contains(QStringLiteral("diag"))) {
        const QJsonObject dg = c.value(QStringLiteral("diag")).toObject();
        m.insert(QStringLiteral("diag"), timedBlock(dg, originUs, rt, {}, { "onsetTUs", "topTUs" }));
    }
    if (c.contains(QStringLiteral("wedgeObs"))) {
        QVariantList wo;
        for (const QJsonValue &v : c.value(QStringLiteral("wedgeObs")).toArray()) {
            QVariantList e = v.toArray().toVariantList();
            if (!e.isEmpty())
                e[0] = rt(v.toArray().at(0));
            wo.append(QVariant(e));
        }
        m.insert(QStringLiteral("wedgeObs"), wo);
    }
    return m;
}

// analysis.impact (impactTrackToAnalysisJson): samples, the ball's departure, the fitted path's points.
QVariantMap impactDetail(const QJsonObject &io, qint64 originUs, const Retime &rt)
{
    QVariantMap m = timedBlock(io, originUs, rt, { "samples" }, { "ballLeaveTUs" });
    if (originUs != 0 && io.contains(QStringLiteral("path")))
        m.insert(QStringLiteral("path"),
                 timedBlock(io.value(QStringLiteral("path")).toObject(), originUs, rt, { "points" }, {}));
    return m;
}

} // namespace

QVariantMap analysisDetailFor(const QJsonObject &an, qint64 originUs)
{
    const Retime rt = [originUs](const QJsonValue &v) -> qint64 {
        return qint64(analysis::windowTimeUs(int64_t(v.toDouble()), originUs));
    };

    QVariantMap d{
        { QStringLiteral("tier"),    an.value(QStringLiteral("tier")).toInt() },
        { QStringLiteral("overall"), overallScoreFromAnalysis(an) },   // int (/2) or object (/3+)
        { QStringLiteral("series"),  seriesDetail(an.value(QStringLiteral("metrics")).toArray(), originUs, rt) },
        { QStringLiteral("phases"),  timedList(an.value(QStringLiteral("phases")).toArray(), originUs, rt) } };

    // The score's siblings (/3): the resemblance estimand, its interval and the adherence
    // contribution maps, as keys of the map so QML reads detail.pattern / .interval / .perRegion.
    const QJsonValue scoreVal = an.value(QStringLiteral("score"));
    if (scoreVal.isObject()) {
        const QJsonObject so = scoreVal.toObject();
        for (const char *k : { "pattern", "blended", "resemblance", "interval", "perRegion", "perPhase" }) {
            const QString key = QString::fromLatin1(k);
            if (so.contains(key))
                d.insert(key, so.value(key).toVariant());
        }
    }

    if (an.contains(QStringLiteral("segmentation")))
        d.insert(QStringLiteral("segmentation"),
                 timedBlock(an.value(QStringLiteral("segmentation")).toObject(), originUs, rt,
                            {}, { "swingStartUs", "swingEndUs" }));
    if (an.contains(QStringLiteral("pose2d")))
        d.insert(QStringLiteral("pose2d"), poseDetail(an.value(QStringLiteral("pose2d")).toObject(), originUs, rt));
    if (an.contains(QStringLiteral("club")))
        d.insert(QStringLiteral("club"), clubDetail(an.value(QStringLiteral("club")).toObject(), originUs, rt));
    if (an.contains(QStringLiteral("ball")))
        d.insert(QStringLiteral("ball"),
                 timedBlock(an.value(QStringLiteral("ball")).toObject(), originUs, rt, { "samples" }, { "launchTUs" }));
    if (an.contains(QStringLiteral("impact")))
        d.insert(QStringLiteral("impact"), impactDetail(an.value(QStringLiteral("impact")).toObject(), originUs, rt));
    // No instants in these two (durations in ms; device bindings).
    if (an.contains(QStringLiteral("bindings")))
        d.insert(QStringLiteral("bindings"), an.value(QStringLiteral("bindings")).toArray().toVariantList());
    if (an.contains(QStringLiteral("timings")))
        d.insert(QStringLiteral("timings"), an.value(QStringLiteral("timings")).toObject().toVariantMap());
    // The kinematic sequence (kinematic_sequence_json.h): its two instants through the same rule.
    if (an.contains(QStringLiteral("kinematicSequence")))
        d.insert(QStringLiteral("kinematicSequence"),
                 analysis::retimeKinematicSequence(an.value(QStringLiteral("kinematicSequence")).toObject(), rt));
    // Gate records (gate_record.h): evidence is impact-relative, so they pass through as stored.
    if (an.contains(QStringLiteral("gatesVersion"))) {
        d.insert(QStringLiteral("gatesVersion"), an.value(QStringLiteral("gatesVersion")).toInt());
        d.insert(QStringLiteral("gates"), an.value(QStringLiteral("gates")).toArray().toVariantList());
    }

    // The down-the-line tile's overlay (dtl_overlay_payload.h), nested under `dtl` so nothing that
    // reads a top-level pose2d/club as face-on misfires: analysis.poseDtl through the face-on pose
    // shaping, analysis.clubDtl through the one translator, the face-on P-positions and the Impact
    // phase already in the map's window time.
    {
        const QVariantMap dtlPose = an.contains(QStringLiteral("poseDtl"))
            ? poseDetail(an.value(QStringLiteral("poseDtl")).toObject(), originUs, rt) : QVariantMap{};
        const QVariantList foPositions = d.value(QStringLiteral("club")).toMap()
                                             .value(QStringLiteral("positions")).toList();
        qint64 impactUs = -1;
        for (const QVariant &pv : d.value(QStringLiteral("phases")).toList()) {
            const QVariantMap p = pv.toMap();
            if (p.value(QStringLiteral("phase")).toInt() == int(analysis::Phase::Impact)) {
                impactUs = p.value(QStringLiteral("t_us")).toLongLong();
                break;
            }
        }
        QVariantMap dtl = dtlOverlayDetail(dtlPose, an.value(QStringLiteral("clubDtl")).toObject(),
                                           foPositions, impactUs, rt);
        // The coach lines' edges (analysis.addressMarks, address_marks_json.h): the face-on view's
        // object at the top level, the DTL view's (and, schema /2, its P-frames) under `dtl`.
        if (an.contains(QStringLiteral("addressMarks"))) {
            const QJsonObject am = an.value(QStringLiteral("addressMarks")).toObject();
            d.insert(QStringLiteral("addressMarks"),
                     analysis::viewMarksPayload(am.value(QStringLiteral("faceOn")).toObject(), rt));
            if (!dtl.isEmpty()) {
                dtl.insert(QStringLiteral("addressMarks"),
                           analysis::viewMarksPayload(am.value(QStringLiteral("dtl")).toObject(), rt));
                dtl.insert(QStringLiteral("addressMarksPhases"), analysis::dtlPhaseMarksPayload(am, rt));
            }
        }
        // The DTL ruler (analysis.dtlRuler, dtl_ruler_json.h): cm per DTL pixel. No instants in it.
        if (an.contains(QStringLiteral("dtlRuler")) && !dtl.isEmpty())
            dtl.insert(QStringLiteral("ruler"),
                       analysis::dtlRulerPayload(an.value(QStringLiteral("dtlRuler")).toObject()));
        if (!dtl.isEmpty())
            d.insert(QStringLiteral("dtl"), dtl);
    }
    return d;
}

QVariantMap analysisDetailForDocument(const QJsonObject &root)
{
    if (!root.contains(QStringLiteral("analysis")))
        return {};
    return analysisDetailFor(root.value(QStringLiteral("analysis")).toObject(), analysisReadOriginUs(root));
}

QVariantMap liveAnalysisDetail(const analysis::SwingAnalysis &a, qint64 windowT0Us, const QJsonObject &manifest)
{
    // The disk form the document gets (swingdoc_detail::analysisBlockFor), in window time and stamped
    // so — then the one projection, at origin 0.
    return analysisDetailFor(swingdoc_detail::analysisBlockFor(a, windowT0Us, manifest), 0);
}


} // namespace pinpoint
