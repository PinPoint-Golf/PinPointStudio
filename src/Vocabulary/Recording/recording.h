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

#pragma once

// THE RECORDING — everything Analysis is allowed to know about a captured swing, and nothing else
// (governance/artefacts/information_model.md §2, "The Recording contract"). A SOURCE FACT: made once by
// capture at the window freeze, or loaded by the repository from the swing file; never regenerated,
// immutable once made. Live analysis and re-analysis consume the same value, so the same Recording
// and the same effective context build the same job (buildAnalysisJob, src/Analysis/
// analysis_job_builder.h).
//
// ONE TIME BASE. Every time in here is WINDOW-RELATIVE (µs from the capture window's start), plus
// t0Us, that start on the window's own clock: the ring clock live, 0 for a window loaded from disk
// (whose entries are already relative). The job builder adds t0Us back, because the stages run in
// the window's own clock; nothing else converts.
//
// Who makes it: the live capture-side snapshot at the window freeze (src/Gui/shot/capture_context.h,
// step 1.5) and the Recording loader behind the domain's RecordingReader (src/Stores, steps 1.2 and
// 1.5). Both feed the one job builder; there is no other.
//
// Vocabulary ring: value types and one code mapping, no rules.

#include <QRectF>
#include <QString>
#include <cstdint>
#include <vector>

#include "../../Buffer/types.h"               // pinpoint::SourceId, kInvalidSourceId
#include "capture_time_types.h"            // ImuSegmentBinding, BallTrack2D, BallBaselineRef
#include "analysis_context.h"
#include "perspective.h"                  // Perspective, perspectiveFromCode, perspectiveCode
#include "../Rig/rig_state.h"              // pinpoint::rig::RigReference (rig_design.md §6 rule 2: never the reverse)

namespace pinpoint { class SwingWindow; }

namespace pinpoint::recording {

// The one perspective mapping, `Perspective`, `perspectiveFromCode` and `perspectiveCode`, is in
// perspective.h (included above), so the rig state can hold it without this whole contract.

// ── The shot kind (R-REC-8; Mark, 14 Nov 2026: DEC-44, DEC-87) ────────────────────────────────
// Which kind of shot the Recording is: CAPTURED (cameras / IMU saw it: it has, or had, streams) or
// DEVICE-ONLY (a launch monitor alone saw it: no streams, only the reading). An LM-only shot IS a
// Recording. The kind is the Shot's own fact: the one header writer writes it when the shot is created
// (the swing file's `shotKind`) wherever no later write can make it false, and it never changes. A
// document without the field (older, or one whose kind a later stream or reading could still decide)
// is classified once, by the repository's reader (readShotKind, src/Stores/recording_header.h).
enum class ShotKind : int { Captured = 0, DeviceOnly = 1 };

// The one spelling on disk ("captured" / "deviceOnly"); fromName → false on any other text.
inline const char *shotKindName(ShotKind k)
{
    return k == ShotKind::DeviceOnly ? "deviceOnly" : "captured";
}
inline bool shotKindFromName(const QString &name, ShotKind *out)
{
    if (name == QLatin1String("captured"))   { *out = ShotKind::Captured;   return true; }
    if (name == QLatin1String("deviceOnly")) { *out = ShotKind::DeviceOnly; return true; }
    return false;
}

// ── Sources by role ───────────────────────────────────────────────────────────────────────────
// One camera stream in the window, in the order the capture (or the file) lists them. Which camera
// is face-on, impact or down the line is decided from `perspective` by the job builder's one rule.
struct CameraStream {
    pinpoint::SourceId source = pinpoint::kInvalidSourceId;
    Perspective        perspective = Perspective::None;
    // Rig facts per stream, as the stream's own `setup` records them: what the job builder reads. The
    // Recording's rig reference (Recording::rig, below) is provenance beside them, not read by analysis.
    bool               mirrored = false;
    bool               fixedInPlace = false;
    // What backs the frames: "" for the live ring, "raw" (raw sidecar) or "mp4" for a loaded window.
    // Telemetry only (analysis.path.framesFaceOn / framesDtl).
    QString            frames;
};

struct RecordingSources {
    std::vector<CameraStream>       cameras;
    // The IMU and HackMotion lanes present in the window (a lane with no samples is not listed).
    std::vector<pinpoint::SourceId> imuLanes;
};

// ── Capture facts ─────────────────────────────────────────────────────────────────────────────
struct CaptureFacts {
    int     sessionType = -1;   // SessionController::Type as persisted (capture.sessionType); -1 = unknown
    int     shotSource  = 0;    // ShotController::Source as persisted (capture.shotSource)
    int64_t impactUs    = -1;   // the impact instant, WINDOW-RELATIVE; < 0 = unknown
    // The motion-capture quality tier the swing was captured under ("Medium" / "High"); selects the
    // offline pose model. Empty = ViTPose-B (the legacy default).
    QString motionCaptureQuality;
};

// ── Ball inputs ───────────────────────────────────────────────────────────────────────────────
struct BallInputs {
    // The face-on ball stream as captured (the accumulator snapshot frozen at the window), times
    // WINDOW-RELATIVE (frames[].t_us, launchTUs). Empty = none recorded.
    pinpoint::analysis::BallTrack2D     track;
    QRectF                              searchRoi;   // hitting-area box, full-frame normalised; empty = none
    pinpoint::analysis::BallBaselineRef baseline;    // the live empty-mat baseline; invalid = none
};

// ── Integrity inputs ──────────────────────────────────────────────────────────────────────────
// What the capture and IMU integrity checks are judged against (integrityFor, step 1.5).
struct IntegrityInputs {
    // The host-side orientation filter the IMU lanes were fused with at capture ("madgwick",
    // "eskf"); empty when the recording does not say or its lanes disagree. The re-fusion check is
    // meaningful only for Madgwick.
    QString                         hostOrientationFilter;
    // The capture window the lanes were cut from, window-relative. end <= start = not recorded.
    int64_t                         windowStartUs = 0;
    int64_t                         windowEndUs   = -1;
    // Camera lanes not on the window's clock (a phone clip): their holes are judged, not their coverage.
    std::vector<pinpoint::SourceId> offClockCameras;
};

// ── The Recording ─────────────────────────────────────────────────────────────────────────────
struct Recording {
    // The frozen window the streams are read from: the paused ring live, a disk-backed window when
    // loaded. NOT OWNED — whoever made the Recording keeps the window alive for the analysis run.
    // Null in a test that builds a job without streams.
    const pinpoint::SwingWindow *window = nullptr;
    int64_t                      t0Us   = 0;      // the window's start on its own clock (0 loaded)

    ShotKind         kind = ShotKind::Captured;  // the shot kind (above); never changes
    RecordingSources sources;
    CaptureFacts     capture;
    BallInputs       ball;
    // Each IMU / HackMotion lane's anatomical binding: role, the A/M calibration snapshot and its
    // provenance, as they stood at capture.
    std::vector<pinpoint::analysis::ImuSegmentBinding> imuBindings;
    IntegrityInputs  integrity;
    AnalysisContext  context;                    // the analysis context recorded (analysis_context.h)
    // THE RIG IT WAS CAPTURED WITH (OBJ-RECORDING; rig_design.md §4.5): a recorded input, the swing file's
    // `rig` block as read (readRigReference, src/Stores/recording_header.h). Unknown for a document with no
    // block (everything written before the Rig), a block this build cannot read, and the live capture
    // until the header writer writes one (C-8b); never looked up in this machine's Rig. NOT AN ANALYSIS
    // INPUT: the job builder reads the per-stream setup above, so the block is not in the input stamp.
    pinpoint::rig::RigReference rig;   // qualified: the member is named `rig` too
};

} // namespace pinpoint::recording
