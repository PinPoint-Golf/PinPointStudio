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

// AthleteRepository — THE ONE DOOR TO THE ATHLETE'S RECORD (refactor step 2.3; build/refactor/step-2/
// BRIEF.md §4.5; governance/artefacts/information_model.md CLS-REPOSITORIES, FILE-ATH-01, SET-01, LC-ATHLETE).
// AthleteStore (src/Stores/athlete_store.h) implements it; the composition root (main.cpp) holds the one
// instance and hands it to AthleteController, so a caller names this interface and never the store.
//
//   list      every athlete of the library: each <library>/*/athlete.json, and each settings record
//             (SET-01) that has no athlete.json yet (until M1)
//   load      the instance it holds for that id (the identity map: one per AthleteId, DEC-52)
//   create    mints the AthleteId (v4); the folder is the sanitised name ONCE, with -2, -3 … when it is
//             taken (DEC-04, D4: DEC-151); writes athlete.json there at once (DEC-05)
//   save      the record, where it lives: athlete.json (under the folder's advisory lock, for that one
//             write: J-11), or the settings record of an athlete M1 has not moved yet
//   trash     the whole athlete folder to the recoverable trash (DEC-79); the caller (Athlete::remove)
//             has refused it while a session is InProgress (DEC-99). The folder stays when another
//             athlete resolves to it (only this athlete's record goes), and the delete is refused when
//             the folder's athlete.json names another athlete (J-30; AthleteRemoval)
//   readActivity  the picker's two derived figures (DEC-89), from the index, by a session reader of its
//             own: the one call that is SAFE FROM ANY THREAD
//
// A READ NEVER WRITES: list and load write nothing — not the standard bag a settings record lacks, not
// an athlete.json for an athlete created before step 2 (M1 does that).
//
// A WRITE THAT FAILS SAYS SO (DEC-126, DEC-140): every write returns WriteResult. A newer athlete.json
// (schema above this build's) is read-only; a folder held by another writer past the wait is Failed,
// with the holder named.
//
// INTERIM (IM-S2-4: DEC-160): until step 3 the writer's caller is AthleteController (the QML adapter).
//
// THE WRITE KEYS (write_keys.h; phase 3b): each write takes its writer's key: the Athlete's (its record, its trash, its
// tuning log, its copy; a new athlete and the Unassigned owner's record through Athlete::create and Athlete::unassigned),
// the AthleteDiagnostics' for its caches (FILE-ATH-02, 03). The census and its hand-over (holdUnheld) write nothing and take
// none. A store forwards the key it was handed and never makes one.
//
// Domain model ring (src/DomainModel): names no store type.

#include "athlete.h"
#include "session_repository.h"   // JsonFileRead
#include "../Vocabulary/Identity/identity.h"

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QStringList>
#include <QVector>

namespace pinpoint {

struct AthleteCreateResult {
    Athlete    *athlete = nullptr;   // owned by the repository; null when nothing was made
    WriteResult result;
    bool ok() const { return athlete && result.ok(); }
};

class AthleteRepository
{
public:
    virtual ~AthleteRepository() = default;

    virtual QList<AthleteId> list() = 0;
    // Null for an id list() does not know (and has not handed out before).
    virtual Athlete *load(const AthleteId &id) = 0;
    // `record.name` must not be blank.
    virtual AthleteCreateResult create(AthleteWriteKey, const AthleteRecord &record) = 0;
    virtual WriteResult save(AthleteWriteKey, Athlete &athlete, const AthleteRecord &record) = 0;
    virtual AthleteRemoval trash(AthleteWriteKey, const AthleteId &id) = 0;

    // THE UNASSIGNED OWNER (information_model.md §5.11, R-UNASSIGNED-1..5; DEC-198; J-66, J-67): the athlete a session
    // captured with no golfer chosen belongs to — its fixed id, its folder `<library>/(unassigned)`, an athlete.json
    // holding only its id and the name "Unassigned". HELD IN MEMORY while the library holds no record of it (a read never
    // writes): listed by list() once it holds a session — its own folder's, or a no-golfer one an older build left in
    // `unknown/` (held where it is). `create` true (capture's Start, a move): the record is written first if it is not
    // there yet. Null when it cannot be had (`*result` says why).
    virtual Athlete *unassigned(AthleteWriteKey, bool create, WriteResult *result = nullptr)
    {
        Q_UNUSED(create);
        if (result) *result = { WriteResult::Status::Failed, QStringLiteral("This library has no Unassigned owner.") };
        return nullptr;
    }

    // THE LIBRARY CENSUS (the owner's ruling, 30 Nov 2026: R-UNASSIGNED-4 widened; the shot-ownership plan's phase 5): the
    // session folders no golfer holds, for the Unassigned owner to hold where they are. In three steps, so the walk never
    // runs on the owner's thread and the top level is read once:
    //   censusInput()   OWNER THREAD, after list(): the top level as list() read it — each listed golfer's folder (an
    //                   athlete.json's, or a settings record's) and every other top-level folder (none, or an unreadable
    //                   athlete.json), never the trash, Unassigned's own folder or the no-golfer `unknown/` (held as before)
    //   census(input)   ANY THREAD, reads only: a session folder is one with a readable session.json, or swing folders
    //                   holding a document; it is unheld when it sits directly in the library root with its own session.json,
    //                   or one level inside a top-level folder that is not a golfer's when one of that folder's sessions
    //                   names a golfer, or in a golfer's folder while its session.json names someone else. Never deeper.
    //                   A session whose id a golfer's own folder holds (a copy) is logged and never handed back.
    //   holdUnheld(found)   OWNER THREAD: the Unassigned owner holds exactly these folders (listed by list() while it holds
    //                   any). A golfer listed again takes its own back at the next list().
    virtual LibraryCensusInput     censusInput() { return {}; }
    virtual QVector<UnheldSession> census(const LibraryCensusInput &input) const { Q_UNUSED(input); return {}; }
    virtual void                   holdUnheld(const QVector<UnheldSession> &found) { Q_UNUSED(found); }

    // Each session of `owner`'s SessionIndex with its day (SessionDate): what housekeeping's age and space rules read. Reads
    // only, keeps no state: SAFE FROM A WORKER THREAD.
    virtual QList<SessionDate> readSessionDates(const SessionOwner &owner) const { Q_UNUSED(owner); return {}; }

    // Reads only, keeps no state: safe from a worker thread.
    virtual AthleteActivity readActivity(const SessionOwner &owner) const = 0;
    // THE INDEX WITH ITS SUMMARIES (platform refactor P-3b; PR-21): every session of `owner`'s SessionIndex, each entry's
    // summary filled through SessionRepository::deferredSummary, by a session reader of its own (readActivity's rule: the
    // owner thread's identity map is untouched). Reads only, keeps no state: SAFE FROM A WORKER THREAD. The model
    // browser's gate count reads every athlete's this way, on its worker. Default: none (summary.read false throughout).
    virtual QList<SessionIndexEntry> readIndexWithSummaries(const SessionOwner &owner) const
    {
        (void)owner;
        return {};
    }

    // THE TUNING LOG's append (OBJ-TUNING-LOG, FILE-ATH-04: append-only, never rewritten; DEC-43): one line
    // added to `athlete`'s log under its folder's lock, for that one append (refactor step 3.4b-i: the
    // Athlete's own append, on EVT-06).
    virtual WriteResult appendTuningLine(AthleteWriteKey, const Athlete &athlete, const QByteArray &line) = 0;

    // THE ATHLETE LEVEL'S DERIVED CACHES (refactor step 3.7-f; IM FILE-ATH-02, FILE-ATH-03 — their rows name this
    // repository): tendencies.json and swing_themes.json (every club; a club scope's or shot filter's own file stays the
    // owner's too since Mark's J-50 answer, DEC-195). Read and written by their one writer, AthleteDiagnostics. A write
    // replaces the file whole (atomic); a read of a file that is not there is `exists` false. GUI thread.
    enum class Cache { Tendencies, Themes };
    // `keys`: a club scope's (and shot filter's) own swing_themes file (FILE-ATH-03's per-scope files; DEC-195), each
    // made file-safe by the caller (clubScopeFileKey); none: every club's.
    virtual JsonFileRead readCache(const Athlete &athlete, Cache which, const QStringList &keys = {}) = 0;
    virtual WriteResult  writeCache(AthleteDiagnosticsWriteKey, const Athlete &athlete, Cache which, const QJsonObject &root, const QStringList &keys = {}) = 0;

    // A TOOLS-ONLY COPY INTO A SCRATCH LIBRARY (the owner, 29 Nov 2026; parity_baseline): the athlete's record
    // (athlete.json) copied into `destAthleteFolder`, and with `allFiles` every other plain file directly in its folder
    // (its caches), each file's modification time kept. Refused into the library it came from, into a swing folder, or over
    // a file already there. The source is only read.
    virtual WriteResult copyRecordTo(AthleteWriteKey, const Athlete &athlete, const QString &destAthleteFolder, bool allFiles,
                                     QStringList *copied = nullptr)
    {
        Q_UNUSED(athlete); Q_UNUSED(destAthleteFolder); Q_UNUSED(allFiles); Q_UNUSED(copied);
        return { WriteResult::Status::Failed, QStringLiteral("This library cannot copy an athlete's record.") };
    }
};

} // namespace pinpoint
