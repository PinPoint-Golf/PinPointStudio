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

// HOUSEKEEPING (refactor step 3.8; build/refactor/step-3/BRIEF.md §4.11, §6 row 3.8; src/App/housekeeping.h): the one
// application service that ends things for good, over the REAL parts the app wires (main.cpp): ONE session store with its
// worker-safe archive job (SessionArchiveRun::archiveInOwnRun), ONE athlete store and the athlete callables over it (the
// library census and each session's day included: phase 5), the purge and the size (SwingPaths) — on a temporary library
// and a scratch settings file, never the share, the live INI or the OS trash.
//
// ⚠ EVERY EXPECTATION COMES FROM A STATED CONTRACT, NEVER FROM RUNNING THE CODE: information_model.md §5.4 (housekeeping),
// LC-SESSION (`archive`, InProgress → Ended → Archived), EVT-18, FILE-LIB-01, SET-10…SET-14; DEC-80 (one service, through
// the roots' commands), DEC-137 (one purge; SET-14 off drops raw frames), DEC-167 (the composition root's callables),
// DEC-175 (the OS trash is not the app's), DEC-188 (the library's size from housekeeping); the Archiving tab's rules as
// archive_controller.cpp kept them before the move (today's sessions and the live one never touched; the oldest first
// below the floor).
//
//   H1  ONE PURGE: an entry trashed before the cutoff goes, a newer one stays, nothing outside the trash is touched; no
//       cutoff empties the trash; the retention
//       pass goes through the same purge door, once; the pass purges nothing with retention off
//   H2  BY AGE, THROUGH THE APP'S Session, FROM A WORKER: the pass on another thread; an ended session older than SET-11 is
//       archived (its marker, its mirror) and EVT-18 is heard on the app's one Session (held before the pass), on its own
//       thread; no second Athlete is made (every load answers the one instance); a session the pass loaded itself is let
//       go again; a newer one, today's and an archived one are left alone
//   H3  REFUSES AN InProgress SESSION: Session::archive refuses it (no marker, no event) and the pass leaves it alone
//   H4  BY SPACE: below SET-12's floor the OLDEST sessions go first, until there is room; the live session is skipped
//   H5  SET-14 off: the archive leaves the raw frames out (a permanent delete of raw frames, DEC-137)
//   H6  the library's size: every file, hidden ones included; -1 when aborted part-way
//   H7  nothing switched on: the pass does nothing (no purge, no athlete listed)
//   H12 THE LIBRARY'S OWN FILES, THROUGH ONE DOOR (LibraryFiles; the shot-ownership plan's phase 5, Q3): what a swing costs
//       is exactly the Archiving tab's measurement before 5.4 (the 30 most recent swings, newest first) on the same
//       library; the trash's entries and bytes; the free space; an archive location that is a folder or not; the write
//       probe, which leaves nothing behind
//   H11 THE TRASH IS NOT WALKED (#242): the census and the athletes' indexes skip the library's .pinpoint-trash by name, as
//       Windows needs: a session folder in it is held by nobody and never archived
//   H9  CANCEL WHILE A GUI STEP RUNS (review 2, A2): the started step is waited for, its session finished and landed, no
//       Session is left "in use", and nothing after it is archived
//   H10 BY HAND, THROUGH THE HELD SESSION, KEEPING A CURRENT REPORT CURRENT (refactor step 5.6b; S-D6; the Solution
//       Architect's option a, 23 Nov 2026): the Archiving tab's archive and then restore of one session go through its
//       Session's own archiveJob / restoreJob, and the Session re-stamps FILE-SESS-07's
//       fingerprint after each: a report current before stays current, its other derived facts kept, report_input.json
//       untouched; a report out of date before stays out of date
//   H8  A SESSION NO GOLFER HOLDS (its golfer's athlete.json gone: the shot-ownership plan's phase 5): the census hands it
//       to the Unassigned owner, so the pass archives it through that owner's Session, in the one oldest-first order with
//       the athletes' own — a session with a session file and one older than step 2 (named as its golfer would name it,
//       from its swings) alike; its session file keeps naming its golfer, no record of the Unassigned owner is made, no
//       session file is made for the older one; it is restored by hand the same way. One whose golfer cannot be named at
//       all is held read-only and refused, saying why, nothing of it touched. The no-golfer `unknown` folder is the
//       Unassigned owner's too (H8u, step 5.1)
//
//   cmake --build build/tests --target housekeeping_test -j 6
//   ctest --test-dir build/tests -R '^housekeeping_test$' --output-on-failure

#include "../housekeeping.h"
#include "../../DomainModel/athlete.h"
#include "../../DomainModel/session.h"
#include "../../Stores/athlete_store.h"
#include "../../Stores/session_archiver.h"
#include "../../Stores/library_files_store.h"   // the library's own files (phase 5, Q3)
#include "../../Stores/session_files.h"
#include "../../Stores/session_report_io.h"   // the report's records, read and written for H10 (step 5.6b)
#include "../../Stores/session_store.h"
#include "../../Stores/swing_paths.h"
#include "../../Stores/tests/swing_doc_test_writes.h"   // a swing's document, through the one door
#include "../../Core/pp_settings.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QMap>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QThread>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QUuid>

#include <atomic>
#include <cstdio>
#include <chrono>
#include <memory>
#include <thread>
#include "../../Core/tests/isolated_stores.h"   // pinpoint::test::IsolatedStores (#187)
#include "../../DomainModel/tests/write_keys_for_tests.h"   // the tests' write keys (phase 3b)

using namespace pinpoint;

static int g_fail = 0;
static int g_run  = 0;

static void check(const QString &label, bool ok)
{
    ++g_run;
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", qPrintable(label));
    if (!ok) ++g_fail;
}

static bool put(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}

// A swing as capture writes one (its document through the one door), with its media and, optionally, raw frames.
static void makeSwing(const QString &dir, int index, const AthleteId &athlete, bool withRaw)
{
    QDir().mkpath(dir);
    QJsonArray tUs;
    for (int i = 0; i < 10; ++i) tUs.append(qint64(i) * 6667);
    const QJsonObject manifest{
        { "schema", "pinpoint.swing/2" },
        { "athlete", QJsonObject{ { "name", "Test Golfer" }, { "uuid", athlete.toString() } } },
        { "clock", QJsonObject{ { "t0_us", 0 }, { "wallclock", "2026-01-01T10:00:00.000Z" } } },
        { "swing", QJsonObject{ { "index", index }, { "id", QStringLiteral("swing_%1").arg(index, 4, 10, QLatin1Char('0')) } } },
        { "streams", QJsonArray{ QJsonObject{ { "kind", "video" }, { "alias", "Face-On" },
                                              { "file", "Face-On.mp4" }, { "frames", QJsonObject{ { "t_us", tUs } } } } } },
        { "thumbnail", QJsonObject{ { "file", "thumb.jpg" } } } };
    testdoc::writeSwingJson(dir, manifest, nullptr);
    put(dir + "/Face-On.mp4", QByteArray(4096, 'v'));
    put(dir + "/thumb.jpg", QByteArray(512, 't'));
    if (withRaw) put(dir + "/Face-On.raw", QByteArray(8192, 'r'));
}

// A session folder as SessionStore writes one (FILE-SESS-01), started at noon UTC on `day`, with `swings` swings.
static QString makeSession(const QString &athleteDir, const AthleteId &athlete, const QDate &day, int n, bool inProgress,
                           int swings, bool withRaw = false)
{
    const QString dir = QStringLiteral("%1/%2_Test-Golfer_Wrist_%3").arg(athleteDir, day.toString(Qt::ISODate))
                            .arg(n, 2, 10, QLatin1Char('0'));
    QDir().mkpath(dir);
    QJsonObject o{ { "schema", "pinpoint.session/1" },
                   { "sessionId", QUuid::createUuid().toString(QUuid::WithoutBraces) },
                   { "athleteId", athlete.toString() }, { "type", "wrist" },
                   { "status", inProgress ? "inProgress" : "ended" },
                   { "startedAt", QDateTime(day, QTime(12, 0), QTimeZone::UTC).toString(Qt::ISODateWithMs) },
                   { "origin", QJsonObject{ { "kind", "captured" } } } };
    if (!inProgress) o.insert("endedAt", QDateTime(day, QTime(13, 0), QTimeZone::UTC).toString(Qt::ISODateWithMs));
    put(dir + "/session.json", QJsonDocument(o).toJson(QJsonDocument::Indented));
    for (int i = 1; i <= swings; ++i)
        makeSwing(dir + QStringLiteral("/swing_%1").arg(i, 4, 10, QLatin1Char('0')), i, athlete, withRaw);
    return dir;
}

static bool archivedMark(const QString &sessionDir) { return QFileInfo::exists(SessionFiles::archiveMarker(sessionDir)); }

// Every file and folder under `root`, with its size and mtime: two snapshots equal = nothing touched (H8).
static QMap<QString, QString> treeOf(const QString &root)
{
    QMap<QString, QString> out;
    QDirIterator it(root, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString p = it.next();
        const QFileInfo fi(p);
        out.insert(QDir(root).relativeFilePath(p), fi.isDir() ? QStringLiteral("dir")
                                                              : QStringLiteral("%1/%2").arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch()));
    }
    return out;
}

// The app's composition root in small: one session store (its archive job wired, its trash the library's own), one
// athlete store over it, the athlete callables over that (every Athlete handed out recorded), the library's own files
// (LibraryFilesStore, its purges counted), and an owner object on this (the "GUI") thread.
struct CountingLibrary : LibraryFiles {
    LibraryFilesStore real;
    mutable int       purges = 0;
    TrashPurge purgeTrash(const QString &r, const QDateTime &cutoff) const override { ++purges; return real.purgeTrash(r, cutoff); }
    TrashContents trashContents(const QString &r) const override { return real.trashContents(r); }
    qint64 libraryBytes(const QString &r, const std::atomic_bool *abort) const override { return real.libraryBytes(r, abort); }
    qint64 freeBytes(const QString &r) const override { return real.freeBytes(r); }
    bool isFolder(const QString &path) const override { return real.isFolder(path); }
    bool canWrite(const QString &r) const override { return real.canWrite(r); }
    SwingSizeSample measureSwingSize(const QStringList &folders, int swings) const override
    {
        return real.measureSwingSize(folders, swings);
    }
};

struct AppRig {
    SessionStore                 sessions;
    std::unique_ptr<AthleteStore> athletes;
    QObject                      owner;
    QSet<Athlete *>              handedOut;
    CountingLibrary              library;
    int                          lists = 0;
    int                         &purges = library.purges;
    QString                      root;

    explicit AppRig(const QString &libraryRoot) : root(libraryRoot)
    {
        sessions.setOsTrashForTest(false);
        athletes = std::make_unique<AthleteStore>([this] { return root; }, &sessions);
    }
    HousekeepingDoors doors()
    {
        HousekeepingDoors d;
        d.athletes.listAthletes = [this] { ++lists; return athletes->list(); };
        d.athletes.loadAthlete  = [this](const AthleteId &id) {
            Athlete *a = athletes->load(id);
            if (a) handedOut.insert(a);
            return a;
        };
        d.athletes.censusInput      = [this] { return athletes->censusInput(); };
        d.athletes.census           = [this](const LibraryCensusInput &in) { return athletes->census(in); };
        d.athletes.holdUnheld       = [this](const QVector<UnheldSession> &found) { athletes->holdUnheld(found); };
        d.athletes.readSessionDates = [this](const SessionOwner &o) { return athletes->readSessionDates(o); };
        d.library = &library;
        return d;
    }
};

// The pass on a worker thread while this thread runs its event loop (as the Archiving tab's job runs it), then the posted
// landings delivered.
static Housekeeping::Report runOnWorker(const Housekeeping &hk, const Housekeeping::Plan &plan, AppRig &app,
                                        const std::atomic_bool *abort = nullptr)
{
    Housekeeping::Report r;
    std::atomic_bool done{ false };
    std::thread worker([&] { r = hk.run(plan, &app.owner, abort); done = true; });
    while (!done) {
        QCoreApplication::processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    worker.join();
    for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
    return r;
}

// One scratch library with one athlete (athlete.json, made by the real store), and a scratch archive.
struct Library {
    QTemporaryDir tmp;
    QString       root, archive, athleteDir;
    AthleteId     athlete;

    Library()
    {
        root    = tmp.filePath("library");
        archive = tmp.filePath("archive");
        QDir().mkpath(root);
        QDir().mkpath(archive);
        SessionStore sessions;
        AthleteStore athletes([this] { return root; }, &sessions);
        AthleteRecord rec;
        rec.name = QStringLiteral("Test Golfer");
        const AthleteCreateResult made = athletes.create(pinpoint::WriteKeysForTests::athlete(), rec);
        if (made.ok()) {
            athlete    = made.athlete->id();
            athleteDir = made.athlete->folder();
        }
    }
    bool valid() const { return tmp.isValid() && !athlete.isNull() && QFileInfo(athleteDir).isDir(); }
};

int main(int argc, char **argv)
{
    // ppSettings() (the run's athlete store reads this machine's settings athletes) points at a scratch folder first.
    pinpoint::test::IsolatedStores stores;   // #187
    QCoreApplication app(argc, argv);
    if (!stores.contains(ppSettings().fileName())) {
        std::printf("FAIL: the settings file is not the scratch one: %s\n", qPrintable(ppSettings().fileName()));
        return 1;
    }
    const QDate today = QDate::currentDate();

    std::printf("=== H1 one purge ===\n");
    {
        Library lib;
        check("H1 the scratch library and its athlete", lib.valid());
        const QString trash = lib.root + "/.pinpoint-trash/Test-Golfer";
        const QString oldEntry = trash + "/" + QDateTime::currentDateTime().addDays(-30).toString("yyyyMMdd-HHmmss")
                                 + "_2026-01-01_Test-Golfer_Wrist_01";
        const QString newEntry = trash + "/" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss")
                                 + "_2026-01-02_Test-Golfer_Wrist_01_swing_0001";
        put(oldEntry + "/session.json", "{}");
        put(newEntry + "/swing.ppsw", "x");
        // A golfer's own session, older than the cutoff, outside the trash: never the purge's.
        const QString kept = makeSession(lib.athleteDir, lib.athlete, today.addDays(-60), 1, false, 1);
        const auto outsideTrash = [&lib] {
            QMap<QString, QString> t = treeOf(lib.root);
            for (auto it = t.begin(); it != t.end();)
                it = it.key().startsWith(SwingPaths::trashFolderName()) ? t.erase(it) : std::next(it);
            return t;
        };
        const QMap<QString, QString> libraryBefore = outsideTrash();
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        const TrashPurge p = hk.purge(lib.root, QDateTime::currentDateTime().addDays(-7));
        check("H1 an entry trashed before the cutoff is deleted for good", p.removed == 1 && !QFileInfo::exists(oldEntry));
        check("H1 one trashed after it stays", QFileInfo::exists(newEntry) && p.failed == 0);
        check("H1 nothing outside the library's trash is touched (an old session of the golfer's included)",
              QFileInfo::exists(kept + "/swing_0001/Face-On.mp4") && outsideTrash() == libraryBefore);
        check("H1 the purge went through the one purge door", app.purges == 1);
        put(oldEntry + "/session.json", "{}");
        Housekeeping::Plan plan;
        plan.libraryRoot = lib.root;
        plan.trashRetentionDays = 7;
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H1 the retention pass purges through the same door, once", app.purges == 2 && r.trashRemoved == 1
                  && !QFileInfo::exists(oldEntry) && QFileInfo::exists(newEntry));
        check("H1 …and lists no athlete when no archiving is switched on", app.lists == 0);
        const TrashPurge all = hk.purge(lib.root);
        check("H1 no cutoff: the whole trash is emptied (\"Empty now\")", all.removed == 1 && SwingPaths::trashEntries(lib.root).isEmpty());
    }

    std::printf("\n=== H2 by age, through the app's Session, from a worker; H3 an InProgress session refused ===\n");
    {
        Library lib;
        check("H2 the scratch library and its athlete", lib.valid());
        const QString old1    = makeSession(lib.athleteDir, lib.athlete, today.addDays(-60), 1, false, 2);
        const QString old2    = makeSession(lib.athleteDir, lib.athlete, today.addDays(-45), 1, false, 1);
        const QString recent  = makeSession(lib.athleteDir, lib.athlete, today.addDays(-10), 1, false, 1);
        const QString todays  = makeSession(lib.athleteDir, lib.athlete, today, 1, false, 1);
        const QString crashed = makeSession(lib.athleteDir, lib.athlete, today.addDays(-50), 1, /*inProgress=*/true, 1);
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());

        // The app's Athlete, and old1's Session held before the pass (a view has it open).
        Athlete *athlete = app.athletes->load(lib.athlete);
        Session *open1   = athlete ? athlete->sessionAt(old1) : nullptr;
        check("H2 the app's Athlete holds old1's Session before the pass", open1 != nullptr);
        QStringList heard;
        if (open1)
            QObject::connect(open1, &Session::sessionArchived, open1, [&heard](const SessionId &id) {
                heard << id.toString() + (QThread::currentThread() == QCoreApplication::instance()->thread() ? "@owner" : "@worker");
            });

        // H3 first, directly: the Session's own command refuses a session in progress (no job, no write, no event).
        {
            Session *s = athlete ? athlete->sessionAt(crashed) : nullptr;
            check("H3 the app's Athlete holds the in-progress session", s && s->inProgress());
            bool fired = false;
            if (s) QObject::connect(s, &Session::sessionArchived, s, [&fired] { fired = true; });
            const SessionArchiveJob job = s ? s->archiveJob(SessionArchiveOptions{ lib.archive, true }) : SessionArchiveJob{};
            const SessionArchiveResult r = s ? s->archive(SessionArchiveOptions{ lib.archive, true }) : SessionArchiveResult{};
            check("H3 Session::archiveJob refuses a session in progress, saying why", !job && !job.refused.error.isEmpty());
            check("H3 Session::archive refuses it: no marker, no mirror", !r.ok && !archivedMark(crashed)
                      && !QFileInfo::exists(lib.archive + "/Test-Golfer/" + QFileInfo(crashed).fileName()));
            check("H3 …and emits no EVT-18", !fired);
        }

        Housekeeping::Plan plan;
        plan.libraryRoot      = lib.root;
        plan.archiveAfterDays = 30;
        plan.archiveLocation  = lib.archive;
        const Housekeeping::Report r = runOnWorker(hk, plan, app);
        check("H2 the ended sessions older than SET-11 are archived (their markers)", archivedMark(old1) && archivedMark(old2));
        check("H2 …mirrored into <archive>/<athlete>/<session>",
              QFileInfo::exists(lib.archive + "/Test-Golfer/" + QFileInfo(old1).fileName() + "/swing_0001/Face-On.mp4"));
        check("H2 …and thinned: its media are no longer in the library", !QFileInfo::exists(old1 + "/swing_0001/Face-On.mp4"));
        check("H2 EVT-18 is heard on the app's one Session, on its own thread",
              open1 && heard == QStringList{ open1->id().toString() + "@owner" });
        check("H2 …and its record reads archived", open1 && open1->entry() && open1->entry()->archived);
        check("H2 no second Athlete: every load answered the app's one instance",
              app.handedOut.size() == 1 && app.handedOut.contains(athlete));
        check("H2 the Session held before the pass is still the Athlete's", athlete && athlete->loadedSession(open1->id()) == open1);
        bool old2Held = false;
        if (athlete)
            for (Session *s : athlete->loadedSessions())
                if (s->entry() && QDir::cleanPath(s->entry()->folder) == QDir::cleanPath(old2)) old2Held = true;
        check("H2 a Session the pass loaded itself is let go again", !old2Held);
        check("H2 counted: 2 archived through their Sessions", r.archived == 2);
        check("H2 a session newer than SET-11 is left alone", !archivedMark(recent));
        check("H2 today's session is never touched", !archivedMark(todays));
        check("H3 the pass leaves the in-progress session alone", !archivedMark(crashed) && r.inProgress == 1);
        check("H2 nothing failed, nothing stopped", r.archiveFailed == 0 && !r.stopped);
        const Housekeeping::Report again = runOnWorker(hk, plan, app);
        check("H2 a second pass archives nothing more", again.archived == 0 && heard.size() == 1 && again.archiveFailed == 0);
    }

    std::printf("\n=== H4 by space: the oldest first, until there is room; the live session skipped ===\n");
    {
        Library lib;
        check("H4 the scratch library and its athlete", lib.valid());
        const QString oldest = makeSession(lib.athleteDir, lib.athlete, today.addDays(-40), 1, false, 1);
        const QString older  = makeSession(lib.athleteDir, lib.athlete, today.addDays(-30), 1, false, 1);
        const QString old    = makeSession(lib.athleteDir, lib.athlete, today.addDays(-20), 1, false, 1);
        const QString recent = makeSession(lib.athleteDir, lib.athlete, today.addDays(-2), 1, false, 1);
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot     = lib.root;
        plan.archiveFloorGb  = 50;
        plan.archiveLocation = lib.archive;
        plan.liveFolder      = oldest;   // the running session's folder: never archived
        // The volume has room again once two sessions have gone.
        plan.freeBytes = [&]() -> qint64 { return (archivedMark(older) && archivedMark(old)) ? qint64(100) << 30 : 0; };
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H4 the live session is skipped", !archivedMark(oldest));
        check("H4 the oldest others go first", archivedMark(older) && archivedMark(old));
        check("H4 …until there is room: the newer one stays", !archivedMark(recent) && r.archived == 2);
    }

    std::printf("\n=== H5 SET-14 off: the raw frames left out ===\n");
    {
        Library lib;
        const QString s = makeSession(lib.athleteDir, lib.athlete, today.addDays(-60), 1, false, 1, /*withRaw=*/true);
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot      = lib.root;
        plan.archiveAfterDays = 30;
        plan.archiveLocation  = lib.archive;
        plan.keepRaw          = false;
        hk.run(plan, &app.owner);
        const QString mirror = lib.archive + "/Test-Golfer/" + QFileInfo(s).fileName() + "/swing_0001";
        check("H5 archived", archivedMark(s) && QFileInfo::exists(mirror + "/Face-On.mp4"));
        check("H5 the raw frames are neither in the archive nor in the library",
              !QFileInfo::exists(mirror + "/Face-On.raw") && !QFileInfo::exists(s + "/swing_0001/Face-On.raw"));
    }

    std::printf("\n=== H6 the library's size (DEC-188) ===\n");
    {
        Library lib;
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        const qint64 base = hk.libraryBytes(lib.root);   // the athlete's own file
        check("H6 the athlete's file counts", base >= QFileInfo(lib.athleteDir + "/athlete.json").size() && base > 0);
        put(lib.root + "/a/one.bin", QByteArray(1000, 'a'));
        put(lib.root + "/a/b/two.bin", QByteArray(2000, 'b'));
        put(lib.root + "/.hidden/three.bin", QByteArray(3000, 'c'));
        check("H6 every file, in sub-folders and hidden ones included", hk.libraryBytes(lib.root) == base + 6000);
        check("H6 the size door handed out answers the same", hk.librarySize()(lib.root, nullptr) == base + 6000);
        for (int i = 0; i < 300; ++i) put(lib.root + QStringLiteral("/many/f%1").arg(i), "x");
        std::atomic_bool stop{ true };
        check("H6 aborted part-way: -1, never a partial sum", hk.libraryBytes(lib.root, &stop) == -1);
    }

    std::printf("\n=== H12 the library's own files, through its door (the shot-ownership plan's phase 5, Q3) ===\n");
    {
        Library lib;
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        // What a swing costs (the Archiving tab's "hours left"): exactly today's measurement — the 30 most recent swings,
        // the sessions newest first, each one's swings newest first, raw frames and all — on the same library.
        QStringList newestFirst;
        for (int d = 0; d < 4; ++d)   // 4 sessions of 9 swings: the 30 stop inside the oldest
            newestFirst << makeSession(lib.athleteDir, lib.athlete, today.addDays(-10 - d), 1, false, 9, /*withRaw=*/d % 2 == 0);
        put(newestFirst.at(1) + "/swing_0003/extra.bin", QByteArray(777, 'e'));   // one swing bigger than the rest
        qint64 bytes = 0;
        int measured = 0;
        for (const QString &folder : std::as_const(newestFirst)) {   // today's loop (archive_controller.cpp before 5.4)
            QStringList swings = SwingPaths::swingFolders(folder);
            std::sort(swings.begin(), swings.end());
            std::reverse(swings.begin(), swings.end());
            for (const QString &sw : swings) {
                if (measured >= 30) break;
                bytes += SessionArchiver::folderBytes(folder + QLatin1Char('/') + sw);
                ++measured;
            }
            if (measured >= 30) break;
        }
        const SwingSizeSample sample = hk.measureSwingSize(newestFirst, 30);
        check(QStringLiteral("H12 hours left: the door measures exactly today's 30 swings (%1 measured, %2 bytes a swing)")
                  .arg(sample.measured).arg(sample.bytesPerSwing),
              measured == 30 && sample.measured == measured && sample.bytesPerSwing == double(bytes) / measured);
        // The trash: its entries and their size, as the tab showed them.
        const QString trash = lib.root + "/" + SwingPaths::trashFolderName() + "/Test-Golfer";
        put(trash + "/20260101-100000_2026-01-01_Test-Golfer_Wrist_01/session.json", QByteArray(100, 's'));
        put(trash + "/20260101-100000_2026-01-01_Test-Golfer_Wrist_01/swing_0001/swing.ppsw", QByteArray(400, 'p'));
        put(trash + "/20260102-100000_2026-01-02_Test-Golfer_Wrist_01_swing_0002/swing.ppsw", QByteArray(250, 'q'));
        const TrashContents t = hk.trashContents(lib.root);
        check("H12 the trash: its two entries and every byte under them", t.entries == 2 && t.bytes == 750.0);
        check("H12 the free space on the library's volume is read", hk.freeBytes(lib.root) > 0);
        check("H12 an archive location is a folder here, or not one", hk.isArchiveLocation(lib.archive)
                  && !hk.isArchiveLocation(lib.root + "/not-made-yet") && !hk.isArchiveLocation(QString()));
        // The launch's write probe: the library can be written, and nothing of the probe stays.
        const QMap<QString, QString> before = treeOf(lib.root);
        check("H12 the library can be written, and the probe leaves nothing behind",
              hk.canWrite(lib.root) && treeOf(lib.root) == before);
    }

    std::printf("\n=== H7 nothing switched on ===\n");
    {
        Library lib;
        const QString s = makeSession(lib.athleteDir, lib.athlete, today.addDays(-60), 1, false, 1);
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot     = lib.root;
        plan.archiveLocation = lib.archive;   // a location alone switches nothing on
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H7 no purge, no athlete listed, nothing archived", app.purges == 0 && app.lists == 0 && !archivedMark(s)
                  && r.archived == 0 && !plan.anythingOn());
    }

    std::printf("\n=== H11 the census and the walk never take a session from the library's trash (#242) ===\n");
    {
        Library lib;
        const QString s = makeSession(lib.athleteDir, lib.athlete, today.addDays(-60), 1, false, 1);
        // A golfer's session trashed whole, in the shape a session folder has one level inside a top-level folder: listed
        // on Windows, where a dot-named folder is not hidden, unless the census skips the trash by name.
        const QString trashed = makeSession(lib.root + "/" + SwingPaths::trashFolderName() + "/Test-Golfer", lib.athlete,
                                            today.addDays(-61), 1, false, 1);
        AppRig app(lib.root);
        const QVector<UnheldSession> found = app.athletes->census(app.athletes->censusInput());
        check("H11 the census finds nothing in the trash", found.isEmpty());
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot      = lib.root;
        plan.archiveAfterDays = 20;
        plan.archiveLocation  = lib.archive;
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H11 the athlete's session is archived, and the trashed one is not touched",
              archivedMark(s) && !archivedMark(trashed) && r.archived == 1 && r.archiveFailed == 0);
    }

    std::printf("\n=== H8 a session no golfer holds: the Unassigned owner's, archived and restored through its Session ===\n");
    {
        Library lib;
        check("H8 the scratch library and its athlete", lib.valid());
        // A second golfer's folder whose athlete.json is gone: a session with its file naming them, and one older than step
        // 2 (no session file; its swings record the golfer), each with a swing.
        const AthleteId gone = AthleteId::fromString(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QString goneDir = lib.root + "/Gone-Golfer";
        const QString lone    = makeSession(goneDir, gone, today.addDays(-35), 1, false, 1);
        const QString legacy  = makeSession(goneDir, gone, today.addDays(-36), 1, false, 1);
        QFile::remove(legacy + "/session.json");
        const QString mine40 = makeSession(lib.athleteDir, lib.athlete, today.addDays(-40), 1, false, 1);
        const QString mine30 = makeSession(lib.athleteDir, lib.athlete, today.addDays(-30), 1, false, 1);
        const QByteArray loneFile = [&] { QFile f(lone + "/session.json"); f.open(QIODevice::ReadOnly); return f.readAll(); }();
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot      = lib.root;
        plan.archiveAfterDays = 20;
        plan.archiveLocation  = lib.archive;
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H8 by age: the two no golfer holds archived through the Unassigned owner's Sessions, the athlete's two "
              "through theirs, nothing refused",
              archivedMark(lone) && archivedMark(legacy) && archivedMark(mine40) && archivedMark(mine30) && r.archived == 4
                  && r.archiveFailed == 0);
        Athlete *u = app.athletes->load(unassignedAthleteId());
        check("H8 …held where they are by the Unassigned owner", u && u->holdsUnheld(lone) && u->holdsUnheld(legacy));
        SessionStore golfers;   // how its golfer names the older one (D3 from the golfer, J-39): never a second id
        const SessionId golferId = golfers.openFolder(legacy, gone);
        Session *legacyHeld = u ? u->sessionAt(legacy) : nullptr;
        check("H8 …the older one under the id its golfer gives it",
              !golferId.isNull() && legacyHeld && legacyHeld->id() == golferId);
        const QByteArray loneAfter = [&] { QFile f(lone + "/session.json"); f.open(QIODevice::ReadOnly); return f.readAll(); }();
        check("H8 …its session file still names its golfer; no session file made for the older one; no record of the "
              "Unassigned owner made",
              QJsonDocument::fromJson(loneAfter).object().value("athleteId").toString() == gone.toString()
                  && !QFileInfo::exists(legacy + "/session.json") && !QFileInfo::exists(lib.root + "/(unassigned)"));
        // By hand: restored through the Unassigned owner's Session too.
        const SessionArchiveResult back = hk.restoreSession(lone, &app.owner, nullptr, {}, {});
        const SessionArchiveResult backLegacy = hk.restoreSession(legacy, &app.owner, nullptr, {}, {});
        for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
        check("H8 restored by hand through the Unassigned owner's Sessions, every swing back",
              back.ok && backLegacy.ok && !archivedMark(lone) && !archivedMark(legacy)
                  && QFileInfo::exists(lone + "/swing_0001/Face-On.mp4") && QFileInfo::exists(legacy + "/swing_0001/Face-On.mp4"));
        check("H8 …its session file as it was before the archive", [&] {
            QFile f(lone + "/session.json");
            return f.open(QIODevice::ReadOnly)
                   && QJsonDocument::fromJson(f.readAll()).object().value("athleteId") == QJsonDocument::fromJson(loneFile).object().value("athleteId");
        }());
    }
    {
        // A session older than step 2 in that folder whose swings record no golfer: no golfer can be named for it, so it
        // is held read-only (its id is only a guess), refused saying why, and nothing of it touched.
        Library lib;
        const AthleteId gone = AthleteId::fromString(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QString goneDir = lib.root + "/Gone-Golfer";
        makeSession(goneDir, gone, today.addDays(-35), 1, false, 1);
        const QString nameless = makeSession(goneDir, AthleteId(), today.addDays(-36), 1, false, 1);
        QFile::remove(nameless + "/session.json");
        const QMap<QString, QString> before = treeOf(nameless);
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot      = lib.root;
        plan.archiveAfterDays = 20;
        plan.archiveLocation  = lib.archive;
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H8 a session no golfer can be named for: refused, saying why, nothing of it touched",
              !archivedMark(nameless) && treeOf(nameless) == before && r.archived == 1 && r.archiveFailed == 1
                  && r.why.join('|').contains("no golfer"));
    }
    {
        // H8u (step 5.1): a no-golfer session an older build left in `unknown/` is the Unassigned owner's, held where it
        // is (J-66), so it is archived through its Session — not by today's path.
        Library lib;
        const QString lone = makeSession(lib.root + "/unknown", AthleteId(), today.addDays(-35), 1, false, 1);
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot      = lib.root;
        plan.archiveAfterDays = 20;
        plan.archiveLocation  = lib.archive;
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H8u a no-golfer session in unknown/: archived through the Unassigned owner's Session",
              archivedMark(lone) && r.archived == 1);
    }
    {
        // Below the floor, one session's room: the oldest of the WHOLE library goes first, whoever holds it.
        Library lib;
        const AthleteId gone = AthleteId::fromString(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QString lone   = makeSession(lib.root + "/Gone-Golfer", gone, today.addDays(-50), 1, false, 1);
        const QString mine40 = makeSession(lib.athleteDir, lib.athlete, today.addDays(-40), 1, false, 1);
        AppRig app(lib.root);
        const Housekeeping hk(app.doors());
        Housekeeping::Plan plan;
        plan.libraryRoot     = lib.root;
        plan.archiveFloorGb  = 50;
        plan.archiveLocation = lib.archive;
        plan.freeBytes = [&]() -> qint64 { return archivedMark(lone) ? qint64(100) << 30 : 0; };
        const Housekeeping::Report r = hk.run(plan, &app.owner);
        check("H8 below the floor the session no golfer holds, the oldest, goes first (through the Unassigned owner's "
              "Session), and then there is room",
              archivedMark(lone) && !archivedMark(mine40) && r.archived == 1 && r.archiveFailed == 0);
    }

    std::printf("\n=== H9 cancel while a GUI step runs: nothing left in use ===\n");
    {
        Library lib;
        const QString a1 = makeSession(lib.athleteDir, lib.athlete, today.addDays(-60), 1, false, 1);
        const QString a2 = makeSession(lib.athleteDir, lib.athlete, today.addDays(-50), 1, false, 1);
        AppRig app(lib.root);
        Athlete *athlete = app.athletes->load(lib.athlete);
        Session *s1 = athlete ? athlete->sessionAt(a1) : nullptr;   // held by a view before the pass
        Session *s2 = athlete ? athlete->sessionAt(a2) : nullptr;
        std::atomic_bool abort{ false };
        HousekeepingDoors doors = app.doors();
        // Cancel is pressed while the GUI thread is inside the pass's first archive step (listing and loading the athletes
        // to find the newest session's — after the walk's own listing), and the step goes on long enough for the worker to
        // see it.
        const auto load = doors.athletes.loadAthlete;
        auto loads = std::make_shared<int>(0);
        doors.athletes.loadAthlete = [load, &abort, loads](const AthleteId &id) {
            if (++*loads == 2) {
                abort = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            return load(id);
        };
        const Housekeeping hk(doors);
        Housekeeping::Plan plan;
        plan.libraryRoot      = lib.root;
        plan.archiveAfterDays = 30;
        plan.archiveLocation  = lib.archive;
        const Housekeeping::Report r = runOnWorker(hk, plan, app, &abort);
        check("H9 the pass stopped after the cancel", r.stopped);
        check("H9 the started step was finished: its session archived and landed, the other not",
              r.archived == 1 && archivedMark(a2) && !archivedMark(a1));
        check("H9 no Session is left in use", s1 && s2 && s1->uses() == 0 && s2->uses() == 0);
    }

    std::printf("\n=== H10 by hand, through the held Session: a current report stays current (5.6b) ===\n");
    {
        namespace io = pinpoint::session_report_io;
        Library lib;
        const QString cur   = makeSession(lib.athleteDir, lib.athlete, today.addDays(-40), 1, false, 2);
        const QString stale = makeSession(lib.athleteDir, lib.athlete, today.addDays(-41), 1, false, 1);
        // The report's fingerprint: it moves with how the swings are stored (the archive's marker), as the real one moves
        // with each document's size and time.
        const ReportFingerprintFn fp = [](const QString &dir) {
            return QStringLiteral("fp-") + (archivedMark(dir) ? QStringLiteral("archived") : QStringLiteral("live"));
        };
        const auto report = [](const QString &dir, const QString &fingerprint) {
            put(io::reportDir(dir) + "/2026-01-01_Test-Golfer_session-report.pdf", "%PDF-1.4 report");
            ReportRecord rec;
            rec.fingerprint = fingerprint;
            rec.pdfName = QStringLiteral("2026-01-01_Test-Golfer_session-report.pdf");
            rec.preparedMs = 1767225600000;
            rec.photosIncluded = true;
            io::writeRecord(dir, rec);
            io::writeInput(dir, ReportInput{ QStringLiteral("The coach's note"), {}, { 1767225600000 }, {} });
        };
        report(cur, fp(cur));
        report(stale, QStringLiteral("fp-before-an-edit"));
        const QByteArray inputBefore = [&] { QFile f(io::inputFile(cur)); f.open(QIODevice::ReadOnly); return f.readAll(); }();
        AppRig app(lib.root);
        Athlete *athlete = app.athletes->load(lib.athlete);
        Session *s = athlete ? athlete->sessionAt(cur) : nullptr;   // held by a view, as the tab's sessions are
        const Housekeeping hk(app.doors());
        int archived = 0;
        if (s) QObject::connect(s, &Session::sessionArchived, [&archived](const SessionId &) { ++archived; });
        SessionArchiveOptions options;
        options.archiveRoot = lib.archive;
        const SessionArchiveResult a = hk.archiveSession(cur, options, &app.owner, nullptr, {}, fp);
        for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
        check("H10 the archive by hand ran through the held Session (EVT-18 on it)",
              s && a.ok && archivedMark(cur) && archived == 1 && s->uses() == 0);
        const ReportRead afterArchive = io::read(cur);
        check("H10 after the archive the report is still current: its fingerprint re-stamped, its other facts kept",
              afterArchive.record.fingerprint == fp(cur) && afterArchive.record.pdfName.endsWith("_session-report.pdf")
                  && afterArchive.record.photosIncluded && afterArchive.record.preparedMs == 1767225600000
                  && reportIsCurrent(afterArchive, fp(cur)));
        const SessionArchiveResult r = hk.restoreSession(cur, &app.owner, nullptr, {}, fp);
        for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
        const ReportRead afterRestore = io::read(cur);
        check("H10 the restore by hand ran through the held Session",
              r.ok && !archivedMark(cur) && s && s->uses() == 0);
        check("H10 after the restore the report is still current",
              afterRestore.record.fingerprint == fp(cur) && reportIsCurrent(afterRestore, fp(cur)));
        const QByteArray inputAfter = [&] { QFile f(io::inputFile(cur)); f.open(QIODevice::ReadOnly); return f.readAll(); }();
        check("H10 report_input.json (FILE-SESS-13) untouched by either restamp", !inputBefore.isEmpty() && inputAfter == inputBefore);
        const SessionArchiveResult st = hk.archiveSession(stale, options, &app.owner, nullptr, {}, fp);
        for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
        check("H10 a report out of date before the archive stays out of date",
              st.ok && archivedMark(stale) && io::read(stale).record.fingerprint == QLatin1String("fp-before-an-edit"));
    }

    std::printf("\n%s: %d of %d checks passed\n", g_fail ? "FAIL" : "PASS", g_run - g_fail, g_run);
    return g_fail ? 1 : 0;
}
