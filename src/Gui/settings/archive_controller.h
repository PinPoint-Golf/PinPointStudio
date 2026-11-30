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

// ArchiveController — the Archiving settings tab (swing_storage_impl.md, Phase 2 stage 6).
//
//   · the library's sessions, with their size and whether they are archived: every library athlete's rows of the one
//     session list (SessionListPresenter, refactor step 5.7a, R-QML-6: a view over each Athlete's SessionIndex), rebuilt
//     when it changes, so an archive, a restore, a trash or a move made anywhere shows here at once;
//   · archive / restore one session — through its Session (Housekeeping::archiveSession / restoreSession: Session::
//     archiveJob or restoreJob on this thread, the job on the worker, the result landed back on the Session; refactor
//     5.6b); a session no golfer holds is the Unassigned owner's (the library census, asked when the tab is shown: the
//     shot-ownership plan's phase 5), so every row has a Session;
//   · space: the free space as HOURS of capture at the swing size THIS library actually records
//     (measured over its most recent swings, not assumed);
//   · housekeeping at startup and "Empty now" FORWARD TO HOUSEKEEPING (refactor step 3.8; src/App/housekeeping.h, the
//     one application service that ends things for good: DEC-80, DEC-137), which the composition root hands in
//     (setHousekeeping). Every piece of the pass is OFF until the user sets it: empty the library's .pinpoint-trash of
//     entries older than N days; archive sessions older than N days; archive the oldest sessions while free space is
//     below a floor — each through its Session (the app's instance, Session::archiveJob on this thread, the job on the
//     worker, the result posted back: EVT-18), the Unassigned owner's for a session no golfer holds (the census runs
//     first: the shot-ownership plan's phase 5). The trash is emptied by ONE purge
//     (Housekeeping::purge), for "Empty now" and the retention pass alike. This controller reads the settings, runs
//     the pass on its worker and words the outcome; it decides nothing.
//
// Every file operation runs on a worker thread, one at a time.

#include "../../App/housekeeping.h"
#include "../../Vocabulary/Identity/identity.h"

#include <QFutureWatcher>
#include <QObject>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <functional>
#include <memory>

class AppSettings;
namespace pinpoint { class SessionListPresenter; }

class ArchiveController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList sessions     READ sessions     NOTIFY changed)
    Q_PROPERTY(bool         busy         READ busy         NOTIFY changed)
    Q_PROPERTY(QString      status       READ status       NOTIFY changed)
    Q_PROPERTY(double       progress     READ progress     NOTIFY changed)   // 0..1 of the operation in hand
    Q_PROPERTY(double       freeBytes    READ freeBytes    NOTIFY changed)
    Q_PROPERTY(double       swingBytes   READ swingBytes   NOTIFY changed)   // measured mean; 0 = unknown
    Q_PROPERTY(int          swingsMeasured READ swingsMeasured NOTIFY changed)
    Q_PROPERTY(double       hoursLeft    READ hoursLeft    NOTIFY changed)   // at one swing a minute; -1 = unknown
    Q_PROPERTY(double       trashBytes   READ trashBytes   NOTIFY changed)
    Q_PROPERTY(int          trashEntries READ trashEntries NOTIFY changed)

public:
    explicit ArchiveController(AppSettings *settings, QObject *parent = nullptr);
    ~ArchiveController() override;

    QVariantList sessions() const { return m_sessions; }
    bool    busy()      const { return m_busy; }
    QString status()    const { return m_status; }
    double  progress()  const { return m_progress; }
    double  freeBytes() const { return m_freeBytes; }
    double  swingBytes() const { return m_swingBytes; }
    int     swingsMeasured() const { return m_swingsMeasured; }
    double  hoursLeft() const;
    double  trashBytes() const { return m_trashBytes; }
    int     trashEntries() const { return m_trashEntries; }

    Q_INVOKABLE void refresh();                          // the sessions read again, and the space and trash
    // False when it did not start: the live session (refused, logged), or a job already running.
    Q_INVOKABLE bool archiveSession(const QString &sessionDir);
    Q_INVOKABLE void restoreSession(const QString &sessionDir);
    Q_INVOKABLE void emptyTrash();                       // everything in the library trash, now
    Q_INVOKABLE void cancel();                           // stop between files
    // At quit, before the composition root's other locals go (refactor step 3.8): a running job is asked to stop and
    // waited for, so the housekeeping pass never reaches an Athlete after the athlete repository is gone.
    void stopJobs();
    // The startup pass: trash retention, then archive-by-age, then archive-below-floor. Each is a
    // no-op while its setting is 0 / no archive location is set.
    Q_INVOKABLE void runHousekeeping();

    // Housekeeping (step 3.8): the composition root's, which outlives this controller. Without it, "Empty now" and the
    // startup pass do nothing (logged).
    void setHousekeeping(const pinpoint::Housekeeping *housekeeping) { m_housekeeping = housekeeping; }
    // The running session's folder (main.cpp's, as the session list is told it); empty when none.
    // Archiving it is refused, by hand or by housekeeping.
    void setLiveSessionDir(const QString &dir);
    // SessionReportModel::fingerprintFunction, asked on this thread as each job starts: archive and restore keep a report
    // that was current, current (S-D6): through the Session's own archive and restore commands (refactor 5.6b, through
    // housekeeping's archiveSession / restoreSession).
    // The one session list, and the library's athletes it is to follow (the composition root's: each library athlete
    // followed in the list, their ids returned). Both outlive this controller.
    void setSessionList(pinpoint::SessionListPresenter *list,
                        std::function<QList<pinpoint::AthleteId>()> libraryAthletes);
    void setReportFingerprint(std::function<std::function<QString(const QString &)>()> snapshot)
    {
        m_fingerprint = std::move(snapshot);
    }
    // THE LIBRARY CENSUS (the shot-ownership plan's phase 5): asked when the tab is shown (refresh), so a session no golfer
    // holds is listed under the Unassigned owner; when it lands (athletesMoved) the library's athletes are taken again.
    void setCensus(std::function<void()> census) { m_census = std::move(census); }
    void athletesMoved();

signals:
    void changed();
    void sessionRestored(const QString &sessionDir);     // the review re-opens it, now complete

private:
    struct Scan;
    bool startJob(const QString &what, std::function<QString(ArchiveController *self,
                                                                std::shared_ptr<std::atomic_bool>)> job,
                  const QString &restoredDir = {}, std::shared_ptr<std::atomic_bool> restored = {});
    void applyScan(const Scan &scan);
    void rebuildSessions();            // m_sessions from the one session list's rows
    void measureSoon();                // the swing size, over the newest swings the list holds
    void setProgress(double p, const QString &status);
    bool isLive(const QString &sessionDir) const;
    std::function<QString(const QString &)> reportFingerprint() const;

    AppSettings *m_settings = nullptr;
    const pinpoint::Housekeeping *m_housekeeping = nullptr;
    QString      m_liveDir;
    std::function<std::function<QString(const QString &)>()> m_fingerprint;
    QVariantList m_sessions;
    pinpoint::SessionListPresenter *m_list = nullptr;
    std::function<QList<pinpoint::AthleteId>()> m_libraryAthletes;
    std::function<void()>                       m_census;
    QList<pinpoint::AthleteId> m_athletes;   // the groups this tab lists
    bool    m_rebuildArmed = false;
    bool    m_measureArmed = false;
    QFutureWatcher<void> m_measureWatcher;
    bool    m_busy = false;
    QString m_status;
    double  m_progress = 0.0;
    double  m_freeBytes = 0.0;
    double  m_swingBytes = 0.0;
    int     m_swingsMeasured = 0;
    double  m_trashBytes = 0.0;
    int     m_trashEntries = 0;
    std::shared_ptr<std::atomic_bool> m_abort;
    QFutureWatcher<QString> m_watcher;
    QFutureWatcher<void>    m_scanWatcher;
};
