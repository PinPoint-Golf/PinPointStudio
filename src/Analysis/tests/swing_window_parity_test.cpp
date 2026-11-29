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

// RAM-vs-disk SwingWindow parity — the accuracy gate for the streaming, disk-
// backed SwingWindow used by offline re-analysis. The same synthetic swing is
// built two ways and proven observationally identical:
//
//   W_ram  : registered in a real EventBuffer, frames+IMU written, captured.
//   W_disk : that window exported (SwingVideoWriter + the first document's header, saveRaw) to a temp dir, then
//            reloaded via SwingDiskLoader (raw-sidecar backing — bit-faithful).
//
//   Test 1  byte-exact backing parity — counts, formats, every frame/IMU payload
//           (memcmp), interpolateImu over a sweep, window bounds. This exhaustively
//           covers the analyzer's observable surface → a deterministic analyzer
//           CANNOT diverge between the two backings.
//   Test 2  analyzer-layer parity — ImuVisionFuser (a real IMU analysis stage)
//           run on both windows must produce identical fused streams.
//   Test 3  MP4 fallback (tolerance) — reload the same swing via the lossy MP4
//           path: counts/format match, decoded pixels are close (not bit-exact).
//   Test 4  double-run analyzer determinism — PipelineAnalyzer::analyze() (the stage
//           pipeline, analysis_pipeline.cpp) run TWICE over the SAME job with identical
//           empty overrides must produce byte-identical "analysis" JSON (serialized
//           through the production document writer (RecordingRepository::create), wall-clock
//           "timings" excluded by design), over the SAME RAM window Tests 1-3 built.
//           Run twice: 4a IMU-only (no camera), 4b camera path (+ face-on cam).
//   Test 6  re-analysis keeps the wrist assessment (#110/#111) — a swing recorded as a
//           Swing session, stored with its live analysis, re-analysed through
//           reanalyzeSwingDir: same analysis.assessment block, same headline score.
//   Test 7  stage order — EventRefine before ImpactAnchor, so the address ball is searched for
//           around the P1 a reused track would hold (#161).
//   Test 8  the export holds the Recording inputs frozen at capture (step 1.5, H-02): baseline,
//           search box, placement, pose-quality tier and IMU filter re-read "later" lose to the
//           frozen ones in the exported file; a LoadedSwing survives being moved.
//
// Built as a tools target (PINPOINT_BUILD_TOOLS) in the root CMakeLists, beside
// swinglab_run, where the Buffer/Export/FFmpeg/OpenCV deps are already wired.

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <new>
#include <stdexcept>
#include <cstring>
#include <optional>
#include <vector>

#include "event_buffer.h"
#include "format_descriptor.h"
#include "imu_sample.h"
#include "source_descriptor.h"
#include "swing_window.h"

#include "../../Vocabulary/Recording/frame_decode.h"
#include "../../Stores/swing_doc.h"
#include "../../Stores/video_encoder.h"   // IVideoEncoder: Test 15's throwing encoder
#include "../../Stores/tests/swing_doc_test_writes.h"   // the writes, through RecordingRepository (step 1.4)
#include "../../Stores/swing_video_writer.h"
#include "../../Stores/capture_writers.h"
#include "../../Stores/recording_header.h"   // readRigReference   // captureManifest: the first document's header, every writer's part

#include "../../IMU/imu_vision_fuser.h"
#include "swing_reanalyzer.h"
#include "recording_integrity.h"
#include "../../Vocabulary/Recording/capture_export_facts.h"
#include "../../Stores/recording_loader.h"
#include "../../Stores/swing_folder_reanalysis.h"   // a folder re-analysed by its path (refactor step 3.4b-ii)
#include "../../Stores/rule_data_store.h"   // the norm slot's assembly with no RuleData (refactor step 7.1)
#include "analysis_pipeline.h"
#include "mp4_frame_reader.h"                 // the direct decode: the tone case's reference
#include "../../Video/display_tone.h"          // the tone curve's one table (Test 9)

using namespace pinpoint;
using namespace pinpoint::analysis;

static int g_failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

namespace {

// ── Synthetic swing geometry ────────────────────────────────────────────────
constexpr int     kW       = 64;
constexpr int     kH       = 48;
constexpr int     kFrames  = 12;
constexpr int     kImu     = 30;
constexpr int64_t kT0      = 1'000'000;
constexpr int64_t kFrameDt = 10'000;   // 100 fps
constexpr int64_t kImuDt   = 5'000;    // 200 Hz
constexpr int64_t kImpact  = kT0 + 50'000;

// A smooth per-(x,y,frame) Bayer byte — gradients survive h264 near-losslessly,
// keeping the Test-3 tolerance meaningful; the value is still distinct per frame.
uint8_t bayerByte(int x, int y, int i)
{
    return uint8_t((x + y + i * 3) & 0xFF);
}

ImuSample makeSyntheticImu(int j)
{
    const float a   = float(j) * 0.03f;          // slowly rotating quaternion
    const float qw  = std::cos(a * 0.5f);
    const float qz  = std::sin(a * 0.5f);
    return makeImuSample(0.01f * j, -0.02f * j, 1.0f,       // accel (g)
                         0.5f * j, 0.25f * j, -0.1f * j,    // gyro (deg/s)
                         qw, 0.0f, 0.0f, qz);               // quat (wxyz)
}

// Distinct source ids present in a window (order-independent).
std::vector<SourceId> sourceIds(const SwingWindow& w)
{
    std::vector<SourceId> ids;
    for (const IndexEntry& e : w.entries())
        if (std::find(ids.begin(), ids.end(), e.source_id) == ids.end())
            ids.push_back(e.source_id);
    return ids;
}

// Match sources across two windows by device_serial (the absolute SourceId
// numbering need not agree between the two backings).
SourceId matchBySerial(const SwingWindow& w, const std::string& serial)
{
    for (SourceId id : sourceIds(w))
        if (w.formatOf(id).device_serial == serial)
            return id;
    return kInvalidSourceId;
}

bool cameraFormatsEqual(const CameraFormat& a, const CameraFormat& b)
{
    return a.pixel_format == b.pixel_format && a.width == b.width && a.height == b.height
        && a.fps_numerator == b.fps_numerator && a.fps_denominator == b.fps_denominator
        && a.max_payload_bytes == b.max_payload_bytes
        && a.plane_strides[0] == b.plane_strides[0];
}

// ── Build the in-RAM (ring-backed) window ───────────────────────────────────
struct RamSwing {
    std::unique_ptr<EventBuffer> buf;          // outlives the window (RingPayloadSource holds it)
    std::optional<SwingWindow>   window;
    SourceId                     camId = kInvalidSourceId;
    SourceId                     imuId = kInvalidSourceId;
    std::string                  camSerial = "CAMSERIAL1";
    std::string                  imuSerial = "IMUSER1";
};

RamSwing buildRamSwing()
{
    RamSwing r;
    r.buf = std::make_unique<EventBuffer>();
    EventBuffer& buf = *r.buf;

    SourceDescriptor cdesc;
    cdesc.name       = "FaceCam";
    cdesc.identifier = r.camSerial;
    {
        CameraFormat cf{};
        cf.pixel_format      = PixelFormat::BayerRG8;
        cf.width             = kW;
        cf.height            = kH;
        cf.fps_numerator     = 100;
        cf.fps_denominator   = 1;
        cf.max_payload_bytes = uint32_t(kW * kH);
        cf.plane_strides[0]  = uint32_t(kW);
        cdesc.format.device        = DeviceKind::Camera_UVC;
        cdesc.format.device_serial = r.camSerial;
        cdesc.format.format        = cf;
    }
    cdesc.window_duration          = std::chrono::milliseconds(8000);
    cdesc.expected_interarrival_us = std::chrono::microseconds(kFrameDt);
    r.camId = buf.registerSource(cdesc);

    SourceDescriptor idesc;
    idesc.name       = "Hand";
    idesc.identifier = r.imuSerial;
    {
        ImuFormat imf{};
        imf.device         = DeviceKind::IMU_WitMotion;
        imf.sample_rate_hz = 200;
        imf.packet_bytes   = sizeof(ImuSample);
        imf.packet_schema  = "imu_sample_v2";
        idesc.format.device        = DeviceKind::IMU_WitMotion;
        idesc.format.device_serial = r.imuSerial;
        idesc.format.format        = imf;
    }
    idesc.window_duration          = std::chrono::milliseconds(8000);
    idesc.expected_interarrival_us = std::chrono::microseconds(kImuDt);
    r.imuId = buf.registerSource(idesc);

    buf.start();

    // IMU samples first (cheap), then camera frames — at their real timestamps.
    for (int j = 0; j < kImu; ++j) {
        auto slot = buf.acquireWriteSlot(r.imuId);
        if (!slot.valid) continue;
        const ImuSample s = makeSyntheticImu(j);
        std::memcpy(slot.data, &s, sizeof s);
        *slot.bytes_written = uint32_t(sizeof s);
        *slot.timestamp_us  = kT0 + int64_t(j) * kImuDt;
        buf.publish(r.imuId, slot.sequence);
    }
    std::vector<uint8_t> frame(size_t(kW * kH));
    for (int i = 0; i < kFrames; ++i) {
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
                frame[size_t(y * kW + x)] = bayerByte(x, y, i);
        auto slot = buf.acquireWriteSlot(r.camId);
        if (!slot.valid) continue;
        std::memcpy(slot.data, frame.data(), frame.size());
        *slot.bytes_written = uint32_t(frame.size());
        *slot.timestamp_us  = kT0 + int64_t(i) * kFrameDt;
        buf.publish(r.camId, slot.sequence);
    }

    buf.pause();
    const int64_t lastImu   = kT0 + int64_t(kImu - 1) * kImuDt;
    const int64_t lastFrame = kT0 + int64_t(kFrames - 1) * kFrameDt;
    r.window.emplace(buf.captureSwingWindow(kT0 - 1, std::max(lastImu, lastFrame) + 1));
    return r;
}

SwingExportJob baseExportJob(const RamSwing& ram, const QString& dir, bool saveRaw)
{
    SwingExportJob job;
    job.swingDir = dir;
    job.swingId  = "swing_0001";
    SwingExportCamera cam;
    cam.sourceId    = ram.camId;
    cam.alias       = "FaceCam";
    cam.fileName    = "FaceCam.mp4";
    cam.perspective = 2;   // FaceOn
    job.cameras.push_back(cam);
    job.imuAliasBySerial[QString::fromStdString(ram.imuSerial)] = "Hand";
    SwingImuDeviceInfo dev;
    dev.outputRateHz = 200;
    dev.role         = int(SegmentRole::LeadHand);
    dev.roleName     = "LeadHand";
    job.imuDeviceBySerial[QString::fromStdString(ram.imuSerial)] = dev;
    job.sessionType          = 1;
    job.codec                = "h264";
    job.crf                  = 23;
    job.saveRaw              = saveRaw;
    job.resolutionMode       = "native";
    job.athleteName          = "Test";
    job.handedness           = "Right";
    job.wallclockAnchorUtc   = QDateTime::currentDateTimeUtc();
    job.thumbnailSourceId    = ram.camId;
    job.thumbnailTimestampUs = kImpact;
    return job;
}

// Export W_ram to <dir> and write the swing.json (no analysis) the loader reads.
bool exportSwing(const SwingWindow& w, const SwingExportJob& job)
{
    const SwingExportResult res = SwingVideoWriter::run(w, job);
    if (!res.ok) {
        std::fprintf(stderr, "  export failed: %s\n", res.error.toUtf8().constData());
        return false;
    }
    QString werr;
    if (!pinpoint::testdoc::writeSwingJson(job.swingDir, captureManifest(w, job, res), nullptr, &werr)) {
        std::fprintf(stderr, "  writeSwingJson failed: %s\n", werr.toUtf8().constData());
        return false;
    }
    return true;
}

// ── Test 1: bit-exact backing parity (raw path) ─────────────────────────────
void testBackingParity(const RamSwing& ram, const SwingWindow& disk)
{
    std::fprintf(stderr, "[Test 1] byte-exact RAM-vs-disk backing parity\n");
    const SwingWindow& w0 = *ram.window;

    CHECK(sourceIds(w0).size() == sourceIds(disk).size());

    // swing.json stores WINDOW-RELATIVE timestamps (exporter subtracts t0), so the
    // disk timeline is the RAM timeline shifted by a constant t0. Derive that shift
    // from the camera's first entry and require it to hold for every entry/source —
    // payloads are then compared bit-for-bit. (The analyzer is shift-invariant: it
    // works relative to impact, which swing.json stores in the same relative domain.)
    int64_t shift = 0;
    bool     shiftKnown = false;

    struct Pair { SourceId ram; SourceId disk; bool isImu; };
    const Pair pairs[] = {
        { ram.camId, matchBySerial(disk, ram.camSerial), false },
        { ram.imuId, matchBySerial(disk, ram.imuSerial), true  },
    };

    for (const Pair& p : pairs) {
        CHECK(p.disk != kInvalidSourceId);
        if (p.disk == kInvalidSourceId) continue;

        // Format descriptor parity.
        const FormatDescriptor& fr = w0.formatOf(p.ram);
        const FormatDescriptor& fd = disk.formatOf(p.disk);
        CHECK(fr.device == fd.device);
        CHECK(fr.device_serial == fd.device_serial);
        if (p.isImu) {
            const auto* ar = std::get_if<ImuFormat>(&fr.format);
            const auto* ad = std::get_if<ImuFormat>(&fd.format);
            CHECK(ar && ad);
            if (ar && ad) {
                CHECK(ar->sample_rate_hz == ad->sample_rate_hz);
                CHECK(ar->packet_bytes   == ad->packet_bytes);
                CHECK(ar->packet_schema  == ad->packet_schema);
            }
        } else {
            const auto* ar = std::get_if<CameraFormat>(&fr.format);
            const auto* ad = std::get_if<CameraFormat>(&fd.format);
            CHECK(ar && ad);
            if (ar && ad) CHECK(cameraFormatsEqual(*ar, *ad));
        }

        // Per-entry payload parity (chronological alignment) + constant shift.
        // Camera frames go through the raw sidecar → BIT-EXACT (memcmp). IMU goes
        // through inline JSON → float values, exact to a JSON double round-trip
        // (≤ ~1 ULP); compared within a tight epsilon (the binary/csv IMU sidecar
        // would be bit-exact, but json is the default corpus format).
        const std::vector<IndexEntry> er = w0.entriesFor(p.ram);
        const std::vector<IndexEntry> ed = disk.entriesFor(p.disk);
        CHECK(er.size() == ed.size());
        const size_t n = std::min(er.size(), ed.size());
        size_t mismatches = 0, shiftViolations = 0;
        double maxImuDelta = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const int64_t d = er[i].timestamp_us - ed[i].timestamp_us;
            if (!shiftKnown) { shift = d; shiftKnown = true; }
            else if (d != shift) ++shiftViolations;
            const SourceRing::ReadHandle hr = w0.payloadOf(er[i]);
            const SourceRing::ReadHandle hd = disk.payloadOf(ed[i]);
            if (!hr.data || !hd.data || hr.bytes != hd.bytes) { ++mismatches; continue; }
            if (p.isImu) {
                ImuSample sr{}, sd{};
                std::memcpy(&sr, hr.data, sizeof sr);
                std::memcpy(&sd, hd.data, sizeof sd);
                const float* fr2 = reinterpret_cast<const float*>(&sr);
                const float* fd2 = reinterpret_cast<const float*>(&sd);
                for (size_t k = 0; k < sizeof(ImuSample) / sizeof(float); ++k) {
                    const double delta = std::abs(double(fr2[k]) - double(fd2[k]));
                    maxImuDelta = std::max(maxImuDelta, delta);
                    if (delta > 1e-4 + 1e-4 * std::abs(double(fr2[k]))) ++mismatches;
                }
            } else if (std::memcmp(hr.data, hd.data, hr.bytes) != 0) {
                ++mismatches;
            }
        }
        CHECK(mismatches == 0);
        CHECK(shiftViolations == 0);
        if (p.isImu)
            std::fprintf(stderr, "  imu: %zu entries, %zu mismatches, maxDelta=%.2e, shift=%lld\n",
                         n, mismatches, maxImuDelta, (long long)shift);
        else
            std::fprintf(stderr, "  cam: %zu entries, %zu payload mismatches (bit-exact), shift=%lld\n",
                         n, mismatches, (long long)shift);
    }

    // interpolateImu parity across a sweep — query RAM at T (absolute) and DISK at
    // T-shift (relative); the interpolated samples must be byte-identical.
    const SourceId imuD = matchBySerial(disk, ram.imuSerial);
    size_t interpMismatch = 0, interpAgree = 0;
    for (int64_t t = kT0 - 2 * kImuDt; t <= kT0 + int64_t(kImu) * kImuDt; t += 777) {
        std::byte a[sizeof(ImuSample)];
        std::byte b[sizeof(ImuSample)];
        const bool okR = w0.interpolateImu(ram.imuId, t, a, sizeof a);
        const bool okD = disk.interpolateImu(imuD, t - shift, b, sizeof b);
        CHECK(okR == okD);
        if (okR && okD) {
            if (std::memcmp(a, b, sizeof a) != 0) ++interpMismatch; else ++interpAgree;
        }
    }
    CHECK(interpAgree > 0);
    CHECK(interpMismatch == 0);
    std::fprintf(stderr, "  interpolateImu: %zu agree, %zu mismatch\n",
                 interpAgree, interpMismatch);
}

// ── Test 2: analyzer-layer parity (ImuVisionFuser) ──────────────────────────
void testFuserParity(const RamSwing& ram, const SwingWindow& disk)
{
    std::fprintf(stderr, "[Test 2] ImuVisionFuser RAM-vs-disk parity\n");

    auto binding = [](SourceId id) {
        ImuSegmentBinding b;
        b.source     = id;
        b.role       = SegmentRole::LeadHand;
        b.calibrated = true;            // alignA/mountM default to identity
        return b;
    };

    const FusedStreams sr =
        ImuVisionFuser::fuse(*ram.window, { binding(ram.imuId) });
    const FusedStreams sd =
        ImuVisionFuser::fuse(disk, { binding(matchBySerial(disk, ram.imuSerial)) });

    // The fused grids are the same length, shifted by the same constant t0 as the
    // raw timeline (RAM absolute vs disk window-relative).
    CHECK(sr.timeGrid.size() == sd.timeGrid.size());
    CHECK(sr.segments.size() == sd.segments.size());
    CHECK(!sr.segments.empty());
    if (sr.timeGrid.size() == sd.timeGrid.size() && !sr.timeGrid.empty()) {
        const int64_t gshift = sr.timeGrid.front() - sd.timeGrid.front();
        size_t gridShiftViolations = 0;
        for (size_t k = 0; k < sr.timeGrid.size(); ++k)
            if (sr.timeGrid[k] - sd.timeGrid[k] != gshift) ++gridShiftViolations;
        CHECK(gridShiftViolations == 0);
    }

    const size_t ns = std::min(sr.segments.size(), sd.segments.size());
    size_t quatMismatch = 0;
    for (size_t s = 0; s < ns; ++s) {
        const SegmentStream& a = sr.segments[s];
        const SegmentStream& b = sd.segments[s];
        CHECK(a.role == b.role);
        CHECK(a.qAnat.size() == b.qAnat.size());
        const size_t nq = std::min(a.qAnat.size(), b.qAnat.size());
        for (size_t k = 0; k < nq; ++k) {
            const QQuaternion d = a.qAnat[k] - b.qAnat[k];
            if (d.lengthSquared() > 1e-12f) ++quatMismatch;
        }
    }
    CHECK(quatMismatch == 0);
    std::fprintf(stderr, "  grid=%zu segments=%zu quat mismatches=%zu\n",
                 sr.timeGrid.size(), sr.segments.size(), quatMismatch);

    // ── The grid rate follows the data, and the FLOOR must bind here ─────────
    //
    // ⚠ THIS IS THE REGRESSION GATE FOR THE WHOLE CORPUS. This fixture is an
    // ordinary Witmotion-shaped capture, so its fastest lane is nowhere near the
    // deferred rates and gridHzForWindow() must return EXACTLY the rate this
    // pipeline hardcoded before Phase E. If it ever returns something else,
    // every existing swing's metrics move underneath us — silently, because
    // nothing else in this suite would notice.
    const double gridRam  = ImuVisionFuser::gridHzForWindow(*ram.window, { binding(ram.imuId) });
    const double gridDisk = ImuVisionFuser::gridHzForWindow(disk, { binding(matchBySerial(disk, ram.imuSerial)) });
    CHECK(gridRam  == ImuVisionFuser::kGridHzMin);
    CHECK(gridDisk == ImuVisionFuser::kGridHzMin);
    std::fprintf(stderr, "  gridHz ram=%.1f disk=%.1f (floor %.1f — corpus unmoved)\n",
                 gridRam, gridDisk, ImuVisionFuser::kGridHzMin);

    // And the peak measurement must actually SEE this lane, or the check above
    // would pass for the entirely wrong reason — a lane it could not measure
    // also lands on the floor.
    const double peak = ImuVisionFuser::peakHzFor(*ram.window, ram.imuId,
                                                  ImuVisionFuser::kProbeUs);
    CHECK(peak > 0.0);
    std::fprintf(stderr, "  measured peak rate on the fixture lane = %.1f Hz\n", peak);
}

// ── Test 3: MP4 fallback (tolerance) ────────────────────────────────────────
void testMp4Fallback(const RamSwing& ram, const SwingWindow& mp4)
{
    std::fprintf(stderr, "[Test 3] MP4 fallback (tolerance)\n");

    const SourceId camD = matchBySerial(mp4, ram.camSerial);
    CHECK(camD != kInvalidSourceId);
    if (camD == kInvalidSourceId) return;

    const std::vector<IndexEntry> er = ram.window->entriesFor(ram.camId);
    const std::vector<IndexEntry> ed = mp4.entriesFor(camD);
    CHECK(er.size() == ed.size());

    const FormatDescriptor& fd = mp4.formatOf(camD);
    const auto* cf = std::get_if<CameraFormat>(&fd.format);
    CHECK(cf != nullptr);
    if (cf) {
        CHECK(cf->pixel_format == PixelFormat::BGR24);
        CHECK(cf->width == kW && cf->height == kH);
    }

    // Compare one decoded frame: reference = demosaiced raw of W_ram; actual = the
    // MP4-decoded BGR. Lossy h264 → mean-abs-diff, not bit-exact.
    const size_t n = std::min(er.size(), ed.size());
    if (n > 0 && cf) {
        const size_t i = n / 2;
        const SourceRing::ReadHandle hr = ram.window->payloadOf(er[i]);
        const auto* rawCf = std::get_if<CameraFormat>(&ram.window->formatOf(ram.camId).format);
        cv::Mat ref;
        CHECK(rawCf && decodeToBgr(*rawCf, hr.data, hr.bytes, ref));

        const SourceRing::ReadHandle hd = mp4.payloadOf(ed[i]);
        CHECK(hd.data && hd.bytes == size_t(kW * kH * 3));
        const cv::Mat got(kH, kW, CV_8UC3,
                          const_cast<void*>(reinterpret_cast<const void*>(hd.data)));

        if (!ref.empty() && hd.data && ref.size() == got.size()) {
            cv::Mat diff;
            cv::absdiff(ref, got, diff);
            const double mad = cv::mean(diff)[0];
            CHECK(mad < 25.0);   // smooth gradient + CRF 23 → small residual
            std::fprintf(stderr, "  frame %zu mean-abs-diff = %.2f (threshold 25)\n", i, mad);
        }
    }
    std::fprintf(stderr, "  mp4 entries=%zu (ram=%zu)\n", ed.size(), er.size());
}

// ── Test 9: the tone curve for #183's analysis A/B (decode.toneExponent) ────
//
// The oracle for every frame is the clip decoded directly (Mp4FrameDecoder, a fresh decoder per read), and for
// the table it is values worked by hand from out = 255·(in/255)^0.8, rounded: 0→0, 60→80, 128→147, 235→239,
// 255→255 (#183: the mat at 60 goes to 80, the ball at 235 to 239).

LoadedSwing loadWithTone(const QString &dir, const QVariant &exponent)
{
    SwingLoadOptions o;
    if (exponent.isValid())
        o.tuningOverrides.insert(QStringLiteral("decode.toneExponent"), exponent);
    return loadSwingFolder(dir, o);
}

// The frame at `seq` decoded straight from the clip, as BGR bytes.
std::vector<uint8_t> directFrame(const QString &mp4Path, int64_t seq)
{
    Mp4FrameDecoder dec(mp4Path.toStdString(), Mp4FrameDecoder::Config{});
    cv::Mat bgr;
    if (!dec.read(seq, bgr) || bgr.empty() || !bgr.isContinuous())
        return {};
    return std::vector<uint8_t>(bgr.data, bgr.data + bgr.total() * bgr.elemSize());
}

std::vector<uint8_t> payloadBytes(const SwingWindow &w, const IndexEntry &e)
{
    const SourceRing::ReadHandle h = w.payloadOf(e);
    if (!h.data) return {};
    const auto *b = reinterpret_cast<const uint8_t *>(h.data);
    return std::vector<uint8_t>(b, b + h.bytes);
}

void testToneCurve(const RamSwing &ram, const QString &mp4Dir, const QString &rawDir)
{
    std::fprintf(stderr, "[Test 9] the tone curve (decode.toneExponent, #183's A/B)\n");

    // The table, against values worked by hand.
    CHECK(kDisplayToneExponent == 0.80);
    const std::array<uint8_t, 256> &lut = displayToneLut();
    CHECK(lut[0] == 0 && lut[60] == 80 && lut[128] == 147 && lut[235] == 239 && lut[255] == 255);
    CHECK(displayToneLutFor(0.80) == lut);
    bool identity = true, monotone = true, neverDarker = true;
    const std::array<uint8_t, 256> one = displayToneLutFor(1.0);
    for (int v = 0; v < 256; ++v) {
        identity    &= one[size_t(v)] == v;
        neverDarker &= lut[size_t(v)] >= v;
        if (v > 0) monotone &= lut[size_t(v)] >= lut[size_t(v - 1)];
    }
    CHECK(identity && monotone && neverDarker);

    const QString mp4Path = mp4Dir + QStringLiteral("/FaceCam.mp4");
    LoadedSwing off  = loadWithTone(mp4Dir, QVariant());
    LoadedSwing unit = loadWithTone(mp4Dir, 1.0);
    LoadedSwing on   = loadWithTone(mp4Dir, 0.8);
    CHECK(off.ok && unit.ok && on.ok);
    if (!off.ok || !unit.ok || !on.ok) {
        std::fprintf(stderr, "  load failed: %s | %s | %s\n", off.error.toUtf8().constData(),
                     unit.error.toUtf8().constData(), on.error.toUtf8().constData());
        return;
    }
    const SourceId cOff = matchBySerial(*off.window, ram.camSerial);
    const SourceId cUnit = matchBySerial(*unit.window, ram.camSerial);
    const SourceId cOn  = matchBySerial(*on.window, ram.camSerial);
    const std::vector<IndexEntry> eOff = off.window->entriesFor(cOff);
    const std::vector<IndexEntry> eUnit = unit.window->entriesFor(cUnit);
    const std::vector<IndexEntry> eOn  = on.window->entriesFor(cOn);
    CHECK(!eOff.empty() && eOff.size() == eOn.size() && eOff.size() == eUnit.size());

    int curvedFrames = 0, changedFrames = 0;
    for (size_t i = 0; i < std::min(eOff.size(), eOn.size()) && i < eUnit.size(); ++i) {
        const std::vector<uint8_t> ref = directFrame(mp4Path, int64_t(eOff[i].source_sequence));
        CHECK(!ref.empty());
        // Off (key absent, or 1.0): the bytes are the clip's own, as today.
        CHECK(payloadBytes(*off.window, eOff[i]) == ref);
        CHECK(payloadBytes(*unit.window, eUnit[i]) == ref);
        // On: every byte is the table of the clip's byte, so the stages see a changed frame.
        std::vector<uint8_t> want(ref.size());
        for (size_t k = 0; k < ref.size(); ++k) want[k] = lut[ref[k]];
        const std::vector<uint8_t> got = payloadBytes(*on.window, eOn[i]);
        if (got == want) ++curvedFrames;
        if (got != ref) ++changedFrames;
    }
    CHECK(curvedFrames == int(eOn.size()));
    CHECK(changedFrames == int(eOn.size()));
    // The same index read twice, and after another frame: curved once, never twice.
    if (eOn.size() >= 2) {
        const std::vector<uint8_t> a = payloadBytes(*on.window, eOn[1]);
        const std::vector<uint8_t> b = payloadBytes(*on.window, eOn[1]);
        (void)payloadBytes(*on.window, eOn[0]);
        const std::vector<uint8_t> c = payloadBytes(*on.window, eOn[1]);
        CHECK(!a.empty() && a == b && a == c);
    }
    std::fprintf(stderr, "  %d/%zu frames curved = table(clip) and changed\n", curvedFrames, eOn.size());

    // A raw sidecar with the key set: the load fails and says why (it would otherwise run uncurved).
    {
        const LoadedSwing r = loadWithTone(rawDir, 0.8);
        CHECK(!r.ok && r.error.contains(QStringLiteral("MP4 frames only")));
        CHECK(loadWithTone(rawDir, QVariant()).ok);   // and without it, as before
    }
    // A value it can't use fails the load, never a quiet uncurved run.
    CHECK(!loadWithTone(mp4Dir, 0.1).ok);
    CHECK(!loadWithTone(mp4Dir, QStringLiteral("bright")).ok);

    // A stream whose source is not raw Bayer (a phone's or webcam's clip) is left uncurved.
    QTemporaryDir nb;
    const SwingExportJob nbJob = baseExportJob(ram, nb.path(), /*saveRaw=*/false);
    const SwingExportResult res = SwingVideoWriter::run(*ram.window, nbJob);
    CHECK(res.ok);
    if (res.ok) {
        QJsonObject m = captureManifest(*ram.window, nbJob, res);
        QJsonArray streams = m[QStringLiteral("streams")].toArray();
        for (int i = 0; i < streams.size(); ++i) {
            QJsonObject st = streams[i].toObject();
            if (st[QStringLiteral("kind")].toString() != QLatin1String("video")) continue;
            QJsonObject src = st[QStringLiteral("source")].toObject();
            CHECK(src[QStringLiteral("pixelFormat")].toString() == QLatin1String("BayerRG8"));
            src[QStringLiteral("pixelFormat")] = QStringLiteral("NV12");
            st[QStringLiteral("source")] = src;
            streams[i] = st;
        }
        m[QStringLiteral("streams")] = streams;
        CHECK(pinpoint::testdoc::writeSwingJson(nb.path(), m, nullptr));
        LoadedSwing n = loadWithTone(nb.path(), 0.8);
        CHECK(n.ok);
        if (n.ok) {
            const std::vector<IndexEntry> en = n.window->entriesFor(matchBySerial(*n.window, ram.camSerial));
            CHECK(!en.empty());
            if (!en.empty())
                CHECK(payloadBytes(*n.window, en[0])
                      == directFrame(nb.path() + QStringLiteral("/FaceCam.mp4"), int64_t(en[0].source_sequence)));
        }
    }
}

// ── Test 4: double-run analyzer determinism ─────────────────────────────────

// Path to the first differing value between two JSON trees ("" when equal).
// Object key sets are unioned so a key present on only one side is reported as
// a diff instead of silently skipped; array length mismatches are reported
// before recursing into elements.
QString firstJsonDiff(const QJsonValue &a, const QJsonValue &b, const QString &path)
{
    if (a.type() != b.type())
        return QStringLiteral("%1 (type %2 vs %3)").arg(path).arg(int(a.type())).arg(int(b.type()));

    if (a.isObject()) {
        const QJsonObject oa = a.toObject(), ob = b.toObject();
        QStringList keys = oa.keys();
        for (const QString &k : ob.keys())
            if (!keys.contains(k)) keys.append(k);
        keys.sort();
        for (const QString &k : keys) {
            const QString sub = path + QLatin1Char('.') + k;
            if (!oa.contains(k)) return sub + QStringLiteral(" (missing in run A)");
            if (!ob.contains(k)) return sub + QStringLiteral(" (missing in run B)");
            const QString d = firstJsonDiff(oa.value(k), ob.value(k), sub);
            if (!d.isEmpty()) return d;
        }
        return QString();
    }
    if (a.isArray()) {
        const QJsonArray aa = a.toArray(), ab = b.toArray();
        if (aa.size() != ab.size())
            return QStringLiteral("%1[] size %2 vs %3").arg(path).arg(aa.size()).arg(ab.size());
        for (int i = 0; i < aa.size(); ++i) {
            const QString d = firstJsonDiff(aa.at(i), ab.at(i), QStringLiteral("%1[%2]").arg(path).arg(i));
            if (!d.isEmpty()) return d;
        }
        return QString();
    }
    if (a != b) {
        auto leaf = [](const QJsonValue &v) {
            if (v.isString()) return v.toString();
            if (v.isDouble()) return QString::number(v.toDouble(), 'g', 17);
            if (v.isBool())   return QString::fromLatin1(v.toBool() ? "true" : "false");
            if (v.isNull())   return QStringLiteral("null");
            return QStringLiteral("?");
        };
        return QStringLiteral("%1: %2 != %3").arg(path, leaf(a), leaf(b));
    }
    return QString();
}

// Serialize a ShotAnalysisResult through the PRODUCTION swing.json seam
// (RecordingRepository::create → SwingDocWriter::writeDocument — the analysis-block
// builder is internal to the store, so writing + re-reading the file is the
// smallest available seam) and return its "analysis" object with the wall-
// clock-only "timings" key removed (the one expected divergence between two
// runs of a deterministic pipeline — covered separately by the presence-pattern
// check in runDoubleRunParity). A halted result (detail == nullptr) writes no
// "analysis" key at all; that reads back as an empty QJsonObject, same as its
// counterpart, so the two compare equal without special-casing here.
QJsonObject serializedAnalysisMinusTimings(const QString &dir, const ShotAnalysisResult &r)
{
    QString err;
    if (!pinpoint::testdoc::writeSwingJson(dir, QJsonObject(), r.detail.get(), &err)) {
        std::fprintf(stderr, "  writeSwingJson failed: %s\n", err.toUtf8().constData());
        return QJsonObject();
    }
    const QJsonObject root = SwingStore::load(dir, &err);
    if (root.isEmpty()) {
        std::fprintf(stderr, "  reopen failed: %s\n", err.toUtf8().constData());
        return QJsonObject();
    }
    QJsonObject an = root.value(QStringLiteral("analysis")).toObject();
    an.remove(QStringLiteral("timings"));
    return an;
}

// Run PipelineAnalyzer::analyze() TWICE over the SAME job with identical (empty)
// tuningOverrides and assert the two results are indistinguishable — a determinism
// check on the stage pipeline (the analyzer must be a pure function of the frozen
// window + job). Serialization/diff machinery is shared with the RAM-vs-disk tests.
//
// imuBindings binds the fixture's ONE synthetic IMU source (ram.imuId) TWICE —
// once as LeadForearm, once as LeadHand. This is the construction that drives a
// REAL (non-halted) run rather than only the degraded path: metric_extractor.cpp
// requires a LeadForearm stream together with EITHER a LeadHand or a LeadUpperArm
// stream before it emits anything, and the fixture (built for Tests 1-3's byte-exact
// backing parity, not for exercising wrist kinematics) registers exactly one physical
// IMU source. Binding it under two roles is physically degenerate — both segments
// read the identical orientation stream, so the relative wrist angle is a fixed
// constant rather than a real swing — but it is numerically legitimate and fully
// deterministic (ImuVisionFuser::fuse has no dedup-by-source logic; see imu_vision_
// fuser.cpp), and it drives WristMetrics -> PhaseSegmenter -> ResemblanceStage ->
// AssessmentStage, instead of only RequireProductsStage's halt branch.
//
// withCamera additionally binds the fixture's face-on camera. No particular
// pose/ball/shaft outcome is assumed: PoseRunner::run() degrades to an empty
// track when no ViTPose model is resolvable at runtime, and BallRunner needs
// >= 26 frames (this fixture has 12) so it degrades regardless — but a model
// IS present in some build trees (checked in next to the test binary), in
// which case real inference runs instead. Either way both runs call
// PoseRunner/BallRunner/ShaftTracker with identical arguments over the SAME
// frozen window, so the two must agree regardless of which outcome occurs.
void runDoubleRunParity(const RamSwing &ram, bool withCamera)
{
    const char *tag = withCamera ? "4b" : "4a";
    std::fprintf(stderr, "[Test %s] double-run analyzer determinism (%s)\n", tag,
                 withCamera ? "camera path" : "IMU-only");

    ImuSegmentBinding fore, hand;
    fore.source = ram.imuId; fore.role = SegmentRole::LeadForearm; fore.calibrated = true;
    hand.source = ram.imuId; hand.role = SegmentRole::LeadHand;    hand.calibrated = true;

    ShotAnalysisJob job;
    job.sessionType   = 1;   // Wrist
    job.impactUs      = kImpact;
    job.handedness    = 1;   // right
    job.imuBindings   = { fore, hand };
    if (withCamera) {
        job.cameraSources     = { ram.camId };
        job.faceOnCameraCount = 1;
    }

    PipelineAnalyzer analyzer;
    const ShotAnalysisResult rA = analyzer.analyze(*ram.window, job);
    const ShotAnalysisResult rB = analyzer.analyze(*ram.window, job);

    CHECK(rA.ok == rB.ok);
    CHECK(rA.error == rB.error);
    CHECK(rA.score == rB.score);
    CHECK(rA.metrics == rB.metrics);
    CHECK(rA.tracePoints == rB.tracePoints);
    CHECK((rA.detail == nullptr) == (rB.detail == nullptr));

    if (rA.detail && rB.detail) {
        // Timings are wall-clock, so only their PRESENCE (stage ran vs skipped)
        // is comparable between two independently-timed runs, not the values.
        const AnalysisTimings &ta = rA.detail->timings;
        const AnalysisTimings &tb = rB.detail->timings;
        CHECK((ta.poseMs  >= 0) == (tb.poseMs  >= 0));
        CHECK((ta.ballMs  >= 0) == (tb.ballMs  >= 0));
        CHECK((ta.shaftMs >= 0) == (tb.shaftMs >= 0));
        CHECK((ta.totalMs >= 0) == (tb.totalMs >= 0));
        std::fprintf(stderr, "  ok=%d score=%d series=%zu timings-present(pose/ball/shaft/total)"
                             " A=%d/%d/%d/%d B=%d/%d/%d/%d\n",
                     rA.ok, rA.score, rA.detail->series.size(),
                     ta.poseMs >= 0, ta.ballMs >= 0, ta.shaftMs >= 0, ta.totalMs >= 0,
                     tb.poseMs >= 0, tb.ballMs >= 0, tb.shaftMs >= 0, tb.totalMs >= 0);
    } else {
        std::fprintf(stderr, "  ok=%d (halted) error A=\"%s\" B=\"%s\"\n", rA.ok,
                     rA.error.toUtf8().constData(), rB.error.toUtf8().constData());
    }

    QTemporaryDir dA, dB;
    CHECK(dA.isValid() && dB.isValid());
    const QJsonObject anA = serializedAnalysisMinusTimings(dA.path(), rA);
    const QJsonObject anB = serializedAnalysisMinusTimings(dB.path(), rB);
    const QString diff = firstJsonDiff(anA, anB, QStringLiteral("analysis"));
    CHECK(diff.isEmpty());
    if (!diff.isEmpty())
        std::fprintf(stderr, "  FIRST DIFF: %s\n", diff.toUtf8().constData());
}


// ── Test 6: re-analysis keeps the wrist assessment (#110 / #111) ────────────
//
// Re-analysis built its own job without the assessment switch, and picked its analyzer by
// session type, so a re-analysed swing lost analysis.assessment and the headline score it
// sets. The swing is recorded as a SWING session (type 0) on purpose: analysis must decide
// from the data the swing has, never from its type. The "live" analysis is Test 4b's job
// (both IMU roles + the face-on camera), stored in swing.json the way capture stores it;
// re-analysing that document must give back the same assessment block.
void testReanalysisKeepsAssessment(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 6] re-analysis keeps the wrist assessment (#110/#111)\n");

    ImuSegmentBinding fore, hand;
    fore.source = ram.imuId; fore.role = SegmentRole::LeadForearm; fore.calibrated = true;
    hand.source = ram.imuId; hand.role = SegmentRole::LeadHand;    hand.calibrated = true;

    ShotAnalysisJob job;
    job.sessionType       = 0;   // Swing — must not matter
    job.impactUs          = kImpact;
    job.handedness        = 1;   // right
    job.imuBindings       = { fore, hand };
    job.cameraSources     = { ram.camId };
    job.faceOnCameraCount = 1;
    const ShotAnalysisResult live = makeShotAnalyzer()->analyze(*ram.window, job);
    CHECK(live.detail != nullptr);
    if (!live.detail) return;
    CHECK(live.detail->assessmentScore >= 0);   // a Swing-type shot is assessed too

    QTemporaryDir dir;
    CHECK(dir.isValid());
    SwingExportJob ej = baseExportJob(ram, dir.path(), /*saveRaw=*/true);
    ej.sessionType = 0;
    const SwingExportResult res = SwingVideoWriter::run(*ram.window, ej);
    CHECK(res.ok);
    QString err;
    CHECK(pinpoint::testdoc::writeSwingJson(dir.path(), captureManifest(*ram.window, ej, res), live.detail.get(), &err));
    const QJsonObject before =
        SwingStore::load(dir.path(), &err).value(QStringLiteral("analysis")).toObject();
    CHECK(before.contains(QStringLiteral("assessment")));

    const ReanalyzeResult re = reanalyzeSwingDir(dir.path());
    CHECK(re.ok);
    if (!re.ok || !re.analysis.detail) {
        std::fprintf(stderr, "  re-analysis failed: %s\n", re.error.toUtf8().constData());
        ++g_failures;
        return;
    }
    const SwingAnalysis &a = *re.analysis.detail;
    CHECK(a.assessmentScore == live.detail->assessmentScore);
    CHECK(a.findings.size() == live.detail->findings.size());
    CHECK(a.score.overall == live.detail->score.overall);

    // Through the document, as the write-back would store it.
    QTemporaryDir out;
    CHECK(out.isValid());
    const QJsonObject after = serializedAnalysisMinusTimings(out.path(), re.analysis);
    CHECK(after.contains(QStringLiteral("assessment")));
    const QString diff = firstJsonDiff(before.value(QStringLiteral("assessment")),
                                       after.value(QStringLiteral("assessment")),
                                       QStringLiteral("analysis.assessment"));
    CHECK(diff.isEmpty());
    std::fprintf(stderr, "  live score=%d assessment=%d findings=%zu | re-analysed score=%d assessment=%d"
                         " findings=%zu%s%s\n",
                 live.detail->score.overall, live.detail->assessmentScore, live.detail->findings.size(),
                 a.score.overall, a.assessmentScore, a.findings.size(),
                 diff.isEmpty() ? "" : " FIRST DIFF: ", diff.toUtf8().constData());
}


// ── Test 7: the address ball is found after P1 has moved (#161) ─────────────

// EventRefine moves P1 back to the real address on a fresh track, and ImpactAnchor searches around
// P1 and reads the toes at P1. In the other order a fresh track and a reused one find different
// balls: 11 June swing 4 took the edge of a shoe, 117 px from the ball.
void testBallFoundAfterRefine()
{
    const QJsonArray stages = pinpoint::analysis::analysisGraphJson().value(QStringLiteral("nodes")).toArray();
    int refine = -1, anchor = -1, lean = -1;
    for (int i = 0; i < stages.size(); ++i) {
        const QString name = stages.at(i).toObject().value(QStringLiteral("name")).toString();
        if (name == QStringLiteral("EventRefine"))  refine = i;
        if (name == QStringLiteral("ImpactAnchor")) anchor = i;
        if (name == QStringLiteral("ShaftLean"))    lean = i;
    }
    CHECK(refine >= 0 && anchor >= 0 && lean >= 0);
    CHECK(refine < anchor);
    CHECK(anchor < lean);   // shaft lean reads the ball line
}

// ── Test 5: burst-stamped lane must keep the grid on the floor ──────────────
//
// Witmotion samples are stamped at HOST arrival (WT9011DCL_Base::receiveData),
// BLE delivers several per connection interval, and the EventBuffer merger
// clamps non-monotonic stamps to +1µs — so a REAL Witmotion lane is clusters
// of near-identical timestamps, not the even 5 ms spacing Tests 1-4 use. A
// peak measured over a two-sample window inside such a burst reads as ~10^6 Hz
// and would clamp the grid to kGridHzMax, nondeterministically per shot. This
// is the gate for peakHzFor()'s min-span guard and gridHzForWindow()'s floor
// slack: the burst shape must land on kGridHzMin exactly, while a genuinely
// dense lane (a deferred pull) must still lift the grid.
void testBurstStampedGrid()
{
    std::fprintf(stderr, "[Test 5] burst-stamped lane keeps the grid on the floor\n");

    auto makeLane = [](EventBuffer& buf, const char* serial, int64_t dt) {
        SourceDescriptor idesc;
        idesc.name       = "Hand";
        idesc.identifier = serial;
        ImuFormat imf{};
        imf.device         = DeviceKind::IMU_WitMotion;
        imf.sample_rate_hz = 200;
        imf.packet_bytes   = sizeof(ImuSample);
        imf.packet_schema  = "imu_sample_v2";
        idesc.format.device        = DeviceKind::IMU_WitMotion;
        idesc.format.device_serial = serial;
        idesc.format.format        = imf;
        idesc.window_duration          = std::chrono::milliseconds(8000);
        idesc.expected_interarrival_us = std::chrono::microseconds(dt);
        return buf.registerSource(idesc);
    };
    auto push = [](EventBuffer& buf, SourceId id, int j, int64_t tUs) {
        auto slot = buf.acquireWriteSlot(id);
        if (!slot.valid) return;
        const ImuSample s = makeSyntheticImu(j);
        std::memcpy(slot.data, &s, sizeof s);
        *slot.bytes_written = uint32_t(sizeof s);
        *slot.timestamp_us  = tUs;
        buf.publish(id, slot.sequence);
    };
    auto binding = [](SourceId id) {
        ImuSegmentBinding b;
        b.source     = id;
        b.role       = SegmentRole::LeadHand;
        b.calibrated = true;
        return b;
    };

    // A 200 Hz-nominal lane delivered as bursts of three, 1 µs apart, one batch
    // per 15 ms connection interval — the shape the production hosts actually
    // record. Peak-over-any-window without the guard reads 10^6 Hz here.
    {
        EventBuffer buf;
        const SourceId id = makeLane(buf, "WT-BURST", 5'000);
        buf.start();
        int64_t last = 0;
        int j = 0;
        for (int burst = 0; burst < 80; ++burst)
            for (int k = 0; k < 3; ++k, ++j) {
                last = kT0 + int64_t(burst) * 15'000 + k;   // mates 1 µs apart
                push(buf, id, j, last);
            }
        buf.pause();
        SwingWindow w = buf.captureSwingWindow(kT0 - 1, last + 1);

        const double peak = ImuVisionFuser::peakHzFor(w, id, ImuVisionFuser::kProbeUs);
        const double grid = ImuVisionFuser::gridHzForWindow(w, { binding(id) });
        CHECK(peak > 0.0);
        CHECK(peak < ImuVisionFuser::kGridHzMin * ImuVisionFuser::kGridHzFloorSlack);
        CHECK(grid == ImuVisionFuser::kGridHzMin);
        std::fprintf(stderr, "  bursty 200 Hz lane: peak=%.1f grid=%.1f (floor %.1f)\n",
                     peak, grid, ImuVisionFuser::kGridHzMin);
    }

    // And the guard must not blind the measurement to a lane that is GENUINELY
    // dense across the probe — the deferred-pull case the peak statistic exists
    // to see. 800 Hz sustained for 600 ms must still reach kGridHzMax.
    {
        EventBuffer buf;
        const SourceId id = makeLane(buf, "WT-DENSE", 1'250);
        buf.start();
        int64_t last = 0;
        const int n = 480;   // 600 ms at 800 Hz
        for (int j = 0; j < n; ++j) {
            last = kT0 + int64_t(j) * 1'250;
            push(buf, id, j, last);
        }
        buf.pause();
        SwingWindow w = buf.captureSwingWindow(kT0 - 1, last + 1);

        const double grid = ImuVisionFuser::gridHzForWindow(w, { binding(id) });
        CHECK(grid == ImuVisionFuser::kGridHzMax);
        std::fprintf(stderr, "  dense 800 Hz lane:  grid=%.1f (max %.1f)\n",
                     grid, ImuVisionFuser::kGridHzMax);
    }
}

} // namespace

// ── Test 8 (step 1.5, review round 1 — H-02): the file holds the FROZEN Recording inputs ─────────
// The live export runs 12–37 s after the window freeze; by then the ball detector has re-learned its
// empty-mat baseline, the golfer may have moved the search box, and the pose-quality and IMU-filter
// settings may have changed. The export job is first filled the way a second read would fill it, then
// given the frozen facts through the production seam (capture_export_facts.h, which ShotProcessor's
// export calls); the exported document, read back by the Recording loader, holds the frozen values.
// Also: a LoadedSwing survives being moved (its Recording points at a window that never moves).
void testExportHoldsFrozenInputs(const RamSwing &ram)
{
    std::fprintf(stderr, "Test 8: the export holds the inputs frozen at capture\n");
    QTemporaryDir dir;
    CHECK(dir.isValid());
    SwingExportJob job = baseExportJob(ram, dir.path(), /*saveRaw=*/true);
    // What a re-read 12–37 s later would find.
    SwingExportCamera &cam = job.cameras.front();
    cam.perspective = 1; cam.mirrored = false; cam.fixedInPlace = false;
    cam.ballSearchRoi = QRectF(0.1, 0.1, 0.2, 0.2);
    cam.ballBaselineBlob = QByteArray(4 * 3 * int(sizeof(float)), char(0x11));
    cam.ballBaselineW = 4; cam.ballBaselineH = 3; cam.ballBaselineRoi = QRectF(0.1, 0.1, 0.2, 0.2);
    job.motionCaptureQuality = QStringLiteral("Medium");
    job.imuDeviceBySerial[QString::fromStdString(ram.imuSerial)].orientationFilter = QStringLiteral("ESKF");

    // What the capture froze at the window freeze.
    CaptureCameraFacts f;
    f.source = ram.camId; f.perspective = 2; f.mirrored = true; f.fixedInPlace = true;
    f.searchRoi = QRectF(0.3, 0.6, 0.4, 0.3);
    f.baselineBlob = QByteArray(8 * 6 * int(sizeof(float)), char(0x42));
    f.baselineW = 8; f.baselineH = 6; f.baselineRoi = QRectF(0.3, 0.6, 0.4, 0.3);
    f.baselineRHat = 5.5; f.baselineFps = 150.0; f.baselineNoise0 = 2.0;
    applyCaptureCameraFacts(cam, f);
    applyCaptureSettings(job, QStringLiteral("High"), QStringLiteral("Madgwick"));

    CHECK(exportSwing(*ram.window, job));
    LoadedRecording lr = loadRecording(dir.path());
    CHECK(lr.ok);
    if (!lr.ok) return;
    const recording::Recording &r = lr.recording;
    CHECK(!r.sources.cameras.empty() && r.sources.cameras.front().perspective == recording::Perspective::FaceOn);
    CHECK(!r.sources.cameras.empty() && r.sources.cameras.front().mirrored && r.sources.cameras.front().fixedInPlace);
    CHECK(r.ball.searchRoi == f.searchRoi);
    CHECK(r.ball.baseline.isValid() && r.ball.baseline.w == 8 && r.ball.baseline.h == 6
          && r.ball.baseline.roi == f.baselineRoi && r.ball.baseline.noise0 == 2.0);
    {
        QFile blob(r.ball.baseline.path);
        CHECK(blob.open(QIODevice::ReadOnly) && blob.readAll() == f.baselineBlob);
    }
    CHECK(r.capture.motionCaptureQuality == QStringLiteral("High"));
    CHECK(r.integrity.hostOrientationFilter.compare(QStringLiteral("Madgwick"), Qt::CaseInsensitive) == 0);

    // A LoadedSwing moved, and moved again inside a growing vector: the Recording still reads its window.
    LoadedSwing a = loadSwingFolder(dir.path());
    CHECK(a.ok && a.window && a.recording.window == a.window.get());
    const SwingWindow *w = a.window.get();
    LoadedSwing b = std::move(a);
    CHECK(b.window.get() == w && b.recording.window == w);
    std::vector<LoadedSwing> many;
    many.push_back(std::move(b));
    for (int i = 0; i < 8; ++i) many.push_back(loadSwingFolder(dir.path()));
    CHECK(many.front().recording.window == many.front().window.get() && many.front().window.get() == w);
    CHECK(!many.front().recording.window->entries().empty());
    const IntegrityVerdicts v = integrityFor(many.front().recording);
    CHECK(v.capture.has_value() && v.capture->camerasChecked == 1);
}


// ── Test 10: every kind of data reaches the shot's first document, whatever the video does (#379 step 15) ──
//
// The owner's rule: each kind of data in the frozen window is written by its own writer, and none is ever discarded.
// Every sensor lane with samples is written, camera or not, and whether or not a video encode worked; a ball track is
// kept whatever the encode did; one camera that fails never takes another camera's video with it. `firstDocumentStreams` is the first document's `streams[]` as the stores write it.
QJsonArray firstDocumentStreams(const SwingWindow &w, const SwingExportJob &job)
{
    // As the Shot's first write does it: the video by the video writer, then the document's header with every writer's
    // entries (the sensors' and the ball tracks' written there, each by its own writer).
    return captureManifest(w, job, SwingVideoWriter::run(w, job)).value(QStringLiteral("streams")).toArray();
}

int countKind(const QJsonArray &streams, const QString &kind)
{
    int n = 0;
    for (const QJsonValue &v : streams)
        if (v.toObject().value(QStringLiteral("kind")).toString() == kind) ++n;
    return n;
}

void testEveryKindReachesTheDocument(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 10] every kind of data reaches the first document, whatever the video does\n");
    SwingBallStream ball;
    ball.alias  = QStringLiteral("FaceCam");
    ball.serial = QString::fromStdString(ram.camSerial);
    ball.tUs    = { 0, 10000 };
    ball.data   = { 1.f, .5f, .5f, .01f, .9f, 1.f, .5f, .5f, .01f, .9f };
    {   // (a) a shot with no camera: its sensors are still saved
        QTemporaryDir d;
        SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
        job.cameras.clear();
        const QJsonArray streams = firstDocumentStreams(*ram.window, job);
        std::fprintf(stderr, "  (a) no camera: %d imu stream(s)\n", countKind(streams, QStringLiteral("imu")));
        CHECK(countKind(streams, QStringLiteral("imu")) == 1);
    }
    {   // (c) the only camera's encode fails: the sensors and the ball track are still saved
        QTemporaryDir d;
        SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
        job.cameras.front().fileName = QStringLiteral("no-such-folder/FaceCam.mp4");
        job.ballStreams.push_back(ball);
        const QJsonArray streams = firstDocumentStreams(*ram.window, job);
        std::fprintf(stderr, "  (c) the video failed: %d imu, %d ball\n", countKind(streams, QStringLiteral("imu")),
                     countKind(streams, QStringLiteral("ball")));
        CHECK(countKind(streams, QStringLiteral("imu")) == 1);
        CHECK(countKind(streams, QStringLiteral("ball")) == 1);
        CHECK(countKind(streams, QStringLiteral("video")) == 0);
    }
    {   // (e) the rig block lists the sensor whose stream was written, through the real writers (#379 step 15)
        QTemporaryDir d;
        SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
        job.cameras.clear();
        rig::RigState state;
        rig::SensorSetup lane;
        lane.key  = rig::PlacementKey(rig::DeviceKey::sensor(QStringLiteral("WT901"), QStringLiteral("IMUSER1")));
        lane.role = SegmentRole::LeadHand;
        rig::SensorSetup other;   // in the rig, but with no data in this shot: no entry
        other.key = rig::PlacementKey(rig::DeviceKey::sensor(QStringLiteral("WT901"), QStringLiteral("OTHER9")));
        state.sensors = { lane, other };
        job.rig = rig::RigReference::known(RigRef(RigId::create(), rig::rigStateIdOf(state)), state);
        job.imuPlacementBySerial.insert(QString::fromStdString(ram.imuSerial), lane.key.persisted());
        const QJsonObject header = captureManifest(*ram.window, job, SwingVideoWriter::run(*ram.window, job));
        const rig::RigReference block = readRigReference(header).reference;
        std::fprintf(stderr, "  (e) rig block sensors: %d\n", int(block.rigState().sensors.size()));
        CHECK(block.state() == rig::RigReference::State::Known);
        CHECK(block.rigState().sensors.size() == 1
              && block.rigState().sensors.front().key.persisted() == lane.key.persisted());
    }
    {   // (d) one camera fails to open its file: the other camera's video and the sensors are still saved
        QTemporaryDir d;
        SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
        SwingExportCamera bad = job.cameras.front();
        bad.alias    = QStringLiteral("Broken");
        bad.fileName = QStringLiteral("no-such-folder/Broken.mp4");
        job.cameras.insert(job.cameras.begin(), bad);
        const QJsonArray streams = firstDocumentStreams(*ram.window, job);
        std::fprintf(stderr, "  (d) one camera failed: %d video, %d imu\n", countKind(streams, QStringLiteral("video")),
                     countKind(streams, QStringLiteral("imu")));
        CHECK(countKind(streams, QStringLiteral("video")) == 1);
        CHECK(countKind(streams, QStringLiteral("imu")) == 1);
    }
}


// ── Test 11: the video writer never writes over a file that is there (#379 step 15; R-REC-1) ──
void testVideoWriterRefusesExistingFiles(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 11] the video writer refuses a media file that is already in the swing folder\n");
    QTemporaryDir d;
    SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/true);
    const SwingExportResult first = SwingVideoWriter::run(*ram.window, job);
    CHECK(first.ok);
    const auto bytes = [&](const QString &name) {
        QFile f(d.path() + QLatin1Char('/') + name);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    const QByteArray mp4 = bytes(QStringLiteral("FaceCam.mp4")), raw = bytes(QStringLiteral("FaceCam.raw")),
                     thumb = bytes(QStringLiteral("thumb.jpg"));
    CHECK(!mp4.isEmpty() && !raw.isEmpty() && !thumb.isEmpty());
    SwingExportJob again = job;
    again.crf = 40;   // a different encode, so an overwrite would change the bytes
    const SwingExportResult second = SwingVideoWriter::run(*ram.window, again);
    std::fprintf(stderr, "  the second run: ok=%d error=\"%s\"\n", second.ok, second.error.toUtf8().constData());
    CHECK(!second.ok && second.error.contains(QStringLiteral("already")));
    CHECK(second.videoStreams.isEmpty());
    CHECK(bytes(QStringLiteral("FaceCam.mp4")) == mp4);
    CHECK(bytes(QStringLiteral("FaceCam.raw")) == raw);
    CHECK(bytes(QStringLiteral("thumb.jpg")) == thumb);
}


// ── Test 12: a camera whose video fails keeps its data, with a warning (#379 step 15; the owner, 29 Nov 2026) ──
// The swing file records the camera with an entry saying its video failed and why; its frames are kept as a raw
// sidecar (the setting is for good video, not for a camera with none), any partial video is referenced, the rig block
// lists the camera, and the shot carries a data warning. Additive: the entry's kind ("videoFailed") is one no older
// reader knows, so it skips it, as readers skip kinds they do not know.
void testFailedCameraKeepsItsData(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 12] a camera whose video fails keeps its data, with a warning\n");
    QTemporaryDir d;
    SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
    job.cameras.front().fileName = QStringLiteral("no-such-folder/FaceCam.mp4");   // its encoder cannot open
    const rig::DeviceKey camKey = rig::DeviceKey::camera(QStringLiteral("FaceCam"), QString::fromStdString(ram.camSerial), QString::fromStdString(ram.camSerial));
    job.cameras.front().rigKey = camKey;
    rig::RigState state;
    state.cameras = { rig::CameraSetup(camKey) };
    job.rig = rig::RigReference::known(RigRef(RigId::create(), rig::rigStateIdOf(state)), state);
    const SwingExportResult video = SwingVideoWriter::run(*ram.window, job);
    const QJsonObject header = captureManifest(*ram.window, job, video);
    QJsonObject failed;
    for (const QJsonValue &v : header.value(QStringLiteral("streams")).toArray())
        if (v.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("videoFailed")) failed = v.toObject();
    const QJsonObject raw = failed.value(QStringLiteral("raw")).toObject();
    std::fprintf(stderr, "  the failed camera's entry: reason \"%s\", raw \"%s\" x%d\n",
                 failed.value(QStringLiteral("failed")).toObject().value(QStringLiteral("reason")).toString().toUtf8().constData(),
                 raw.value(QStringLiteral("file")).toString().toUtf8().constData(), raw.value(QStringLiteral("count")).toInt());
    CHECK(!video.ok);
    CHECK(failed.value(QStringLiteral("alias")).toString() == QStringLiteral("FaceCam"));
    CHECK(!failed.value(QStringLiteral("failed")).toObject().value(QStringLiteral("reason")).toString().isEmpty());
    CHECK(raw.value(QStringLiteral("count")).toInt() > 0
          && QFileInfo(d.path() + QLatin1Char('/') + raw.value(QStringLiteral("file")).toString()).size()
                 == qint64(raw.value(QStringLiteral("count")).toInt()) * raw.value(QStringLiteral("frameBytes")).toInteger());
    CHECK(failed.value(QStringLiteral("frames")).toObject().value(QStringLiteral("t_us")).toArray().size()
          == raw.value(QStringLiteral("count")).toInt());
    const rig::RigReference block = readRigReference(header).reference;
    CHECK(block.rigState().cameras.size() == 1);
    CHECK(dataWarningDetailFrom(header).contains(QStringLiteral("videoFailed")));
}


// ── Test 13: a sensor lane's missing device facts and missing binding are said, never dropped silently (#379 step 15) ──
// A lane whose device was not listed at the freeze keeps its samples, and its entry says its device facts are unknown,
// and why (`deviceUnknown`); a lane recorded but bound to no segment says why (`unbound`). Both are keys on the stream
// entry only (never `analysis.bindings`, an analysis input), so an older reader ignores them: the document still loads.
void testSensorLaneSaysWhatIsUnknown(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 13] a sensor lane's unknown device and missing binding are said\n");
    QTemporaryDir d;
    SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
    const QString serial = QString::fromStdString(ram.imuSerial);
    job.imuDeviceBySerial.clear();   // the lane's device was not listed at the freeze
    job.imuUnboundBySerial.insert(serial, QStringLiteral("a HackMotion lane with no frame candidate selected"));
    const SwingExportResult video = SwingVideoWriter::run(*ram.window, job);
    const QJsonObject header = captureManifest(*ram.window, job, video);
    QJsonObject imu;
    for (const QJsonValue &v : header.value(QStringLiteral("streams")).toArray())
        if (v.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("imu")) imu = v.toObject();
    std::fprintf(stderr, "  deviceUnknown \"%s\", unbound \"%s\"\n",
                 imu.value(QStringLiteral("deviceUnknown")).toString().toUtf8().constData(),
                 imu.value(QStringLiteral("unbound")).toString().toUtf8().constData());
    CHECK(imu.value(QStringLiteral("samples")).toObject().value(QStringLiteral("count")).toInt() > 0);
    CHECK(!imu.contains(QStringLiteral("device")) && !imu.value(QStringLiteral("deviceUnknown")).toString().isEmpty());
    CHECK(imu.value(QStringLiteral("unbound")).toString() == QStringLiteral("a HackMotion lane with no frame candidate selected"));
    // The document still loads, its sensor lane with it.
    QString err;
    CHECK(pinpoint::testdoc::writeSwingJson(d.path(), header, nullptr, &err));
    LoadedSwing back = loadSwingFolder(d.path());
    if (!back.ok) std::fprintf(stderr, "  the load: %s\n", back.error.toUtf8().constData());
    CHECK(back.ok && back.window && !back.window->entriesFor(matchBySerial(*back.window, ram.imuSerial)).empty());

    // A document carrying every key #379 step 15 added: the two above, a failed camera (`videoFailed`) and a `rig` block.
    // The library's reader reads it (the reanalysis loader above needs a camera's video, as for any camera-less shot).
    QTemporaryDir all;
    SwingExportJob allJob = baseExportJob(ram, all.path(), /*saveRaw=*/false);
    allJob.imuDeviceBySerial.clear();
    allJob.imuUnboundBySerial = job.imuUnboundBySerial;
    allJob.cameras.front().fileName = QStringLiteral("no-such-folder/FaceCam.mp4");   // its encoder cannot open
    const rig::DeviceKey camKey = rig::DeviceKey::camera(QStringLiteral("FaceCam"), QString::fromStdString(ram.camSerial),
                                                         QString::fromStdString(ram.camSerial));
    allJob.cameras.front().rigKey = camKey;
    rig::RigState state;
    state.cameras = { rig::CameraSetup(camKey) };
    allJob.rig = rig::RigReference::known(RigRef(RigId::create(), rig::rigStateIdOf(state)), state);
    const QJsonObject allHeader = captureManifest(*ram.window, allJob, SwingVideoWriter::run(*ram.window, allJob));
    CHECK(pinpoint::testdoc::writeSwingJson(all.path(), allHeader, nullptr, &err));
    QStringList kinds;
    for (const QJsonValue &v : allHeader.value(QStringLiteral("streams")).toArray()) kinds << v.toObject().value(QStringLiteral("kind")).toString();
    CHECK(allHeader.contains(QStringLiteral("rig")) && kinds.contains(QStringLiteral("videoFailed")) && kinds.contains(QStringLiteral("imu")));
    const PersistedShot read = SwingDocReader::readSwingJson(all.path());
    CHECK(read.ok);
    // PP_PARITY_KEEP_DOC=<folder>: that document is copied there, for a load by the Python reader (tools/pp_swingdoc.py).
    if (const QString keep = qEnvironmentVariable("PP_PARITY_KEEP_DOC"); !keep.isEmpty()) {
        QDir().mkpath(keep);
        for (const QString &name : QDir(all.path()).entryList(QDir::Files))
            QFile::copy(all.path() + QLatin1Char('/') + name, keep + QLatin1Char('/') + name);
        std::fprintf(stderr, "  kept the document in %s\n", keep.toUtf8().constData());
    }
}


// ── Test 14: a failed camera's frame times match the frames kept (#379 step 15; the review's finding 2) ──────────────
// A camera that encoded its frames and then failed to finalise (a full disk), with no raw sidecar of its own (raw frames
// off, or the sidecar's commit failed), has its frames kept from the window. Its entry lists one time per frame KEPT —
// never the encoded frames' times as well, which would index past the end of the sidecar.
void testFailedCameraTimesMatchItsFrames(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 14] a failed camera's frame times match the frames kept\n");
    QTemporaryDir d;
    SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
    const SwingExportCamera &cam = job.cameras.front();
    // What the finalise failure hands over with no sidecar: no raw file, and the encoded frames' times.
    std::vector<int64_t> encodedTimes;
    for (const IndexEntry &e : ram.window->entriesFor(cam.sourceId))
        encodedTimes.push_back(e.timestamp_us - ram.window->startTimestampUs());
    const QJsonObject failed = SwingVideoWriter::keptFailedCamera(*ram.window, job, cam,
                                                                  QStringLiteral("failed to finalise FaceCam.mp4"),
                                                                  QString(), encodedTimes);
    const QJsonObject raw = failed.value(QStringLiteral("raw")).toObject();
    const qint64 count = raw.value(QStringLiteral("count")).toInteger();
    const qint64 fileFrames = raw.value(QStringLiteral("frameBytes")).toInteger() > 0
        ? QFileInfo(d.path() + QLatin1Char('/') + raw.value(QStringLiteral("file")).toString()).size()
              / raw.value(QStringLiteral("frameBytes")).toInteger()
        : -1;
    const qint64 times = failed.value(QStringLiteral("frames")).toObject().value(QStringLiteral("t_us")).toArray().size();
    std::fprintf(stderr, "  %zu encoded, kept %lld frame(s) in the sidecar; raw.count %lld, %lld time(s)\n",
                 encodedTimes.size(), static_cast<long long>(fileFrames), static_cast<long long>(count),
                 static_cast<long long>(times));
    CHECK(fileFrames > 0);
    CHECK(count == fileFrames);
    CHECK(times == fileFrames);
    CHECK(failed.value(QStringLiteral("frames")).toObject().value(QStringLiteral("count")).toInteger() == fileFrames);
}


// ── Test 15: a camera whose encode throws is kept, and the next camera is still written (#379 step 15) ──────────────
// An encode that throws part-way through a camera (an allocation failure, an OpenCV error) is that camera's failure,
// caught where the camera is written: it is kept as a `videoFailed` entry with the reason, its frames as a raw sidecar
// and its partial video referenced, and the camera after it is written as ever. Before the catch, the throw left the
// writer: no camera after it was written, and the partial video was left with nothing pointing to it.
namespace {
// Writes a few bytes at open (a partial video, as an encoder leaves one), then throws on its third frame.
struct ThrowingEncoder : IVideoEncoder {
    int frames = 0;
    bool open(const VideoEncoderConfig &cfg) override
    {
        QFile f(QString::fromStdString(cfg.path));
        return f.open(QIODevice::WriteOnly) && f.write("partial") == 7;
    }
    bool writeBgr(const cv::Mat &) override
    {
        if (++frames == 3) throw std::runtime_error("out of memory in the encode (a stand-in throw)");
        return true;
    }
    bool finish() override { return true; }
};
} // namespace
void testThrowingCameraIsKept(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 15] a camera whose encode throws is kept, and the next camera is still written\n");
    QTemporaryDir d;
    SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
    SwingExportCamera second = job.cameras.front();   // a second camera, from the same frames
    second.alias    = QStringLiteral("SecondCam");
    second.fileName = QStringLiteral("SecondCam.mp4");
    job.cameras.push_back(second);
    int made = 0;
    const SwingVideoWriter::EncoderFactory factory = [&made](const std::string &codec) -> std::unique_ptr<IVideoEncoder> {
        if (made++ == 0) return std::make_unique<ThrowingEncoder>();   // the first camera's encoder throws
        return makeVideoEncoder(codec);
    };
    SwingExportResult video;
    bool threw = false;
    try {
        SwingVideoWriter::Hooks hooks;
        hooks.makeEncoder = factory;
        video = SwingVideoWriter::run(*ram.window, job, hooks);
    } catch (const std::exception &e) {
        threw = true;
        std::fprintf(stderr, "  the writer threw: %s\n", e.what());
    }
    CHECK(!threw);
    QJsonObject failed;
    bool secondWritten = false;
    for (const QJsonValue &v : video.videoStreams) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("kind")).toString() == QStringLiteral("videoFailed")) failed = o;
        if (o.value(QStringLiteral("kind")).toString() == QStringLiteral("video")
            && o.value(QStringLiteral("alias")).toString() == QStringLiteral("SecondCam")) secondWritten = true;
    }
    const QJsonObject raw = failed.value(QStringLiteral("raw")).toObject();
    const QString reason = failed.value(QStringLiteral("failed")).toObject().value(QStringLiteral("reason")).toString();
    std::fprintf(stderr, "  failed \"%s\": \"%s\", partial \"%s\", raw x%lld; the second camera written: %d\n",
                 failed.value(QStringLiteral("alias")).toString().toUtf8().constData(), reason.toUtf8().constData(),
                 failed.value(QStringLiteral("partialFile")).toString().toUtf8().constData(),
                 static_cast<long long>(raw.value(QStringLiteral("count")).toInteger()), secondWritten);
    CHECK(!video.ok);
    CHECK(failed.value(QStringLiteral("alias")).toString() == job.cameras.front().alias);
    CHECK(reason.contains(QStringLiteral("out of memory in the encode")));
    CHECK(failed.value(QStringLiteral("partialFile")).toString() == job.cameras.front().fileName
          && QFileInfo::exists(d.path() + QLatin1Char('/') + job.cameras.front().fileName));
    CHECK(raw.value(QStringLiteral("count")).toInteger() > 0
          && QFileInfo(d.path() + QLatin1Char('/') + raw.value(QStringLiteral("file")).toString()).size()
                 == raw.value(QStringLiteral("count")).toInteger() * raw.value(QStringLiteral("frameBytes")).toInteger()
          && failed.value(QStringLiteral("frames")).toObject().value(QStringLiteral("t_us")).toArray().size()
                 == raw.value(QStringLiteral("count")).toInteger());
    CHECK(secondWritten && QFileInfo(d.path() + QStringLiteral("/SecondCam.mp4")).size() > 0);
}


// ── Test 16: a shot with no camera video is re-analysed from what it holds (#379 step 15) ────────────────────────────
// The loader refused any document with no `video` stream, so two kinds of shot this step saves could never be
// re-analysed: (a) a camera-less shot that kept its sensor lanes, and (b) a shot whose only camera's video failed, kept
// as a `videoFailed` entry with its frames as a raw sidecar. Each is re-analysed from what it holds — (a) its sensors,
// (b) its sensors and the failed camera's raw frames, read as a camera's raw sidecar is — and comes to the same
// assessment as the live analysis of the same data.
void testReanalysisWithoutVideo(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 16] a shot with no camera video is re-analysed from what it holds\n");
    ImuSegmentBinding fore, hand;
    fore.source = ram.imuId; fore.role = SegmentRole::LeadForearm; fore.calibrated = true;
    hand.source = ram.imuId; hand.role = SegmentRole::LeadHand;    hand.calibrated = true;
    const auto liveOf = [&](bool withCamera) {
        ShotAnalysisJob job;
        job.sessionType = 0;
        job.impactUs    = kImpact;
        job.handedness  = 1;
        job.imuBindings = { fore, hand };
        if (withCamera) {
            job.cameraSources     = { ram.camId };
            job.faceOnCameraCount = 1;
        }
        return makeShotAnalyzer()->analyze(*ram.window, job);
    };
    for (const bool failedCamera : { false, true }) {
        const char *what = failedCamera ? "(b) the only camera's video failed" : "(a) no camera, its sensors kept";
        const ShotAnalysisResult live = liveOf(failedCamera);
        CHECK(live.detail != nullptr);
        if (!live.detail) continue;
        QTemporaryDir dir;
        SwingExportJob ej = baseExportJob(ram, dir.path(), /*saveRaw=*/false);
        ej.sessionType = 0;
        if (failedCamera)
            ej.cameras.front().fileName = QStringLiteral("no-such-folder/FaceCam.mp4");   // its encoder cannot open
        else
            ej.cameras.clear();
        const SwingExportResult res = SwingVideoWriter::run(*ram.window, ej);
        QString err;
        CHECK(pinpoint::testdoc::writeSwingJson(dir.path(), captureManifest(*ram.window, ej, res), live.detail.get(), &err));
        const ReanalyzeResult re = reanalyzeSwingDir(dir.path());
        std::fprintf(stderr, "  %s: re-analysed %s%s%s; raw frames used %d\n", what, re.ok ? "ok" : "NOT",
                     re.ok ? "" : ": ", re.error.toUtf8().constData(), re.usedRaw);
        CHECK(re.ok && re.analysis.detail);
        if (!re.ok || !re.analysis.detail) continue;
        CHECK(re.usedRaw == failedCamera);
        CHECK(re.analysis.detail->assessmentScore == live.detail->assessmentScore);
        CHECK(re.analysis.detail->score.overall == live.detail->score.overall);
        CHECK(re.analysis.detail->findings.size() == live.detail->findings.size());
    }
}


// ── Test 17: a throw between cameras keeps the cameras already written (#379 step 15) ───────────────────────────────
// A throw outside any camera's own catch (here: after the first camera is done, before the second) used to leave the
// writer with every entry still unbuilt: the first camera's finished video sat in the folder with nothing pointing to
// it. Each camera's entry is now kept the moment that camera is done; the writer's own catch hands back what it has, and
// a camera it never reached is kept from the window as a failed camera, so nothing is left unreferenced.
void testThrowBetweenCamerasKeepsWhatIsDone(const RamSwing &ram)
{
    std::fprintf(stderr, "[Test 17] a throw between cameras keeps the cameras already written\n");
    QTemporaryDir d;
    SwingExportJob job = baseExportJob(ram, d.path(), /*saveRaw=*/false);
    SwingExportCamera second = job.cameras.front();
    second.alias    = QStringLiteral("SecondCam");
    second.fileName = QStringLiteral("SecondCam.mp4");
    job.cameras.push_back(second);
    SwingVideoWriter::Hooks hooks;
    hooks.afterCamera = [first = job.cameras.front().alias](const QString &alias) {
        if (alias == first) throw std::bad_alloc();   // after the first camera is done, outside its catch
    };
    SwingExportResult video;
    bool threw = false;
    try {
        video = SwingVideoWriter::run(*ram.window, job, hooks);
    } catch (const std::exception &e) {
        threw = true;
        std::fprintf(stderr, "  the writer threw: %s\n", e.what());
    }
    QJsonObject firstEntry, secondEntry;
    for (const QJsonValue &v : video.videoStreams) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("alias")).toString() == job.cameras.front().alias) firstEntry = o;
        if (o.value(QStringLiteral("alias")).toString() == QStringLiteral("SecondCam")) secondEntry = o;
    }
    std::fprintf(stderr, "  first camera: %s (%s); second: %s; error \"%s\"\n",
                 firstEntry.value(QStringLiteral("kind")).toString().toUtf8().constData(),
                 firstEntry.value(QStringLiteral("file")).toString().toUtf8().constData(),
                 secondEntry.value(QStringLiteral("kind")).toString().toUtf8().constData(),
                 video.error.toUtf8().constData());
    CHECK(!threw);
    CHECK(firstEntry.value(QStringLiteral("kind")).toString() == QStringLiteral("video")
          && QFileInfo(d.path() + QLatin1Char('/') + firstEntry.value(QStringLiteral("file")).toString()).size() > 0);
    CHECK(video.camerasWritten.size() == 2);
    // The camera never reached is kept from the window, with why.
    CHECK(secondEntry.value(QStringLiteral("kind")).toString() == QStringLiteral("videoFailed")
          && secondEntry.value(QStringLiteral("raw")).toObject().value(QStringLiteral("count")).toInteger() > 0);
    CHECK(!video.ok && !video.error.isEmpty());
}

// ── Test 18: the card's one projection (the shot-ownership plan's phase 2b) ──────────────────────────────────────────
// The first document's write (Stores) and capture's card for a shot with no document used to carry two copies of the
// card's projection; they are one, cardDetailOfCapture (Analysis/swing_analysis_detail). Its invariant: the live card,
// from the header and the analysis in hand, is the card the reloaded document gives (its analysis block composed by the
// writer's own composer): the refused club and the down-the-line top-out-of-view facts under the same keys, and the
// same analysis detail. No analysis: the header's warning alone, and no detail.
void testCardDetailOfCapture()
{
    std::fprintf(stderr, "[Test 18] the live card is the reloaded document's card\n");
    analysis::SwingAnalysis a;
    a.shaft.refusedReason = 1;
    a.shaft.frameWidth    = 1920;
    a.shaft.frameHeight   = 1080;
    a.shaft.samples.emplace_back();
    a.versions.shaftDtl        = 1;
    a.shaftDtl.topChecked      = true;
    a.shaftDtl.topOutOfView    = true;
    a.shaftDtl.handsFromTopPx  = 70.6;
    a.shaftDtl.topClubPx       = 411.4;
    const qint64 t0 = 1'000'000;
    const QJsonObject header;   // no integrity block: nothing warns from the header itself
    QJsonObject reloaded = header;
    reloaded.insert(QStringLiteral("analysis"), swingdoc_detail::analysisBlockFor(a, t0, header));

    const CardDetailOfCapture card = cardDetailOfCapture(header, &a, t0);
    std::fprintf(stderr, "  the live card: %s\n",
                 QJsonDocument(QJsonObject::fromVariantMap(card.dataWarningDetail)).toJson(QJsonDocument::Compact).constData());
    CHECK(card.dataWarningDetail.value(QStringLiteral("clubRefused")).toString()
          == QString::fromLatin1(shaftRefusedReasonName(a.shaft.refusedReason)));
    CHECK(card.dataWarningDetail.value(QStringLiteral("dtlTopOutOfView")).toBool());
    CHECK(card.dataWarningDetail.value(QStringLiteral("dtlHandsFromTopPx")).toInt() == 71);
    CHECK(card.dataWarningDetail.value(QStringLiteral("dtlClubPx")).toInt() == 411);
    CHECK(card.dataWarningDetail == dataWarningDetailFrom(reloaded));
    CHECK(!card.analysisDetail.isEmpty());
    CHECK(card.analysisDetail == analysisDetailForDocument(reloaded));

    const CardDetailOfCapture none = cardDetailOfCapture(header, nullptr, t0);
    CHECK(none.dataWarningDetail.isEmpty());
    CHECK(none.analysisDetail.isEmpty());
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    pinpoint::analysis::installNormFileFactory();   // the norm slot reads the shipped and user norms (no RuleData)

    RamSwing ram = buildRamSwing();
    if (!ram.window) {
        std::fprintf(stderr, "FATAL: could not build in-RAM window\n");
        return 1;
    }

    // ── raw-sidecar export → disk window (Tests 1 & 2) ──
    QTemporaryDir rawDir;
    CHECK(rawDir.isValid());
    if (!exportSwing(*ram.window, baseExportJob(ram, rawDir.path(), /*saveRaw=*/true))) {
        std::fprintf(stderr, "FATAL: raw export failed\n");
        return 1;
    }
    LoadedSwing diskRaw = loadSwingFolder(rawDir.path());
    CHECK(diskRaw.ok);
    CHECK(diskRaw.usedRaw);
    if (diskRaw.ok && diskRaw.window) {
        testBackingParity(ram, *diskRaw.window);
        testFuserParity(ram, *diskRaw.window);
    } else {
        std::fprintf(stderr, "FATAL: raw reload failed: %s\n", diskRaw.error.toUtf8().constData());
        ++g_failures;
    }

    // ── MP4-only export → disk window (Test 3) ──
    QTemporaryDir mp4Dir;
    CHECK(mp4Dir.isValid());
    if (exportSwing(*ram.window, baseExportJob(ram, mp4Dir.path(), /*saveRaw=*/false))) {
        LoadedSwing diskMp4 = loadSwingFolder(mp4Dir.path());
        CHECK(diskMp4.ok);
        CHECK(!diskMp4.usedRaw);
        if (diskMp4.ok && diskMp4.window)
            testMp4Fallback(ram, *diskMp4.window);
        testToneCurve(ram, mp4Dir.path(), rawDir.path());   // Test 9: over the same two exports
    } else {
        std::fprintf(stderr, "FATAL: mp4 export failed\n");
        ++g_failures;
    }

    // ── double-run analyzer determinism (Test 4) — over the RAM window ──
    runDoubleRunParity(ram, /*withCamera=*/false);   // 4a: IMU-only
    runDoubleRunParity(ram, /*withCamera=*/true);    // 4b: camera path

    // ── burst-stamped grid invariant (Test 5) — standalone lanes ──
    testBurstStampedGrid();

    // ── re-analysis keeps the wrist assessment (Test 6) ──
    testReanalysisKeepsAssessment(ram);

    // ── the address ball is found after P1 has moved (Test 7) ──
    testBallFoundAfterRefine();

    // ── the export holds the inputs frozen at capture; a LoadedSwing survives a move (Test 8) ──
    testExportHoldsFrozenInputs(ram);

    // ── every kind of data reaches the first document, whatever the video does (Test 10) ──
    testEveryKindReachesTheDocument(ram);

    // ── the video writer refuses a file that is there (Test 11) ──
    testVideoWriterRefusesExistingFiles(ram);

    // ── a camera whose video fails keeps its data, with a warning (Test 12) ──
    testFailedCameraKeepsItsData(ram);

    // ── a sensor lane's unknown device and missing binding are said (Test 13) ──
    testSensorLaneSaysWhatIsUnknown(ram);

    // ── a failed camera's frame times match the frames kept (Test 14) ──
    testFailedCameraTimesMatchItsFrames(ram);

    // ── a camera whose encode throws is kept, the next still written (Test 15) ──
    testThrowingCameraIsKept(ram);

    // ── a shot with no camera video is re-analysed from what it holds (Test 16) ──
    testReanalysisWithoutVideo(ram);

    // ── a throw between cameras keeps the cameras already written (Test 17) ──
    testThrowBetweenCamerasKeepsWhatIsDone(ram);

    // ── the card's one projection: the live card is the reloaded document's (Test 18) ──
    testCardDetailOfCapture();

    std::fprintf(stderr, "\n%s — %d check failure(s)\n",
                 g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
