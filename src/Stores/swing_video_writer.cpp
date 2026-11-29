/*
 * Copyright (C) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include "swing_video_writer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <variant>

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>

#include <opencv2/imgproc.hpp>

#include "format_descriptor.h"
#include "../Vocabulary/Recording/frame_decode.h"
#include "imu_sample.h"
#include "pixel_format_names.h"   // canonical pixelFormatName (shared with the reanalyzer)
#include "recording_header.h"   // the one header writer
#include "swing_paths.h"
#include "swing_window.h"
#include "video_encoder.h"
#include "../Core/atomic_write.h"
#include "../Core/pp_debug.h"

namespace pinpoint {

namespace {

QJsonArray toJsonTimestamps(const std::vector<int64_t>& tUs)
{
    QJsonArray a;
    for (int64_t t : tUs)
        a.append(static_cast<qint64>(t));
    return a;
}

// A camera stream's `capture` block (swing_json_schema.md): its rate, exposure, the rate its frames came at, its tuning
// and its clock. One builder for a camera whose video was written and for one whose video failed (keptFailedCamera), so
// a failed camera's raw frames are re-read with the same facts.
QJsonObject captureBlockOf(const CameraFormat &fmt, const SwingExportCamera &cam, const std::vector<int64_t> &tUs)
{
    QJsonObject captureObj{
        {QStringLiteral("fps_num"), static_cast<int>(fmt.fps_numerator)},
        {QStringLiteral("fps_den"), static_cast<int>(fmt.fps_denominator)},
    };
    // Exposure (additive) — written only when known so legacy streams stay
    // clean. exposureUs feeds the shaft detector's blur/wedge assessment;
    // exposureSource records chunk-measured vs fps-derived provenance;
    // exposureAuto (only for measured streams) flags auto-exposure drift.
    if (fmt.exposure_source != ExposureSource::Unknown && fmt.exposure_us > 0.0) {
        captureObj[QStringLiteral("exposureUs")]     = fmt.exposure_us;
        captureObj[QStringLiteral("exposureSource")] =
            QString::fromLatin1(exposureSourceName(fmt.exposure_source));
        if (fmt.exposure_source == ExposureSource::Measured
            || fmt.exposure_source == ExposureSource::MeasuredAuto)
            captureObj[QStringLiteral("exposureAuto")] =
                (fmt.exposure_source == ExposureSource::MeasuredAuto);
    }
    // The rate the frames actually arrived at (median inter-frame
    // interval), beside the nominal fps_num/den — the nominal is what the
    // camera was asked for or reported, and a frame-rate node has been
    // caught reporting 30 for a camera delivering 591 (2026-09-15).
    if (tUs.size() >= 8) {
        std::vector<int64_t> dts;
        dts.reserve(tUs.size() - 1);
        for (size_t i = 1; i < tUs.size(); ++i)
            dts.push_back(tUs[i] - tUs[i - 1]);
        std::nth_element(dts.begin(), dts.begin() + dts.size() / 2, dts.end());
        const int64_t medianDt = dts[dts.size() / 2];
        if (medianDt > 0)
            captureObj[QStringLiteral("measuredFps")] =
                std::round(1e6 / double(medianDt) * 10.0) / 10.0;
    }
    // The impact camera's tuning (impact_camera_design.md §10.3) —
    // additive, written only where set so every other stream stays clean.
    if (cam.gainDb >= 0.0) {
        captureObj[QStringLiteral("gainDb")]     = cam.gainDb;
        captureObj[QStringLiteral("gainSource")] = cam.gainSource;
    }
    if (cam.blackLevelLift > 0.0)
        captureObj[QStringLiteral("blackLevelLift")] = cam.blackLevelLift;
    // How the frames were timestamped, and how well (event_buffer_design.md §9). Absent means the
    // stream was stamped on arrival, which is every swing before 2026-09-16.
    if (!cam.timestampSource.isEmpty())
        captureObj[QStringLiteral("timestampSource")] = cam.timestampSource;
    if (cam.hasClock) {
        const pinpoint::DeviceClockStats &c = cam.clock;
        QJsonObject clockMap{
            {QStringLiteral("method"),        QString::fromLatin1(pinpoint::clockMapMethodName(c.method))},
            {QStringLiteral("skewPpm"),       std::round(c.skewPpm * 100.0) / 100.0},
            {QStringLiteral("fitSpanS"),      std::round(c.fitSpanS * 10.0) / 10.0},
            {QStringLiteral("residualP50Us"), static_cast<qint64>(c.residualP50Us)},
            {QStringLiteral("residualP99Us"), static_cast<qint64>(c.residualP99Us)},
            // What the delivery path cost — arrival minus the exposure instant. This is the jitter
            // that used to BE the timestamp.
            {QStringLiteral("lagP50Us"),      static_cast<qint64>(c.lagP50Us)},
            {QStringLiteral("lagP99Us"),      static_cast<qint64>(c.lagP99Us)},
            {QStringLiteral("lagMaxUs"),      static_cast<qint64>(c.lagMaxUs)},
            {QStringLiteral("frames"),        static_cast<qint64>(c.frames)},
            {QStringLiteral("droppedFrames"), static_cast<qint64>(c.frameIdGaps)},
        };
        if (c.latchRttUs >= 0)      clockMap[QStringLiteral("latchRttUs")]   = static_cast<qint64>(c.latchRttUs);
        if (c.minLatencyUs >= 0)    clockMap[QStringLiteral("minLatencyUs")] = static_cast<qint64>(c.minLatencyUs);
        if (c.streams > 1)          clockMap[QStringLiteral("streams")]      = static_cast<qint64>(c.streams);
        if (c.shortBaseline)        clockMap[QStringLiteral("shortBaseline")] = true;
        if (c.degenerate)           clockMap[QStringLiteral("degenerate")]    = true;
        if (c.implausible)          clockMap[QStringLiteral("implausibleRate")] = true;
        if (c.clampedMonotonic > 0) clockMap[QStringLiteral("clampedMonotonic")] = static_cast<qint64>(c.clampedMonotonic);
        if (c.clampedToArrival > 0) clockMap[QStringLiteral("clampedToArrival")] = static_cast<qint64>(c.clampedToArrival);
        captureObj[QStringLiteral("clockMap")] = clockMap;
    }
    if (cam.perspective == 4) {   // Impact — the strobe and the view are its own
        captureObj[QStringLiteral("strobe")]   = cam.strobe;
        captureObj[QStringLiteral("viewGain")] = cam.viewGain;
    }
    if (!cam.note.isEmpty())
        captureObj[QStringLiteral("note")] = cam.note;
    return captureObj;
}

// A CAMERA WHOSE VIDEO FAILED KEEPS ITS DATA, WITH A WARNING (#379 step 15; the owner, 29 Nov 2026): its frames as a raw
// sidecar (whatever the raw-frames setting: that setting is for a camera with good video, and this one has none), any
// partial video referenced, and an entry of its own saying the video failed and why. The entry's kind, "videoFailed", is
// one no older reader knows, so an older build skips it (readers skip kinds they do not know) and the file stays
// readable. Its frames are `frames.t_us` (window-relative), one per raw frame. `rawFile`/`rawTUs`: a raw sidecar this
// run already committed for the camera (kept as it is); otherwise one is written here from the window.
QJsonObject keptFailedCamera(const SwingWindow &window, const SwingExportJob &job, const SwingExportCamera &cam,
                             const std::vector<IndexEntry> &entries, int64_t t0, const QString &reason,
                             QString rawFile = {}, std::vector<int64_t> rawTUs = {})
{
    const FormatDescriptor &fd = window.formatOf(cam.sourceId);
    const auto *cfmt = std::get_if<CameraFormat>(&fd.format);
    QJsonObject s;
    s[QStringLiteral("kind")]   = QStringLiteral("videoFailed");
    s[QStringLiteral("alias")]  = cam.alias;
    s[QStringLiteral("failed")] = QJsonObject{ { QStringLiteral("reason"), reason } };
    QJsonObject source{ { QStringLiteral("serial"), QString::fromStdString(fd.device_serial) } };
    if (cfmt) {
        source[QStringLiteral("pixelFormat")] = pixelFormatName(cfmt->pixel_format);
        source[QStringLiteral("width")]       = static_cast<int>(cfmt->width);
        source[QStringLiteral("height")]      = static_cast<int>(cfmt->height);
    }
    s[QStringLiteral("source")] = source;
    s[QStringLiteral("setup")]  = QJsonObject{
        { QStringLiteral("perspective"),  cam.perspective },
        { QStringLiteral("mirrored"),     cam.mirrored },
        { QStringLiteral("fixedInPlace"), cam.fixedInPlace },
    };
    // Any partial video the encoder left: referenced, never removed (it may hold frames; it may not play).
    const QString partial = job.swingDir + QLatin1Char('/') + cam.fileName;
    if (QFileInfo(partial).isFile() && QFileInfo(partial).size() > 0)
        s[QStringLiteral("partialFile")] = cam.fileName;

    // Its frames, as a raw sidecar: the one this run committed, else written now from the window. Times come only with
    // a committed sidecar: with none, any times handed in are the encoded frames', not the sidecar's, and go.
    if (rawFile.isEmpty())
        rawTUs.clear();
    size_t stride = 0, frameBytes = 0;
    if (cfmt && !frameGeometry(*cfmt, stride, frameBytes)) { stride = 0; frameBytes = 0; }
    if (rawFile.isEmpty() && cfmt) {
        const QString name = cam.alias + QStringLiteral(".raw");
        if (!QFileInfo::exists(job.swingDir + QLatin1Char('/') + name)) {
            pinpoint::AtomicFile sink(job.swingDir + QLatin1Char('/') + name, pinpoint::AtomicWriteOptions::intoExistingFolder());
            if (sink.open().ok) {
                for (const IndexEntry &e : entries) {
                    const SourceRing::ReadHandle h = window.payloadOf(e);
                    if (!h.data || h.bytes == 0) continue;
                    if (frameBytes == 0) frameBytes = h.bytes;   // a format with no known geometry: its first payload's size
                    if (h.bytes < frameBytes) continue;          // one size per sidecar frame
                    if (!sink.write(reinterpret_cast<const char *>(h.data), static_cast<qint64>(frameBytes))) break;
                    rawTUs.push_back(e.timestamp_us - t0);
                }
                if (!rawTUs.empty() && sink.commit().ok)
                    rawFile = name;
                else
                    rawTUs.clear();
            }
        }
    }
    // Its capture facts and the hitting-area search box, as a written camera's entry has them: re-analysis reads the
    // raw frames as that camera's (recording_loader.cpp).
    if (cfmt)
        s[QStringLiteral("capture")] = captureBlockOf(*cfmt, cam, rawTUs);
    if (!cam.ballSearchRoi.isEmpty()) {
        QJsonObject setup = s[QStringLiteral("setup")].toObject();
        const QRectF &r = cam.ballSearchRoi;
        setup[QStringLiteral("ballDetection")] =
            QJsonObject{ { QStringLiteral("searchRoi"), QJsonArray{ r.x(), r.y(), r.width(), r.height() } } };
        s[QStringLiteral("setup")] = setup;
    }
    if (!rawFile.isEmpty()) {
        QJsonObject raw{
            { QStringLiteral("file"),       rawFile },
            { QStringLiteral("stride"),     static_cast<qint64>(stride) },
            { QStringLiteral("frameBytes"), static_cast<qint64>(frameBytes) },
            { QStringLiteral("count"),      static_cast<qint64>(rawTUs.size()) },
        };
        if (cfmt) {
            raw[QStringLiteral("pixelFormat")] = pixelFormatName(cfmt->pixel_format);
            raw[QStringLiteral("width")]       = static_cast<int>(cfmt->width);
            raw[QStringLiteral("height")]      = static_cast<int>(cfmt->height);
        }
        s[QStringLiteral("raw")]    = raw;
        s[QStringLiteral("frames")] = QJsonObject{
            { QStringLiteral("count"), static_cast<qint64>(rawTUs.size()) },
            { QStringLiteral("t_us"),  toJsonTimestamps(rawTUs) },
        };
    }
    ppWarn() << "[SwingExport]" << cam.alias << ": the video failed (" << reason << ") — kept"
             << (rawFile.isEmpty() ? QStringLiteral("no frames") : QStringLiteral("%1 raw frame(s)").arg(rawTUs.size()))
             << (s.contains(QStringLiteral("partialFile")) ? "and its partial video" : "");
    return s;
}

// Export-time target size for a source frame, honoring AppSettings
// videoResolutionMode. Forces even dims (libx264/yuv420p) and NEVER upscales —
// mirroring the exporter's "crop, never pad" rule (we don't invent pixels).
// "half" halves both axes; "native"/unknown keep the (even-cropped) source.
void exportTargetSize(int srcW, int srcH, const QString& mode, int& outW, int& outH)
{
    const int evenW = srcW & ~1;
    const int evenH = srcH & ~1;

    if (mode == QLatin1String("half")) {
        outW = (srcW / 2) & ~1;
        outH = (srcH / 2) & ~1;
        return;
    }

    outW = evenW;
    outH = evenH;
}

// Demosaics the frame nearest impactUs from one camera and writes it as
// thumb.jpg (≤480 px wide) in the swing dir.  One small frame off the hot
// path — the extra demosaic is irrelevant next to the encode loop.  Returns
// the absolute entry timestamp used, or -1 when nothing could be written
// (no frames, unsupported format, short payload, imwrite failure).
int64_t writeThumbnail(const SwingWindow& window, SourceId sid,
                       int64_t impactUs, const QString& thumbPath)
{
    const auto entries = window.entriesFor(sid);
    if (entries.empty())
        return -1;

    const FormatDescriptor& fd = window.formatOf(sid);
    const auto* cfmt = std::get_if<CameraFormat>(&fd.format);
    if (!cfmt)
        return -1;

    // Entry nearest impact — clamps naturally to the captured range when a
    // backdated impact timestamp falls outside it.
    const IndexEntry* best = &entries.front();
    for (const IndexEntry& e : entries) {
        if (std::llabs(e.timestamp_us - impactUs) < std::llabs(best->timestamp_us - impactUs))
            best = &e;
    }

    // Shared zero-copy demosaic (frame_decode) — false on unsupported formats
    // and absent/short payloads alike.
    const SourceRing::ReadHandle handle = window.payloadOf(*best);
    cv::Mat bgr;
    if (!decodeToBgr(*cfmt, handle.data, handle.bytes, bgr))
        return -1;

    // Downscale for cheap carousel I/O; never upscale.
    constexpr int kMaxThumbWidth = 480;
    cv::Mat thumb;
    if (bgr.cols > kMaxThumbWidth) {
        const double scale = double(kMaxThumbWidth) / bgr.cols;
        cv::resize(bgr, thumb, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        thumb = bgr;
    }

    // Save via Qt, NOT cv::imwrite: OpenCV's imgcodecs resolves libjpeg symbols
    // against whichever libjpeg generation loaded first in this multi-FFmpeg
    // process, and a mismatched jpeg_error_mgr layout turns its error-handler
    // longjmp into a crash. QImage uses Qt's own (self-consistent) JPEG handler.
    const QImage img(thumb.data, thumb.cols, thumb.rows,
                     static_cast<qsizetype>(thumb.step), QImage::Format_BGR888);
    if (!img.save(thumbPath, "JPG", 85)) {
        ppWarn() << "[SwingExport] failed to write thumbnail" << thumbPath;
        return -1;
    }
    return best->timestamp_us;
}

} // namespace

SwingExportResult SwingVideoWriter::run(const SwingWindow& window, const SwingExportJob& job)
{
    return run(window, job, Hooks{});
}

SwingExportResult SwingVideoWriter::run(const SwingWindow& window, const SwingExportJob& job, const Hooks& hooks)
{
    const EncoderFactory makeEncoder = hooks.makeEncoder
        ? hooks.makeEncoder : EncoderFactory([](const std::string &codec) { return makeVideoEncoder(codec); });
    SwingExportResult result;
    result.swingDir = job.swingDir;

    const int64_t t0 = window.startTimestampUs();

    struct VideoStreamRecord {
        const SwingExportCamera* cam = nullptr;
        const CameraFormat*      fmt = nullptr;
        QString serial;
        const char* demosaicTag = "none";
        int     outW = 0;          // encoded dimensions (post-downscale)
        int     outH = 0;
        QString rawFile;           // "<alias>.raw" sidecar; empty when not saved
        size_t  rawStride = 0;     // plane-0 stride of the raw payload
        size_t  rawFrameBytes = 0; // bytes per raw frame written
        std::vector<int64_t> tUs;
    };
    std::vector<VideoStreamRecord> videoStreams;
    // ONE CAMERA'S FAILURE IS THAT CAMERA'S (#379 step 15): it is said, and the next camera is still written. Nothing
    // here writes another kind of data, so nothing else can be lost with it.
    QStringList failures;
    QJsonArray  failedCameras;   // each camera whose video failed, with its kept data (keptFailedCamera)
    QList<rig::DeviceKey> failedKeys;
    const auto failCamera = [&](const SwingExportCamera &cam, const std::vector<IndexEntry> &entries, const QString &why,
                                const QString &rawFile = {}, const std::vector<int64_t> &rawTUs = {}) {
        failures << why;
        failedCameras.append(pinpoint::keptFailedCamera(window, job, cam, entries, t0, why, rawFile, rawTUs));
        failedKeys.push_back(cam.rigKey);
    };

    // A written camera's `streams[]` entry (the document is the Shot's, written last). Built the moment the camera is
    // done, and kept then (below): a throw after it cannot drop it.
    const auto entryOf = [&](const VideoStreamRecord &rec) {
        QJsonObject s;
        s[QStringLiteral("kind")]  = QStringLiteral("video");
        s[QStringLiteral("alias")] = rec.cam->alias;
        s[QStringLiteral("file")]  = rec.cam->fileName;
        s[QStringLiteral("source")] = QJsonObject{
            {QStringLiteral("serial"),      rec.serial},
            {QStringLiteral("pixelFormat"), pixelFormatName(rec.fmt->pixel_format)},
            {QStringLiteral("width"),       static_cast<int>(rec.fmt->width)},
            {QStringLiteral("height"),      static_cast<int>(rec.fmt->height)},
        };
        // Encoded (post-downscale) dimensions — equal to source when native.
        s[QStringLiteral("encoded")] = QJsonObject{
            {QStringLiteral("width"),  rec.outW},
            {QStringLiteral("height"), rec.outH},
        };
        // Raw sidecar (saveRawFrames) — enough metadata to reconstruct the
        // undecoded payloads: one frame is `frameBytes` long at `stride`, same
        // pixelFormat/dimensions as the source, `count` frames matching t_us.
        if (!rec.rawFile.isEmpty()) {
            s[QStringLiteral("raw")] = QJsonObject{
                {QStringLiteral("file"),        rec.rawFile},
                {QStringLiteral("pixelFormat"), pixelFormatName(rec.fmt->pixel_format)},
                {QStringLiteral("width"),       static_cast<int>(rec.fmt->width)},
                {QStringLiteral("height"),      static_cast<int>(rec.fmt->height)},
                {QStringLiteral("stride"),      static_cast<qint64>(rec.rawStride)},
                {QStringLiteral("frameBytes"),  static_cast<qint64>(rec.rawFrameBytes)},
                {QStringLiteral("count"),       static_cast<qint64>(rec.tUs.size())},
            };
        }
        s[QStringLiteral("capture")] = captureBlockOf(*rec.fmt, *rec.cam, rec.tUs);
        // Camera setup at capture time (additive). perspectiveName saves
        // readers a magic-number table; fixedInPlace is the camera-side
        // "calibrated" signal SwingLab filters on.
        static const char* kPerspectiveNames[] = {"None", "DownTheLine", "FaceOn", "Other", "Impact"};
        const int pi = (rec.cam->perspective >= 0 && rec.cam->perspective <= 4)
                           ? rec.cam->perspective : 0;
        QJsonObject ballDetection{
            {QStringLiteral("calibrated"),     rec.cam->ballCalibrated},
            {QStringLiteral("margin"),         rec.cam->ballMargin},
            {QStringLiteral("driftAtCapture"), rec.cam->ballDriftAtCapture},
        };
        ballDetection[QStringLiteral("calibratedAt")] = rec.cam->ballCalibratedAtMs > 0
            ? QJsonValue(QDateTime::fromMSecsSinceEpoch(rec.cam->ballCalibratedAtMs, QTimeZone::UTC)
                             .toString(Qt::ISODate))
            : QJsonValue();
        // Additive: stable ball position + scale (full-frame normalized), co-
        // registered with analysis.club head samples. Omitted when unavailable
        // so older/uncalibrated swings simply carry no position (see
        // docs/design/low_point_metric_design.md).
        if (rec.cam->ballHasPos) {
            ballDetection[QStringLiteral("center")] = QJsonArray{
                rec.cam->ballCenterX, rec.cam->ballCenterY };
            ballDetection[QStringLiteral("radiusNorm")]     = rec.cam->ballRadiusNorm;
            ballDetection[QStringLiteral("positionSource")] = rec.cam->ballPosSource;
        }
        // Hitting-area search box (full-frame normalized) — offline re-analysis
        // uses it so ball detection searches the same region the live detector
        // did, excluding out-of-box distractors (feet/shoes). Omitted when unset.
        if (!rec.cam->ballSearchRoi.isEmpty()) {
            const QRectF &r = rec.cam->ballSearchRoi;
            ballDetection[QStringLiteral("searchRoi")] = QJsonArray{
                r.x(), r.y(), r.width(), r.height() };
        }
        // Learned empty-mat baseline sidecar — a raw row-major float32 blob,
        // not an image (the QImage-not-cv::imwrite rule is moot here).
        // Written only when CameraInstance actually cached
        // one live; blob empty ⇒ nothing was learned (legacy swing, or a shot
        // fired before the first seed completed) — omit sidecar + JSON key.
        // Short-write handling mirrors the raw sidecar above: drop the file and
        // the key rather than record a broken reference.
        if (!rec.cam->ballBaselineBlob.isEmpty() && rec.cam->ballBaselineW > 0
            && rec.cam->ballBaselineH > 0 && !rec.cam->ballBaselineRoi.isEmpty()) {
            const QString blobName = rec.cam->alias + QStringLiteral(".ballbase.f32");
            // Atomic, into the swing folder, which must already be there (src/Core/atomic_write.h).
            pinpoint::AtomicFile bf(job.swingDir + QLatin1Char('/') + blobName,
                                    pinpoint::AtomicWriteOptions::intoExistingFolder());
            if (bf.open().ok) {
                bf.write(rec.cam->ballBaselineBlob);   // a short write is remembered; commit() refuses
                const bool ok = bf.commit().ok;
                if (ok) {
                    const QRectF &br = rec.cam->ballBaselineRoi;
                    ballDetection[QStringLiteral("baseline")] = QJsonObject{
                        {QStringLiteral("file"),   blobName},
                        {QStringLiteral("w"),      rec.cam->ballBaselineW},
                        {QStringLiteral("h"),      rec.cam->ballBaselineH},
                        {QStringLiteral("roi"),    QJsonArray{br.x(), br.y(), br.width(), br.height()}},
                        {QStringLiteral("rHat"),   rec.cam->ballBaselineRHat},
                        {QStringLiteral("fps"),    rec.cam->ballBaselineFps},
                        {QStringLiteral("noise0"), rec.cam->ballBaselineNoise0},
                    };
                } else {
                    ppWarn() << "[SwingExport] short write on baseline sidecar" << blobName
                             << "— dropping (disk full?)";   // the temporary is gone; nothing at blobName
                }
            } else {
                ppWarn() << "[SwingExport] could not open baseline sidecar" << blobName
                         << "— continuing without a learned baseline";
            }
        }
        s[QStringLiteral("setup")] = QJsonObject{
            {QStringLiteral("perspective"),     rec.cam->perspective},
            {QStringLiteral("perspectiveName"), QString::fromLatin1(kPerspectiveNames[pi])},
            {QStringLiteral("mirrored"),        rec.cam->mirrored},
            {QStringLiteral("fixedInPlace"),    rec.cam->fixedInPlace},
            {QStringLiteral("ballDetection"),   ballDetection},
        };
        s[QStringLiteral("playback")] = QJsonObject{{QStringLiteral("fps"), 30}};
        // The impact camera's keep band, window-relative — says the stream is a
        // deliberate clip of the window, not a capture gap (replay loops it).
        if (rec.cam->keepStartUs >= 0 && rec.cam->keepEndUs >= rec.cam->keepStartUs) {
            s[QStringLiteral("clip")] = QJsonObject{
                {QStringLiteral("start_us"), static_cast<qint64>(rec.cam->keepStartUs - t0)},
                {QStringLiteral("end_us"),   static_cast<qint64>(rec.cam->keepEndUs   - t0)},
            };
        }
        s[QStringLiteral("processing")] = QJsonObject{
            {QStringLiteral("demosaic"), QString::fromLatin1(rec.demosaicTag)},
            {QStringLiteral("restorer"), QStringLiteral("none")},
        };
        s[QStringLiteral("frames")] = QJsonObject{
            {QStringLiteral("count"), static_cast<qint64>(rec.tUs.size())},
            {QStringLiteral("t_us"),  toJsonTimestamps(rec.tUs)},
        };
        return s;
    };
    QJsonArray streams;                                  // each written camera's entry, in camera order
    std::vector<bool> reached(job.cameras.size(), false);   // each camera the loop has begun

    // ⚠ A THROW OUTSIDE A CAMERA'S OWN CATCH (between cameras, or in the thumbnail) is caught below the loop: the
    // result keeps every entry made so far, and each camera not reached yet is kept from the window as a failed camera,
    // so no file is left with nothing pointing to it and no camera's frames are dropped.
    QString threwBetween;
    try {
    // ── Per-camera encode (sequential — lowest peak RAM; per-camera
    //    parallelism is a possible future option) ──────────────────────────
    cv::Mat bgr;      // single reused BGR scratch across all cameras
    cv::Mat scaled;   // reused downscale scratch (only used when resizing)
    for (size_t ci = 0; ci < job.cameras.size(); ++ci) {
      const SwingExportCamera &cam = job.cameras[ci];
      reached[ci] = true;
      std::vector<IndexEntry> entries;
      // ⚠ A THROW IS THIS CAMERA'S FAILURE (#379 step 15): an encode that throws part-way (an allocation failure, an
      // OpenCV error) is caught here, its encoder and raw temporary let go, and the camera kept as any failed camera is
      // (failCamera: the reason, its frames as a raw sidecar, its partial video referenced); the next camera is still
      // written. The Shot's own barrier (Shot::startPending) is the last resort, for a throw outside a camera.
      try {
        entries = window.entriesFor(cam.sourceId);
        // The impact camera's keep band (SwingExportCamera::keepStartUs): the
        // only camera whose export is trimmed. Everything else keeps every frame.
        if (cam.keepStartUs >= 0 && cam.keepEndUs >= cam.keepStartUs) {
            const size_t before = entries.size();
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                                         [&](const IndexEntry& e) {
                                             return e.timestamp_us < cam.keepStartUs
                                                 || e.timestamp_us > cam.keepEndUs;
                                         }),
                          entries.end());
            ppInfo() << "[SwingExport]" << cam.alias << ": impact keep band"
                     << (cam.keepStartUs - t0) / 1000 << ".." << (cam.keepEndUs - t0) / 1000
                     << "ms keeps" << entries.size() << "of" << before << "frames";
        }
        if (entries.empty()) {
            ppWarn() << "[SwingExport] no frames for camera" << cam.alias << "— skipping";
            continue;
        }

        const FormatDescriptor& fd = window.formatOf(cam.sourceId);
        const auto* cfmt = std::get_if<CameraFormat>(&fd.format);
        if (!cfmt) {
            ppWarn() << "[SwingExport] source" << cam.sourceId << "is not a camera — skipping";
            continue;
        }

        const DemosaicPlan plan = demosaicPlanFor(cfmt->pixel_format);
        if (!plan.supported) {
            failCamera(cam, entries, QStringLiteral("unsupported pixel format %1 for %2")
                                         .arg(QLatin1String(pixelFormatName(cfmt->pixel_format)), cam.alias));
            continue;
        }

        const int srcW  = static_cast<int>(cfmt->width);
        const int srcH  = static_cast<int>(cfmt->height);
        const int cropW = srcW & ~1;   // even crop of the source (no padding —
        const int cropH = srcH & ~1;   // libx264/yuv420p needs even dims)
        if (cropW <= 0 || cropH <= 0) {
            failCamera(cam, entries, QStringLiteral("degenerate dimensions for %1").arg(cam.alias));
            continue;
        }
        const cv::Rect cropRect(0, 0, cropW, cropH);

        // Raw-payload geometry (shared with the per-frame decode below). Cannot
        // fail here — the format and dimensions were vetted above.
        size_t stride = 0, minBytes = 0;
        if (!frameGeometry(*cfmt, stride, minBytes)) {
            failCamera(cam, entries, QStringLiteral("degenerate dimensions for %1").arg(cam.alias));
            continue;
        }

        // Honor videoResolutionMode as an export-time downscale (never upscale).
        int outW = cropW, outH = cropH;
        exportTargetSize(srcW, srcH, job.resolutionMode, outW, outH);
        if (outW <= 0 || outH <= 0) { outW = cropW; outH = cropH; }
        const bool needResize = (outW != cropW) || (outH != cropH);

        // NEVER OVER A FILE THAT IS THERE (#379 step 15; R-REC-1): a shot's media are written once, like its first document.
        // A camera any of whose files is already in the folder is refused, its files left as they are.
        {
            QStringList there;
            for (const QString &name : { cam.fileName, cam.alias + QStringLiteral(".raw"),
                                         cam.alias + QStringLiteral(".ballbase.f32") })
                if (QFileInfo::exists(job.swingDir + QLatin1Char('/') + name)) there << name;
            if (!there.isEmpty()) {
                failures << QStringLiteral("%1: already in the swing folder (%2); a shot's media are never written over")
                                .arg(cam.fileName, there.join(QStringLiteral(", ")));
                continue;
            }
        }

        auto encoder = makeEncoder(job.codec.toStdString());
        if (!encoder) {
            failCamera(cam, entries, QStringLiteral("no '%1' encoder available (built without FFmpeg?) for %2")
                                         .arg(job.codec, cam.fileName));
            continue;
        }

        VideoEncoderConfig cfg;
        cfg.width   = outW;
        cfg.height  = outH;
        cfg.out_fps = 30;
        cfg.crf     = cam.crf >= 0 ? cam.crf : job.crf;   // per-stream override (impact clip)
        cfg.preset  = "medium";
        cfg.path    = QString(job.swingDir + QLatin1Char('/') + cam.fileName).toStdString();
        if (!encoder->open(cfg)) {
            failCamera(cam, entries, QStringLiteral("failed to open encoder for %1").arg(cam.fileName));
            continue;
        }

        VideoStreamRecord rec;
        rec.cam         = &cam;
        rec.fmt         = cfmt;
        rec.serial      = QString::fromStdString(fd.device_serial);
        rec.demosaicTag = plan.tag;
        rec.outW        = outW;
        rec.outH        = outH;
        rec.tUs.reserve(entries.size());

        // Optional raw-payload sidecar (saveRawFrames): the undecoded sensor
        // bytes for every encoded frame, concatenated into one "<alias>.raw".
        // Through the atomic helper's streaming form (src/Core/atomic_write.h):
        // written frame by frame into a temporary, renamed into the swing folder
        // (which must already be there) only once every frame is in.
        std::optional<pinpoint::AtomicFile> rawSink;
        if (job.saveRaw) {
            const QString rawName = cam.alias + QStringLiteral(".raw");
            rawSink.emplace(job.swingDir + QLatin1Char('/') + rawName,
                            pinpoint::AtomicWriteOptions::intoExistingFolder());
            if (rawSink->open().ok) {
                rec.rawFile       = rawName;
                rec.rawStride     = stride;
                rec.rawFrameBytes = minBytes;
            } else {
                ppWarn() << "[SwingExport] could not open raw sidecar" << rawName
                         << "— continuing without raw frames";
                rawSink.reset();
            }
        }

        bool encodeFailed = false;
        for (const IndexEntry& e : entries) {
            const SourceRing::ReadHandle handle = window.payloadOf(e);
            // Skip absent/short payloads entirely so MP4 frame i == t_us[i].
            if (!handle.data || handle.bytes < minBytes)
                continue;

            // Shared zero-copy demosaic (frame_decode) of the frozen ring
            // payload (stable while Paused). Infallible after the guards above.
            if (!decodeToBgr(*cfmt, handle.data, handle.bytes, bgr))
                continue;

            // Raw sidecar mirrors the encoded frame set exactly (same guard), so
            // raw frame i corresponds to encoded frame i and t_us[i]. A short
            // write (disk full) would desync that mapping — drop the sidecar
            // instead of recording a truncated file as complete.
            if (rawSink
                && !rawSink->write(reinterpret_cast<const char*>(handle.data),
                                   static_cast<qint64>(minBytes))) {
                ppWarn() << "[SwingExport] short write on raw sidecar" << rec.rawFile
                         << "— dropping raw frames (disk full?)";
                rawSink.reset();   // the temporary goes; nothing was ever at the sidecar's name
                rec.rawFile.clear();
            }

            // TODO(restorer): frame restoration hook

            const cv::Mat cropped = bgr(cropRect);   // header only — no copy
            bool encOk;
            if (needResize) {
                cv::resize(cropped, scaled, cv::Size(outW, outH), 0, 0, cv::INTER_AREA);
                encOk = encoder->writeBgr(scaled);
            } else {
                encOk = encoder->writeBgr(cropped);
            }
            if (!encOk) {
                encodeFailed = true;
                break;
            }
            rec.tUs.push_back(e.timestamp_us - t0);
        }
        if (encodeFailed) {
            // The partial raw temporary goes; the camera's frames are kept whole, from the window (keptFailedCamera).
            rawSink.reset();
            failCamera(cam, entries, QStringLiteral("encode failed for %1").arg(cam.fileName));
            continue;   // the next camera is still written
        }
        if (rawSink) {
            if (const pinpoint::AtomicWriteResult w = rawSink->commit(); !w.ok) {
                ppWarn() << "[SwingExport] could not write raw sidecar" << rec.rawFile << "—" << w.detail
                         << "— dropping raw frames (disk full?)";
                rec.rawFile.clear();
            }
            rawSink.reset();
        }

        // Every payload skipped (size/descriptor mismatch) would otherwise
        // "succeed" with an empty MP4 — fail loudly instead so the UI surfaces
        // it (the toast on swingSaveFailed) rather than a blank swing.
        if (rec.tUs.empty()) {
            failCamera(cam, entries, QStringLiteral("0 frames written for %1 — all %2 buffered "
                                                    "payloads skipped (payload/descriptor mismatch?)")
                                         .arg(cam.fileName).arg(entries.size()), rec.rawFile,
                       rec.rawFile.isEmpty() ? std::vector<int64_t>{} : rec.tUs);
            continue;
        }

        if (!encoder->finish()) {
            // The encoded frames' times go with the sidecar that holds those frames, or not at all (keptFailedCamera).
            failCamera(cam, entries, QStringLiteral("failed to finalise %1").arg(cam.fileName), rec.rawFile,
                       rec.rawFile.isEmpty() ? std::vector<int64_t>{} : rec.tUs);
            continue;
        }

        streams.append(entryOf(rec));   // kept now (above)
        result.camerasWritten.push_back(rec.cam->rigKey);
        ppInfo() << "[SwingExport]" << cam.fileName << ":" << rec.tUs.size() << "frames";
        videoStreams.push_back(std::move(rec));
      } catch (const std::exception &e) {
        failCamera(cam, entries, QStringLiteral("the encode of %1 threw: %2")
                                     .arg(cam.fileName, QString::fromLocal8Bit(e.what())));
      } catch (...) {
        failCamera(cam, entries, QStringLiteral("the encode of %1 threw an unknown exception").arg(cam.fileName));
      }
      if (hooks.afterCamera)
          hooks.afterCamera(cam.alias);   // the tests' hook: outside the camera's own catch
    }


    // ── Impact thumbnail ──────────────────────────────────────────────────
    // Prefer the designated camera (face-on); fall back to the other exported
    // streams in order. A missing thumbnail never fails the export.
    int64_t thumbTsUs = -1;
    const bool thumbThere = QFileInfo::exists(job.swingDir + QStringLiteral("/thumb.jpg"));
    if (thumbThere)
        failures << QStringLiteral("thumb.jpg: already in the swing folder; a shot's media are never written over");
    if (job.thumbnailTimestampUs >= 0 && !thumbThere) {
        std::vector<SourceId> tryOrder;
        if (job.thumbnailSourceId != kInvalidSourceId)
            tryOrder.push_back(job.thumbnailSourceId);
        for (const VideoStreamRecord& rec : videoStreams)
            if (std::find(tryOrder.begin(), tryOrder.end(), rec.cam->sourceId) == tryOrder.end())
                tryOrder.push_back(rec.cam->sourceId);

        const QString thumbPath = job.swingDir + QStringLiteral("/thumb.jpg");
        for (SourceId sid : tryOrder) {
            thumbTsUs = writeThumbnail(window, sid, job.thumbnailTimestampUs, thumbPath);
            if (thumbTsUs >= 0) {
                result.thumbnailPath = thumbPath;
                break;
            }
        }
        if (result.thumbnailPath.isEmpty())
            ppWarn() << "[SwingExport] no thumbnail written for" << job.swingId;
    }
    result.thumbnailTUs = thumbTsUs >= 0 ? thumbTsUs - t0 : -1;
    } catch (const std::exception &e) {
        threwBetween = QStringLiteral("the video writer threw: %1").arg(QString::fromLocal8Bit(e.what()));
    } catch (...) {
        threwBetween = QStringLiteral("the video writer threw an unknown exception");
    }
    if (!threwBetween.isEmpty()) {
        failures << threwBetween;
        ppWarn() << "[SwingExport]" << threwBetween << "— keeping the" << streams.size() << "camera(s) written";
        for (size_t ci = 0; ci < job.cameras.size(); ++ci) {
            if (reached[ci])
                continue;
            const SwingExportCamera &cam = job.cameras[ci];
            try {
                const std::vector<IndexEntry> entries = window.entriesFor(cam.sourceId);
                if (!entries.empty() && std::holds_alternative<CameraFormat>(window.formatOf(cam.sourceId).format))
                    failCamera(cam, entries, QStringLiteral("%1 not written: %2").arg(cam.fileName, threwBetween));
            } catch (...) {
                failures << QStringLiteral("%1: not written, and not kept (%2)").arg(cam.fileName, threwBetween);
            }
        }
    }

    result.ok = failures.isEmpty() && !videoStreams.empty();
    if (!failures.isEmpty())
        result.error = failures.join(QStringLiteral("; "));
    // Every camera that had frames was skipped (no frames, unsupported format, degenerate dimensions): said, not a
    // vacuous success (a stream-less "ok" would mark the shot hasVideo and offer a replay that can never start).
    else if (videoStreams.empty() && !job.cameras.empty())
        result.error = QStringLiteral("no exportable video streams — all %1 camera(s) skipped (no frames or "
                                      "unsupported pixel format)").arg(job.cameras.size());
    // A camera whose video failed is in the shot too: its entry (kind "videoFailed") after the good ones, and its rig
    // key beside them, so the rig block lists it.
    for (const QJsonValue &v : failedCameras) streams.append(v);
    for (const rig::DeviceKey &k : failedKeys) result.camerasWritten.push_back(k);
    result.videoStreams = streams;
    return result;
}



QJsonObject SwingVideoWriter::keptFailedCamera(const SwingWindow &window, const SwingExportJob &job,
                                               const SwingExportCamera &cam, const QString &reason,
                                               const QString &rawFile, const std::vector<int64_t> &rawTUs)
{
    return pinpoint::keptFailedCamera(window, job, cam, window.entriesFor(cam.sourceId), window.startTimestampUs(), reason,
                                      rawFile, rawTUs);
}

} // namespace pinpoint
