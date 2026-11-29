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

#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QQuaternion>
#include <QRectF>
#include <QString>
#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <optional>

#include "types.h"
#include "../Vocabulary/Common/trunk_calib_provenance.h"   // TrunkCalibProvenance
#include "../Vocabulary/Recording/analysis_context.h"   // the analysis context recorded with the swing (IM-1)
#include "../Vocabulary/Rig/rig_state.h"   // rig::RigReference, rig::DeviceKey: the rig at the freeze (#379 step 15)
#include <QJsonArray>
#include <QList>
#include <QStringList>
// DeviceClockStats — the camera clock → host clock mapping recorded on every stream
// (event_buffer_design.md §9).
#include "device_clock_mapper.h"

namespace pinpoint {

class SwingWindow;

// One camera to export.  alias/fileName are resolved (sanitised, deduped) on
// the UI thread before the job is handed to the worker.
struct SwingExportCamera {
    SourceId sourceId = kInvalidSourceId;
    // The camera's rig key (#379 step 15): which of the rig's cameras this is, read at the freeze, so the rig block
    // lists the camera beside its stream. Null: not a rig camera (none is listed for it).
    rig::DeviceKey rigKey;
    QString  alias;        // human label recorded in swing.json
    QString  fileName;     // "<alias>.mp4"
    // Camera setup at capture time (stream "setup" object): CameraInstance
    // perspective enum (None 0, DownTheLine 1, FaceOn 2, Other 3, Impact 4),
    // mirroring, and the AppSettings fixed-in-place flag (the camera-side
    // "calibrated").
    int      perspective  = 0;
    bool     mirrored     = false;
    bool     fixedInPlace = false;
    // Keep range, absolute buffer-clock µs; -1 = keep every captured frame
    // (the rule below for every camera). THE ONE EXCEPTION TO "EXPORTS ARE NEVER
    // TRIMMED": the impact camera (impact_camera_design.md §10.2) records a
    // 640×240 strip at ~600 fps whose only content is the few frames of club and
    // ball around impact — ungated, its 4 s window is ~2400 frames, a 79 s file
    // at the 30 fps container rate, and ~360 MB of raw sidecar per shot. The
    // shot processor sets this band around the arbiter's impact instant for an
    // Impact-perspective camera only; the exporter drops entries outside it
    // and records the band as the stream's "clip" object.
    qint64   keepStartUs  = -1;
    qint64   keepEndUs    = -1;
    // The impact camera's tuning (impact_camera_design.md §10.3), stamped into
    // the stream's "capture" object so a clip says what the camera and the
    // room were doing. gainDb is what the camera HELD (read back after
    // the write) when gainSource is "applied", else the requested value.
    // blackLevelLift is the percent the black level was raised over the
    // camera's factory calibration (flir_camera_settings.md §5), which moves
    // every recorded level up by ~2.5 per percent.
    // -1 / 0 = not written. viewGain is the display stretch the operator had
    // on the tile (never in the pixels); note is their free text (lens,
    // aperture, light). crf ≥ 0 overrides the job's encoder quality for this
    // one stream: a dark 640×240 clip at the library's default quantises into
    // 16-px blocks, and it is six seconds long, so near-lossless is cheap.
    double   gainDb       = -1.0;
    double   blackLevelLift = 0.0;
    QString  gainSource;
    // How this stream's frames were timestamped (event_buffer_design.md §9): "device" when the camera's
    // own clock was mapped onto ours, "devicePts" for a platform instant already on it, "hostArrival"
    // when there was nothing but arrival time — which is what every local camera had before 2026-09-16,
    // and what an absent field means on an older swing. `clock` carries how well that mapping was doing;
    // `hasClock` false leaves the whole block out.
    QString  timestampSource;
    bool     hasClock = false;
    pinpoint::DeviceClockStats clock;
    bool     strobe       = false;
    double   viewGain     = 1.0;
    QString  note;
    int      crf          = -1;
    // Ball-detection provenance (ball_detection_calibration.md §7): whether
    // the environment-calibrated detector was active on this stream, its
    // validation margin / timestamp, and the drift severity at capture.
    bool     ballCalibrated     = false;
    double   ballMargin         = 0.0;
    qint64   ballCalibratedAtMs = 0;     // epoch ms, 0 = n/a
    double   ballDriftAtCapture = 0.0;
    // Calibrated ball position + scale in FULL-FRAME normalized coords, co-
    // registered with the shaft-track head samples — the stable address-ball
    // reference for the deferred low-point-ahead-of-ball metric. radiusNorm is
    // normalized to frame width (px scale = kBallDiameterMm / (2·radiusNorm·W)).
    // hasPos=false ⇒ the block's position/radius are omitted from swing.json.
    bool     ballHasPos         = false;
    double   ballCenterX        = 0.0;   // [0,1]
    double   ballCenterY        = 0.0;   // [0,1]
    double   ballRadiusNorm     = 0.0;   // normalized to frame width
    QString  ballPosSource;              // "calibrated" (else empty)
    // Hitting-area ROI (ball search box) at capture, full-frame normalized —
    // lets offline re-analysis (BallRunner) search the same box the live
    // detector used instead of the pose-derived stance corridor. Empty ⇒ omitted.
    QRectF   ballSearchRoi;
    // Learned empty-mat baseline B (v2 temporal detector), cached live by
    // CameraInstance and copied here at export time so offline re-analysis can
    // reconstruct the tracker instead of self-seeding over an already-placed
    // ball. blob empty ⇒ no baseline learned live
    // (legacy swing, or a shot fired before the first seed completed) — the
    // exporter omits the sidecar + JSON key entirely. fps is provenance only
    // (re-analysis re-measures its own rate; see ball_detector.h R2 note).
    QByteArray ballBaselineBlob;             // row-major float32, w*h*4 bytes
    int        ballBaselineW    = 0;
    int        ballBaselineH    = 0;
    QRectF     ballBaselineRoi;              // full-frame normalized
    double     ballBaselineRHat   = 0.0;
    double     ballBaselineFps    = 0.0;
    double     ballBaselineNoise0 = 1.0;
};

// Per-IMU device configuration at capture time (stream "device" object),
// keyed by device serial like imuAliasBySerial. outputRateHz is the live
// instance's rate — authoritative over the registration-time ImuFormat.
struct SwingImuDeviceInfo {
    int     outputRateHz = 0;
    QString fusionMode;          // device 6/9-axis algorithm
    QString orientationFilter;   // host fusion algo (Madgwick / ESKF)
    QString placementSlot;       // LEGACY "A"/"B"/"C" — no longer filled by capture (role-keyed
                                 // placement); written only when non-empty, kept for readers
    int     role = 0;            // pinpoint::analysis::SegmentRole (0 = Unknown)
    QString roleName;            // stable role name, e.g. "LeadHand" (segmentRoleName)

    // Live A/M calibration snapshot, baked into the stream's "device" block so a
    // swing captured with analysis SKIPPED (corpus capture — no analysis.bindings)
    // can still be re-analysed: the disk loader rebuilds the IMU→segment bindings
    // from here when analysis.bindings is absent. alignA: fusion-world →
    // anatomical-world (A); mountM: anatomical-body → sensor-body (M).
    bool        hasCalibration = false;   // false → omit the calibration keys entirely
    QQuaternion alignA;
    QQuaternion mountM;
    bool        anatCalibrated = false;
    bool        calibrated     = false;
    double      mountDeviationDeg     = 0.0;
    double      mountGravityErrorDeg  = 0.0;
    QString     calibratedAtUtc;          // ISO8601; empty = never calibrated
    double      calibAgeSec = -1.0;       // age at shot time; -1 = never calibrated
    TrunkCalibProvenance trunkCalib;      // present only when A/M came from the trunk solve (§6.8)

    // HackMotion only: measured palm-minus-lower-arm skew, microseconds — the
    // SESSION MEDIAN, not a mean and never one record's reading. A single record's
    // tick difference is dominated by ±½-sample pairing jitter (89 and 99 ticks on
    // two consecutive records against a session median of 59), because the two units
    // share a sample index by construction and run two free-running MCU timers. The
    // wG3's two units are read from ONE stream but are NOT sampled
    // simultaneously — the measured skew is a stable ~0.92 ms, worth ~0.9° of
    // relative angle at 1000°/s (the device's primary output, wrist angular
    // velocity through impact). It is recorded rather than silently
    // subtracted from one lane's timestamps because its physical meaning is
    // unresolved and cannot be settled from the counters alone: it could be
    // real inter-unit sampling skew, or just the arbitrary phase between two
    // free-running counters that happens to be stable. 0.0 = not measured
    // (omit the key rather than write a fake zero-skew claim).
    double      skewUs = 0.0;

    // ── HackMotion capture provenance (Phase B′) ─────────────────────────────
    //
    // ⚠ THESE SAY WHETHER THE NUMBERS IN THIS STREAM CAN BE TRUSTED, and nothing
    // else in swing.json carries that. A HackMotion lane is ten floats per sample
    // like any other, so a reading taken before calibration and one taken after are
    // byte-indistinguishable — and the device applies its transform itself, so the
    // difference cannot be recovered later. §8.1 puts the uncalibrated mounting
    // offset at 11-15° at a straight wrist: real geometry, meaningless anatomy.
    //
    // -1 throughout means NOT MEASURED, never "fine". The exporter omits the keys
    // rather than writing a default that reads as a clean bill of health.
    int  hmCalibrationStateAtStart = -1;  // wr_calibration_state at the window start
    int  hmCalibrationStateAtEnd   = -1;  // ...and at its end
    bool hmCalibrationSpansTransition = false;  // it changed INSIDE the window
    int  hmConfigBits = -1;               // the `a0 01 <cfg>` byte behind these samples

    // ⚠ Saturation, counted over THIS window. int16 fields saturate rather than
    // wrap, so a clipped peak is a plausible flat top and nothing in the protocol
    // reports it (§6.4). A non-zero count here means a metric computed at impact may
    // be reading a clamped value; it is not a reason to discard the swing, and the
    // decision belongs to whoever reads it.
    int  hmPinnedSamples = 0;
    // Samples whose quaternion norm was outside tolerance — the decode may have been
    // misaligned, which makes the orientation meaningless rather than merely noisy.
    int  hmQuatNormSuspect = 0;
    // ⚠ Non-zero means pinning outran the capture ring, so hmPinnedSamples is a
    // FLOOR and not a count. It also invalidates the rarity assumption that ring is
    // sized on — see the plan's Phase B′.
    int  hmProvenanceDropped = 0;
    // ⚠ SESSION TOTAL, not windowed: a sample skipped for having no mapped host time
    // has no host time to attribute to a window. Should be 0 — the clock fit exists
    // from the first live frame — so a non-zero value is a symptom, not a rate.
    int  hmNoFitSkippedSession = 0;

    // ── Deferred history provenance (Phase E) ────────────────────────────────
    //
    // ⚠ A STITCHED LANE CHANGES SAMPLE RATE PARTWAY THROUGH THE WINDOW, AND
    // NOTHING IN THE SAMPLE DATA RECORDS THAT. A trace that is ~800 Hz for 2 s
    // and ~100 Hz either side is byte-indistinguishable from one that is not, so
    // without this block `effectiveHz` would be computed from a window whose
    // provenance nobody can audit — and re-analysis could not reproduce the
    // day's alignment. -1 means NOT MEASURED, never "fine".
    int    hmHistoryStatus   = -1;   // wr_history_status; -1 = no pull attempted
    int    hmHistoryAttempts = 0;    // how many `a1` requests were issued
    // ⚠ When true the interval list is a SUPERSET and the two figures below are
    // OPTIMISTIC. An optimistic gap list that does not say so reads as a clean pull.
    bool   hmCoverageOverflowed = false;
    double hmCoverageFraction   = -1.0;  // of what was ASKED FOR
    double hmDensity            = -1.0;  // 1 / median delivered index step
    double hmAchievedHz         = -1.0;  // AVERAGE rate across what arrived
    // ⚠ THE NUMBER THAT DECIDES WHETHER IMPACT SURVIVED. Read beside the other
    // three: none of them substitutes for another.
    qint64 hmLargestGapUs       = -1;

    // ⚠ READ AS A PAIR. Zero mismatches beside zero samples is NO EVIDENCE, not
    // agreement — the stitch assumes history is a strict superset of live, and
    // these two are that assumption measured rather than argued.
    int    hmLiveOverlapSamples    = -1;
    int    hmLiveOverlapMismatches = -1;

    // ⚠ THE HOLE THE PULL ITSELF CAUSED, and it falls OUTSIDE the requested
    // window by construction — the device stops counting samples while it
    // replays them, so the cost lands in whatever comes next. Nothing on the
    // wire marks it; this is the only artefact that survives. With more than one
    // attempt it is the ENVELOPE over all of them, which over-claims on purpose.
    qint64 hmSelfRecordingGapStartUs = 0;
    qint64 hmSelfRecordingGapEndUs   = 0;

    // The stitched lane's composition, so a reader can tell a dense pull from a
    // window that mostly fell back to the live rate.
    int    hmStitchedFromLive     = -1;
    int    hmStitchedFromDeferred = -1;

    // The clock fit THESE SAMPLES WERE DATED BY, carried by value. ⚠ The fit
    // re-anchors at every bracket close, so the session's current fit is not
    // this one — persisting it with the block is what lets a re-analysis a year
    // later reproduce the day's alignment instead of re-deriving a different one.
    bool    hmFitValid         = false;
    quint32 hmFitFlags         = 0;
    int     hmFitObservations  = -1;
    double  hmFitRateHz        = 0.0;   // ~799.2, NOT 800
    qint64  hmFitAnchorHostUs  = 0;
    quint32 hmFitAnchorIndex   = 0;
    double  hmFitSlopeUsPerIndex = 0.0;
    qint64  hmFitOffsetUs      = 0;
    qint64  hmFitSpanUs        = 0;
    // ⚠ PRECISION, and while spanUs is 0 these carry the connection's LAST
    // measurement rather than reading zero — a fit resting on one instant has no
    // spread, and a zero there is absence of evidence, not absence of error.
    // That is exactly the state a re-anchor leaves behind after every pull.
    quint32 hmFitResidualMedianUs = 0;
    quint32 hmFitResidualP90Us    = 0;
    quint32 hmFitResidualMaxUs    = 0;
    double  hmFitDriftUsPerS      = 0.0;

    // Half-open [start,end) host-time intervals actually delivered, and the gaps
    // with their kind. ⚠ The three gap kinds MAY OVERLAP — they are three
    // independent statements about one index axis, not a partition of it.
    std::vector<std::pair<qint64, qint64>>          hmDelivered;
    std::vector<std::tuple<qint64, qint64, int>>    hmGaps;
};

// Host/app provenance recorded under capture.host — explains cross-host
// analysis variance (e.g. pose backend CPU vs CUDA) in a SwingLab corpus.
struct SwingHostInfo {
    QString appVersion, gitSha, hostname, platform, poseBackend;
};

// One camera's 2D pose series for the swing window, resolved on the UI thread.
// The swing exporter only *serialises* whatever is present here — it does NOT
// run pose estimation. There is no producer yet (pose buffering / the analyzer
// pose pipeline are a separate scope), so this is normally empty and nothing is
// written; the plumbing is in place for when a producer lands.
struct SwingPoseStream {
    QString alias;                 // camera label (matches the video stream alias)
    QString serial;                // camera serial, for cross-stream correlation
    std::vector<int64_t> tUs;      // per-frame timestamps, window-relative (us)
    // 17 COCO keypoints per frame as (y, x, score) normalised 0..1, flattened to
    // 51 floats per frame; size MUST be tUs.size() * 51.
    std::vector<float> keypoints;
};

// One camera's face-on ball stream for the swing window (v3.4 design §9.7 —
// deliberately low-entropy: a constant plus a single launch step). Sourced
// from CameraInstance::ballSamples()/ballLaunchInfo(), resolved on the UI
// thread. Empty ⇒ nothing written (additive — ball detection may be
// disabled, or this camera may not be the one running it).
struct SwingBallStream {
    QString alias;
    QString serial;
    std::vector<int64_t> tUs;      // per-frame timestamps, window-relative (us)
    // found/x/y/r/conf per frame, flattened to 5 floats/frame (x,y,r normalised
    // 0..1; found is 0.0/1.0); size MUST be tUs.size() * 5.
    std::vector<float> data;
    int64_t launchTUs = -1;        // window-relative; -1 = no launch in this window
    float   launchX = 0.f, launchY = 0.f;
};

// Self-contained job description.  Everything that touches QSettings or
// controllers is resolved on the UI thread; the worker sees only values.
struct SwingExportJob {
    QString swingDir;      // absolute, already created by SwingPaths
    QString swingId;       // "swing_0007"
    int     swingIndex = 0;

    std::vector<SwingExportCamera> cameras;
    QHash<QString, QString> imuAliasBySerial;  // device serial/id -> alias
    QHash<QString, SwingImuDeviceInfo> imuDeviceBySerial;  // device serial/id -> config
    // Each sensor lane's rig placement key (PlacementKey::persisted(): "<deviceId>", "<deviceId>#lowerArm" …), by the
    // serial its source registered with (#379 step 15): the rig block lists the placement of every lane written.
    QHash<QString, QString> imuPlacementBySerial;
    // Each sensor lane recorded but bound to no segment, by its serial, with why (#379 step 15; the owner, 29 Nov 2026):
    // its stream entry says so (`unbound`), never dropped silently. A lane bound has no entry here.
    QHash<QString, QString> imuUnboundBySerial;
    // THE RIG AT THE FREEZE (#379 step 15; rig_design.md §4.5): the whole rig state and its RigRef, read once, with the
    // devices' facts above. The header writer projects it onto the streams written (recordingHeaderFor). Unknown: no Rig.
    rig::RigReference rig;
    std::vector<SwingPoseStream> poseStreams;  // pose to serialise (empty today)
    std::vector<SwingBallStream> ballStreams;  // v3.4 (design §9.7) — face-on ball stream(s)

    // Session context + provenance for the top-level "capture" block.
    int     sessionType = -1;    // SessionController::Type (-1 = none)
    int     shotSource  = 0;     // ShotController::Source as int
    QString swingDetectionSensitivity;   // "Low"/"Medium"/"High"
    QString motionCaptureQuality;        // "Medium"/"High" — offline pose model tier
    qint64  imuBleLatencyUs     = 0;     // detector back-dating constants at capture
    int     audioDeviceLatencyUs = 0;    // residual device latency (post mic-distance split)
    // Acoustic travel hitting-strip -> mic subtracted from the anchor at capture
    // (AppSettings::micTravelUs). Persisted as latencyUs.micTravel; its PRESENCE
    // tells SwingReanalyzer the anchor is already travel-corrected — absent =
    // legacy capture whose anchor carries the old 20 ms over-correction.
    qint64  micTravelUs         = 0;
    SwingHostInfo host;

    QString codec = QStringLiteral("h264");  // AppSettings videoCodec -> factory key
    int  crf     = 23;     // from AppSettings videoQuality

    // AppSettings videoResolutionMode — export-time downscale (never upscale):
    // "native" (source) or "half" (½ each axis).
    QString resolutionMode = QStringLiteral("native");
    // AppSettings saveRawFrames — also dump the undecoded sensor payloads to an
    // "<alias>.raw" sidecar (single concatenated blob) per camera.
    bool    saveRaw = false;

    QString athleteName, athleteUuid, handedness;
    double  athleteHeightM = 0.0;   // athlete profile height (m), 0 = unknown → athlete.heightM
    // The analysis context recorded with the swing (IM-1; recording_header.h): the athlete facts
    // and the club the analysis consumes, frozen at capture into the document's `analysisContext`
    // block (captureAnalysisContext). Unset = not written: the swing then reads as a document
    // older than the block (the legacy context).
    std::optional<pinpoint::recording::AnalysisContext> analysisContext;
    QString sessionId;     // session folder name, e.g. "2026-06-05_Mark-Liversedge_Swing_01"

    // Club geometry for the shaft tracker's E1 band matcher, resolved from the
    // athlete's active club at capture and persisted into capture.club so
    // re-analysis can recover it (swing.json is otherwise the only record of the
    // club used). Empty/0 ⇒ the club block is omitted.
    double  clubLengthM = 0.0;             // metres
    QString shaftType;                     // "steel" | "graphite" | ""
    std::vector<double> bandCentersMm;     // retro-band centres from the butt (mm)
    double  hoselFromButtMm = 0.0;         // hosel offset from the butt (mm); 0 = unknown
    double shaftLengthMm = 0.0;   // markerless P4: exposed shaft (mm), 0 = unknown
    double handsEndMm    = 0.0;   // markerless P4: hands' end from the butt (mm), 0 = unknown

    // Club-length prior (club_length_fusion.h / plan: robust club length):
    // clubName is the canonical club-vocabulary id (persisted so re-analysis can
    // rebuild the athleteUuid|clubName|cameraKey prior key); priorClubLen* are
    // the SAME values ShotProcessor fed into the ShotAnalysisJob for this shot
    // (the prior BEFORE this shot's update), so re-analysis reproduces the exact
    // fuse the live shot ran. <0 / 0 ⇒ no prior joined this shot.
    QString clubName;
    double  priorClubLenPx    = -1.0;
    double  priorClubLenVarPx = -1.0;
    int     priorClubLenN     = 0;

    // The UTC instant of the window's end: snapshotted on the UI thread in the
    // same breath as the monotonic endTimestampUs() was frozen (ShotProcessor::
    // beginGather), so the two name the same moment. The manifest subtracts the
    // window duration to get clock.wallclock, the window START.
    QDateTime wallclockAnchorUtc;

    // Impact thumbnail (thumb.jpg in the swing dir): the frame nearest this
    // instant from the designated camera (face-on, else the first exported
    // stream as a fallback). -1 disables thumbnail extraction.
    SourceId thumbnailSourceId    = kInvalidSourceId;
    int64_t  thumbnailTimestampUs = -1;

    // Impact instant, WINDOW-RELATIVE microseconds (impact − window.start), written
    // to capture.impactUs. This is the re-analysis impact reference: a corpus swing
    // captured with analysis skipped has no analysis.phases[Impact], so offline
    // re-analysis recovers impact from here. -1 = unknown.
    int64_t  impactUs = -1;

    // NOTE (product decision, 2026-06-11): exports are NEVER trimmed to the
    // detected swing — the saved artifact preserves every captured frame.
    // Segmentation bounds trim playback (replay span, metric grids) and the
    // analyzer's scan only.
};

// What the video writer wrote. Each camera with frames is written on its own: one that fails is named in `error`, and
// the others are still written.
struct SwingExportResult {
    bool                  ok = false;        // every camera with frames was written
    QString               swingDir;
    QString               error;             // the cameras that were not, and why
    QString               thumbnailPath;     // absolute path to thumb.jpg; empty if none written
    int64_t               thumbnailTUs = -1; // its instant, window-relative; -1: none
    QJsonArray            videoStreams;      // each written camera's `streams[]` entry
    QList<rig::DeviceKey> camerasWritten;    // …and its rig key, in the same order
};

// Stateless worker entry point.  Runs on a worker thread; the window must stay
// alive (buffer Paused) until this returns — enforced by CameraManager's
// resume gating.  Peak extra memory is one BGR scratch frame plus the
// encoder's single YUV frame; payloads are read zero-copy from the window.
// SwingVideoWriter (#379 step 15: the video half of what was SwingExporter): the cameras' video (FILE-SHOT-03), their
// raw-frame and ball-baseline sidecars (FILE-SHOT-04) and the thumbnail (FILE-SHOT-05), into the shot's folder, and
// each written camera's `streams[]` entry. VIDEO ONLY: the sensor streams are SensorStreamWriter's and the ball tracks
// BallTrackWriter's, and the document (its header and `rig` block from every entry written) is the Shot's first-document
// command's, through the recording repository. The Shot's media command calls it through the repository
// (RecordingRepository::writeMedia), never capture.
class IVideoEncoder;

class SwingVideoWriter {
public:
    static SwingExportResult run(const SwingWindow& window, const SwingExportJob& job);
    // The same, with test hooks: the encoders made by `makeEncoder` (run() above: makeVideoEncoder, video_encoder.h),
    // for an encoder that fails or throws as a real one can; and `afterCamera`, told each camera's alias once that camera
    // is done, outside its own catch, for a throw between cameras.
    using EncoderFactory = std::function<std::unique_ptr<IVideoEncoder>(const std::string& codec)>;
    struct Hooks {
        EncoderFactory                              makeEncoder;
        std::function<void(const QString& alias)>  afterCamera;
    };
    static SwingExportResult run(const SwingWindow& window, const SwingExportJob& job, const Hooks& hooks);

    // A camera whose video failed, kept: its `videoFailed` entry (swing_json_schema.md), with its frames as a raw sidecar
    // in the job's folder. `rawFile` and `rawTUs` are what this run already kept of it, both or neither: a raw sidecar
    // it committed, and that sidecar's frame times. run() makes every failed camera's entry through it; the tests call it.
    static QJsonObject keptFailedCamera(const SwingWindow& window, const SwingExportJob& job, const SwingExportCamera& cam,
                                        const QString& reason, const QString& rawFile = {},
                                        const std::vector<int64_t>& rawTUs = {});
};

} // namespace pinpoint
