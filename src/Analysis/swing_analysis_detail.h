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

// THE ANALYSIS BLOCK AND ITS ONE PROJECTION, AS PURE JSON (#379 step 15; moved from src/Stores word for word: the
// owner, 29 Nov 2026, "these functions should sit where they belong"). Nothing here opens a file, a folder or a store:
// JSON and values in, JSON and maps out (architecture_lint_test, A11). The stores write documents with them, and capture
// shows a shot's card with them, so capture needs no store to draw a shot it could not save.
//
//   the `analysis` block      serializeAnalysis, analysisBlockFor (swingdoc_detail), analysisReadOriginUs,
//                             analysisFromDocument, poseTrackToJson
//   its one projection        analysisDetailFor, analysisDetailForDocument, liveAnalysisDetail
//   the integrity blocks      imuIntegrityJson, applyImuIntegrity, captureIntegrityJson, applyCaptureIntegrity
//   the card's data warning   dataWarningDetailFrom, insertDtlTopOutOfView, overallScoreFromAnalysis
//
// Application ring (src/Analysis): Vocabulary, the Rules' per-block serialisers and the Platform only.

#include <QJsonObject>
#include <QString>
#include <QVariantMap>

namespace pinpoint::analysis { struct SwingAnalysis; struct ImpactTrack2D; struct PoseTrack2D; }

namespace pinpoint {

struct ImuRefusionVerdict;        // IMU/imu_refusion_check.h — by pointer
struct CaptureIntegrityVerdict;   // Analysis/capture_integrity_check.h — same reason

// ── The swing.json "imuIntegrity" block ──────────────────────────────────────
//
// Two producers write this block — the live capture join (ShotProcessor) and the
// re-analysis write-back — so it is spelled ONCE here rather than inline at each.
// The block's fields are subtle enough that two hand-rolled copies would drift:
// `filter` describes the sources that WERE checked, not every IMU lane in the
// window, and `sourcesChecked` is the field that says how many that was.
QJsonObject imuIntegrityJson(const ImuRefusionVerdict &v);

// A pose track in the `analysis.pose2d` shape: { camera, keypointCount, frames,
// [decode], [cropRect], [smoothed], [adaptFallbacks], [synth] }. ONE builder for
// the face-on `pose2d` and the down-the-line `poseDtl` blocks, so every reader
// parses one shape: it forwards to the block's serialiser,
// poseTrackToAnalysisJson (Pose/pose_track_json.h). Times go through the one rule,
// windowTimeUs (absolute ≥ windowT0 made relative, relative passes through; 0 keeps the
// live domain). The caller skips an empty track — this writes what it is given.
QJsonObject poseTrackToJson(const analysis::PoseTrack2D &t, qint64 windowT0);

// ── One time base (refactor step 1.3a; information_model.md §7, IM-2) ────────────────────────
// A swing document's analysis is window time and says so: `analysis.timeBase: "window"`.
// analysisReadOriginUs is THE ONE PLACE a document without the key (written before step 1.3a)
// is guessed: 0 for a stamped document (read as written), else its clock.t0_us, through which
// the one rule (windowTimeUs, swing_analysis.h) takes an absolute value to window time and
// leaves a relative one alone. Every per-block typed reader takes that origin.
qint64 analysisReadOriginUs(const QJsonObject &root);

// The document's `analysis` block read back TYPED (TimeBase::Window), through the per-block
// readers and analysisReadOriginUs — an old absolute-time document and its rebased twin read to
// the same values. Reading never rewrites the document. Not read back (writer-only blocks):
// assessment, timings, bindings, clubDtl, club3d, skeleton3d, addressMarks.
analysis::SwingAnalysis analysisFromDocument(const QJsonObject &root);

// ── The one projection (refactor step 1.3b; audit H-01) ──────────────────────────────────────────
// The QML map a shot's analysis is shown from — ShotListModel's analysisDetail role, ShotReplay's
// analysisDetail, ShotProcessor's replayAnalysisDetail — built from the DISK FORM of the analysis
// block, so a live, a replayed and a reloaded shot read one map, key for key. Window time: `originUs`
// is analysisReadOriginUs(root), through which every instant goes by windowTimeUs (a stamped
// document is copied as written). Keys: tier, overall, series (= analysis.metrics), phases, the
// score's siblings (pattern, blended, resemblance, interval, perRegion, perPhase), segmentation,
// pose2d, club, ball, impact, bindings, timings, kinematicSequence, gatesVersion + gates,
// addressMarks, and `dtl` (dtl_overlay_payload.h) — each present when its block is.
QVariantMap analysisDetailFor(const QJsonObject &analysis, qint64 originUs);
// The same from a document root; empty when it has no `analysis` block.
QVariantMap analysisDetailForDocument(const QJsonObject &root);
// A live shot's map: its in-memory analysis composed into the disk form the document gets
// (`windowT0Us` = the capture window's start on the analysis' clock; `manifest` names the DTL stream
// and carries the integrity blocks the whole-shot gate records come from), then the one projection.
// Equal to the reloaded document's map: every pose track is written (no setting drops one).
QVariantMap liveAnalysisDetail(const analysis::SwingAnalysis &a, qint64 windowT0Us, const QJsonObject &manifest);

// Patch a manifest that is about to be written back so its "imuIntegrity" block
// reflects THIS pass rather than whatever capture concluded.
//
// ⚠ nullptr REMOVES THE KEY, AND THAT IS THE WHOLE POINT. Before this existed the
// block was written once at capture and then rode through every re-analysis
// verbatim (the document write replaces only schema/review/analysis), so a verdict
// reached by a build that could not yet tell a host-fused lane from a wG3 became
// permanent — the ⚠ badge on eleven perfectly good 2026-08-18 wrist swings. A
// caller that could not establish the capture-time filter, or found no checkable
// lane, passes nullptr and the document then makes NO claim. "Not checkable" must
// never be persisted as "checked and passed".
void applyImuIntegrity(QJsonObject &manifest, const ImuRefusionVerdict *v);

// ── The swing.json "captureIntegrity" block ──────────────────────────────────
//
// Frame-timestamp holes in the camera lanes (capture_integrity_check.h): the
// 2026-08-18 s3 stall that lost ~80 frames after impact and left the user none
// the wiser — and, since issue #53, each lane's coverage of the capture window
// (missing at the start / end, frames before impact, per camera; additive keys,
// absent from older blocks). Same two producers, same lifecycle as imuIntegrity:
// nullptr or a verdict that checked no camera REMOVES the block, so a re-analysis
// can only ever replace or withdraw a claim, never inherit one.
QJsonObject captureIntegrityJson(const CaptureIntegrityVerdict &v);
void applyCaptureIntegrity(QJsonObject &manifest, const CaptureIntegrityVerdict *v);

// The per-shot DATA WARNING, read from both integrity blocks of a manifest. Empty
// when neither block warns. Otherwise { capture: bool, imu: bool, holes, framesLost,
// worstHoleMs, preImpact, postImpact, worstMaxDeg } plus, only when true, the short-clip
// facts { startsAfterImpact, lateStart + missingStartMs, earlyEnd + missingEndMs } (issue #53).
// A late start or early end alone carries those facts WITHOUT `capture`: a ⚠, not an exclusion
// — facts, not sentences, so the QML tooltip and the session ledger word it themselves.
// The one place the rule "which blocks constitute a warning" is spelled; readSwingJson
// and the live join both call it.
QVariantMap dataWarningDetailFrom(const QJsonObject &manifest);

// The swing's overall score out of a stored "analysis" block, in either shape it has
// been written: a bare int (pinpoint.analysis/2) or the ScoreBreakdown object whose
// "overall" it is (/3+, serializeScore). 0 when the block has no score.
// The one place that rule is spelled — every reader of a stored score calls it (the summary,
// the full reader, the replay and the data viewer's Properties row), so none can fall back
// to `score.toInt()` and read a /3 object as 0.
int overallScoreFromAnalysis(const QJsonObject &analysis);

// The down-the-line top-out-of-view fact (analysis.clubDtl.summary.topOutOfView)
// as the three dataWarningDetail keys — dtlTopOutOfView, dtlHandsFromTopPx,
// dtlClubPx (px, rounded) — spelled once so the on-disk read above and the live
// join (shot_processor.cpp, which has the track in memory, not the JSON) agree.
// Never sets `capture`/`imu`: it does not exclude the shot from the assessment.
void insertDtlTopOutOfView(QVariantMap &detail, double handsFromTopPx, double clubPx);

// THE CARD'S VIEW OF A CAPTURED SHOT (#379 step 15): its data warning and its analysis detail, from the header capture
// wrote (or would have written) and the analysis in hand. The header carries no analysis block, so the analysis's
// refused-club fact (clubRefused) and its down-the-line top-out-of-view fact are added from the analysis, under the keys
// the on-disk read gives them. No analysis: the header's data warning alone and no analysis detail. The one copy: the
// first document's write (Stores) and capture's card for a shot with no document both call it.
struct CardDetailOfCapture {
    QVariantMap dataWarningDetail;   // empty when nothing warns
    QVariantMap analysisDetail;      // window time; empty with no analysis
};
CardDetailOfCapture cardDetailOfCapture(const QJsonObject &manifest, const analysis::SwingAnalysis *a, qint64 windowT0Us);


namespace swingdoc_detail {

// swing_analysis_detail.cpp — the whole `analysis` block, composed from the per-block serialisers and
// stamped `timeBase: "window"`. A TimeBase::Clock analysis is taken to window time against windowT0
// (the document's clock.t0_us) through windowTimeUs; a TimeBase::Window one is written as it is.
// Called by SwingDocWriter::writeDocument (through analysisBlockFor), behind RecordingRepository.
QJsonObject serializeAnalysis(const analysis::SwingAnalysis &a, qint64 windowT0,
                              const QString &dtlAlias, const QString &dtlFile);

// swing_analysis_detail.cpp — the `analysis` block a document written from `manifest` carries: the DTL
// club block's stream named from the manifest's own streams[] (dtlStreamName), serializeAnalysis
// against `windowT0` (the window's start on the analysis' clock), and the whole-shot gate records
// re-derived from the manifest's integrity blocks (manifest_gates.h). Composed ONCE: writeDocument
// (swing_doc_writer.cpp) writes it, then applies what only a write has an input for (the "Save pose
// keypoints" rule, the carried launch monitor rows and their gate records); the live shot's detail is
// projected from it (liveAnalysisDetail, refactor step 1.3b).
QJsonObject analysisBlockFor(const analysis::SwingAnalysis &a, qint64 windowT0, const QJsonObject &manifest);

} // namespace swingdoc_detail

} // namespace pinpoint
