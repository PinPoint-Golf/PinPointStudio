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

#include "archive_controller.h"

#include "../app/app_settings.h"
#include "../../Core/pp_debug.h"
#include "../session/session_list_presenter.h"   // the one session list (refactor step 5.7a)

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <optional>

namespace {


// A row as the tab shows it: every session with a swing, newest first by its day.
struct TabRow {
    QString dir, name, athlete;
    qint64  dateMs = 0, bytes = 0;
    int     swings = 0;
    bool    archived = false;
};

} // namespace

struct ArchiveController::Scan {
    double freeBytes = 0, trashBytes = 0;
    int    trashEntries = 0;
};

ArchiveController::ArchiveController(AppSettings *settings, QObject *parent)
    : QObject(parent), m_settings(settings)
{
}

ArchiveController::~ArchiveController()
{
    if (m_abort) m_abort->store(true);
    m_watcher.disconnect();
    m_scanWatcher.disconnect();
    m_measureWatcher.disconnect();
    if (m_watcher.isRunning())        m_watcher.waitForFinished();
    if (m_scanWatcher.isRunning())    m_scanWatcher.waitForFinished();
    if (m_measureWatcher.isRunning()) m_measureWatcher.waitForFinished();
}

double ArchiveController::hoursLeft() const
{
    if (m_swingBytes <= 0 || m_freeBytes <= 0) return -1.0;
    return m_freeBytes / m_swingBytes / 60.0;   // one swing a minute
}

void ArchiveController::applyScan(const Scan &scan)
{
    m_freeBytes      = scan.freeBytes;
    m_trashBytes     = scan.trashBytes;
    m_trashEntries   = scan.trashEntries;
    emit changed();
}

void ArchiveController::setSessionList(pinpoint::SessionListPresenter *list,
                                       std::function<QList<pinpoint::AthleteId>()> libraryAthletes)
{
    if (m_list) disconnect(m_list, nullptr, this, nullptr);
    m_list = list;
    m_libraryAthletes = std::move(libraryAthletes);
    if (!m_list) return;
    // Coalesced to the next turn: the list's changes arrive in bursts.
    const auto soon = [this] {
        if (m_rebuildArmed) return;
        m_rebuildArmed = true;
        QTimer::singleShot(0, this, [this] { m_rebuildArmed = false; rebuildSessions(); });
    };
    connect(m_list, &pinpoint::SessionListPresenter::rowsChanged, this, [this, soon](const pinpoint::AthleteId &a) {
        if (m_athletes.contains(a)) { soon(); measureSoon(); }
    });
    connect(m_list, &pinpoint::SessionListPresenter::rowChanged, this, [this, soon](const pinpoint::SessionId &id) {
        const std::optional<pinpoint::SessionListRow> r = m_list->row(id);
        if (r && m_athletes.contains(r->owner)) soon();
    });
}

void ArchiveController::rebuildSessions()
{
    QList<TabRow> rows;
    for (const pinpoint::AthleteId &a : std::as_const(m_athletes)) {
        if (!m_list) break;
        for (const pinpoint::SessionListRow &s : m_list->rowsOf(a)) {
            if (!s.entry.summary.read || s.entry.summary.swings.swings == 0) continue;   // not read yet, or nothing was hit
            TabRow t;
            t.dir      = QDir::cleanPath(s.entry.folder);
            t.name     = s.entry.identity.folderName();
            t.athlete  = QFileInfo(QFileInfo(t.dir).path()).fileName();
            t.dateMs   = s.entry.identity.localDay().isValid() ? s.entry.identity.localDay().startOfDay().toMSecsSinceEpoch()
                                                               : s.entry.summary.modifiedMs;
            t.bytes    = s.entry.summary.bytes;
            t.swings   = s.entry.summary.swings.swings;
            t.archived = s.entry.archived;
            rows << t;
        }
    }
    std::sort(rows.begin(), rows.end(), [](const TabRow &x, const TabRow &y) {
        return x.dateMs != y.dateMs ? x.dateMs > y.dateMs : x.dir > y.dir;
    });
    m_sessions.clear();
    for (const TabRow &s : std::as_const(rows))
        m_sessions << QVariantMap{
            { QStringLiteral("dir"), s.dir }, { QStringLiteral("name"), s.name },
            { QStringLiteral("athlete"), s.athlete }, { QStringLiteral("dateMs"), double(s.dateMs) },
            { QStringLiteral("bytes"), double(s.bytes) }, { QStringLiteral("swings"), s.swings },
            { QStringLiteral("archived"), s.archived } };
    emit changed();
}

void ArchiveController::measureSoon()
{
    if (m_measureArmed || m_measureWatcher.isRunning()) { m_measureArmed = true; return; }
    // What a swing costs HERE: the mean of the most recent swings still in the library, raw frames and all — the settings
    // in force when they were recorded, not a table. The sessions newest first, as the tab lists them.
    QList<QPair<qint64, QString>> folders;
    for (const pinpoint::AthleteId &a : std::as_const(m_athletes)) {
        if (!m_list) break;
        for (const pinpoint::SessionListRow &s : m_list->rowsOf(a))
            if (s.entry.summary.read && s.entry.summary.swings.swings > 0 && !s.entry.archived)
                folders.append({ s.entry.identity.localDay().isValid()
                                     ? s.entry.identity.localDay().startOfDay().toMSecsSinceEpoch() : s.entry.summary.modifiedMs,
                                 QDir::cleanPath(s.entry.folder) });
    }
    std::sort(folders.begin(), folders.end(), [](const auto &x, const auto &y) {
        return x.first != y.first ? x.first > y.first : x.second > y.second;
    });
    QStringList newestFirst;
    for (const auto &row : std::as_const(folders)) newestFirst << row.second;
    if (!m_housekeeping) return;
    const pinpoint::Housekeeping housekeeping = *m_housekeeping;   // a copy for the worker: it keeps no state
    auto result = std::make_shared<pinpoint::SwingSizeSample>();
    m_measureWatcher.disconnect();
    connect(&m_measureWatcher, &QFutureWatcher<void>::finished, this, [this, result] {
        m_swingBytes     = result->bytesPerSwing;
        m_swingsMeasured = result->measured;
        emit changed();
        if (m_measureArmed) { m_measureArmed = false; measureSoon(); }
    });
    // The 30 most recent swings, measured through the library's door (Housekeeping::measureSwingSize).
    m_measureWatcher.setFuture(QtConcurrent::run([housekeeping, newestFirst, result] {
        *result = housekeeping.measureSwingSize(newestFirst, 30);
    }));
}

void ArchiveController::refresh()
{
    if (!m_settings) return;
    const QString root = m_settings->athleteLibraryPath();
    if (root.isEmpty()) return;
    // The sessions: every library athlete's rows of the one session list, read again (the tab shown, a job landed), and the
    // library census asked (a session no golfer holds: the Unassigned owner's; athletesMoved when it lands).
    if (m_census)
        m_census();
    if (m_list && m_libraryAthletes) {
        m_athletes = m_libraryAthletes();
        for (const pinpoint::AthleteId &a : std::as_const(m_athletes)) m_list->reload(a);
        rebuildSessions();
    }
    if (m_scanWatcher.isRunning() || !m_housekeeping) return;
    const pinpoint::Housekeeping housekeeping = *m_housekeeping;   // a copy for the worker: it keeps no state
    auto result = std::make_shared<Scan>();
    m_scanWatcher.disconnect();
    connect(&m_scanWatcher, &QFutureWatcher<void>::finished, this, [this, result] { applyScan(*result); });
    // The free space and the trash, through the library's door (the tab reads no file itself).
    m_scanWatcher.setFuture(QtConcurrent::run([housekeeping, root, result] {
        Scan &s = *result;
        const qint64 free = housekeeping.freeBytes(root);
        s.freeBytes = free > 0 ? double(free) : 0.0;
        const pinpoint::TrashContents t = housekeeping.trashContents(root);
        s.trashEntries = t.entries;
        s.trashBytes   = t.bytes;
    }));
}

void ArchiveController::athletesMoved()
{
    // Only once the tab has listed (refresh): the library's athletes taken again, a new one (the Unassigned owner, holding
    // a session no golfer holds) followed and read by the list; its rows arrive with rowsChanged.
    if (!m_list || !m_libraryAthletes || m_athletes.isEmpty())
        return;
    m_athletes = m_libraryAthletes();
    for (const pinpoint::AthleteId &a : std::as_const(m_athletes))
        if (!m_list->loaded(a) && !m_list->loading(a))
            m_list->reload(a);
    rebuildSessions();
    measureSoon();
}

void ArchiveController::setProgress(double p, const QString &status)
{
    m_progress = p;
    m_status = status;
    emit changed();
}

void ArchiveController::setLiveSessionDir(const QString &dir)
{
    m_liveDir = dir.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
}

bool ArchiveController::isLive(const QString &sessionDir) const
{
    return !m_liveDir.isEmpty() && QDir::cleanPath(QFileInfo(sessionDir).absoluteFilePath()) == m_liveDir;
}

pinpoint::ReportFingerprintFn ArchiveController::reportFingerprint() const
{
    return m_fingerprint ? m_fingerprint() : pinpoint::ReportFingerprintFn();
}

bool ArchiveController::startJob(const QString &what,
                                 std::function<QString(ArchiveController *, std::shared_ptr<std::atomic_bool>)> job,
                                 const QString &restoredDir, std::shared_ptr<std::atomic_bool> restored)
{
    if (m_busy) return false;
    m_busy = true;
    m_progress = 0.0;
    m_status = what;
    emit changed();

    auto abort = std::make_shared<std::atomic_bool>(false);
    m_abort = abort;
    m_watcher.disconnect();
    connect(&m_watcher, &QFutureWatcher<QString>::finished, this, [this, restoredDir, restored] {
        const QString outcome = m_watcher.result();
        m_busy = false;
        m_progress = 1.0;
        m_status = outcome;
        ppInfo() << "[Archive]" << outcome;
        emit changed();
        // Restored whole: the restore's result says so (its marker goes last, only over a whole library: step 2.8b).
        if (!restoredDir.isEmpty() && restored && restored->load())
            emit sessionRestored(restoredDir);
        refresh();
    });
    m_watcher.setFuture(QtConcurrent::run([this, job, abort]() -> QString { return job(this, abort); }));
    return true;
}

namespace {
// A progress callback that reports to the controller on its own thread and honours cancel.
pinpoint::SessionArchiveProgress reporter(std::shared_ptr<std::atomic_bool> abort,
                                             const QString &verb, const QString &name,
                                             std::function<void(double, QString)> post)
{
    return [abort, verb, name, post](int done, int total) {
        post(total > 0 ? double(done) / total : 0.0,
             QStringLiteral("%1 %2 — %3 of %4 files").arg(verb, name).arg(done).arg(total));
        return !abort->load();
    };
}

} // namespace

bool ArchiveController::archiveSession(const QString &sessionDir)
{
    if (!m_settings) return false;
    // The running session is still being written: its swings are not to be thinned under it.
    if (isLive(sessionDir)) {
        ppWarn() << "[Archive] refused: the live session cannot be archived:" << sessionDir;
        return false;
    }
    const QString location = m_settings->archiveLocation();
    const bool keepRaw = m_settings->archiveKeepRaw();
    const QString name = QFileInfo(sessionDir).fileName();
    const pinpoint::ReportFingerprintFn fp = reportFingerprint();
    const std::optional<pinpoint::Housekeeping> housekeeping =
        m_housekeeping ? std::optional<pinpoint::Housekeeping>(*m_housekeeping) : std::nullopt;   // a copy: it keeps no state
    return startJob(tr("Archiving %1…").arg(name), [sessionDir, location, keepRaw, name, fp, housekeeping](
                                                        ArchiveController *self, std::shared_ptr<std::atomic_bool> abort) {
        QPointer<ArchiveController> p(self);
        auto post = [p](double v, QString s) {
            QMetaObject::invokeMethod(p, [p, v, s] { if (p) p->setProgress(v, s); }, Qt::QueuedConnection);
        };
        const pinpoint::SessionArchiveProgress progress = reporter(abort, QStringLiteral("Archiving"), name, post);
        // THROUGH THE SESSION'S OWN COMMANDS (refactor step 5.6b, as housekeeping archives one: Session::archiveJob on this
        // controller's thread, the job here, archiveLanded back there — EVT-18, and the report kept current by the Session's
        // own restamp). A session no golfer holds is the Unassigned owner's (phase 5): there is no other path.
        pinpoint::SessionArchiveOptions opt;
        opt.archiveRoot = location;
        opt.keepRaw     = keepRaw;
        pinpoint::SessionArchiveResult r;
        if (housekeeping)
            r = housekeeping->archiveSession(sessionDir, opt, self, abort.get(), progress, fp);
        else
            r.error = QObject::tr("No session holds these swings.");
        if (!r.ok) {
            ppWarn() << "[Archive] archiving" << sessionDir << "failed:" << r.error;
            return QObject::tr("%1 was not archived: %2").arg(name, r.error);
        }
        return QObject::tr("%1 archived: %2 swings, %3 MB freed in the library.")
            .arg(name).arg(r.swings).arg(qint64(r.bytesFreed / (1024 * 1024)));
    });
}

void ArchiveController::restoreSession(const QString &sessionDir)
{
    const QString name = QFileInfo(sessionDir).fileName();
    const pinpoint::ReportFingerprintFn fp = reportFingerprint();
    const std::optional<pinpoint::Housekeeping> housekeeping =
        m_housekeeping ? std::optional<pinpoint::Housekeeping>(*m_housekeeping) : std::nullopt;
    auto restored = std::make_shared<std::atomic_bool>(false);
    startJob(tr("Restoring %1…").arg(name), [sessionDir, name, fp, housekeeping, restored](ArchiveController *self,
                                                                             std::shared_ptr<std::atomic_bool> abort) {
        QPointer<ArchiveController> p(self);
        auto post = [p](double v, QString s) {
            QMetaObject::invokeMethod(p, [p, v, s] { if (p) p->setProgress(v, s); }, Qt::QueuedConnection);
        };
        const pinpoint::SessionArchiveProgress progress = reporter(abort, QStringLiteral("Restoring"), name, post);
        // Through the Session's own commands (refactor step 5.6b): Session::restoreJob, then restoreLanded — the Unassigned
        // owner's for a session no golfer holds (phase 5).
        pinpoint::SessionArchiveResult r;
        if (housekeeping)
            r = housekeeping->restoreSession(sessionDir, self, abort.get(), progress, fp);
        else
            r.error = QObject::tr("No session holds these swings.");
        if (!r.ok) {
            ppWarn() << "[Archive] restoring" << sessionDir << "failed:" << r.error;
            return QObject::tr("%1 was not restored: %2").arg(name, r.error);
        }
        restored->store(true);
        return QObject::tr("%1 restored: %2 swings are back in the library.").arg(name).arg(r.swings);
    }, sessionDir, restored);
}

void ArchiveController::emptyTrash()
{
    if (!m_settings) return;
    const QString root = m_settings->athleteLibraryPath();
    if (root.isEmpty()) return;
    if (!m_housekeeping) {
        ppWarn() << "[Archive] no housekeeping: the trash was not emptied";
        return;
    }
    // THE ONE PURGE (DEC-80, DEC-137): housekeeping's, on the worker (a copy: it keeps no state).
    const pinpoint::Housekeeping housekeeping = *m_housekeeping;
    startJob(tr("Emptying the trash…"), [root, housekeeping](ArchiveController *, std::shared_ptr<std::atomic_bool>) {
        const pinpoint::TrashPurge p = housekeeping.purge(root);
        return p.failed == 0 ? QObject::tr("Trash emptied: %1 items removed.").arg(p.removed)
                             : QObject::tr("Trash: %1 removed, %2 could not be.").arg(p.removed).arg(p.failed);
    });
}

void ArchiveController::cancel()
{
    if (m_abort) m_abort->store(true);
}

void ArchiveController::stopJobs()
{
    if (m_abort) m_abort->store(true);
    if (m_watcher.isRunning()) m_watcher.waitForFinished();
}

void ArchiveController::runHousekeeping()
{
    if (!m_settings) return;
    pinpoint::Housekeeping::Plan plan;
    plan.libraryRoot        = m_settings->athleteLibraryPath();
    plan.trashRetentionDays = m_settings->trashRetentionDays();
    plan.archiveAfterDays   = m_settings->archiveAfterDays();
    plan.archiveFloorGb     = m_settings->archiveFloorGb();
    plan.keepRaw            = m_settings->archiveKeepRaw();
    plan.liveFolder         = m_liveDir;
    // An archive location that is not a folder here archives nothing (as before).
    const QString location = m_settings->archiveLocation();
    plan.archiveLocation = m_housekeeping && m_housekeeping->isArchiveLocation(location) ? location : QString();
    if (plan.libraryRoot.isEmpty()) return;
    if (!plan.anythingOn()) {
        refresh();
        return;   // nothing is switched on: not even a status line
    }
    if (!m_housekeeping) {
        ppWarn() << "[Archive] no housekeeping: the startup pass did not run";
        refresh();
        return;
    }
    const pinpoint::ReportFingerprintFn fp = plan.canArchive() ? reportFingerprint() : pinpoint::ReportFingerprintFn();
    plan.keepReport = fp;   // a held session's archive keeps its report current through its Session (refactor 5.6b)
    const pinpoint::Housekeeping housekeeping = *m_housekeeping;   // a copy for the worker: it keeps no state
    const QString root = plan.libraryRoot;
    plan.freeBytes = [housekeeping, root] { return housekeeping.freeBytes(root); };

    startJob(tr("Housekeeping…"), [plan, housekeeping](ArchiveController *self, std::shared_ptr<std::atomic_bool> abort) {
        // The Athletes and their Sessions are reached on this controller's (the GUI) thread; the census's walk and the
        // archives run here. Each report current before its archive is kept current by its Session (plan.keepReport).
        const pinpoint::Housekeeping::Report r = housekeeping.run(plan, self, abort.get());
        QStringList done;
        if (r.trashRemoved)
            done << QObject::tr("%1 trash items older than %2 days removed").arg(r.trashRemoved).arg(plan.trashRetentionDays);
        if (r.archived)
            done << QObject::tr("%1 sessions archived").arg(r.archived);
        return done.isEmpty() ? QObject::tr("Housekeeping: nothing to do.")
                              : QObject::tr("Housekeeping: %1.").arg(done.join(QStringLiteral("; ")));
    });
}
