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

#include "housekeeping.h"

#include "../Core/pp_debug.h"

#include <QDir>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace pinpoint {

Housekeeping::Housekeeping(HousekeepingDoors doors) : m_doors(std::move(doors)) {}

TrashPurge Housekeeping::purge(const QString &libraryRoot, const QDateTime &cutoff) const
{
    if (libraryRoot.isEmpty())
        return {};
    if (!m_doors.library) {
        ppWarn() << "[Housekeeping] no library door: the trash was not emptied";
        return {};
    }
    const TrashPurge p = m_doors.library->purgeTrash(libraryRoot, cutoff);
    const QString line = QStringLiteral("[Housekeeping] purged %1 trash entries %2%3")
                             .arg(p.removed)
                             .arg(cutoff.isValid() ? QStringLiteral("trashed before ") + cutoff.toString(Qt::ISODate)
                                                   : QStringLiteral("(all)"))
                             .arg(p.failed ? QStringLiteral(" - %1 could not be removed").arg(p.failed) : QString());
    ppInfo() << qPrintable(line);
    return p;
}

qint64 Housekeeping::libraryBytes(const QString &libraryRoot, const std::atomic_bool *abort) const
{
    if (libraryRoot.isEmpty() || !m_doors.library)
        return -1;
    return m_doors.library->libraryBytes(libraryRoot, abort);
}

Housekeeping::LibrarySizer Housekeeping::librarySize() const
{
    const LibraryFiles *library = m_doors.library;   // the composition root's: it outlives every holder of the sizer
    if (!library)
        return {};
    return [library](const QString &root, const std::atomic_bool *abort) { return library->libraryBytes(root, abort); };
}

TrashContents Housekeeping::trashContents(const QString &libraryRoot) const
{
    return libraryRoot.isEmpty() || !m_doors.library ? TrashContents{} : m_doors.library->trashContents(libraryRoot);
}

qint64 Housekeeping::freeBytes(const QString &libraryRoot) const
{
    return libraryRoot.isEmpty() || !m_doors.library ? -1 : m_doors.library->freeBytes(libraryRoot);
}

bool Housekeeping::isArchiveLocation(const QString &path) const
{
    return m_doors.library && m_doors.library->isFolder(path);
}

bool Housekeeping::canWrite(const QString &libraryRoot) const
{
    return !libraryRoot.isEmpty() && m_doors.library && m_doors.library->canWrite(libraryRoot);
}

SwingSizeSample Housekeeping::measureSwingSize(const QStringList &sessionFolders, int swings) const
{
    return m_doors.library ? m_doors.library->measureSwingSize(sessionFolders, swings) : SwingSizeSample{};
}

namespace {

// THE HAND-OVER TO THE OWNER'S THREAD. Qt's event queue is the transport; the visibility of what each side wrote is made
// explicit with standard mutexes (which ThreadSanitizer sees, unlike Qt's queue and semaphores): the poster holds
// g_post while it builds and posts the step, and the step takes g_post first, so everything the poster wrote is visible
// to it; the step's own writes reach the waiter through the hand-over's mutex.
std::mutex g_post;

struct Handoff {
    std::mutex              m;
    std::condition_variable cv;
    bool                    started = false;   // the owner's thread is running the step: it is never abandoned then
    bool                    done    = false;
};

// `fn` posted to `owner`'s thread, without waiting.
void postToOwner(QObject *owner, std::function<void()> fn)
{
    const std::lock_guard<std::mutex> posting(g_post);
    QMetaObject::invokeMethod(owner, [fn = std::move(fn)] {
        { const std::lock_guard<std::mutex> after(g_post); }   // the poster has let go: its writes are visible
        fn();
    }, Qt::QueuedConnection);
}

// `fn` on `owner`'s thread, waited for; false when `abort` was set before the step STARTED. A step that has started is
// always waited for to its end (review 2, A2: abandoning one mid-way would leave what it did — a use added, a Session
// loaded — with nobody to undo it); the owner's thread is running it, so the wait cannot deadlock. A step that has not
// started when the pass gives up finds `gaveUp` set and does nothing (a teardown never meets a step the pass let go of).
bool onOwner(QObject *owner, const std::function<void()> &fn, const std::atomic_bool *abort,
             const std::shared_ptr<std::atomic_bool> &gaveUp)
{
    if (!owner || QThread::currentThread() == owner->thread()) {
        fn();
        return true;
    }
    const auto h = std::make_shared<Handoff>();
    postToOwner(owner, [fn, h, gaveUp] {
        {
            const std::lock_guard<std::mutex> l(h->m);
            if (gaveUp->load()) {
                h->done = true;
                h->cv.notify_one();
                return;
            }
            h->started = true;
        }
        fn();
        {
            const std::lock_guard<std::mutex> l(h->m);
            h->done = true;
        }
        h->cv.notify_one();
    });
    std::unique_lock<std::mutex> l(h->m);
    while (!h->done) {
        h->cv.wait_for(l, std::chrono::milliseconds(50));
        if (!h->done && !h->started && abort && abort->load()) {
            gaveUp->store(true);   // under h->m: the step sees it before it can start
            return false;
        }
    }
    return true;
}

// What the owner's thread found for one folder.
struct Prepared {
    enum class Kind { Unheld, Held, InProgress, Refused } kind = Kind::Unheld;
    SessionArchiveJob  job;
    QPointer<Session>  session;
    QPointer<Athlete>  athlete;
    bool               wasLoaded = false;   // its Athlete held it before the pass asked
};

// The pass's view of the athletes, made on the owner's thread on first need: the app's own instances (DEC-52, DEC-190).
struct Athletes {
    bool                    listed = false;
    QList<QPointer<Athlete>> all;
};

// THE HELD SESSION OF ONE FOLDER, ON THE OWNER'S THREAD (the pass's and, since refactor 5.6b, the Archiving tab's by-hand
// archive and restore): the Athlete whose folder holds it (or, for the Unassigned owner, its other folder: §5.11, J-66), its
// Session (loaded when no screen has), then `ask` — the Session's archiveJob or restoreJob — and a use held while the job
// runs (Q-18). Null: the pass gave up before the step started. Kind Unheld: no Athlete holds the folder (refused: a folder
// no golfer holds is the Unassigned owner's once the census has run).
std::shared_ptr<Prepared> prepareOnOwner(QObject *owner, const std::shared_ptr<Athletes> &athletes,
                                         const AthleteCallables &callables, const QString &folder,
                                         const std::atomic_bool *abort, const std::shared_ptr<std::atomic_bool> &gaveUp,
                                         const std::function<SessionArchiveJob(Session *)> &ask)
{
    auto prep = std::make_shared<Prepared>();
    const bool reached = onOwner(owner, [prep, athletes, callables, folder, ask] {
        if (!athletes->listed) {
            athletes->listed = true;
            if (callables.listAthletes && callables.loadAthlete)
                for (const AthleteId &id : callables.listAthletes())
                    if (Athlete *a = callables.loadAthlete(id))
                        athletes->all.append(a);
        }
        for (const QPointer<Athlete> &a : std::as_const(athletes->all)) {
            // Only a folder in this athlete's folder can be one of its sessions (path text: nothing read) — or, for the
            // Unassigned owner, in its other folder (the no-golfer `unknown/` an older build left: §5.11, J-66), or one of
            // the session folders no golfer holds (the census's: phase 5).
            if (!a)
                continue;
            const QString parent = QDir::cleanPath(folder + QStringLiteral("/.."));
            const QStringList others = a->otherFolders();
            if (parent != QDir::cleanPath(a->folder()) && !a->holdsUnheld(folder)
                && std::none_of(others.cbegin(), others.cend(),
                                [&parent](const QString &o) { return QDir::cleanPath(o) == parent; }))
                continue;
            const auto loaded = a->loadedSessions();
            prep->wasLoaded = std::any_of(loaded.cbegin(), loaded.cend(), [&folder](Session *s) {
                const auto e = s->entry();
                return e && QDir::cleanPath(e->folder) == folder;
            });
            Session *s = a->sessionAt(folder);
            if (!s)
                continue;
            prep->session = s;
            prep->athlete = a.data();
            if (s->inProgress()) {
                prep->kind = Prepared::Kind::InProgress;
                return;
            }
            prep->job  = ask(s);
            prep->kind = prep->job ? Prepared::Kind::Held : Prepared::Kind::Refused;
            if (prep->job)
                s->addUse();   // held while its job runs (Q-18: not released under it)
            return;
        }
    }, abort, gaveUp);
    return reached ? prep : nullptr;
}

// The job's result back to its Session, on the owner's thread (R-CON-3): archiveLanded (EVT-18 on success) or restoreLanded,
// each of which keeps a current report current (S-D6); the use dropped; a Session the step loaded let go again.
void landOnOwner(QObject *owner, const std::shared_ptr<Prepared> &prep, const SessionArchiveResult &r, bool restore)
{
    const auto land = [prep, r, restore] {
        Session *s = prep->session;
        if (!s)
            return;   // let go meanwhile: its next load reads the marker
        if (restore) s->restoreLanded(r);
        else         s->archiveLanded(r);
        s->dropUse();
        if (!prep->wasLoaded && prep->athlete && s->uses() == 0)
            prep->athlete->releaseSession(s->id());   // the step loaded it: let it go again
    };
    if (!owner || QThread::currentThread() == owner->thread())
        land();
    else
        postToOwner(owner, land);
}

} // namespace

SessionArchiveResult Housekeeping::archiveSession(const QString &folder, const SessionArchiveOptions &options, QObject *owner,
                                                  const std::atomic_bool *abort, const SessionArchiveProgress &progress,
                                                  const ReportFingerprintFn &keepReport) const
{
    return oneSession(QDir::cleanPath(folder), owner, abort, progress,
                      [options, keepReport](Session *s) { return s->archiveJob(options, keepReport); }, false);
}

SessionArchiveResult Housekeeping::restoreSession(const QString &folder, QObject *owner, const std::atomic_bool *abort,
                                                  const SessionArchiveProgress &progress,
                                                  const ReportFingerprintFn &keepReport) const
{
    return oneSession(QDir::cleanPath(folder), owner, abort, progress,
                      [keepReport](Session *s) { return s->restoreJob(keepReport); }, true);
}

bool Housekeeping::holdCensus(QObject *owner, const std::atomic_bool *abort) const
{
    const AthleteCallables &c = m_doors.athletes;
    if (!c.censusInput || !c.census || !c.holdUnheld)
        return false;
    const auto gaveUp = std::make_shared<std::atomic_bool>(false);
    auto input = std::make_shared<LibraryCensusInput>();
    if (!onOwner(owner, [input, c] { *input = c.censusInput(); }, abort, gaveUp))
        return false;
    const QVector<UnheldSession> found = c.census(*input);   // here: reads only, a reader of its own
    if (abort && abort->load())
        return false;
    return onOwner(owner, [found, c] { c.holdUnheld(found); }, abort, gaveUp);
}

SessionArchiveResult Housekeeping::oneSession(const QString &folder, QObject *owner, const std::atomic_bool *abort,
                                              const SessionArchiveProgress &progress,
                                              const std::function<SessionArchiveJob(Session *)> &ask, bool restore) const
{
    SessionArchiveResult refused;
    const std::shared_ptr<Prepared> prep = prepareOnOwner(owner, std::make_shared<Athletes>(), m_doors.athletes, folder, abort,
                                                          std::make_shared<std::atomic_bool>(false), ask);
    if (!prep) {
        refused.error = QStringLiteral("Stopped.");
        return refused;
    }
    switch (prep->kind) {
    case Prepared::Kind::InProgress:
        refused.error = QStringLiteral("The session is still in progress.");
        return refused;
    case Prepared::Kind::Refused:
        return prep->job.refused;
    case Prepared::Kind::Held: {
        const SessionArchiveResult r = prep->job.run(progress);   // here, on the caller's (worker) thread: values only
        landOnOwner(owner, prep, r, restore);
        return r;
    }
    case Prepared::Kind::Unheld:
        break;
    }
    // A folder no Athlete holds, not even the Unassigned owner (the census has not seen it yet): nothing moved.
    ppWarn() << "[Housekeeping] no Athlete holds" << folder << "- not changed";
    refused.error = QStringLiteral("No golfer's session holds these swings.");
    return refused;
}

namespace {
// Housekeeping's walk: every session (with a swing) each listed Athlete's index holds, the Unassigned owner's included,
// newest first (then folder, descending), each folder once. The athletes listed on `owner`'s thread; the indexes read here.
QList<SessionDate> walkTheIndexes(QObject *owner, const AthleteCallables &c, const std::atomic_bool *abort,
                                  const std::shared_ptr<std::atomic_bool> &gaveUp, bool *stopped)
{
    auto owners = std::make_shared<QList<SessionOwner>>();
    *stopped = !onOwner(owner, [owners, c] {
        if (!c.listAthletes || !c.loadAthlete)
            return;
        for (const AthleteId &id : c.listAthletes())
            if (Athlete *a = c.loadAthlete(id))
                owners->append(a->sessionOwner());
    }, abort, gaveUp);
    QList<SessionDate> out;
    if (*stopped || !c.readSessionDates)
        return out;
    QSet<QString> seen;
    for (const SessionOwner &o : std::as_const(*owners))
        for (const SessionDate &d : c.readSessionDates(o))
            if (!seen.contains(d.folder)) {
                seen.insert(d.folder);
                out.append(d);
            }
    std::sort(out.begin(), out.end(), [](const SessionDate &x, const SessionDate &y) {
        return x.dateMs != y.dateMs ? x.dateMs > y.dateMs : x.folder > y.folder;
    });
    return out;
}
} // namespace

Housekeeping::Report Housekeeping::run(const Plan &plan, QObject *owner, const std::atomic_bool *abort) const
{
    Report rep;
    if (!plan.anythingOn())
        return rep;
    const auto stopped = [abort] { return abort && abort->load(); };
    const QDate     today = plan.today.isValid() ? plan.today : QDate::currentDate();
    const QDateTime now   = plan.now.isValid() ? plan.now : QDateTime::currentDateTime();

    // 1. The trash, past its retention (SET-10): the one purge.
    if (plan.trashRetentionDays > 0) {
        const TrashPurge p = purge(plan.libraryRoot, now.addDays(-plan.trashRetentionDays));
        rep.trashRemoved = p.removed;
        rep.trashFailed  = p.failed;
    }
    if (!plan.canArchive() || stopped())
        return rep;

    // The library census first, so a session no golfer holds is the Unassigned owner's (phase 5); then the walk: every
    // session with a swing the athletes' indexes hold, newest first (then folder, descending), its day as the tab lists it.
    holdCensus(owner, abort);
    const auto    gaveUp    = std::make_shared<std::atomic_bool>(false);
    const auto    athletes  = std::make_shared<Athletes>();
    const AthleteCallables callables = m_doors.athletes;
    bool walkStopped = false;
    QList<SessionDate> sessions = walkTheIndexes(owner, callables, abort, gaveUp, &walkStopped);
    if (walkStopped) {
        rep.stopped = true;
        return rep;
    }
    const QString live      = plan.liveFolder.isEmpty() ? QString() : QDir::cleanPath(plan.liveFolder);
    const qint64  todayMs   = today.startOfDay().toMSecsSinceEpoch();
    const SessionArchiveOptions options{ plan.archiveLocation, plan.keepRaw };
    // Today's sessions are never touched (one may still be recording), nor the live one, nor one already archived.
    const auto leftAlone = [&](const SessionDate &f) {
        return f.archived || f.dateMs >= todayMs || (!live.isEmpty() && f.folder == live);
    };

    // One folder: its Session's archive (the app's instance; the Unassigned owner's for a session no golfer holds: §5.11,
    // phase 5). False: not archived.
    const auto archiveOne = [&](SessionDate &f) -> bool {
        const QString folder = f.folder;
        const std::shared_ptr<Prepared> prep = prepareOnOwner(owner, athletes, callables, folder, abort, gaveUp,
                                                              [options, keep = plan.keepReport](Session *s) {
                                                                  return s->archiveJob(options, keep);
                                                              });
        if (!prep) {
            rep.stopped = true;
            return false;
        }

        switch (prep->kind) {
        case Prepared::Kind::InProgress:
            ++rep.inProgress;
            ppInfo() << "[Housekeeping] left alone: in progress:" << folder;
            return false;
        case Prepared::Kind::Refused:
            ++rep.archiveFailed;
            rep.why << QStringLiteral("%1: %2").arg(folder, prep->job.refused.error);
            return false;
        case Prepared::Kind::Held: {
            // The job here, on this thread: values only. Then the result back to the Session, on its own thread.
            const SessionArchiveResult r = prep->job.run({});
            landOnOwner(owner, prep, r, /*restore=*/false);   // EVT-18 on success; the restamp (S-D6) is the Session's
            if (!r.ok) {
                ++rep.archiveFailed;
                rep.why << QStringLiteral("%1: %2").arg(folder, r.error);
                return false;
            }
            f.archived = true;
            ++rep.archived;
            return true;
        }
        case Prepared::Kind::Unheld:
            // Listed by an index a moment ago, held by nobody now (a golfer trashed meanwhile): nothing moved.
            ++rep.archiveFailed;
            rep.why << QStringLiteral("%1: %2").arg(folder, QStringLiteral("No golfer's session holds these swings."));
            return false;
        }
        return false;
    };

    // 2. By age (SET-11).
    if (plan.archiveAfterDays > 0) {
        const qint64 cutoff = today.addDays(-plan.archiveAfterDays).startOfDay().toMSecsSinceEpoch();
        for (SessionDate &f : sessions) {
            if (stopped() || rep.stopped)
                break;
            if (leftAlone(f) || f.dateMs >= cutoff)
                continue;
            archiveOne(f);
        }
    }
    // 3. Below the floor (SET-12): the oldest first, until there is room again or nothing is left.
    if (plan.archiveFloorGb > 0) {
        const qint64 floor = qint64(plan.archiveFloorGb) * 1024 * 1024 * 1024;
        for (auto it = sessions.rbegin(); it != sessions.rend(); ++it) {
            if (stopped() || rep.stopped)
                break;
            if (plan.freeBytes && plan.freeBytes() >= floor)
                break;
            if (leftAlone(*it))
                continue;
            archiveOne(*it);
        }
    }
    if (stopped())
        rep.stopped = true;
    const QString line = QStringLiteral("[Housekeeping] pass: %1 trash entries purged, %2 sessions archived%3")
                             .arg(rep.trashRemoved).arg(rep.archived)
                             .arg(rep.archiveFailed ? QStringLiteral(" - %1 not archived").arg(rep.archiveFailed) : QString());
    ppInfo() << qPrintable(line);
    return rep;
}

} // namespace pinpoint
