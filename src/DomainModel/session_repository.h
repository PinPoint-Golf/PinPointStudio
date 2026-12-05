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

// SessionRepository — THE ONE DOOR TO A SESSION'S OWN FILES (refactor step 2.2; build/refactor/step-2/
// BRIEF.md §4.3, §4.4; governance/artefacts/information_model.md FILE-SESS-01, FILE-SESS-10, LC-SESSION,
// OBJ-SESSION-INDEX). SessionStore (src/Stores/session_store.h) implements it; the composition root
// (main.cpp) holds the one instance and hands it to the callers, so a caller names this interface and
// never the store.
//
//   start            mints the SessionId (v4, DEC-41), names and makes the folder (SwingPaths, SET-04)
//                    and writes the session file InProgress; first ends any other InProgress session
//                    of the athlete (one InProgress per athlete: DEC-78, DEC-73)
//   todaysSession    the session a resume would take: the athlete's latest session STARTED TODAY of
//                    the same type (MD-05: DEC-134 — today's "extend" rule)
//   resume           that session InProgress again, with the same SessionId (DEC-77); refused for any
//                    other; any other InProgress session of the athlete is ended first
//   end              Ended, with its end time — and nothing more: the empty-session discard (DEC-93) is
//                    Session::end's, which ends the session here and then asks Athlete::trashSession
//                    (DEC-143; refactor step 3.4a-ii). A library re-pointed mid-session (D7: DEC-154) is
//                    an end and a start, made by the capture service through the Session and its
//                    Athlete; a session's folder never changes during its life, so nothing relocates
//   enumerate        one typed entry per session folder of the athlete, without loading the session:
//                    identity, status, start and end times (MD-07: DEC-136); n-of-day by start time
//   deferredSummary  the entry's summary (P1, step 5.7a-P1): the swing roll-up, the size on disk, the lead work-on;
//                    the folder now, the read on any thread later
//   allocateSwing    the next swing number past the recorded high-water (DEC-91), its folder made
//   shots            the session's swings, as ShotRefs (the one swing_* listing is SwingPaths')
//   open, openFolder the identity map's record; openFolder is the translation of a foreign id (a
//                    path from a tool or a picker) into a SessionId, once, at the edge (DEC-90)
//   openSwingFolder  the same for a swing folder: its ShotRef (step 2.4)
//   swingFolder      a shot's folder (for RecordingRepository's and RecordingReader's adapters, which are
//                    keyed by ShotRef: step 2.4). THE ONE METHOD SAFE FROM ANY THREAD: it reads the folders
//                    the identity map publishes, so a worker writing a shot (the live join, re-analysis)
//                    resolves it without touching the map
//   archive, restore the whole session out of the library into its archive mirror and back (FILE-SESS-06,
//                    FILE-LIB-02; brief §4.12; step 2.6). Refused while the session file says InProgress
//                    (D11: DEC-158 — the session file's status is what keeps a second writer off a live
//                    session). The session's advisory lock is taken around EACH write into the library —
//                    one stub, one file put back, the marker — never across the run (J-11)
//   trash            the whole session folder to the recoverable trash (FILE-LIB-01), refused while its
//                    session file says InProgress; the identity map lets it go (step 2.6)
//   trashShot        one shot's swing folder to the same trash, its number kept as the high-water (step 3.4a;
//                    J-24), behind Session::trashShot
//   withdrawSwing    a dropped shot's swing folder removed while it is still empty, its number kept as the
//                    high-water (#396 step 90), behind Session::withdrawShot
//   readDiagnostics … writeWorkOns   the session's diagnostics files (FILE-SESS-02…05) by its id (step 3.4a;
//                    J-42): the folder-keyed SessionDiagnosticsFiles' reads and writes, for the session held
//                    under that id
//   readReport … reportStillsWriter   the session report's records (FILE-SESS-07, FILE-SESS-13) and its stills
//                    (FILE-SESS-09) by its id (refactor step 5.6a; DEC-201, J-66): behind the Session's report
//                    commands (Session::recordReportMake, recordReportSend, saveReport, migrateReport), and the reads
//                    of the session list and the archive's restamp
//
// THE IDENTITY MAP. One record per SessionId while held, on the owner thread (the GUI thread in the
// app; one thread in a tool). The open session's folder lives here and is never re-resolved per shot
// (E-01): capture asks for the folder of the session it writes into. Workers read only the folders it
// publishes (swingFolder; P8: "workers read immutable values out of them").
//
// A SESSION WITHOUT A SESSION FILE (every session before step 2's migration M2, a corpus or scratch
// copy) is read from its folder's name with D3's identity (SessionIdentity::fromLegacyFolder; DEC-150),
// in memory. A READ NEVER WRITES IT. Its first write — a resume — writes the file (origin "backfilled",
// saying what it read); writing the file for every old session is M2's (step 2.8).
//
// A WRITE THAT FAILS SAYS SO (DEC-126, DEC-140): every write returns WriteResult, and the caller
// surfaces a failure with the existing notifications. A newer session file (schema above this build's)
// is read-only: every write refuses it (WriteResult::Status::ReadOnly). A folder held by another
// writer's advisory lock (FolderLock, R-PERS-6) past the wait is Locked, with the holder named (J-22).
//
// ITS CALLERS (refactor step 3.4a): the Athlete and its Sessions (Athlete::startSession / resumeSession /
// trashSession, Session::end / addShot / trashShot: src/DomainModel/athlete.h, session.h), through which
// capture starts, resumes and ends its sessions and allocates every shot, the launch monitor's among them
// (run 3.4a-ii). INTERIM (IM-S2-4: DEC-160), still direct: capture's sessions that no Athlete holds (no
// golfer selected — the "unknown" folder — or a library re-pointed mid-session that does not list the golfer:
// ShotProcessor, NOTES-3.4a-ii N1); the Archiving tab and housekeeping (ArchiveController: archive, restore)
// and the drawer's delete (SessionReviewController: trash), from step 2.6, until steps 3.4b and 3.8.
//
// THE WRITE KEYS (write_keys.h; phase 3b): each write takes its writer's key: the Session's for its own files, its
// archive and restore; the Athlete's for start, resume and trash (LC-SESSION); the SessionDiagnostics' for diagnostics.json
// and work_ons.json (FILE-SESS-03, 05). A store forwards the key it was handed and never makes one.
//
// Domain model ring (src/DomainModel): names no store type.

#include "recording_repository.h"   // WriteResult (step 1's type); write_keys.h (phase 3b)
#include "report_record.h"          // ReportRead, ReportInput, ReportRecord, ReportStillWriter (step 5.6a)
#include "session_identity.h"
#include "session_input.h"          // SessionInput (FILE-SESS-02)
#include "session_roll_up.h"        // SessionIndexSummary: the entry's summary (refactor step 5.7a-P1)
#include "../Vocabulary/Identity/identity.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

namespace pinpoint {

// OBJ-SESSION-STATUS (FILE-SESS-01). A session without a session file is Ended: nothing is in
// progress in it.
enum class SessionStatus { InProgress, Ended };

// Whose sessions, and where they are found. UNTIL STEP 2.3 the athlete's folder is today's derivation
// — the library, then the athlete's name sanitised (the uuid when there is no name) — made in ONE
// place, the store; 2.3's Athlete::folder() replaces `name` and `libraryRoot`.
// A SESSION FOLDER NO GOLFER HOLDS (the owner's ruling, 30 Nov 2026: R-UNASSIGNED-4 widened; the shot-ownership plan's
// phase 5), found by the library census (AthleteRepository::census) and held by the Unassigned owner WHERE IT IS: holding it
// writes nothing, and its session file keeps naming its own golfer. `names`: the golfer its session file names (null: none,
// or it has no session file). `legacyOwner`: for a session with no session file (older than step 2), the athlete its id is
// derived from, as its golfer would derive it — its folder's athlete.json, else the athlete its swings record; null when
// none can be named, and it is then held read-only (an id guessed from Unassigned's is never written into it).
struct UnheldSession {
    QString   folder;
    AthleteId names;
    AthleteId legacyOwner;
    SessionId id;            // as the index holds it: its session file's, or D3's from `legacyOwner` (else the Unassigned owner's)
};

struct SessionOwner {
    AthleteId athlete;        // null only when no athlete is selected (the folder is then "unknown")
    QString   name;           // as typed
    QString   libraryRoot;    // SET-03, athleteLibraryPath; empty = the app-data fallback
    // The Unassigned owner's only: the session folders no golfer holds (the census's), listed with its own.
    QVector<UnheldSession> unheld;
};

// THE LIBRARY CENSUS'S INPUT (AthleteRepository::censusInput): the library's top level as list() read it.
struct LibraryCensusInput {
    QString                           libraryRoot;
    QList<QPair<QString, AthleteId>>  golferFolders;   // each listed golfer's folder (athlete.json's, or a settings record's)
    QStringList                       otherFolders;    // every other top-level folder (no athlete.json, or an unreadable one)
};

// A SESSION'S DAY, FOR HOUSEKEEPING'S AGE AND SPACE RULES (AthleteRepository::readSessionDates; the shot-ownership plan's
// phase 5): its folder, its day's start (SessionIdentity's), else its folder's modification time, and its archive marker.
struct SessionDate {
    SessionId id;
    QString   folder;
    qint64    dateMs   = 0;
    bool      archived = false;
};

// OBJ-SESSION-INDEX's entry (MD-07: DEC-136): what a list of sessions needs, read without loading the
// session. Its summary (proposal P1: the Solution Architect, 23 Nov 2026) is the swing roll-up, the size on disk and the
// lead work-on (session_roll_up.h), filled by deferredSummary below, not by enumerate.
struct SessionIndexEntry {
    SessionIdentity identity;      // id, folder (cleaned), start, local day, type, n-of-day
    QString         folder;        // absolute, spelled as composed (the path handed to capture)
    AthleteId       athlete;       // the session file's athleteId; for a legacy folder, the owner's
    SessionStatus   status = SessionStatus::Ended;
    QDateTime       startedAtUtc;  // invalid for a legacy folder (its day is its name's)
    QDateTime       endedAtUtc;    // invalid while InProgress, and when the end is not known (a session
                                   // ended by the athlete's next start after a crash, none of whose swings
                                   // records a capture time)
    bool            endInferred = false;   // endedAtUtc was INFERRED, not observed: the latest swing's capture
                                           // end, for a session ended by the next start after a crash, or
                                           // backfilled by migration M2 (J-18: Mark, 15 Nov 2026; FILE-SESS-01)
    bool            hasSessionFile = false;   // false: read from its name (D3), never written by a read
    bool            readOnly = false;         // a newer build's session file: every write refuses it
    QString         readOnlyWhy;              // why, when it is read-only for another reason (phase 5: a session no
                                              // golfer holds whose golfer cannot be named); empty: a newer build's
    bool            archived = false;         // its archive marker (archived.json, FILE-SESS-06) is there:
                                              // the library holds its stubs, the archive the rest (step 2.6)
    SessionIndexSummary summary;              // P1: the swing roll-up, the size on disk, the lead work-on. NOT filled by
                                              // enumerate (summary.read false): reading every swing and walking every file
                                              // is too slow for each index read on the owner thread. deferredSummary fills
                                              // it, off that thread; the one session list keeps it, read again on the
                                              // events it follows (Gui/session/session_list_presenter.h)

    SessionId id() const { return identity.id(); }
};

struct SessionStartResult {
    SessionId   id;       // null when nothing started
    QString     folder;   // as SessionIndexEntry::folder
    WriteResult result;
    bool ok() const { return !id.isNull() && result.ok(); }
};

// A swing number issued, and its folder made.
struct SwingAllocation {
    ShotRef     shot;                // the session and the swing number
    QString     swingFolder;         // absolute, created; empty on failure
    QString     swingName;           // "swing_0007"
    QString     sessionFolderName;   // the session folder's name: provenance only, never a key
    WriteResult result;
    bool ok() const { return !shot.isNull() && !swingFolder.isEmpty() && result.ok(); }
};

// THE ARCHIVE (FILE-SESS-06, FILE-LIB-02; brief §4.12; step 2.6). What is asked for, and what happened.
struct SessionArchiveOptions {
    QString archiveRoot;      // SET-13: the session is mirrored at <archiveRoot>/<athlete folder>/<session folder>
    bool    keepRaw = true;   // SET-14: false leaves the raw sensor frames out of the archive AND the library —
                              // a permanent delete of raw frames (DEC-137); never the default
};

struct SessionArchiveResult {
    bool                ok = false;   // a member, not a function: session_report_io.h's keepCurrent reads it
    WriteResult::Status status = WriteResult::Status::Failed;   // Written when ok; else Failed, ReadOnly or
                                                                // Locked (the session lock held past the wait)
    QString error;                    // why, for the user, when !ok
    QString archivePath;              // the mirror folder
    int     swings      = 0;
    int     members     = 0;          // files copied
    qint64  bytesPacked = 0;          // written into the archive
    qint64  bytesFreed  = 0;          // removed from the library (archive) / put back (restore)
    // An archive's swing folders LEFT UNTOUCHED in the library, for want of their Shot's commands (ShotArchiveCommands: the
    // archiver writes into a swing only through its Shot; the shot-ownership plan's phase 5) — a swing_* folder with no
    // number among them. Not copied, not thinned. Their folder names.
    QStringList leftUntouched;
    // A restore's swings NOT PUT BACK because the library no longer has them (trashed since they were archived): the
    // golfer's delete stands; their copies stay in the archive exactly as they are. Their folder names.
    QStringList notPutBack;
    // A restore's swings whose library document cannot be read (a torn file, a damaged share): never overwritten — kept as
    // it is for someone to look at — and never counted as restored; the session stays archived (the marker kept), so
    // nothing is lost. Their folder names; `error` says why.
    QStringList unreadable;
};

// done / total in files, between files (never during one); return false to stop. An archive stopped before
// its copies are all made and proven leaves the library untouched; a restore stopped part-way stays marked
// archived, and restoring again finishes it.
using SessionArchiveProgress = std::function<bool(int done, int total)>;

// AN ARCHIVE THAT RUNS OFF ITS OWNER'S THREAD (refactor step 3.8; R-CON-3): the repository checks the session on its owner
// thread and hands back `run`, a job that touches no domain object and no shared repository state — it archives the
// session's folder through a repository of its own (SessionArchiveRun, as the Archiving tab's jobs do: step 2.4's J4), so
// it is safe on a worker. Empty `run`: refused, and `refused` says why. The result is posted back to the owner, which tells
// the repository (archiveLanded) and emits EVT-18 (Session::archiveLanded).
struct SessionArchiveJob {
    SessionArchiveResult                                                refused;
    std::function<SessionArchiveResult(const SessionArchiveProgress &)> run;
    explicit operator bool() const { return bool(run); }
};

// ── A SESSION'S DIAGNOSTICS FILES, AS READ (FILE-SESS-02…05; refactor step 2.5, moved here in 3.4a for
//    J-42's id-keyed methods below). The rules for each: src/Stores/session_diagnostics_files.h. ──────────

// diagnostics.json as read: the cache half, and the older shape's golfer keys kept apart.
struct DiagnosticsEnvelope {
    int         schemaVersion = 0;   // the envelope's own version (kEnvelopeVersion), not the ledger's
    QJsonObject session;             // the session block (stage, shot count, the swing folders, the stamps)
    QJsonObject ledger;              // diagnostic_ledger.h's object, nested, with ITS schemaVersion
    QJsonObject legacyGolferInput;   // the older shape's golfer keys, verbatim (legacyGolferKeys())
    QJsonObject other;               // any other top-level key this build does not know: kept on rewrite
};

struct DiagnosticsRead {
    enum class State {
        Missing,      // no file: nothing reduced yet (or the cache was deleted)
        Read,         // parsed and of this build's schema or older
        Newer,        // parsed, but a newer build's: read what can be read, write nothing (READ-ONLY)
        Unparseable,  // it opens but is not a JSON object: the file itself is bad (set it aside)
        Unopenable,   // it is there and cannot be opened: met at a bad moment (a share, a permission)
    };
    State               state = State::Missing;
    DiagnosticsEnvelope envelope;
    QString             error;     // why, for Unparseable / Unopenable / Newer
    bool exists() const { return state != State::Missing; }
    bool parsed() const { return state == State::Read || state == State::Newer; }
};

struct SessionInputRead {
    enum class State { Missing, Read, Newer, Unparseable };
    State        state = State::Missing;
    SessionInput input;            // each field present only when the file holds it
    QString      error;
    bool readOnly() const { return state == State::Newer || state == State::Unparseable; }
};

// A small JSON file read whole (club_baseline.json, work_ons.json).
// A file's size and modification time as a tools-only copy read it (SessionCopyOptions' sources), or as a later check
// re-reads it: what shows a source was left untouched.
struct FileStamp {
    QString path;
    bool    exists  = false;
    qint64  size    = 0;
    qint64  mtimeMs = 0;
};

// What a tools-only copy carries (copySessionTo; tone_ab's input trees, parity_baseline's whole sessions).
struct SessionCopyOptions {
    QStringList shots;                         // the swing folders' names to carry; empty: every shot
    bool        leaveOutRaw          = false;  // each stream's raw sidecar (the file its entry names, and <camera>.raw)
    bool        leaveOutBallBaseline = false;  // each stream's stored ball baseline (the file its entry names)
};

struct JsonFileRead {
    bool        exists = false;   // the file is there
    bool        ok = false;       // it opened and is a JSON object
    QJsonObject root;
    QString     error;
};

// A trunk calibration's raw recording written (writeTrunkCeremony): the result, the file's name in the session folder
// (FILE-SESS-11's, as the store spells it) and, when an earlier one was copied aside first, that copy's name.
struct TrunkCeremonyWrite {
    WriteResult result;
    QString     fileName;    // empty unless written
    QString     asideName;   // empty unless an earlier ceremony was copied aside
    bool ok() const { return result.ok(); }
};

class SessionRepository
{
public:
    virtual ~SessionRepository() = default;

    // `type` by name (DEC-88): "swing", "wrist", "grf", "coach", or "" for none. `namingPattern` is
    // SET-04 (sessionNamingPattern).
    virtual SessionStartResult start(AthleteWriteKey, const SessionOwner &owner, const QString &type,
                                     const QString &namingPattern) = 0;

    // The athlete's latest session started today, of `type`; null when there is none.
    virtual SessionId todaysSession(const SessionOwner &owner, const QString &type) = 0;
    // Refused (Failed) unless it was started today and is of `type`; ReadOnly for a newer file.
    virtual WriteResult resume(AthleteWriteKey, const SessionId &id, const QString &type) = 0;

    // Unchanged for a session that is not held or has no session file (nothing to end). Never discards:
    // the empty discard is Session::end's (DEC-143).
    virtual WriteResult end(SessionWriteKey, const SessionId &id) = 0;

    // The athlete's SessionIndex: every session in its folder but one whose session file names another athlete (that one
    // no golfer holds: the Unassigned owner's, phase 5); for the Unassigned owner also the no-golfer `unknown/` sessions
    // and the census's folders (SessionOwner::unheld), held where they are.
    virtual QList<SessionIndexEntry> enumerate(const SessionOwner &owner) = 0;
    // THE ENTRY'S SUMMARY (P1; refactor step 5.7a-P1): the read that fills SessionIndexEntry::summary — the swings' cheap
    // summaries folded (rollUpSwings), every file in the folder, and work-on 1 of the session's summary (FILE-SESS-05,
    // this build's rule only). The folder is taken now, on the owner thread; the read is made later, on any thread (it
    // touches no member: deferredReadWorkOns' pattern). A read never writes (no swing's summary sidecar is written).
    // Empty: the session is not held, or this repository has no summary read (summary.read stays false).
    virtual std::function<SessionIndexSummary()> deferredSummary(const SessionId &id) { (void)id; return {}; }

    virtual std::optional<SessionIndexEntry> open(const SessionId &id) const = 0;
    // A session folder's SessionId: its session file's, or D3's from `legacyAthlete` and its name
    // (null when it has no file and `legacyAthlete` is null, and null when the folder does not exist:
    // a trashed or missing folder is never held, so no Session is made for it). Reads only.
    virtual SessionId openFolder(const QString &folder, const AthleteId &legacyAthlete = {}) = 0;
    // A swing folder's ShotRef: its session's id and its swing number (SwingPaths reads the number; null
    // when the folder is not named as a swing). The session is the held one at that folder if there is
    // one (so a folder already listed keeps the id it was listed with), else openFolder's (null for a
    // session without a file when `legacyAthlete` is null). Reads only.
    virtual ShotRef openSwingFolder(const QString &swingFolder, const AthleteId &legacyAthlete = {}) = 0;

    virtual SwingAllocation allocateSwing(SessionWriteKey, const SessionId &id) = 0;
    // By swing number.
    virtual QList<ShotRef> shots(const SessionId &id) const = 0;
    // "" when the session is not held or the ref is null. Safe from any thread.
    virtual QString swingFolder(const ShotRef &shot) const = 0;
    // Whether the held session's folder is still on disk, whatever state its session file is in (a library that
    // has gone, a dropped share: false; not held: false). Reads only. Its one caller: the capture service's
    // library change (D7), which shows the golfer an old session's failed End only while the folder is still
    // there (DEC-140), and says nothing for a library that has gone (the expected case, DEC-73).
    virtual bool folderPresent(const SessionId &id) const = 0;

    // The archive (step 2.6). The session must be held (enumerate, open, openFolder). Refused while its
    // session file says InProgress, and for a newer build's session file (ReadOnly). Owner thread, like
    // every method but swingFolder: a worker that archives makes a repository of its own.
    // `shots`: its Shots' commands (ShotArchiveCommands, recording_repository.h; the shot-ownership plan's phase 5), the
    // only way the archive writes into a swing: the stub, the conversion before it, the review merged by a restore. Its
    // Session collects them (Session::archiveJob, restoreJob). With none at all the archive and the restore are refused.
    virtual SessionArchiveResult archive(SessionWriteKey, const SessionId &id, const SessionArchiveOptions &options,
                                         const ShotArchiveCommandSet &shots, const SessionArchiveProgress &progress = {}) = 0;
    virtual SessionArchiveResult restore(SessionWriteKey, const SessionId &id, const ShotArchiveCommandSet &shots,
                                         const SessionArchiveProgress &progress = {}) = 0;
    // The archive's two halves for an owner that must not block (refactor step 3.8; above): the check, on the owner
    // thread, refusing what `archive` refuses, and the job; then, back on the owner thread, the landing — the held
    // record reads the marker again. A repository that cannot archive off its thread refuses (the default).
    virtual SessionArchiveJob archiveJob(SessionWriteKey, const SessionId &id, const SessionArchiveOptions &options,
                                         const ShotArchiveCommandSet &shots)
    {
        Q_UNUSED(id);
        Q_UNUSED(options);
        Q_UNUSED(shots);
        SessionArchiveJob j;
        j.refused.error = QStringLiteral("Archiving is not available here.");
        return j;
    }
    virtual void archiveLanded(const SessionId &id) { Q_UNUSED(id); }
    // The restore's job, the same way (refactor step 5.6b: the Archiving tab's restore of a held session through its
    // Session, LC-SESSION's `restore`): the check on the owner thread, refusing what `restore` refuses, and a worker-safe
    // job; its landing is archiveLanded's (the held record reads the marker again). The default refuses.
    virtual SessionArchiveJob restoreJob(SessionWriteKey, const SessionId &id, const ShotArchiveCommandSet &shots)
    {
        Q_UNUSED(id);
        Q_UNUSED(shots);
        SessionArchiveJob j;
        j.refused.error = QStringLiteral("Restoring is not available here.");
        return j;
    }

    // The whole session folder to the recoverable trash (the OS trash, else the library's own:
    // FILE-LIB-01). Refused while its session file says InProgress (Failed) or another writer holds its
    // lock (Locked). `where`, when given, names where it went. The identity map lets the session go.
    virtual WriteResult trash(AthleteWriteKey, const SessionId &id, QString *where = nullptr) = 0;

    // THE MOVE TO ANOTHER ATHLETE (information_model.md §5.11, R-UNASSIGNED-4; DEC-198; J-67): the session's folder
    // renamed into `to`'s athlete folder, keeping its folder NAME and its SessionId (ID-SESSION is immutable); only
    // session.json's athleteId is rewritten (the swing headers keep what capture recorded: R-REC-1). Refused while it
    // is in progress (P3: never change the athlete under a running session), read-only, archived, locked, or when
    // `to`'s folder already holds a folder of that name. `newFolder`: where it now is. The identity map keeps it, at
    // its new folder.
    // A TOOLS-ONLY COPY INTO A SCRATCH LIBRARY (the owner, 29 Nov 2026; parity_baseline, tone_ab): the session's folder
    // copied into `destAthleteFolder`, its files' modification times kept: whole, or (`options`) only the named shots and
    // without the media parts it leaves out. Refused into the library it came from, into a swing folder, or over a
    // folder already there. `copied`: the copy's folder; `sources`: every source file of what it carried (those it left
    // out too), as it read them. The source is only read.
    virtual WriteResult copySessionTo(SessionWriteKey, const SessionId &id, const QString &destAthleteFolder,
                                      const SessionCopyOptions &options = {}, QString *copied = nullptr,
                                      QVector<FileStamp> *sources = nullptr)
    {
        Q_UNUSED(id); Q_UNUSED(destAthleteFolder); Q_UNUSED(options); Q_UNUSED(sources);
        if (copied) copied->clear();
        return { WriteResult::Status::Failed, QStringLiteral("This library cannot copy a session.") };
    }
    // The session's folder moved into `to`'s, only its session file's athleteId rewritten. Its folder name is kept; where
    // `to`'s folder already holds that name, it takes the next free "_NN" for its own base there (#205); a name with no
    // "_NN" is then refused. `newFolder` says where it went. Called only by the Session
    // (Session::moveTo, its Athlete's moveSessionTo: the shot-ownership plan's phase 5).
    virtual WriteResult moveToAthlete(SessionWriteKey, const SessionId &id, const SessionOwner &to, QString *newFolder = nullptr)
    {
        Q_UNUSED(id); Q_UNUSED(to);
        if (newFolder) newFolder->clear();
        return { WriteResult::Status::Failed, QStringLiteral("This library cannot move a session.") };
    }

    // ONE SHOT TO THE TRASH (refactor step 3.4a; J-24; behind Session::trashShot): its swing folder to the
    // recoverable trash (the OS trash, else the library's own: FILE-LIB-01; where it goes is unchanged, D11:
    // DEC-175), its number recorded first as the session's high-water (FILE-SESS-10), so it is never issued
    // again (DEC-91). Under the session's lock for that one write (Locked when another writer holds it).
    // Failed for a shot whose session is not held or whose folder is not there. `where` names where it went.
    virtual WriteResult trashShot(SessionWriteKey, const ShotRef &shot, QString *where = nullptr) = 0;

    // AN ALLOCATION WITHDRAWN (#396 step 90; LC-SHOT "allocation withdrawn"; behind Session::withdrawShot): a shot allocated
    // (at its pause, #425) and dropped before anything of it was written gives its swing folder back. The folder is removed
    // ONLY WHILE IT IS EMPTY (nothing in it, hidden files included): one that holds anything is kept and Failed names
    // it, so this can never take a saved file. Its number is recorded as the high-water first (best effort, as the
    // allocation's), so it is never issued again (DEC-91: gaps stay). Under the session's lock (Locked when another
    // writer holds it). Unchanged when the folder is already gone; Failed for a shot whose session is not held.
    virtual WriteResult withdrawSwing(SessionWriteKey, const ShotRef &shot) = 0;

    // ── THE SESSION'S DIAGNOSTICS FILES BY ITS ID (refactor step 3.4a; J-42) ─────────────────────────────
    // The same reads and writes as SessionDiagnosticsFiles' folder-keyed functions, with the same rules
    // (a newer file read-only, keys this build does not know kept, the session's lock for each write, an
    // atomic write), for the session held under `id`. A session that is not held: every read answers
    // empty (Missing / not there) with `error` saying so, every write Failed. Owner thread, like every
    // method but swingFolder. Their callers come with step 3.5 (SessionDiagnostics); until then the
    // folder-keyed functions stay the callers' door (IM-S2-4's interim).
    virtual DiagnosticsRead  readDiagnostics(const SessionId &id) = 0;
    virtual WriteResult      writeDiagnostics(SessionDiagnosticsWriteKey, const SessionId &id, const QJsonObject &session,
                                              const QJsonObject &ledger, const QJsonObject &legacyFallback,
                                              DiagnosticsRead::State *state = nullptr) = 0;
    virtual WriteResult      backupDiagnostics(SessionWriteKey, const SessionId &id, const QString &tag,
                                               QString *backupPath = nullptr) = 0;
    virtual WriteResult      setAsideDiagnostics(SessionDiagnosticsWriteKey, const SessionId &id, QString *asidePath = nullptr) = 0;
    virtual SessionInputRead readSessionInput(const SessionId &id) = 0;
    virtual WriteResult      writeSessionInput(SessionWriteKey, const SessionId &id, const SessionInput &input) = 0;
    virtual JsonFileRead     readClubBaseline(const SessionId &id) = 0;
    virtual WriteResult      writeClubBaseline(SessionWriteKey, const SessionId &id, const QJsonObject &root) = 0;
    virtual JsonFileRead     readWorkOns(const SessionId &id) = 0;
    virtual WriteResult      writeWorkOns(SessionDiagnosticsWriteKey, const SessionId &id, const QJsonObject &root) = 0;
    // ── THE SESSION REPORT'S RECORDS BY ITS ID (refactor step 5.6a; FILE-SESS-07, 09, 13; DEC-201, J-66) ──────────────
    // Their rules: src/Stores/session_report_io.h (a newer file read-only, the older report_meta.json read as the input
    // while report_input.json is missing, its source keys dropped only once report_input.json reads back, the session's
    // lock for each write, an atomic write). A session that is not held: the read answers empty, every write Failed.
    //   readReport           both files (reads only: a read never migrates)
    //   writeReportInput     FILE-SESS-13, whole — only by the Session's commands for the note, the options, the make
    //                        history and a send
    //   writeReportRecord    FILE-SESS-07, the derived facts (the PDF's SHA-256 and size read from the PDF it names);
    //                        never writes or deletes FILE-SESS-13. `removeReplacedPdf`: a make's, the previous PDF of
    //                        another name removed
    //   migrateReport        the older report_meta.json split (write 13, read it back, rewrite 07 derived only);
    //                        `migrated` says whether anything was written
    //   reportStillsFolder   FILE-SESS-09's folder for one make (`key`: its fingerprint), outside the library: pure path
    //   reportStillsWriter   a write of one still into that folder, for the renderer's workers (any thread)
    //   reportPrintTarget    where the print host writes a make's PDF, OUTSIDE the library (refactor step 5.6b): the
    //                        file's path in a folder of this session's own under the cache, the folder made; "" refused
    //   placeReportPdf       FILE-SESS-08 (refactor step 5.6b): the printed PDF moved into the session's report folder
    //                        as `pdfName`, atomically, under the session's lock; on any failure the PDF there is
    //                        untouched. The printed file is removed once it is in place
    virtual ReportRead  readReport(const SessionId &id) { Q_UNUSED(id); return {}; }
    virtual WriteResult writeReportInput(SessionWriteKey, const SessionId &id, const ReportInput &input)
    {
        Q_UNUSED(id); Q_UNUSED(input);
        return { WriteResult::Status::Failed, QStringLiteral("This library cannot save a report.") };
    }
    virtual WriteResult writeReportRecord(SessionWriteKey, const SessionId &id, const ReportRecord &record, bool removeReplacedPdf = false)
    {
        Q_UNUSED(id); Q_UNUSED(record); Q_UNUSED(removeReplacedPdf);
        return { WriteResult::Status::Failed, QStringLiteral("This library cannot save a report.") };
    }
    virtual WriteResult migrateReport(SessionWriteKey, const SessionId &id, bool *migrated = nullptr)
    {
        Q_UNUSED(id);
        if (migrated) *migrated = false;
        return { WriteResult::Status::Unchanged, {} };
    }
    virtual QString           reportStillsFolder(const SessionId &id, const QString &key) { Q_UNUSED(id); Q_UNUSED(key); return {}; }
    virtual ReportStillWriter reportStillsWriter(SessionWriteKey, const SessionId &id, const QString &key) { Q_UNUSED(id); Q_UNUSED(key); return {}; }
    virtual QString           reportPrintTarget(SessionWriteKey, const SessionId &id, const QString &pdfName) { Q_UNUSED(id); Q_UNUSED(pdfName); return {}; }
    virtual WriteResult       placeReportPdf(SessionWriteKey, const SessionId &id, const QString &printedPdf, const QString &pdfName)
    {
        Q_UNUSED(id); Q_UNUSED(printedPdf); Q_UNUSED(pdfName);
        return { WriteResult::Status::Failed, QStringLiteral("This library cannot save a report.") };
    }

    // THE TRUNK CALIBRATION'S RAW RECORDING (FILE-SESS-11, `trunk_ceremony.json`; platform refactor C-14, #380): the bytes
    // (format pinpoint.trunk_ceremony/1, made by its recorder) written into the session's folder, under the session's lock,
    // atomically. An earlier one in the folder (a resumed session's) is COPIED aside first, to the first free
    // `trunk_ceremony_<n>.json` (n ≥ 2); if that copy cannot be made, nothing is written and the earlier file is untouched
    // (#265: the earlier ceremony is never replaced unless it was kept). A failed write leaves the folder as it was. Owner
    // thread; synchronous, as every write here (the owner's ruling, 27 Nov 2026).
    virtual TrunkCeremonyWrite writeTrunkCeremony(SessionWriteKey, const SessionId &id, const QByteArray &bytes)
    {
        Q_UNUSED(id); Q_UNUSED(bytes);
        return { { WriteResult::Status::Failed, QStringLiteral("This library cannot save a calibration recording.") }, {}, {} };
    }
    // ITS READ (FILE-SESS-11; the tools: swinglab_run --trunk-calib-from; the shot-ownership plan's phase 3): the bytes of
    // the session's trunk_ceremony.json, or, with `fileName`, of one earlier one kept aside (trunk_ceremony_<n>.json, as
    // writeTrunkCeremony names them). Any other name is refused. Empty, *why set, when there is none. Reads only.
    virtual QByteArray readTrunkCeremony(const SessionId &id, const QString &fileName = {}, QString *why = nullptr)
    {
        Q_UNUSED(id); Q_UNUSED(fileName);
        if (why) *why = QStringLiteral("This library cannot read a calibration recording.");
        return {};
    }

    // THE SESSION SUMMARY'S READ, FOR ANOTHER THREAD (refactor 3.7-f, J-57: the athlete level reads its summaries on its
    // lane): resolved here, on the repository's thread, into a read any thread may run once. The default reads now and
    // hands the result over; a store whose reads are file reads (SessionStore) hands over the read itself.
    virtual std::function<JsonFileRead()> deferredReadWorkOns(const SessionId &id)
    {
        return [r = readWorkOns(id)] { return r; };
    }
};

} // namespace pinpoint
