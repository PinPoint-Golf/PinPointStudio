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

// THE VALUES A SHOT'S WRITES CARRY (#379 step 15; information_model.md R-REC-1, R-REC-2, FILE-SHOT-01, 03 to 06). Plain
// values, in a header of their own so that capture and the phone filer, which hand their Shot what they captured, name
// what they hand it without the repository it is written through (P11). recording_repository.h includes this header.
//
//   WriteResult                   what a write did
//   ShotTriggerFacts              what a shot carried at its trigger (its club, its session type, the rig)
//   DeviceOnlyMeta                a first document with no capture of its own (device-only, phone-only): the Shot's facts
//   StreamOrigin, StreamArrival   a phone clip's late part
//   CapturedMedia                 what capture hands its Shot for the first write: the frozen window and the job built
//                                 at the freeze, both opaque here (the stores read them)
//   MediaWritten                  what the video writer wrote (the shot's video files)
//   FirstDocument                 the first document's inputs: the window and the job (the sensor streams, the ball
//                                 tracks and the header are written from them), what the video writer wrote, the
//                                 analysis and the integrity verdicts
//   DocumentWritten               what the first document's write did, with the card's projection of it
//   WriteLater<R>                 where a write is made when it is not made now, and who hears it land
//
// Domain model ring (src/DomainModel): Qt value types, the Rig's and the Recording's vocabulary, the integrity rule's
// result type; no store type is named (SwingWindow and SwingExportJob are declared, never defined, here).

#include "../Vocabulary/Rig/rig_state.h"         // rig::RigReference, rig::DeviceKey
#include "../Analysis/recording_integrity.h"     // analysis::IntegrityVerdicts

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>

class QThreadPool;

namespace pinpoint::analysis { struct SwingAnalysis; }

namespace pinpoint {

class SwingWindow;       // Buffer/swing_window.h: the window frozen at the shot's freeze
struct SwingExportJob;   // Vocabulary/Recording/swing_export_job.h: every writer's facts, read from the devices at the freeze

// What a write did. ok() = the document is as asked (written, or already so).
struct WriteResult {
    enum class Status {
        Written,      // the document was rewritten (on a dry run: WOULD be)
        Unchanged,    // nothing to change; nothing written
        NoDocument,   // no document, or it could not be read: nothing written (the empty-document guard)
        ReadOnly,     // saved by a newer build: never rewritten by this one
        Failed,       // the arguments were refused, the shot could not be found, or the write failed
        Locked,       // another writer holds the folder's advisory lock (FolderLock, R-PERS-6) past the
                      // wait; nothing written. `error` names the holder (step 2.4: J-22)
    };
    Status  status = Status::Failed;
    QString error;   // why, for every status but Written / Unchanged

    bool ok() const      { return status == Status::Written || status == Status::Unchanged; }
    bool changed() const { return status == Status::Written; }
};


// WHAT A SHOT CARRIED AT ITS TRIGGER (#396 step 92): the club the golfer had declared and the session's type, as the
// capture service read them at the trigger and handed them to the allocation after the pause (Session::addShot; #425). Kept by the Shot, in memory, until its
// document records them: the device-only document a late reading writes takes them from here, never from the app's
// state when the reading lands (the shot owns its facts). sessionType is SessionController's type (-1: unknown).
// And THE RIG AS IT WAS AT THE TRIGGER (#379 step 15; rig_design.md §4.5): the whole rig state and its RigRef, read once
// when the shot was allocated, for a first document that has no window freeze of its own (a device-only or a phone-only
// shot): such a document lists no rig camera or sensor, so only its id, stateId and sinceUtc come from here. A camera
// shot's document takes its rig from the freeze instead (SwingExportJob::rig), with its device facts. Unknown: no Rig.
struct ShotTriggerFacts {
    QString            club;
    int                sessionType = -1;
    rig::RigReference  rig;
};

// Who a launch-monitor-only shot belongs to and where it sits: everything its document needs that
// the reading cannot supply. Its Shot writes it (Shot::completeCapture on a shot with no document: #396 step 92): the
// caller fills the wall clock; the Shot its kind, its golfer (its Session's athlete), its club and its session type
// (ShotTriggerFacts), all as bound at the trigger; the repository the shot's identity from its ShotRef and folder.
struct DeviceOnlyMeta {
    QString swingId;              // "swing_0007"
    int     swingIndex = 0;
    QString sessionId;            // the session FOLDER name, for the draw-from filter
    QString athleteName;
    QString athleteUuid;          // what a norm COHORT is resolved through
    // THE GOLFER'S HANDEDNESS (J-101; the owner, 28 Nov 2026: "critical to interpreting the LM data, so it should be in
    // the shot"): the athlete record's spelling, the shot's own golfer's (its Session's athlete, never the Unassigned
    // owner's), written as the header's athlete.handedness. Unset: not written, as before #396 step 92
    // (an older device-only document reads "" and the readers' existing rules apply; nothing is guessed).
    std::optional<QString> handedness;
    QString club;                 // the shot's club at its trigger (ShotTriggerFacts; the Shot fills it), not the device's code
    int     sessionType = -1;
    qint64  wallclockMs = 0;      // when the reading was taken
    // A STANDALONE shot: the launch monitor's own, in a folder it allocated, which no capture or
    // phone clip files into — so its kind is device-only for its whole life and the document records
    // it (`shotKind`, R-REC-8). False for the rescue path (a failed camera shot's folder, which a phone
    // clip may still join): no kind is recorded there, and the content rule reads it.
    bool    standalone = false;
    // THE RIG IT WAS MADE ON (#379 step 15): the Shot's, as at its trigger (ShotTriggerFacts::rig). The store writes the
    // `rig` block from it, Known with no rig camera or sensor (none of their data is in a device-only or phone-only
    // document). Unknown: no block, as before.
    rig::RigReference rig;
};

// ── completeCapture ──────────────────────────────────────────────────────────────────────────────
// Where a stream's bytes came from, when they came off a wire (CORE §8.5). PROVENANCE ONLY: nothing
// in src/Analysis may key on it.
struct StreamOrigin {
    // ⚠ THE TWO WORDS THAT ARE NOT THE SAME WORD.
    //   `transfer`     — THIS HOST's view of the exchange. Ours to assert.
    //   `completeness` — the OWNER's assertion about the Capture (CORE 5.14, I10), carried verbatim
    //                    and NEVER inferred from how many bytes turned up.
    QString transport;      // "ppcp"
    QString peerId;         // the MINTING peer — I34's first part
    QString sessionId;
    QString captureId;
    QString streamId;
    QString transfer;       // requested|arriving|complete|absent|timeout|failed
    QString completeness;   // complete|partial|absent — the owner's word
    QString absentReason;   // 7.3b, e.g. "outside_buffer"; only when absent
    QString committedAt;    // ISO-8601 UTC; empty until capture_committed went

    bool isEmpty() const { return transport.isEmpty() && captureId.isEmpty(); }
};

// The clock a phone clip's frame times run on (its own first frame, not the window's): StreamArrival::framesClock.
inline constexpr char kFramesClockClip[] = "clip";

// A phone clip's late part: its origin on the `streams[]` element `alias` (created when no element
// carries it), and, once the bytes landed, the file, its frame times and its frame rate.
struct StreamArrival {
    QString         alias;
    StreamOrigin    origin;
    QString         fileName;       // relative to the swing folder; empty = not landed (not written)
    QVector<qint64> frameTUs;       // per-frame µs; empty = not written
    double          playbackFps = 0.0;   // the FILE's rate; 0 = not written
    QString         framesClock;    // the clock frameTUs run on when not the window's ("clip")
};


// ── The first write (#379 step 15; R-REC-1) ──────────────────────────────────────────────────────────────────────
// WHAT CAPTURE HANDS ITS SHOT: the window frozen at the freeze (borrowed: capture keeps it alive until the Shot has
// delivered the write it was handed for) and the job built from the devices at that freeze (step 91). The Shot writes
// each part of the shot through the writer for that kind of data; capture writes nothing into the swing folder.
struct CapturedMedia {
    const SwingWindow                      *window = nullptr;
    std::shared_ptr<const SwingExportJob>   job;
    qint64                                  windowStartUs = 0;   // the window's bounds, on the ring clock
    qint64                                  windowEndUs   = 0;
};

// WHAT THE VIDEO WRITER WROTE (FILE-SHOT-03 to 05): each camera with frames is written on its own, so one that fails
// never takes another's video with it.
struct MediaWritten {
    bool                  ok = false;          // every camera with frames was written
    QString               error;               // the cameras that were not, and why ("" when ok)
    QJsonArray            videoStreams;        // the `streams[]` entry of each camera written
    QList<rig::DeviceKey> camerasWritten;      // and its rig key, beside it
    QString               thumbnailPath;       // absolute; "" when none was written
    qint64                thumbnailTUs = -1;   // the thumbnail's instant on the ring clock; -1: none
};

// THE FIRST DOCUMENT'S INPUTS. The store writes the sensor streams (every lane with samples) and the ball tracks from
// `capture`, the video entries from `media`, the header and its `rig` block from the job (every rig camera and sensor
// whose data went into the shot), then the integrity blocks and the analysis; the document last.
struct FirstDocument {
    CapturedMedia                                   capture;
    MediaWritten                                    media;
    std::shared_ptr<const analysis::SwingAnalysis>  analysis;   // null: no analysis
    // The integrity verdicts: run on the worker that writes the document (capture's rule over its frozen Recording;
    // it writes nothing). Null: none reached.
    std::function<analysis::IntegrityVerdicts()>    verdicts;
    // A DOCUMENT HANDED WHOLE, written as it is (a tool's fixture: post_shot_bench stands a corpus swing in for a
    // capture). Capture never hands one: it hands `capture` and `media`, and the store writes each part.
    QJsonObject                                     wholeDocument;
};

struct DocumentWritten {
    WriteResult  result;               // the document's write (a document already there is refused: R-REC-1)
    QJsonObject  manifest;             // the header as written, with its integrity blocks
    int          streams = 0;          // the `streams[]` entries it holds
    QVariantMap  dataWarningDetail;    // the card's data warning; empty when nothing warns
    QVariantMap  analysisDetail;       // the one projection of the analysis block it got (window time)
};

class Shot;
struct ShotPendingWrite;   // shot.cpp: one half of a Shot's first write, shared by the Shot and its worker

// A HALF OF A SHOT'S FIRST WRITE, WAITED FOR WHETHER OR NOT ITS Shot STILL EXISTS (#379 step 15). The worker borrows
// capture's window; capture must not free it before the worker has returned, and its Shot may already be gone (its
// Session deleted under the shot: trashed or moved). So capture keeps this handle on the write's own record, taken when
// it starts the half (Shot::captureWait), and a teardown waits on it. Waiting delivers nothing (as waitForCapture).
class CaptureWait {
public:
    // Blocks until the worker's part of the write is over, and hands back what it did. False: there was none.
    bool wait(MediaWritten *media = nullptr, DocumentWritten *document = nullptr) const;
    bool running() const;   // the worker has not finished
    void reset() { m_pending.reset(); }
private:
    friend class Shot;   // the one maker of a CaptureWait (Shot::captureWait)
    std::shared_ptr<ShotPendingWrite> m_pending;
};

// WHERE A WRITE IS MADE WHEN IT IS NOT MADE NOW: `pool` null makes it now, on the Shot's thread. Otherwise it runs on
// `pool`, and the Shot delivers it on its own thread once it has landed: `beforeLanding` first (if any), then what the
// Shot does with it (EVT-01 for a first document), then `done`. Each runs exactly once, from whichever comes first,
// the queued delivery or the caller's Shot::settleCapture(); `done` is called whether or not the Shot still exists.
template <typename Result>
struct WriteLater {
    QThreadPool                          *pool = nullptr;
    std::function<void()>                 beforeLanding;
    std::function<void(const Result &)>   done;
};

} // namespace pinpoint
