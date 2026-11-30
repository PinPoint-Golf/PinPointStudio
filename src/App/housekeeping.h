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

// Housekeeping — THE ONE APPLICATION SERVICE THAT ENDS THINGS FOR GOOD (refactor step 3.8; build/refactor/step-3/BRIEF.md
// §4.11; governance/artefacts/information_model.md §5.4, DEC-80, DEC-137, DEC-167, DEC-175, DEC-188). Application ring
// (src/App: DEC-11); it includes no repository.
//
//   purge(root, cutoff)   THE ONE PURGE (MD-08: DEC-80, DEC-137): every entry of the library's own trash (FILE-LIB-01)
//                 trashed before `cutoff` (invalid: every entry) deleted for good — sessions, swings and whole athletes
//                 alike. "Empty now" and the retention pass both call it. Carried out by the library's door
//                 (LibraryFiles::purgeTrash, which the composition root hands in: D18 (c), DEC-167). What the app moved to the OS trash is the
//                 OS's: the OS emptying it is a permanent delete OUTSIDE the app (today's trash behaviour kept: Mark,
//                 15 Nov 2026; DEC-175)
//   run(plan, owner)   the housekeeping pass, every part of it OFF until its setting is set, ON A WORKER: the trash
//                 past SET-10's retention (the purge); then, over the athletes' indexes (newest first; the Unassigned
//                 owner's included, after the library census: holdCensus), the sessions older than SET-11's days archived; then — while the library's volume has less free than
//                 SET-12 — the oldest sessions archived until it has; into SET-13, keeping raw frames per SET-14 (off: a
//                 permanent delete of raw frames, said by the setting's subtitle: DEC-137, J-48). Never archived: today's
//                 sessions (one may still be recording), the live one, one already archived, one in progress.
//                 HOW EACH IS ARCHIVED. Every session is archived through ITS Session, the app's one instance
//                 (DEC-190, LIVE-2), reached through the composition root's athlete callables (DEC-167) on `owner`'s thread
//                 (the GUI thread in the app: P8): Session::archiveJob there, the job (values only) here on the worker, and
//                 the result posted back to the Session, which emits EVT-18 (R-CON-3). A session folder no golfer holds is
//                 the Unassigned owner's (the library census, run first: the shot-ownership plan's phase 5), so there is no
//                 other path. One date order over the whole library, so SET-12's "oldest first" is the whole library's
//   holdCensus(owner)   THE LIBRARY CENSUS (AthleteRepository::census): the top level read on `owner`'s thread, the walk
//                 here, and the session folders no golfer holds handed to the Unassigned owner back there
//   libraryBytes(root)   the library's size for the settings page (DEC-188): every file under it, hidden ones included; -1
//                 when aborted part-way. librarySize() hands the same door out, to keep and call from any thread
//   trashContents, freeBytes, isArchiveLocation, canWrite, measureSwingSize   what the Archiving tab and the launch show,
//                 read through the same door (the tab and main.cpp read no library file themselves: phase 5, Q3)
//
// It keeps no state: a copy is the same service, so a worker job may carry one. In the app the pass and the purge run on
// the Archiving tab's worker (ArchiveController forwards to this).

#include "app.h"   // AthleteCallables; Athlete, Session (SessionArchiveOptions / Result / Job)
#include "../DomainModel/library_files.h"   // the library's own files (TrashPurge, TrashContents, SwingSizeSample)

#include <QDate>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

class QObject;

namespace pinpoint {

// The composition root's doors (D18 (c); DEC-167). `athletes` are the app's own callables, over its one athlete
// repository (listAthletes, loadAthlete, censusInput and holdUnheld on the athletes' thread only; census and
// readSessionDates on the worker). `library` is the library's own files (DomainModel/library_files.h: the trash, the size,
// the free space, the write probe, what a swing costs; the shot-ownership plan's phase 5, Q3), constructed by the
// composition root and outliving this service; safe from any thread, each call taking the library root it acts on
// (SET-03, read by the caller). Null: no purge, no size, nothing measured.
struct HousekeepingDoors {
    AthleteCallables    athletes;
    const LibraryFiles *library = nullptr;
};

class Housekeeping
{
public:
    explicit Housekeeping(HousekeepingDoors doors);

    // THE ONE PURGE (header).
    TrashPurge purge(const QString &libraryRoot, const QDateTime &cutoff = QDateTime()) const;

    // The library's size (DEC-188); -1 when `abort` stopped it, or with no door.
    qint64 libraryBytes(const QString &libraryRoot, const std::atomic_bool *abort = nullptr) const;
    using LibrarySizer = std::function<qint64(const QString &libraryRoot, const std::atomic_bool *abort)>;
    LibrarySizer librarySize() const;

    // WHAT THE ARCHIVING TAB SHOWS, read through the library's door (the tab words it, and reads no file itself): the
    // trash's entries and size; the free bytes on the library's volume (-1: unreadable); whether an archive location is a
    // folder here; whether the library can be written (the launch's probe; nothing of it stays); and what a swing costs
    // here — the mean of the most recent `swings` swings, `sessionFolders` walked in the order given (newest first). Any
    // thread; with no door, nothing (0, -1 or false).
    TrashContents   trashContents(const QString &libraryRoot) const;
    qint64          freeBytes(const QString &libraryRoot) const;
    bool            isArchiveLocation(const QString &path) const;
    bool            canWrite(const QString &libraryRoot) const;
    SwingSizeSample measureSwingSize(const QStringList &sessionFolders, int swings = 30) const;

    // The pass's settings, read by the caller (SET-10…SET-14) and the facts of the moment.
    struct Plan {
        QString   libraryRoot;            // SET-03
        int       trashRetentionDays = 0; // SET-10: 0 = never purged by age
        int       archiveAfterDays   = 0; // SET-11: 0 = never archived by age
        int       archiveFloorGb     = 0; // SET-12: 0 = never archived for space
        QString   archiveLocation;        // SET-13: an existing folder (the caller checks), else nothing is archived
        bool      keepRaw = true;         // SET-14
        QString   liveFolder;             // the running session's folder (cleaned), never archived; empty when none
        QDate     today;                  // invalid: QDate::currentDate()
        QDateTime now;                    // invalid: QDateTime::currentDateTime()
        std::function<qint64()> freeBytes;   // the library volume's bytes available now (SET-12's rule)
        // The report's fingerprint now (SessionReportModel::fingerprintFunction), so a report current before a
        // session's archive stays current: given to its Session's archiveJob, whose landing re-stamps it (S-D6; refactor
        // 5.6b, option a).
        ReportFingerprintFn     keepReport;

        bool canArchive() const { return !libraryRoot.isEmpty() && !archiveLocation.isEmpty()
                                         && (archiveAfterDays > 0 || archiveFloorGb > 0); }
        // Nothing switched on: the pass does nothing at all (not even a status line).
        bool anythingOn() const { return !libraryRoot.isEmpty() && (trashRetentionDays > 0 || canArchive()); }
    };

    struct Report {
        int         trashRemoved   = 0;   // purged past the retention
        int         trashFailed    = 0;
        int         archived       = 0;   // by age and for space together
        int         archiveFailed  = 0;   // refused or failed (logged, as today)
        int         inProgress     = 0;   // left alone: still in progress (a crash may have left one)
        bool        stopped        = false;   // `abort` ended it early
        QStringList why;                  // one line per failure
    };

    // ONE SESSION ARCHIVED OR RESTORED BY HAND (the Archiving tab; refactor step 5.6b): as the pass archives one — through
    // its Session (Session::archiveJob or restoreJob on `owner`'s thread, the job on the caller's thread with `progress`,
    // the result landed on the Session: EVT-18 for an archive), a report current before it kept current by that Session's
    // own command (`keepReport`, S-D6). A folder no golfer holds is the Unassigned owner's (holdCensus: the phase 5 rule); a
    // folder no Athlete holds at all is refused, nothing moved. Call it off `owner`'s thread (a worker), or on it (a tool, a
    // test: every step in line).
    SessionArchiveResult archiveSession(const QString &folder, const SessionArchiveOptions &options, QObject *owner,
                                        const std::atomic_bool *abort, const SessionArchiveProgress &progress,
                                        const ReportFingerprintFn &keepReport) const;
    SessionArchiveResult restoreSession(const QString &folder, QObject *owner, const std::atomic_bool *abort,
                                        const SessionArchiveProgress &progress, const ReportFingerprintFn &keepReport) const;

    // THE LIBRARY CENSUS (header), from the caller's thread (a worker), the athletes reached on `owner`'s. False: stopped,
    // or no census door.
    bool holdCensus(QObject *owner, const std::atomic_bool *abort = nullptr) const;

    // The pass (header). `owner`: an object on the athletes' thread (the GUI thread in the app), through which the pass
    // reaches the Athletes and their Sessions; the pass waits for each such step, giving up when `abort` is set. Called on
    // `owner`'s own thread (a tool, a test), every step runs in line. `abort` is asked between sessions.
    Report run(const Plan &plan, QObject *owner, const std::atomic_bool *abort = nullptr) const;

private:
    SessionArchiveResult oneSession(const QString &folder, QObject *owner, const std::atomic_bool *abort,
                                    const SessionArchiveProgress &progress,
                                    const std::function<SessionArchiveJob(Session *)> &ask, bool restore) const;

    HousekeepingDoors m_doors;
};

} // namespace pinpoint
