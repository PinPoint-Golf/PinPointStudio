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

// THE ONE HEADER WRITER of the swing document, and the `analysisContext` block's writer and
// reader (refactor step 1.2; governance/artefacts/information_model.md §2, IM-1; docs/reference/
// swing_json_schema.md).
//
// Before step 1.2 four builders wrote the top of a swing document and drifted: the exporter
// (no athlete.heightM, schema /1), the analysis-only manifest (heightM, "mirrors the exporter
// exactly"), the phone-clip placeholder (schema /1) and the device-only shot (session.id,
// window.startUs/endUs, its own blocks). Now every one of them fills a RecordingHeader and calls
// recordingHeaderJson(); the parts a caller does not know are left out, never invented.
//
//   schema           kSwingDocSchema — THE ONE SCHEMA CONSTANT ("pinpoint.swing/2"), read back by
//                    swingDocSchemaVersionOf(); a document newer than this build is read-only
//   shotKind         "captured" | "deviceOnly" — the shot kind (R-REC-8; DEC-44, DEC-87), written only
//                    where it is TRUE at creation (the kind never changes): the exporter's manifest
//                    with its streams (captured), the STANDALONE device-only shot (deviceOnly: its
//                    folder is its own, so no stream can join it). Not written where the shot could
//                    still become the other kind by content: the analysis-only shot, the phone-clip
//                    placeholder, and the device-only RESCUE of a failed camera shot's folder (a
//                    phone clip may still be filed into it). Those read by today's rule, as an older
//                    document does. Read back by readShotKind() (below)
//   swing            { index, id }
//   athlete          { name, uuid, handedness, heightM (when known) }
//   session          { dir }
//   clock            { t0_us, unit, wallclock }
//   window           { start_us, end_us }
//   thumbnail        { file, t_us }                 media: only beside the streams
//   capture          the capture facts (captureBlockJson for a camera / IMU shot)
//   analysisContext  the analysis context recorded (IM-1), schema-tagged
//   streams          the media streams (empty for an analysis-only or device-only shot)
//
// THE ANALYSIS CONTEXT ON DISK (IM-1, D2, D3; Mark 14 Nov 2026):
//
//   "analysisContext": {
//     "schema":  "pinpoint.analysisContext/1",
//     "athlete": { "handedness": "Right" | "Left" | "unknown", "heightM": 1.80 (0 = unknown),
//                  "clubSet": "men" | "women" | "junior" },
//     "club":    { "name": canonical id ("" = undeclared, never the stub), "lengthMm", "lengthKnown",
//                  "shaftType", "bandCentersMm", "hoselFromButtMm", "shaftLengthMm", "handsEndMm",
//                  "standardLengthMm", "lengthPrior": { "px", "varPx", "n" } (only when present) },
//     "bag":     { "<canonical id>": { the same seven geometry keys }, … }
//   }
//
// No sex, no date of birth, no age band: the cohort recorded is the club set (D3, IM-7).
//
// A DOCUMENT WITHOUT THE BLOCK (everything before step 1.2) gets the LEGACY context, built once in
// memory by readAnalysisContext() and never written back by reading:
//   handedness / heightM   athlete.handedness / athlete.heightM (0 when absent)
//   clubSet                athlete.sex / athlete.dob on the session's date, as today's re-analysis
//                          read them (no writer ever put them in a document, so in practice men's)
//   club                   capture.club: the TRIMMED name as stored, its geometry and prior
//   standardLengthMm       standardClub(the trimmed captured name, club set, height), set only when
//                          that name is a standard club (today's st.valid gate). The DECLARED club
//                          (review.club) is not folded in here: it reaches effectiveContext() as
//                          ClubReview::declared, which applies it exactly as today's re-analysis
//                          did (HANDOFF from 1.1's review).
//   bag                    empty (no bag was recorded)
//
// Adapters ring (src/Stores): JSON in and out, no file I/O.

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVariantMap>
#include <cstdint>
#include <optional>

#include "../Vocabulary/Recording/analysis_context.h"
#include "../Vocabulary/Recording/recording.h"      // recording::ShotKind
#include "../Analysis/effective_context.h"   // pinpoint::analysis::ClubReview
#include "../Vocabulary/Rig/rig_state.h"     // rig::RigReference (the rig block)

#include <QList>
#include <QStringList>

namespace pinpoint {

struct SwingExportJob;

// ── The one schema constant ───────────────────────────────────────────────────────────────────
inline constexpr int kSwingDocSchemaVersion = 2;
inline constexpr const char *kSwingDocSchema = "pinpoint.swing/2";
// The version a document says it is ("pinpoint.swing/<n>" → n); 0 when it says nothing readable.
int swingDocSchemaVersionOf(const QJsonObject &root);

// ── When a shot's capture ended (step 2.8b; J-18) ─────────────────────────────────────────────
// The end of the swing's captured window: its `clock.wallclock` (the window start, UTC) plus the window's
// length (`window.start_us` … `end_us`; a device-only shot has none, so its wallclock). Invalid when the
// document records no wallclock. THE rule for a session's INFERRED end — the latest of its swings' — used by
// the app when the next Start ends a session a crash left in progress, and by the step-2 migration M2 for a
// session older than step 2 (JUDGEMENT-ANSWERS.md, J-18; the session file marks it `endInferred`).
inline QDateTime captureEndUtcOf(const QJsonObject &root)
{
    const QDateTime start = QDateTime::fromString(
        root.value(QStringLiteral("clock")).toObject().value(QStringLiteral("wallclock")).toString(), Qt::ISODateWithMs);
    if (!start.isValid())
        return {};
    const QJsonObject w = root.value(QStringLiteral("window")).toObject();
    const qint64 a = qint64(w.contains(QStringLiteral("start_us")) ? w.value(QStringLiteral("start_us")).toDouble()
                                                                    : w.value(QStringLiteral("startUs")).toDouble());
    const qint64 b = qint64(w.contains(QStringLiteral("end_us")) ? w.value(QStringLiteral("end_us")).toDouble()
                                                                  : w.value(QStringLiteral("endUs")).toDouble());
    return start.toUTC().addMSecs(b > a ? (b - a) / 1000 : 0);
}

inline constexpr int kAnalysisContextSchemaVersion = 1;
inline constexpr const char *kAnalysisContextSchema = "pinpoint.analysisContext/1";

// ── The header ────────────────────────────────────────────────────────────────────────────────
// Every part a caller does not know stays unset and is not written.
struct RecordingHeader {
    struct Identity { QString id; int index = 0; };
    struct Athlete {
        QString name, uuid;
        std::optional<QString> handedness;   // the athlete record's spelling; unset = not written
        double heightM = 0.0;                 // written only when > 0
    };
    struct Clock { int64_t t0Us = 0; QDateTime wallclock; };
    struct Window { int64_t startUs = 0; int64_t endUs = 0; };
    struct Thumbnail { QString file; int64_t tUs = -1; };

    // The shot kind, set only by a caller for which it is true at creation and no later write can
    // make it false: the exporter with streams (Captured), writeDeviceOnlySwing for a standalone shot
    // (DeviceOnly; DeviceOnlyMeta::standalone). Unset = not written (see the file header):
    // recordingHeaderFor leaves it unset, so the analysis-only header has none; nor does a rescue.
    std::optional<recording::ShotKind> kind;
    std::optional<Identity>  swing;
    std::optional<Athlete>   athlete;
    std::optional<QString>   sessionDir;
    std::optional<Clock>     clock;
    std::optional<Window>    window;
    std::optional<Thumbnail> thumbnail;
    QJsonObject              capture;        // empty = not written
    std::optional<recording::AnalysisContext> analysisContext;
    // The rig block (#379 step 15): the rig the shot was captured with, as its writer narrowed it to the rig devices
    // whose data the document holds (rigReferenceOf). Unknown = not written.
    rig::RigReference        rig;
};

// THE header writer: the document's top-level blocks, in the order above, then the `rig` block, with `streams` last.
QJsonObject recordingHeaderJson(const RecordingHeader &header, const QJsonArray &streams);

// THE RIG BLOCK'S ENTRIES (#379 step 15; rig_design.md §4.5; the owner, 29 Nov 2026: "rig block should always be
// listed"): the whole rig state at the freeze (or the trigger), narrowed to exactly the rig cameras and sensor placements
// whose data went into the shot — `cameras` by their DeviceKey (persistedCameraKey), `placements` by
// PlacementKey::persisted(). Its id, stateId (the WHOLE state's digest) and sinceUtc are kept as they were. No enabled
// flag is read: a camera or sensor with no data in the shot has no entry, one with data always has. Unknown and None
// come back as they are. Pure.
rig::RigReference rigReferenceOf(const rig::RigReference &whole, const QList<rig::DeviceKey> &cameras,
                                 const QStringList &placements);

// WHAT A CAPTURED SHOT'S FIRST DOCUMENT HOLDS (#379 step 15): each writer's entries, as each wrote them.
struct CaptureStreams {
    QJsonArray            video;            // SwingVideoWriter: each written camera's entry
    QList<rig::DeviceKey> camerasWritten;   // …and its rig key
    QString               thumbnailFile;    // "thumb.jpg" when written; "" none
    int64_t               thumbnailTUs = -1;
    QJsonArray            sensors;          // SensorStreamWriter: each lane with samples
    QStringList           sensorSerials;    // …and its source serial (the job's imuPlacementBySerial key)
    QJsonArray            ballTracks;       // BallTrackWriter: the ball tracks and pose streams
};
// THE FIRST DOCUMENT'S HEADER of a captured shot (camera, sensors, or analysis alone): the one header writer over the job
// (recordingHeaderFor), with its thumbnail, its kind (captured, when it holds a stream), its `rig` block listing every rig
// camera and sensor whose data it holds (a camera by its video or its ball track; a sensor by its stream), and its
// streams: the video's, then the sensors', then the ball tracks'. `t0Us` / `durationUs`: the window's start and length.
QJsonObject captureHeaderJson(const SwingExportJob &job, int64_t t0Us, int64_t durationUs, const CaptureStreams &streams);

// The header of a camera / IMU shot, from the export job: what the exporter writes beside its
// streams and the analysis-only shot writes with none — the same header either way. `t0Us` and
// `durationUs` are the window's start (ring clock) and length; the wallclock is the job's anchor
// minus the duration (the window START).
RecordingHeader recordingHeaderFor(const SwingExportJob &job, int64_t t0Us, int64_t durationUs);

// The top-level "capture" block (session context + host provenance + capture.club, kept for
// provenance and older readers) from the export job's value fields.
QJsonObject captureBlockJson(const SwingExportJob &job);

// ── The analysis context: capture side ────────────────────────────────────────────────────────
// A bag record (AthleteController::clubsFor's per-club map: lengthMm, shaftType, bandCentersMm,
// hoselFromButtMm, shaftLengthMm, handsEndMm) → its geometry. lengthKnown = lengthMm > 0.
recording::ClubGeometry clubGeometryFromRecord(const QVariantMap &record);

// The context capture records with a shot: the export job's athlete and club (the club the session
// was on, its geometry and the length prior the live fuse used), the club set on `on` (the swing's
// date) from the athlete's sex and date of birth — used here and NOT recorded (IM-7) — and the bag
// (club id → record, canonicalised). The standard length is the captured club's for that set and
// height, 0 when it names no standard club.
recording::AnalysisContext captureAnalysisContext(const SwingExportJob &job, const QString &sex,
                                                  const QString &dobIso, const QDate &on,
                                                  const QVariantMap &bagRecords);

// ── The analysis context: on disk ─────────────────────────────────────────────────────────────
QJsonObject analysisContextJson(const recording::AnalysisContext &context);
// The block's fields (unknown keys ignored). The schema is checked by readAnalysisContext.
recording::AnalysisContext analysisContextFromJson(const QJsonObject &block);

// The context for a document with no block: built from its legacy fields (see the file header).
recording::AnalysisContext legacyAnalysisContext(const QJsonObject &root);

// THE STEP-1 BACKFILL (D4; DEC-34, a one-off migration: R-REC-1, R-PERS-7): the context a document
// with no block would have recorded had its capture written one — its legacy context, with the
// athlete facts that capture never wrote taken from the athlete's record:
//   heightM   the document's own athlete.heightM when it has one (recorded at capture), else the
//             record's `heightM` (0 = unknown, left unknown)
//   clubSet   the document's own athlete.sex / athlete.dob when it has either (as the legacy context
//             reads them), else the record's `sex` / `dobIso`, ON THE SWING'S DATE: the session's
//             (the first 10 characters of session.dir, as the legacy context reads it), else the
//             capture's wallclock date
//   club      the captured club as the legacy context reads it; its standard length again for the
//             club set and height above (standardLengthOf: 0 when it names no standard club)
//   bag       empty: the bag at capture was never recorded, and today's is not that one
// Pure: JSON in, value out. The writer is SwingDocWriter::recordBackfilledContext.
recording::AnalysisContext backfilledAnalysisContext(const QJsonObject &root, double heightM,
                                                     const QString &sex, const QString &dobIso);

struct AnalysisContextRead {
    recording::AnalysisContext context;
    bool    recorded = false;     // true = the document's own block; false = the legacy context
    // The document, or its block, is newer than this build understands: read what is known, write
    // nothing back (a re-analysis refuses, so the newer document is never overwritten).
    bool    readOnly = false;
    QString readOnlyReason;
};
// The one reader: the block when present (schema-checked), else the legacy context; the document's
// own schema checked against kSwingDocSchemaVersion.
AnalysisContextRead readAnalysisContext(const QJsonObject &root);

// ── The shot kind: on disk ────────────────────────────────────────────────────────────────────
// THE ONE CLASSIFICATION of a document's kind (R-REC-8; DEC-44, DEC-87), the repository's reader's
// (SwingStoreRecordingRepository::isDeviceOnly, the Recording loader):
//   `shotKind` recorded ("captured" / "deviceOnly")  → that kind (recorded = true)
//   no `shotKind` (every document before step 1.8), or a spelling this build does not know
//                                                     → today's rule, by content: device-only when
//                                                       `streams` is empty AND the document has a
//                                                       raw `launchMonitor` block; else captured
//                                                       (recorded = false)
// Reading never writes the kind back (R-REC-1: only an approved migration would). Pure: JSON in.
struct ShotKindRead {
    recording::ShotKind kind = recording::ShotKind::Captured;
    bool                recorded = false;   // true = the document's own `shotKind`
};
ShotKindRead readShotKind(const QJsonObject &root);

// ── The rig block: on disk (OBJ-RECORDING, FILE-SHOT-01; docs/design/rig_design.md §4.5) ─────────────────────────
// The Recording's rig reference (rig::RigReference): the optional top-level `rig` block, its own tag. Spelled
// (the owner, 28 Nov 2026, #379 step 14):
//
//   "rig": { "schema": "pinpoint.rigState/1", "state": "none" }
//   "rig": { "schema": "pinpoint.rigState/1", "state": "known",
//            "id": "<RigId>", "stateId": "<RigStateId, 64 hex>", "sinceUtc": "<ISO-8601 UTC, ms>" (when known),
//            "cameras": [ { "key": "<camera key: description|serial>", "perspective": <its integer code>,
//                           "mirrored": bool, "fixedInPlace": bool, "hittingArea": [x, y, w, h] (when held),
//                           "calibrations": [ <record> … ] } ],
//            "sensors": [ { "key": "<placement key: deviceId, deviceId#lowerArm or deviceId#palm>",
//                           "device": "<description|deviceId>", "role": "pelvis" | "thorax" | "leadUpperArm" |
//                           "leadForearm" | "leadHand" | "" (none), "calibration": <record> (when held) } ] }
//
//   <record>  rig.json's record with no `subject` (the entry's own key is the subject): "kind", "method",
//             "parameters", "uncertainty" (σ by name, or null: not known), "observedAtUtc" (or null), and
//             "evidence": { "sessionId", "fileName" } only when set. A camera record's parameters are numbers by
//             name; a sensorAlignment's are streams[].device's names: "role" (the five names above, "" none),
//             "alignA" / "mountM" [w, x, y, z] with "mountDeviationDeg" / "mountGravityErrorDeg" (all four, or
//             none when no A and M are known), and "calibrationSource" + "trunkSolve" when the trunk solve made A/M.
//
// READING. No block → Unknown (written before the Rig existed, or by a writer that does not know the rig; never
// backfilled). "none" → None. "known" → Known, as recorded: the stateId is never recomputed or checked against the
// entries, and the local Rig is never consulted (a RigId that is not this machine's is normal). UNKNOWN, AS A WHOLE,
// for a block this build cannot read: a tag other than pinpoint.rigState/1 (a newer one), a `state` it does not
// know, an id that is not one, or ANY entry or record it cannot read (a key, a role or a kind it does not know, a
// value of the wrong type, a mount check missing beside A and M) — never Known with an entry left out (the owner,
// 28 Nov 2026: never hide a reading). A member this build does not know is ignored, a perspective code it does not
// know is kept as its number, and an absent flag reads false. The block is NOT an analysis input, so none of this
// makes the document read-only (refusesWrite does not look at it), and every writer keeps it verbatim.
inline constexpr const char *kRigBlockSchema = "pinpoint.rigState/1";

struct RigReferenceRead {
    rig::RigReference reference;   // Unknown unless the block was read
    QString           whyUnknown;  // a block was there but cannot be read: why (for the log); "" otherwise
};
// The one reader. Pure: JSON in (the document's root), value out.
RigReferenceRead readRigReference(const QJsonObject &root);

// The block for a rig reference: {} for Unknown (no block is written). Its spelling is the reader's, above. The one
// header writer writes it (recordingHeaderJson, RecordingHeader::rig: #379 step 15).
QJsonObject rigReferenceJson(const rig::RigReference &reference);

// The shot's club facts beyond the captured club, as stored, for effectiveContext(): correction = review.clubOverride
// (the LM board's), declared = review.club (the popover's), device = capture.deviceClub (follow-club's, R-CLUB-1: its name
// and geometry, in capture.club's shape; refactor 6.2).
analysis::ClubReview clubReviewOf(const QJsonObject &root);

} // namespace pinpoint
