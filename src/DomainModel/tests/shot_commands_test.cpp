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

// THE SHOT'S COMMANDS FOR ITS OWN FACTS, AND TODAY'S WRITERS FORWARDING TO THEM (refactor step 3.4b-i;
// build/refactor/step-3/BRIEF.md §4.3, §4.12, §6 row 3.4b). Over the REAL athlete store, session store and swing
// door, on a temporary library (QTemporaryDir) and temporary settings — never the share, never the OS trash.
//
// ⚠ EVERY EXPECTATION COMES FROM A STATED CONTRACT, NEVER FROM RUNNING THE CODE: information_model.md CLS-SHOT,
// CLS-SESSION, P10, FILE-SHOT-02, FILE-SHOT-12, FILE-SESS-02, OBJ-TUNING-LOG; EVT-04/05/06/07/08/10/21/22;
// DEC-43, DEC-69, DEC-70, DEC-94, DEC-103, DEC-126, DEC-187.
//
//   C1  rate and note: saved on the review (its rating, its note), NO event (DEC-70)
//   C2  setDeclaredClub: review.club; EVT-21 once
//   C3  correctClub: review.clubOverride; EVT-04 once; the same club again changes nothing and emits nothing
//   C4  excludeReading: review.excluded; EVT-05 once; again, nothing
//   C5  setShotIntent: review.shotIntent; EVT-07 once — now, and on a worker (SaveLater: the event only once the
//       save has landed, on this thread, then `done` once)
//   C6  correctLabel: review.labelCorrections; EVT-06 once; the Athlete appends ONE tuning-log line with the
//       correction (DEC-43), in the athlete's folder
//   C7  completeCapture (a launch monitor reading, a phone clip's stream): saved; EVT-22 once per saved command
//       (the repository folds the same reading in again as a write, so a repeat emits once more)
//   C8  the markup truth: saved and read back; no event (DEC-187)
//   C9  A FAILED SAVE EMITS NOTHING AND IS REPORTED (DEC-126): a shot with no document — every command answers
//       not-ok with the reason, no event, no tuning line; on a worker `done` is told the failure
//   C10 the Session's intent: setSessionIntent (focus, miss, a screen answer) EVT-10, setIntentRun EVT-08; field by
//       field, the caller's `held` for a field the file does not hold yet (J-33)
//   C11 the door (`app`): a held shot's command is reached and saved; a folder no Session holds is not reached
//       and nothing is written (the caller keeps today's path: N1)
//   C12 THE CAROUSEL'S EDITS GO TO THE SHOT: ShotListModel with the door — the rating saved by Shot::rate (the
//       rating alone); the declared club EVT-21, the board's club EVT-04, its exclusion EVT-05; without a door,
//       today's write-through (rating, note and club together)
//   C13 (moved to session_diagnostics_model_test in refactor 5.4a, onto the adapter) A PANEL EDIT THROUGH THE OLD MODEL EMITS THE SAME EVENT: SessionDiagnosticsModel's setShotIntent → EVT-07,
//       correctOutcome → EVT-06 (and the Athlete's tuning line), declareMiss → EVT-10, setIntentFrom → EVT-08,
//       each saved where it always was; flagForReview → the Athlete appends its "flag" line (one writer of the
//       tuning log: review 1), no event
//   (refactor step 3.4b-ii: the rows and the readers)
//   C14 applyAnalysis: re-analysis's write-back by the Shot (writeAnalysis), EVT-02 once when it changed the
//       document, nothing when it did not (a launch-monitor-only shot whose rows are current); the Session hears it.
//       THE SUMMARY IS THE SHOT'S: read from its document (the repository's cheap read), then kept and updated by
//       its own commands' saves; a late part or a re-analysis makes it read again; a failed save changes nothing
//   C15 THE CAROUSEL'S ROWS OVER THE SHOTS: a session load lists the Session's Shots (rows made from their summaries,
//       the swingDir as today's text); an edit's row shows what the Shot holds after the save, so a refused save
//       leaves the row as the shot is; a live row's review facts are its Shot's; the carousel's delete is the
//       Session's (Session::trashShot: EVT-03, the Shot let go, the number never reissued); without a door, today's
//       paths (its own load, edit and trash)
//   C16 RE-ANALYSIS THROUGH THE SHOT: ReanalysisController reads a held shot through the Shot's RecordingSource (the
//       analysis stubbed, it records what it was handed) and writes back by Shot::applyAnalysis through `app`
//       (EVT-02 once); a launch-monitor-only shot's rows through the Shot too (current: no event); a shot no Session
//       holds keeps today's write through the repository; and (round 2, review 1 CN-1) a camera shot whose folder the
//       launch monitor filled (the rescue: allocated captured, its document device-only) is routed by its DOCUMENT's
//       classification, as before — its rows refreshed through the Shot, never analysed (53a3bb0a)
//   (#294) C16h a quit during a re-analysis: stopForQuit drops the queue, the swing in flight sees its stop (the
//       stub waits for it), and nothing is written, even a result that comes back ok; both swings' files are
//       byte-identical before and after, the controller holds neither, and it starts nothing more
//   (round 2, CN-3b) C16g the Shot's write-back of a camera shot writes the same document and the same swing-file bytes
//       as HEAD's path (persistReanalysis straight to the repository), for the same result and options
//   (round 2, CN-2) C15k a session its Athlete already holds is answered from memory: its session.json unreadable,
//       Athlete::sessionAt still answers the same Session (nothing is read again per row, edit or refresh)
//   C24 A SHOT'S SIDECARS ARE ITS OWN (the shot-ownership plan's phase 5): reading a JSON-era shot's summary writes nothing
//       itself; the Shot keeps the sidecar the read rebuilt, never while another writer holds the session's lock, never
//       with the archive marker there; and the Shot's own read never waits for another writer's lock (C24e)
//   C25 THE ARCHIVE AND THE RESTORE WRITE INTO A SWING ONLY THROUGH ITS SHOT (phase 5): the stub, the conversion before it
//       and the merged review are its Shot's commands; a club merged from an edit made on the stub by another computer
//       raises EVT-21; the documents and raw frames come back whole; a swing with no commands is left whole, a restore
//       missing one refused; the job runs after its Shots are gone
//   C26 A RESTORE PUTS BACK ONLY THE LIBRARY'S STUBS: a swing trashed while archived (or after an earlier restore) is not put
//       back and never blocks the restore, its archive copy left as it is; a whole document is never overwritten; a swing
//       with no Shot's commands (a JSON-era one included) and a swing_* folder that is not a shot are left untouched; a
//       swing folder that appeared since the Shots were listed gets its Shot
//   C27 an edit in the restore window (on the stub before the copy-back, on the restored document after) is announced once
//   C28 with no Shot's commands an archive and a restore are refused and move nothing
//   C29 a fresh run's restore announces a club changed on the stub by another computer once, nothing else
//   C30 a shot's archive commands refuse another shot's swing (the same session's other, another session's same number)
//   C31 a restore stopped part-way (after a swing's first file, or after its document) loses nothing: run again, every
//       archived file is back byte for byte, and the marker goes only then
//   C32 a stub that cannot be read is kept as it is, named, and the session stays archived
//   C33 a swing whose stub has gone (deleted by hand, lost) is put back from the archive, every file of it
//   C34 THE MOVE TO A GOLFER GOES THROUGH THE SESSION (SES-T15; the shot-ownership plan's phase 5): refused while a swing's
//       review edit is still being saved on a worker, nothing moved; through once it has landed — and it rewrites no shot
//       document: field by field only session.json's athleteId changes; every swing's document and media byte-identical
//   C35 EVERY VIEW SHOWS AN EDIT (REQ-REL-4; DEC-70 as changed 26 Nov 2026; #206): two carousels over ONE Session (the
//       live one and the review's): a rating, a note and a club edited through the first are on disk, and the second's
//       row shows each and says so (dataChanged) without a reload. The club (EVT-21) is the control
//   C36 A RE-ANALYSIS THE GOLFER ASKS FOR KEEPS THEIR INPUT (REQ-LIB-31; #356): through the app's path (C16), a shot
//       carrying a rating, a note, both club corrections, its other review input, the markup truth of both views and the
//       Athlete's reference swing is re-analysed; the analysis on disk is the new one, and every input is as it was, on
//       disk and through its owner. The coach's drawn marks are never stored (the telestrator is in memory only), so
//       none are checked
//
//   cmake --build build/tests --target shot_commands_test -j 6
//   ctest --test-dir build/tests -R '^shot_commands_test$' --output-on-failure

#include "../athlete.h"
#include "session_test_access.h"   // a fixture staged by copying is announced as its first write
#include "../session.h"
#include "../shot.h"
#include "../../App/app.h"
#include "../../App/app_state.h"
#include "../../App/session_shot_source.h"
#include "../../Core/pp_settings.h"
#include "../../Core/same_folder.h"
#include "../../Stores/athlete_files.h"
#include "../../Stores/athlete_store.h"
#include "../../Stores/rule_data_install.h"
#include "../../Stores/session_diagnostics_files.h"
#include "../../Stores/session_files.h"
#include "../../Stores/session_store.h"
#include "../../Stores/swing_doc.h"
#include "../../Stores/swing_store.h"
#include "../../Stores/swing_store_repository.h"
#include "../../Stores/swing_paths.h"
#include "../../Stores/session_archiver.h"   // SessionArchiveRun: the app's path for a folder no Session holds (C28)
#include "../../Vocabulary/Club/club_vocabulary.h"   // canonicalClubId (C25)
#include "../../Stores/swing_video_writer.h"   // SwingExportJob, SwingExportResult: the fake video writer (C22)
#include "../../Gui/diagnostics/session_diagnostics_model.h"
#include "../../Gui/shot/reanalysis_controller.h"
#include "../../Gui/shot/shot_list_model.h"
#include "../../Vocabulary/Analysis/swing_analysis.h"
#include "../../Analysis/capture_integrity_check.h"
#include "../../Vocabulary/LaunchMonitor/launch_monitor_reading.h"

#include <QCoreApplication>
#include <QMap>
#include <QDirIterator>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>

#include <new>
#include <stdexcept>
#include <QSemaphore>
#include <QPointer>
#include <QUuid>

#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>
#include <utility>
#include <vector>
#include "../../Core/folder_lock.h"
#include "../../Core/tests/isolated_stores.h"   // pinpoint::test::IsolatedStores (#187)
#include "../../Core/tests/refused_file.h"      // pinpoint::test::RefusedFile: a save made to fail on every platform (#244)
#include "write_keys_for_tests.h"   // the tests' write keys (phase 3b)

using namespace pinpoint;

// THE ANALYSIS, STUBBED (C16): re-analysis's analysis half needs the whole pipeline; this test is about where the
// shot is read from and where it is written back, so the stub records the source it was handed and answers a
// result set here (the reanalysis_controller_test's stub, with a memory).
namespace {
ShotRef                         g_stubReadShot;
bool                            g_stubHadReader = false;
std::atomic<int>                g_stubCalls{ 0 };
pinpoint::analysis::ReanalyzeResult g_stubResult;
// C16h (#294): the stub runs until its stop is set (at most 5 s), as a stage in flight does, and says it saw it.
std::atomic<bool>               g_stubWaitForStop{ false };
std::atomic<bool>               g_stubSawStop{ false };
}
namespace pinpoint::analysis {
ReanalyzeResult reanalyzeShot(const RecordingSource &source, const ReanalyzeOptions &opts)
{
    ++g_stubCalls;
    g_stubReadShot  = source.shot();
    g_stubHadReader = !source.isNull();
    if (g_stubWaitForStop.load()) {
        QElapsedTimer t;
        t.start();
        while (!(opts.stop && opts.stop->load()) && t.elapsed() < 5000)
            QThread::msleep(2);
        g_stubSawStop = opts.stop && opts.stop->load();
    }
    return g_stubResult;   // ok, with an analysis: the controller must still write nothing once stopped
}
} // namespace pinpoint::analysis

static int g_fail = 0;
static int g_run  = 0;

static void check(const QString &label, bool ok)
{
    ++g_run;
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", qPrintable(label));
    if (!ok) ++g_fail;
}

#ifndef PP_LIVE_SWINGS_DIR
#  define PP_LIVE_SWINGS_DIR "."
#endif

static const QString kSwing = QStringLiteral("swing");
static const QString kPat   = QStringLiteral("date-name-type");

// One scratch library: the real stores and doors over it, one athlete made by the athlete store, and `app`.
struct Rig {
    QTemporaryDir                                  dir;
    SessionStore                                   store;
    std::unique_ptr<SwingStoreRecordingRepository> recordings;
    std::unique_ptr<AthleteStore>                  athletes;
    Athlete                                       *athlete = nullptr;
    std::unique_ptr<App>                           app;
    QStringList                                    events;   // every event heard, in order

    Rig()
    {
        store.setLockWaitForTest(200);
        store.setOsTrashForTest(false);   // never the OS trash
        recordings = std::make_unique<SwingStoreRecordingRepository>(store);
        const QString lib = dir.path() + QStringLiteral("/lib");
        QDir().mkpath(lib);
        athletes = std::make_unique<AthleteStore>([lib] { return lib; }, &store);
        athletes->setOsTrashForTest(false);
        athletes->setLockWaitForTest(200);
        athletes->setShotDoors({ recordings.get(), nullptr });
        AthleteRecord r;
        r.name = QStringLiteral("Command Golfer");
        athlete = athletes->create(pinpoint::WriteKeysForTests::athlete(), r).athlete;
        app = std::make_unique<App>([this] { return athlete; });
    }

    void listen(Shot *s)
    {
        const auto rec = [this](const char *evt) {
            return [this, evt](const ShotRef &r) { events << QString::fromLatin1(evt) + QLatin1Char(' ') + r.toString(); };
        };
        QObject::connect(s, &Shot::declaredClubChanged, s, rec("EVT-21"), Qt::DirectConnection);
        QObject::connect(s, &Shot::clubCorrected,       s, rec("EVT-04"), Qt::DirectConnection);
        QObject::connect(s, &Shot::readingExcluded,     s, rec("EVT-05"), Qt::DirectConnection);
        QObject::connect(s, &Shot::labelCorrected,      s, rec("EVT-06"), Qt::DirectConnection);
        QObject::connect(s, &Shot::shotIntentChanged,   s, rec("EVT-07"), Qt::DirectConnection);
        QObject::connect(s, &Shot::captureCompleted,    s, rec("EVT-22"), Qt::DirectConnection);
        QObject::connect(s, &Shot::reviewed,            s, rec("EVT-25"), Qt::DirectConnection);
    }
    void listen(Session *s)
    {
        QObject::connect(s, &Session::sessionIntentChanged, s,
                         [this](const SessionId &id) { events << QStringLiteral("EVT-10 ") + id.toString(); });
        QObject::connect(s, &Session::intentRunChanged, s,
                         [this](const SessionId &id) { events << QStringLiteral("EVT-08 ") + id.toString(); });
    }
    QString tuningLog() const { return AthleteFiles::tuningLogFile(athlete->folder()); }
};

static QString ev(const char *evt, const ShotRef &r) { return QString::fromLatin1(evt) + QLatin1Char(' ') + r.toString(); }
static QString ev(const char *evt, const SessionId &id) { return QString::fromLatin1(evt) + QLatin1Char(' ') + id.toString(); }

// A shot of `s` with a real swing document (a corpus fixture, as golfer_input_test stages them).
static Shot *shotWithDocument(Session *s, Rig &rig)
{
    SwingAllocation a;
    Shot *shot = s->addShot(recording::ShotKind::Captured, &a);
    if (!shot) return nullptr;
    const QString src = QDir(QLatin1String(PP_LIVE_SWINGS_DIR)).filePath(QStringLiteral("rich_7iron/swing.json"));
    if (!QFile::copy(src, QDir(a.swingFolder).filePath(QStringLiteral("swing.json")))) return nullptr;
    rig.listen(shot);
    return shot;
}

static QJsonObject reviewOf(Rig &rig, const ShotRef &ref)
{
    return SwingStore::load(rig.recordings->swingFolder(ref)).value(QStringLiteral("review")).toObject();
}

static QList<QJsonObject> tuningLines(const QString &path)
{
    QList<QJsonObject> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return out;
    for (const QByteArray &line : f.readAll().split('\n'))
        if (!line.trimmed().isEmpty()) out << QJsonDocument::fromJson(line).object();
    return out;
}

static lm::LaunchMonitorReading reading(const char *id)
{
    lm::LaunchMonitorReading r;
    r.deviceShotId  = QString::fromLatin1(id);
    r.deviceKind    = QStringLiteral("fsx2020");
    r.clubheadSpeed = 80.0;
    r.ballSpeed     = 112.0;
    r.launchAngle   = 17.0;
    return r;
}

static bool waitFor(const std::function<bool()> &cond, int ms = 10000)
{
    QElapsedTimer t;
    t.start();
    while (!cond() && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return cond();
}

// ── C1–C9: the Shot's commands ───────────────────────────────────────────────────────────────────────────

static void shotCommands()
{
    std::printf("\nC1–C9: the Shot's commands save, then emit once; a failed save emits nothing and is reported\n");
    Rig rig;
    check(QStringLiteral("C0 a library, an athlete made by its store"), rig.dir.isValid() && rig.athlete);
    if (!rig.athlete) return;
    Session *s = rig.athlete->startSession(kSwing, kPat);
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C0b a session and a shot with its document"), s && shot);
    if (!shot) return;
    const ShotRef ref = shot->ref();

    // C1
    QJsonObject rest = reviewOf(rig, ref);
    rest.remove(QStringLiteral("rating"));
    WriteResult w = shot->rate(4);
    QJsonObject now = reviewOf(rig, ref);
    check(QStringLiteral("C1a rate: saved"), w.ok() && now.value(QStringLiteral("rating")).toInt() == 4);
    now.remove(QStringLiteral("rating"));
    check(QStringLiteral("C1b …the rating alone: every other review key as it was (no club declared by a rating)"), now == rest);
    w = shot->note(QStringLiteral("felt thin"));
    check(QStringLiteral("C1c note: saved"), w.ok() && reviewOf(rig, ref).value(QStringLiteral("note")).toString() == QStringLiteral("felt thin"));
    check(QStringLiteral("C1d a rating and a note each emit EVT-25 once (GU-15, which changed DEC-70)"),
          rig.events == QStringList{ ev("EVT-25", ref), ev("EVT-25", ref) });

    // C2
    rig.events.clear();
    w = shot->setDeclaredClub(QStringLiteral("6 IRON"));
    check(QStringLiteral("C2a setDeclaredClub: review.club"), w.ok() && reviewOf(rig, ref).value(QStringLiteral("club")).toString() == QStringLiteral("6 IRON"));
    check(QStringLiteral("C2b EVT-21 once"), rig.events == QStringList{ ev("EVT-21", ref) });

    // C3
    rig.events.clear();
    w = shot->correctClub(QStringLiteral("5 IRON"));
    check(QStringLiteral("C3a correctClub: review.clubOverride"), w.changed() && reviewOf(rig, ref).value(QStringLiteral("clubOverride")).toString() == QStringLiteral("5 IRON"));
    check(QStringLiteral("C3b EVT-04 once"), rig.events == QStringList{ ev("EVT-04", ref) });
    w = shot->correctClub(QStringLiteral("5 IRON"));
    check(QStringLiteral("C3c the same club again: Unchanged, no event"), w.status == WriteResult::Status::Unchanged && rig.events.size() == 1);

    // C4
    rig.events.clear();
    w = shot->excludeReading(true);
    check(QStringLiteral("C4a excludeReading: review.excluded"), w.changed() && reviewOf(rig, ref).value(QStringLiteral("excluded")).toBool());
    check(QStringLiteral("C4b EVT-05 once"), rig.events == QStringList{ ev("EVT-05", ref) });
    w = shot->excludeReading(true);
    check(QStringLiteral("C4c again: Unchanged, no event"), w.status == WriteResult::Status::Unchanged && rig.events.size() == 1);

    // C5
    rig.events.clear();
    w = shot->setShotIntent(QStringLiteral("fade"));
    check(QStringLiteral("C5a setShotIntent: review.shotIntent"), w.changed() && reviewOf(rig, ref).value(QStringLiteral("shotIntent")).toString() == QStringLiteral("fade"));
    check(QStringLiteral("C5b EVT-07 once"), rig.events == QStringList{ ev("EVT-07", ref) });
    rig.events.clear();
    QThreadPool pool;
    pool.setMaxThreadCount(1);
    int doneCalls = 0;
    WriteResult doneWith;
    shot->setShotIntent(QStringLiteral("draw"), false, SaveLater{ &pool, [&](const WriteResult &r) { ++doneCalls; doneWith = r; } });
    pool.waitForDone();
    check(QStringLiteral("C5c on a worker: no event before the save's landing is handled on this thread"), rig.events.isEmpty() && doneCalls == 0);
    check(QStringLiteral("C5d …then EVT-07 once and `done` once, with the save's result"),
          waitFor([&] { return doneCalls == 1; }) && rig.events == QStringList{ ev("EVT-07", ref) } && doneWith.ok()
              && reviewOf(rig, ref).value(QStringLiteral("shotIntent")).toString() == QStringLiteral("draw"));

    // C6
    rig.events.clear();
    QFile::remove(rig.tuningLog());
    LabelCorrectionNote note;
    note.family = QStringLiteral("direction"); note.detected = QStringLiteral("push"); note.corrected = QStringLiteral("pull");
    note.measures = QJsonObject{ { QStringLiteral("face"), 1.5 } };
    note.sessionName = QStringLiteral("the-session"); note.swingDir = QStringLiteral("/elsewhere/swing_0001");
    w = shot->correctLabel({ LabelCorrection{ QStringLiteral("direction"), QStringLiteral("push"), QStringLiteral("pull") } }, note);
    const QJsonArray lc = reviewOf(rig, ref).value(QStringLiteral("labelCorrections")).toArray();
    check(QStringLiteral("C6a correctLabel: review.labelCorrections"),
          w.changed() && lc.size() == 1 && lc.first().toObject().value(QStringLiteral("to")).toString() == QStringLiteral("pull"));
    check(QStringLiteral("C6b EVT-06 once"), rig.events == QStringList{ ev("EVT-06", ref) });
    const QList<QJsonObject> lines = tuningLines(rig.tuningLog());
    check(QStringLiteral("C6c the Athlete appended ONE tuning line, in its folder (DEC-43)"), lines.size() == 1);
    if (!lines.isEmpty()) {
        const QJsonObject l = lines.first();
        check(QStringLiteral("C6d …today's keys and values"),
              l.value(QStringLiteral("kind")).toString() == QStringLiteral("correction")
                  && l.value(QStringLiteral("session")).toString() == QStringLiteral("the-session")
                  && l.value(QStringLiteral("shotId")).toInt() == ref.swingNumber()
                  && l.value(QStringLiteral("swingDir")).toString() == QStringLiteral("/elsewhere/swing_0001")
                  && l.value(QStringLiteral("family")).toString() == QStringLiteral("direction")
                  && l.value(QStringLiteral("detected")).toString() == QStringLiteral("push")
                  && l.value(QStringLiteral("corrected")).toString() == QStringLiteral("pull")
                  && l.value(QStringLiteral("measures")).toObject().value(QStringLiteral("face")).toDouble() == 1.5
                  && l.value(QStringLiteral("atMs")).toDouble() > 0);
    }

    // C7
    rig.events.clear();
    w = shot->completeCapture(reading("c7"));
    check(QStringLiteral("C7a completeCapture (a reading): saved"), w.ok());
    check(QStringLiteral("C7b EVT-22 once when it changed the shot"),
          rig.events == (w.changed() ? QStringList{ ev("EVT-22", ref) } : QStringList{}) && w.changed());
    // The same reading again: the repository folds it in again (idempotent in content, its status Written:
    // RecordingRepository::completeCapture), so the command saved and emits once more — once per saved command.
    w = shot->completeCapture(reading("c7"));
    check(QStringLiteral("C7c the same reading again: saved again, exactly one more EVT-22"),
          w.ok() && rig.events.size() == (w.changed() ? 2 : 1));
    const int before = rig.events.size();
    StreamArrival arrival;
    arrival.alias = QStringLiteral("phone");
    arrival.origin.transport = QStringLiteral("ppcp");
    arrival.origin.captureId = QStringLiteral("cap-1");
    arrival.origin.completeness = QStringLiteral("complete");
    w = shot->completeCapture(arrival);
    check(QStringLiteral("C7d completeCapture (a phone clip's stream): saved, EVT-22 once"),
          w.changed() && rig.events.size() == before + 1 && rig.events.last() == ev("EVT-22", ref));

    // C8
    rig.events.clear();
    const QJsonObject truth{ { QStringLiteral("schema"), QStringLiteral("probe") }, { QStringLiteral("events"), QJsonArray{} } };
    w = shot->setMarkupTruth(TruthView::FaceOn, truth);
    check(QStringLiteral("C8a the markup truth: saved and read back"),
          w.ok() && rig.recordings->truth(ref, TruthView::FaceOn).value(QStringLiteral("schema")).toString() == QStringLiteral("probe"));
    check(QStringLiteral("C8b no event (DEC-187)"), rig.events.isEmpty());

    // C9
    std::printf("\n");
    SwingAllocation a;
    Shot *bare = s->addShot(recording::ShotKind::Captured, &a);   // its folder, no document
    check(QStringLiteral("C9a a shot with no document"), bare != nullptr);
    if (!bare) return;
    rig.listen(bare);
    rig.events.clear();
    const int linesBefore = tuningLines(rig.tuningLog()).size();
    const QList<WriteResult> results{
        bare->rate(3), bare->note(QStringLiteral("x")), bare->setDeclaredClub(QStringLiteral("7 IRON")),
        bare->correctClub(QStringLiteral("7 IRON")), bare->excludeReading(true), bare->setShotIntent(QStringLiteral("fade")),
        bare->correctLabel({ LabelCorrection{ QStringLiteral("direction"), QStringLiteral("push"), QStringLiteral("pull") } }, note),
        bare->completeCapture(reading("c9")), bare->completeCapture(arrival),
    };
    bool allRefused = true, allSay = true;
    for (const WriteResult &r : results) {
        allRefused = allRefused && !r.ok();
        allSay     = allSay && !r.error.isEmpty();
    }
    check(QStringLiteral("C9b every command's save refused (not ok)"), allRefused);
    check(QStringLiteral("C9c …each reported with its reason (DEC-126)"), allSay);
    check(QStringLiteral("C9d no event at all"), rig.events.isEmpty());
    check(QStringLiteral("C9e no tuning line for a correction that was not saved"), tuningLines(rig.tuningLog()).size() == linesBefore);
    doneCalls = 0;
    bare->setShotIntent(QStringLiteral("draw"), false, SaveLater{ &pool, [&](const WriteResult &r) { ++doneCalls; doneWith = r; } });
    check(QStringLiteral("C9f on a worker: `done` told the failure once, no event"),
          waitFor([&] { return doneCalls == 1; }) && !doneWith.ok() && rig.events.isEmpty());
}

// ── C10: the Session's intent ───────────────────────────────────────────────────────────────────────────

static void sessionIntent()
{
    std::printf("\nC10: the Session's intent: field by field, EVT-10 / EVT-08\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    check(QStringLiteral("C10a a session"), s != nullptr);
    if (!s) return;
    rig.listen(s);
    SessionInput held;   // the caller's: a miss the file does not hold yet (J-33's fallback)
    held.declaredMiss  = QStringLiteral("slice");
    held.screenAnswers = QMap<QString, bool>();
    held.intentRuns    = QVector<IntentRun>();
    SessionIntentEdit focus;
    focus.focus = DeclaredFocus{ QStringLiteral("over_the_top"), 2 };
    WriteResult w = s->setSessionIntent(focus, held);
    SessionInputRead r = rig.store.readSessionInput(s->id());
    check(QStringLiteral("C10b the focus written, and the held miss for the field the file did not hold"),
          w.ok() && r.state == SessionInputRead::State::Read && r.input.declaredFocus
              && r.input.declaredFocus->conditionId == QStringLiteral("over_the_top") && r.input.declaredMiss
              && *r.input.declaredMiss == QStringLiteral("slice"));
    check(QStringLiteral("C10c EVT-10 once"), rig.events == QStringList{ ev("EVT-10", s->id()) });

    rig.events.clear();
    SessionIntentEdit screen;
    screen.screenId = QStringLiteral("early_extension");
    screen.screenPresent = true;
    SessionInput heldOther;   // a held value that differs from the file: the file's wins
    heldOther.declaredMiss = QStringLiteral("hook");
    w = s->setSessionIntent(screen, heldOther);
    r = rig.store.readSessionInput(s->id());
    check(QStringLiteral("C10d a screen answer added; the file's miss kept over a different held one"),
          w.ok() && r.input.screenAnswers && r.input.screenAnswers->value(QStringLiteral("early_extension"))
              && *r.input.declaredMiss == QStringLiteral("slice"));
    check(QStringLiteral("C10e EVT-10 once"), rig.events == QStringList{ ev("EVT-10", s->id()) });

    rig.events.clear();
    w = s->setIntentRun({ IntentRun{ 3, QStringLiteral("fade") } }, {});
    r = rig.store.readSessionInput(s->id());
    check(QStringLiteral("C10f the intent run written"),
          w.ok() && r.input.intentRuns && r.input.intentRuns->size() == 1 && r.input.intentRuns->first().shape == QStringLiteral("fade"));
    check(QStringLiteral("C10g EVT-08 once"), rig.events == QStringList{ ev("EVT-08", s->id()) });
}

// ── C11, C12: the door and the carousel ─────────────────────────────────────────────────────────────────

static void doorAndCarousel()
{
    std::printf("\nC11–C12: the door (`app`) and the carousel's edits\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C11a a session and a shot"), shot != nullptr);
    if (!shot) return;
    const ShotRef ref = shot->ref();
    const QString sessionFolder = s->entry()->folder;

    ForwardResult f = rig.app->rate(sessionFolder, ref, 2);
    check(QStringLiteral("C11b a held shot: reached, saved"), f.reached && f.result.ok() && reviewOf(rig, ref).value(QStringLiteral("rating")).toInt() == 2);
    f = rig.app->rate(rig.dir.path() + QStringLiteral("/elsewhere"), ref, 5);
    check(QStringLiteral("C11c a folder no athlete holds: not reached, nothing written"),
          !f.reached && reviewOf(rig, ref).value(QStringLiteral("rating")).toInt() == 2);
    f = rig.app->rate(sessionFolder, ShotRef(SessionId::create(), 1), 5);
    check(QStringLiteral("C11d another session's ShotRef: not reached"), !f.reached);
    rig.events.clear();
    f = rig.app->correctClub(sessionFolder, ref, QStringLiteral("8 IRON"));
    check(QStringLiteral("C11e through the door, the Shot's event"), f.reached && f.result.changed() && rig.events == QStringList{ ev("EVT-04", ref) });

    // C12: the carousel, a view of the Session (refactor step 5.2; R-QML-5)
    ShotListModel model;
    model.setSource(shotSourceOf(s));
    const int id = model.rowCount() == 1 ? model.data(model.index(0), ShotListModel::ShotIdRole).toInt() : -1;
    check(QStringLiteral("C12a the carousel holds the shot"), id > 0);
    rig.events.clear();
    QJsonObject before = reviewOf(rig, ref);
    before.remove(QStringLiteral("rating"));
    model.setRating(id, 5);
    QJsonObject after = reviewOf(rig, ref);
    check(QStringLiteral("C12b the rating saved by the Shot"), after.value(QStringLiteral("rating")).toInt() == 5);
    after.remove(QStringLiteral("rating"));
    check(QStringLiteral("C12c …the rating alone: every other review key as it was"), after == before);
    check(QStringLiteral("C12d …and EVT-25 once (GU-15)"), rig.events == QStringList{ ev("EVT-25", ref) });
    rig.events.clear();
    model.setClub(id, QStringLiteral("9 IRON"));
    model.setLmClubOverride(id, QStringLiteral("PITCHING WEDGE"));
    model.setLmExcluded(id, true);
    check(QStringLiteral("C12e the declared club, the board's club, its exclusion: EVT-21, EVT-04, EVT-05, once each"),
          rig.events == QStringList{ ev("EVT-21", ref), ev("EVT-04", ref), ev("EVT-05", ref) });
    const QJsonObject rv = reviewOf(rig, ref);
    check(QStringLiteral("C12f …saved to today's keys"),
          rv.value(QStringLiteral("club")).toString() == QStringLiteral("9 IRON")
              && rv.value(QStringLiteral("clubOverride")).toString() == QStringLiteral("PITCHING WEDGE")
              && rv.value(QStringLiteral("excluded")).toBool());

    // A view no Session is given to (no factory, or none holds the folder): no rows of its own, nothing written.
    ShotListModel plain;
    plain.showSession(sessionFolder);
    rig.events.clear();
    const QJsonObject beforePlain = reviewOf(rig, ref);
    plain.setNote(1, QStringLiteral("not saved"));
    check(QStringLiteral("C12g no Session: no rows of its own; nothing written, no event"),
          plain.rowCount() == 0 && reviewOf(rig, ref) == beforePlain && rig.events.isEmpty());
}

// ── V1–V8: the carousel as a view of the Session (refactor step 5.2; R-QML-5, DEC-199) ──────────────────────────
//   V1 EVT-01 (the document lands) inserts one row; no reset
//   V2 a Shot's event from elsewhere (a panel's club, intent, a late reading: EVT-21, 07, 22) changes its row only
//   V3 EVT-03 from elsewhere removes the row; shotTrashed once
//   V4 a re-analysis (EVT-02): the row keeps its id and place; app.state's selection and the replay are kept
//   V5 End (the capture target lets go, today's session the same): no reset, the same ids, the selection kept
//   V6 re-entering the screen (the same live folder): no reset
//   V7 the Session trashed (EVT-20): the view empties, nothing dangles
//   V8 a camera shot that saved nothing, then its device-only document: one row, the same id
//   V9 (lateClipOnTheCard) a late phone clip (EVT-22): the rewrite tells the card its video flag and thumbnail (#208)
static void carouselView()
{
    std::printf("\nV1–V8: the carousel as a view of the Session\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *first = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("V0 a session with a shot"), first != nullptr);
    if (!first) return;
    pinpoint::SessionTestAccess::announce(*s, first->ref());
    const QString folder = s->entry()->folder;

    // app.state over this session, as main.cpp wires it: the live carousel follows liveSessionChanged.
    App &app = *rig.app;
    AppState &st = *app.state();
    QString capture = folder, loaded;
    QStringList stops;
    AppStateDoors d;
    d.currentAthlete = [&rig] { return rig.athlete; };
    d.sessionAt      = [&app](const QString &f) { return app.sessionAt(f); };
    d.captureFolder  = [&capture] { return capture; };
    d.closeCaptureSession = [&capture, &st] { capture.clear(); st.refreshCaptureTarget(); };
    d.todaysFolder   = [&folder] { return folder; };
    d.replayStart    = [&loaded](int, const QString &dir, bool) { loaded = dir; };
    d.replayStop     = [&loaded, &stops] { stops << loaded; loaded.clear(); };
    d.replayFolder   = [&loaded] { return loaded; };
    st.setDoors(d);
    ShotListModel live;
    live.setSourceFactory([&app](const QString &f) { return shotSourceOf(app.sessionAt(f)); });
    QObject::connect(&st, &AppState::liveSessionChanged, &live, [&st, &live] { live.showSession(st.liveSessionFolder()); });
    st.refreshCaptureTarget();
    check(QStringLiteral("V0 the live carousel shows the capture target's session"), live.rowCount() == 1 && live.sessionFolder() == folder);
    QSignalSpy resets(&live, &QAbstractItemModel::modelReset);
    QSignalSpy inserted(&live, &QAbstractItemModel::rowsInserted);
    QSignalSpy changed(&live, &QAbstractItemModel::dataChanged);
    QSignalSpy trashedRows(&live, &ShotListModel::shotTrashed);

    // V1
    Shot *second = shotWithDocument(s, rig);
    check(QStringLiteral("V1 a shot allocated, its document not announced: no row"), second && live.rowCount() == 1);
    pinpoint::SessionTestAccess::announce(*s, second->ref());
    check(QStringLiteral("V1 EVT-01: one row inserted, at the top, no reset"),
          live.rowCount() == 2 && inserted.count() == 1 && resets.isEmpty()
              && live.data(live.index(0), ShotListModel::OrdinalRole).toInt() == second->summary().ordinal);
    const int idFirst = live.idOfShotRef(first->ref()), idSecond = live.idOfShotRef(second->ref());

    // V2
    changed.clear();
    first->setDeclaredClub(QStringLiteral("6 IRON"));            // EVT-21, as a panel sets it
    const int rowFirst = live.data(live.index(1), ShotListModel::ShotIdRole).toInt() == idFirst ? 1 : 0;
    check(QStringLiteral("V2 EVT-21 from elsewhere: that row's dataChanged, showing the Shot's club"),
          changed.count() == 1 && changed.first().at(0).toModelIndex().row() == rowFirst
              && live.data(live.index(rowFirst), ShotListModel::ClubRole).toString() == QStringLiteral("6 IRON"));
    changed.clear();
    first->setShotIntent(QStringLiteral("fade"));                // EVT-07: the row stale before (survey row 2)
    check(QStringLiteral("V2 EVT-07: the row is told"), changed.count() == 1);
    changed.clear();
    const WriteResult late = first->completeCapture(reading("V2"));   // EVT-22: a late reading
    const QList<int> roles = changed.isEmpty() ? QList<int>{} : changed.first().at(2).value<QList<int>>();
    check(QStringLiteral("V2 EVT-22: the row re-reads its Shot, with the board's device role (its cache drops)"),
          late.ok() && changed.count() == 1 && roles.contains(ShotListModel::LmDeviceRole)
              && live.data(live.index(rowFirst), ShotListModel::LmDeviceRole).toString() == first->summary().lmDevice);

    // V4 (before V3, while both rows are there): a re-analysis keeps the row, the selection and the replay.
    st.enterReplay(first->ref().toString(), first->folder());
    const QString replaying = loaded;
    changed.clear();
    QObject::connect(first, &Shot::reanalysed, first, [&rig](const ShotRef &r) { rig.events << QStringLiteral("EVT-02 ") + r.toString(); },
                     Qt::DirectConnection);
    analysis::SwingAnalysis fresh;
    fresh.timeBase      = analysis::TimeBase::Window;
    fresh.score.overall = 41;
    AnalysisOutcome outcome;
    outcome.analysis = &fresh;
    const WriteResult re = first->applyAnalysis(outcome);
    check(QStringLiteral("V4 EVT-02: the row changes in place (the same id and place), no reset"),
          re.changed() && changed.count() == 1 && live.idOfShotRef(first->ref()) == idFirst
              && live.data(live.index(rowFirst), ShotListModel::ShotIdRole).toInt() == idFirst && resets.isEmpty());
    check(QStringLiteral("V4 …the score the Shot now holds"),
          live.data(live.index(rowFirst), ShotListModel::ScoreRole).toInt() == first->summary().score);
    check(QStringLiteral("V4 …app.state's selection and the replay kept"),
          st.selection()->shotRef() == first->ref().toString() && !replaying.isEmpty() && loaded == replaying && stops.isEmpty());

    // V5: End — the capture target lets go, today's session is the same one.
    st.endSession(true);
    check(QStringLiteral("V5 End: no reset, the same ids, the selection kept"),
          resets.isEmpty() && live.idOfShotRef(first->ref()) == idFirst && live.idOfShotRef(second->ref()) == idSecond
              && st.selection()->valid() && stops.isEmpty() && app.session() == s);
    // V6: re-entering the screen names the same session.
    st.setLiveFolder(folder + QLatin1Char('/'));
    check(QStringLiteral("V6 re-entering the screen: no reset"), resets.isEmpty() && live.rowCount() == 2);

    // V3: anyone's trash (EVT-03).
    QString where;
    const ShotRef refSecond = second->ref();
    const WriteResult t = s->trashShot(refSecond, &where);
    check(QStringLiteral("V3 EVT-03 from elsewhere: the row leaves, shotTrashed once"),
          t.ok() && live.rowCount() == 1 && live.idOfShotRef(refSecond) < 0 && trashedRows.count() == 1
              && trashedRows.first().at(0).toInt() == idSecond);

    // V8: a camera shot that saved nothing, then its device-only document (the launch monitor's rescue).
    capture = folder;
    st.refreshCaptureTarget();
    SwingAllocation a;
    Shot *rescued = s->addShot(recording::ShotKind::Captured, &a);
    ShotListModel::CapturedShot card;
    card.shot = rescued ? rescued->ref() : ShotRef();
    card.club = QStringLiteral("7 IRON");
    const int cardId = live.landShot(card, /*documentWritten*/ false);
    const int rowsWithCard = live.rowCount();
    // V8b (#235 (1); the owner, 28 Nov 2026, #396 step 91): a card with no document takes no edit — the rating, the
    // note, the board's exclusion, the declared club and the board's club correction are each refused, and the card
    // shows none of them. (The card's edits handed to the Shot as its document lands, refactor 5.10's V8c, went with
    // that ruling: nothing is kept on a card to hand over. shot_list_model_test V12 pins the refusal and its words.)
    live.setRating(cardId, 4);
    live.setNote(cardId, QStringLiteral("thin, off the toe"));
    live.setLmExcluded(cardId, true);
    live.setClub(cardId, QStringLiteral("6 IRON"));
    live.setLmClubOverride(cardId, QStringLiteral("5 IRON"));
    const QModelIndex cardIx = live.index(0);
    check(QStringLiteral("V8b a card with no document takes no edit: none is shown"),
          live.data(cardIx, ShotListModel::RatingRole).toInt() == 0
              && live.data(cardIx, ShotListModel::NoteRole).toString().isEmpty()
              && !live.data(cardIx, ShotListModel::LmExcludedRole).toBool()
              && live.data(cardIx, ShotListModel::RecordedClubRole).toString() == QStringLiteral("7 IRON"));
    rig.events.clear();
    if (rescued) rig.listen(rescued);
    DeviceOnlyMeta meta;
    meta.swingId    = QFileInfo(a.swingFolder).fileName();
    meta.swingIndex = rescued ? rescued->swingNumber() : 0;
    meta.club       = QStringLiteral("8 IRON");
    const bool wrote = rescued && rig.recordings->create(pinpoint::WriteKeysForTests::shot(), rescued->ref(), reading("V8"), meta).ok();
    if (wrote) pinpoint::SessionTestAccess::announce(*s, rescued->ref());
    check(QStringLiteral("V8 the card, then its document: one row, the same id, now its Shot's"),
          wrote && rowsWithCard == 2 && live.rowCount() == 2 && live.idOfShotRef(rescued->ref()) == cardId
              && !live.data(live.index(0), ShotListModel::SwingDirRole).toString().isEmpty());
    const QJsonObject rv8 = wrote ? reviewOf(rig, rescued->ref()) : QJsonObject();
    check(QStringLiteral("V8b …and nothing refused on the card reaches the document"),
          wrote && rv8.value(QStringLiteral("rating")).toInt() == 0 && rv8.value(QStringLiteral("note")).toString().isEmpty()
              && !rv8.value(QStringLiteral("excluded")).toBool() && !rig.events.contains(ev("EVT-21", rescued->ref())));

    // V7: the Session trashed by its Athlete (EVT-20): the view empties.
    capture.clear();
    st.refreshCaptureTarget();
    const SessionId sid = s->id();
    QString gone;
    s->end();
    const WriteResult ts = rig.athlete->trashSession(sid, &gone);
    QCoreApplication::processEvents();
    check(QStringLiteral("V7 the Session trashed: the view is empty and shows no session"),
          ts.ok() && live.rowCount() == 0 && live.sessionFolder().isEmpty());
}

// ── V9: a late phone clip reaches the card (#208) ──────────────────────────────────────────────────────────────
//   A camera shot whose only video is a phone's: its document lands with the clip asked for (a video element with no
//   `file`) and no thumbnail, so its row says "no video". The clip lands after (after End, in the issue): EVT-22. The
//   row's rewrite must tell the delegates every role the re-read summary can move — the video flag and the thumbnail
//   among them — or the card keeps "no video" until it is rebuilt.
static void lateClipOnTheCard()
{
    std::printf("\nV9: a late phone clip reaches the card (#208)\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("V9 a session with a shot"), shot != nullptr);
    if (!shot) return;
    // The phone's clip asked for, not arrived: no `file` on its video element, no thumbnail (the fixture's own clip
    // and thumbnail taken out).
    const QString doc = QDir(shot->folder()).filePath(QStringLiteral("swing.json"));
    {
        QFile f(doc);
        QJsonObject root = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        f.close();
        QJsonArray streams;
        for (const QJsonValue &v : root.value(QStringLiteral("streams")).toArray()) {
            QJsonObject el = v.toObject();
            if (el.value(QStringLiteral("kind")).toString() == QLatin1String("video")) {
                el.remove(QStringLiteral("file"));
                el[QStringLiteral("alias")] = QStringLiteral("phone");
            }
            streams.append(el);
        }
        root[QStringLiteral("streams")] = streams;
        root.remove(QStringLiteral("thumbnail"));
        check(QStringLiteral("V9 the document staged with the clip owed"),
              !root.isEmpty() && f.open(QIODevice::WriteOnly | QIODevice::Truncate)
                  && f.write(QJsonDocument(root).toJson()) > 0);
    }
    pinpoint::SessionTestAccess::announce(*s, shot->ref());

    ShotListModel live;
    live.setSource(shotSourceOf(s));
    check(QStringLiteral("V9 the card: one row, no video yet"),
          live.rowCount() == 1 && !live.data(live.index(0), ShotListModel::HasVideoRole).toBool());
    QSignalSpy changed(&live, &QAbstractItemModel::dataChanged);
    QSignalSpy resets(&live, &QAbstractItemModel::modelReset);

    StreamArrival clip;
    clip.alias = QStringLiteral("phone");
    clip.origin.transport    = QStringLiteral("ppcp");
    clip.origin.captureId    = QStringLiteral("cap-v9");
    clip.origin.completeness = QStringLiteral("complete");
    clip.fileName = QStringLiteral("phone.mp4");
    const WriteResult w = shot->completeCapture(clip);   // EVT-22: the late part
    const QList<int> roles = changed.isEmpty() ? QList<int>{ -1 } : changed.first().at(2).value<QList<int>>();
    // An empty role list is "every role" (QAbstractItemModel::dataChanged).
    const auto told = [&roles](int role) { return roles.isEmpty() || roles.contains(role); };
    check(QStringLiteral("V9 the clip saved: the Shot now holds video"), w.changed() && shot->summary().hasVideo);
    check(QStringLiteral("V9 EVT-22: one dataChanged for the row, no reset"), changed.count() == 1 && resets.isEmpty());
    check(QStringLiteral("V9 …it carries the video flag and the thumbnail (#208)"),
          told(ShotListModel::HasVideoRole) && told(ShotListModel::ThumbnailSourceRole));
    check(QStringLiteral("V9 …and the time and the number, which a re-read summary can move too"),
          told(ShotListModel::TimestampLabelRole) && told(ShotListModel::OrdinalRole));
    check(QStringLiteral("V9 …and the card shows the video"), live.data(live.index(0), ShotListModel::HasVideoRole).toBool());
}

// ── C13 (refactor 5.4a): a panel edit through the adapter is in session_diagnostics_model_test ("C13 — a panel edit
// through the adapter emits the Shot's and the Session's events"): until then it went through the old model here. ──────

// ── C14: applyAnalysis and the Shot's summary (refactor step 3.4b-ii) ────────────────────────────────────────

// A launch-monitor-only shot of `s` (its document written as the board's standalone shot writes it).
static Shot *deviceOnlyShot(Session *s, Rig &rig, const char *id)
{
    SwingAllocation a;
    Shot *shot = s->addShot(recording::ShotKind::DeviceOnly, &a);
    if (!shot) return nullptr;
    DeviceOnlyMeta meta;
    meta.swingId    = QFileInfo(a.swingFolder).fileName();
    meta.swingIndex = shot->swingNumber();   // as the launch monitor records it
    meta.standalone = true;
    if (!rig.recordings->create(pinpoint::WriteKeysForTests::shot(), shot->ref(), reading(id), meta).ok()) return nullptr;
    rig.listen(shot);
    QObject::connect(shot, &Shot::reanalysed, shot,
                     [&rig](const ShotRef &r) { rig.events << QStringLiteral("EVT-02 ") + r.toString(); },
                     Qt::DirectConnection);
    return shot;
}

static void analysisAndSummary()
{
    std::printf("\nC14: applyAnalysis (EVT-02) and the Shot's summary\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    Shot *lm   = s ? deviceOnlyShot(s, rig, "C14") : nullptr;
    check(QStringLiteral("C14a a session, a camera shot and a launch-monitor-only one"), shot && lm);
    if (!shot || !lm) return;
    QObject::connect(shot, &Shot::reanalysed, shot,
                     [&rig](const ShotRef &r) { rig.events << QStringLiteral("EVT-02 ") + r.toString(); },
                     Qt::DirectConnection);
    const ShotRef ref = shot->ref();

    // The summary: the repository's cheap read, field for field.
    const ShotSummary disk = rig.recordings->readSummary(ref);
    const ShotSummary &sum = shot->summary();
    check(QStringLiteral("C14b summary(): read from its document (readSummary), field for field"),
          sum.ok && disk.ok && sum.ordinal == disk.ordinal && sum.club == disk.club && sum.score == disk.score
              && sum.metrics == disk.metrics && sum.rating == disk.rating && sum.note == disk.note
              && sum.lmExcluded == disk.lmExcluded && sum.lmClubOverride == disk.lmClubOverride
              && sum.hasVideo == disk.hasVideo && sum.dataWarning == disk.dataWarning);
    shot->rate(3);
    shot->note(QStringLiteral("summary note"));
    shot->setDeclaredClub(QStringLiteral("8 IRON"));
    shot->correctClub(QStringLiteral("9 IRON"));
    shot->excludeReading(true);
    const ShotSummary now = rig.recordings->readSummary(ref);
    check(QStringLiteral("C14c the summary follows its saves (kept, not read again), as its document now reads"),
          shot->summary().rating == 3 && shot->summary().note == QStringLiteral("summary note")
              && shot->summary().club == QStringLiteral("8 IRON") && shot->summary().lmClubOverride == QStringLiteral("9 IRON")
              && shot->summary().lmExcluded
              && now.rating == 3 && now.note == QStringLiteral("summary note") && now.club == QStringLiteral("8 IRON")
              && now.lmClubOverride == QStringLiteral("9 IRON") && now.lmExcluded);

    // A DRY RUN (lm_repair's --dry-run, through the Shot since the shot-ownership plan's phase 3): it says it WOULD write,
    // writes nothing, and raises no event: nothing was reanalysed.
    rig.events.clear();
    {
        const int scoreBefore = rig.recordings->readSummary(ref).score;
        analysis::SwingAnalysis dry;
        dry.timeBase      = analysis::TimeBase::Window;
        dry.score.overall = 41;
        AnalysisOutcome wouldBe;
        wouldBe.analysis = &dry;
        PersistOptions probe;
        probe.dryRun = true;
        const WriteResult d = shot->applyAnalysis(wouldBe, probe);
        check(QStringLiteral("C14j a dry run: would write (Written), writes nothing, raises no EVT-02"),
              d.changed() && rig.events.isEmpty() && rig.recordings->readSummary(ref).score == scoreBefore);
    }

    // applyAnalysis: an analysis written → EVT-02 once; the summary read again.
    rig.events.clear();
    analysis::SwingAnalysis fresh;
    fresh.timeBase      = analysis::TimeBase::Window;
    fresh.score.overall = 37;
    AnalysisOutcome outcome;
    outcome.analysis = &fresh;
    WriteResult w = shot->applyAnalysis(outcome);
    check(QStringLiteral("C14d applyAnalysis: written by the Shot (writeAnalysis)"), w.changed());
    check(QStringLiteral("C14e EVT-02 once"), rig.events == QStringList{ ev("EVT-02", ref) });
    const ShotSummary after = rig.recordings->readSummary(ref);
    check(QStringLiteral("C14f …and the summary read again: what the document now holds (its review kept)"),
          shot->summary().score == after.score && shot->summary().metrics == after.metrics
              && shot->summary().rating == 3 && after.rating == 3);

    // A launch-monitor-only shot whose rows are current: nothing changed, nothing emitted.
    rig.events.clear();
    w = lm->applyAnalysis(AnalysisOutcome{});
    check(QStringLiteral("C14g launch monitor only, rows current: Unchanged, no event"),
          w.ok() && !w.changed() && rig.events.isEmpty());

    // A failed save changes nothing in the summary and emits nothing.
    SwingAllocation a;
    Shot *bare = s->addShot(recording::ShotKind::Captured, &a);
    rig.events.clear();
    const bool bareRead = bare && bare->summary().ok;
    w = bare ? bare->rate(5) : WriteResult{};
    check(QStringLiteral("C14h a shot with no document: no summary yet; rate refused, the summary unchanged, no event"),
          bare && !bareRead && !w.ok() && bare->summary().rating == 0 && rig.events.isEmpty());
    w = bare ? bare->applyAnalysis(outcome) : WriteResult{};
    check(QStringLiteral("C14i applyAnalysis on it: NoDocument (the empty-document guard), no event"),
          w.status == WriteResult::Status::NoDocument && rig.events.isEmpty());
}

// ── C15: the carousel's rows over the Shots ─────────────────────────────────────────────────────────────────

static void rowsOverShots()
{
    std::printf("\nC15: the carousel's rows over the Shots\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *one = s ? shotWithDocument(s, rig) : nullptr;
    Shot *two = s ? deviceOnlyShot(s, rig, "C15") : nullptr;
    check(QStringLiteral("C15a a session with two shots"), one && two);
    if (!one || !two) return;
    QStringList trashed;
    QObject::connect(s, &Session::shotTrashed, s, [&trashed](const ShotRef &r) { trashed << r.toString(); },
                     Qt::DirectConnection);
    const QString dir = s->entry()->folder;

    ShotListModel model;
    model.setSource(shotSourceOf(s));
    const auto roleOf = [&model](int row, int role) { return model.data(model.index(row), role); };
    const QString dirOne = one->folder();   // the Shot's folder (a property of the Shot)
    check(QStringLiteral("C15b the view lists the Session's Shots, newest first, the swingDir the Shot's folder"),
          model.rowCount() == 2 && roleOf(0, ShotListModel::OrdinalRole).toInt() == 2
              && roleOf(1, ShotListModel::OrdinalRole).toInt() == 1
              && roleOf(1, ShotListModel::SwingDirRole).toString() == dirOne);
    const ShotSummary &sum = one->summary();
    check(QStringLiteral("C15c a row is its Shot's summary (club, score, metrics, lmDevice)"),
          roleOf(1, ShotListModel::ClubRole).toString() == sum.club && roleOf(1, ShotListModel::ScoreRole).toInt() == sum.score
              && roleOf(1, ShotListModel::MetricsRole).toMap() == sum.metrics
              && roleOf(0, ShotListModel::LmDeviceRole).toString() == two->summary().lmDevice);

    const int idOne = roleOf(1, ShotListModel::ShotIdRole).toInt();
    model.setRating(idOne, 4);
    model.setClub(idOne, QStringLiteral("7 IRON"));
    model.setLmExcluded(idOne, true);
    check(QStringLiteral("C15d an edit's row shows what the Shot holds after its save"),
          roleOf(1, ShotListModel::RatingRole).toInt() == 4 && one->summary().rating == 4
              && roleOf(1, ShotListModel::ClubRole).toString() == QStringLiteral("7 IRON")
              && roleOf(1, ShotListModel::LmExcludedRole).toBool() && one->summary().lmExcluded);

    // A save that fails (the swing document made unreplaceable: its folder read-only on POSIX, the document held open
    // with no delete share on Windows, which ignores a folder's permissions; #244): the row shows the shot as it still is.
    {
        test::RefusedFile refused(SwingStore::ppswPath(one->folder()), test::RefusedFile::Refuse::Replace);
        model.setRating(idOne, 1);
        const bool wasRefused = refused.refused();
        refused.release();
        const int row = roleOf(1, ShotListModel::RatingRole).toInt(), held = one->summary().rating,
                  onFile = reviewOf(rig, one->ref()).value(QStringLiteral("rating")).toInt();
        std::printf("        refused %d, row %d, Shot %d, file %d\n", int(wasRefused), row, held, onFile);
        check(QStringLiteral("C15e a failed save: the row keeps the Shot's value (4), the file too"),
              wasRefused && row == 4 && held == 4 && onFile == 4);
    }

    // A live view: capture's call finds the Shot's row, whose facts are its Shot's.
    ShotListModel live;
    live.setSource(shotSourceOf(s));
    ShotListModel::CapturedShot captured;
    captured.shot = one->ref();
    captured.club = QStringLiteral("DRIVER");   // capture's value: not shown, the Shot's is
    const int liveId = live.landShot(captured, /*documentWritten*/ true);
    int liveRow = -1;   // its row: the view shows the session's two shots, newest first
    for (int r = 0; r < live.rowCount(); ++r)
        if (live.data(live.index(r), ShotListModel::ShotIdRole).toInt() == liveId) liveRow = r;
    check(QStringLiteral("C15f a live row: its number and review facts from its Shot"),
          liveRow >= 0 && live.ordinalForId(liveId) == one->summary().ordinal
              && live.data(live.index(liveRow), ShotListModel::RatingRole).toInt() == 4
              && live.data(live.index(liveRow), ShotListModel::ClubRole).toString() == QStringLiteral("7 IRON"));

    // The carousel's delete: the Session's trashShot (EVT-03), the Shot let go, the number kept.
    const int idTwo = roleOf(0, ShotListModel::ShotIdRole).toInt();
    const ShotRef refTwo = two->ref();
    int finished = -1;
    QObject::connect(&model, &ShotListModel::trashFinished, &model, [&finished](int, int moved, const QString &) { finished = moved; });
    model.trashShots({ idTwo });
    waitFor([&finished] { return finished >= 0; }, 3000);
    check(QStringLiteral("C15g the delete is the Session's: EVT-03 once, the row gone"),
          finished == 1 && trashed == QStringList{ refTwo.toString() } && model.rowCount() == 1);
    check(QStringLiteral("C15h …the Shot let go by its Session, its folder in the library's own trash"),
          s->shot(refTwo) == nullptr && !QFileInfo::exists(dir + QStringLiteral("/swing_0002")));
    SwingAllocation next;
    Shot *third = s->addShot(recording::ShotKind::Captured, &next);
    check(QStringLiteral("C15i …and its number never reissued (the next is 3)"), third && third->swingNumber() == 3);

    // A view no Session is given to: no rows of its own, so nothing of it can be trashed — the swing stays, no event.
    ShotListModel plain;
    plain.showSession(dir);
    rig.events.clear();
    const bool plainMoved = plain.moveToTrash(1);
    check(QStringLiteral("C15j no Session: no rows of its own; nothing trashed (the swing stays, no event)"),
          plain.rowCount() == 0 && !plainMoved && QFileInfo::exists(one->folder()) && rig.events.isEmpty()
              && trashed.size() == 1);

    // C15k: a held session is answered from memory (round 2: no session.json read per row, edit or refresh).
    {
        const QString file = SessionFiles::sessionFile(dir);
        // Unreadable: its permissions cleared on POSIX, held open by this test on Windows (#244).
        test::RefusedFile unopenable(file, test::RefusedFile::Refuse::Open);
        const bool wasRefused = unopenable.refused();
        Session *again = rig.athlete->sessionAt(dir);
        unopenable.release();
        check(QStringLiteral("C15k a held session: Athlete::sessionAt answers it without reading its session file"),
              wasRefused && QFile::exists(file) && again == s);
    }
}

// ── C16: re-analysis through the Shot ───────────────────────────────────────────────────────────────────────

// `app`, counting the write-backs it carries to a Shot.
struct WriteBackCountingApp : App {
    using App::App;
    int writeBacks = 0;
    ForwardResult applyAnalysis(const QString &sessionFolder, const ShotRef &shot, const AnalysisOutcome &outcome,
                                const PersistOptions &options) override
    {
        const ForwardResult f = App::applyAnalysis(sessionFolder, shot, outcome, options);
        if (f.reached) ++writeBacks;
        return f;
    }
};

static void reanalysisThroughTheShot()
{
    std::printf("\nC16: re-analysis reads through the Shot and writes back by Shot::applyAnalysis\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    Shot *lm   = s ? deviceOnlyShot(s, rig, "C16") : nullptr;
    check(QStringLiteral("C16a a session, a camera shot and a launch-monitor-only one"), shot && lm);
    if (!shot || !lm) return;
    QObject::connect(shot, &Shot::reanalysed, shot,
                     [&rig](const ShotRef &r) { rig.events << QStringLiteral("EVT-02 ") + r.toString(); },
                     Qt::DirectConnection);
    WriteBackCountingApp door([&rig] { return rig.athlete; });

    ReanalysisController ctrl;
    ctrl.setShotCommands(&door);
    int ok = -1, failed = -1;
    QObject::connect(&ctrl, &ReanalysisController::reanalyseFinished, &ctrl,
                     [&ok, &failed](int a, int b, const QString &) { ok = a; failed = b; });

    g_stubResult = analysis::ReanalyzeResult{};
    g_stubResult.ok = true;
    g_stubResult.analysis.score  = 55;
    g_stubResult.analysis.detail = std::make_shared<analysis::SwingAnalysis>();
    g_stubResult.analysis.detail->timeBase      = analysis::TimeBase::Window;
    g_stubResult.analysis.detail->score.overall = 55;
    g_stubCalls = 0;
    rig.events.clear();
    ctrl.reanalyse(QVariantList{ shot->folder() });
    waitFor([&ok] { return ok >= 0; }, 5000);
    check(QStringLiteral("C16b the worker read the shot through its Shot's RecordingSource (its ShotRef)"),
          g_stubCalls == 1 && g_stubReadShot == shot->ref());
    check(QStringLiteral("C16c the write-back is the Shot's (through `app`): EVT-02 once"),
          ok == 1 && failed == 0 && door.writeBacks == 1 && rig.events == QStringList{ ev("EVT-02", shot->ref()) });

    ok = failed = -1;
    rig.events.clear();
    g_stubCalls = 0;
    ctrl.reanalyse(QVariantList{ lm->folder() });
    waitFor([&ok] { return ok >= 0; }, 3000);
    check(QStringLiteral("C16d launch monitor only (its Shot's kind): rows through the Shot, current — no analysis, no event"),
          ok == 1 && g_stubCalls == 0 && door.writeBacks == 2 && rig.events.isEmpty());

    // No door (step 5.1: N1's reader and write-back are gone): refused, nothing read or written, no event.
    ReanalysisController plain;
    ok = failed = -1;
    QObject::connect(&plain, &ReanalysisController::reanalyseFinished, &plain,
                     [&ok, &failed](int a, int b, const QString &) { ok = a; failed = b; });
    rig.events.clear();
    g_stubCalls = 0;
    plain.reanalyse(QVariantList{ shot->folder() });
    waitFor([&ok] { return ok >= 0; }, 5000);
    check(QStringLiteral("C16e no door: refused — nothing read, nothing written, no event"),
          ok == 0 && failed == 1 && g_stubCalls == 0 && door.writeBacks == 2 && rig.events.isEmpty());

    // C16f (round 2, CN-1): the rescue — a camera shot (allocated captured) whose export failed and whose folder the
    // launch monitor filled. Device-only by its document (R-REC-8), so its rows are derived again, through its Shot.
    SwingAllocation ra;
    Shot *rescued = s->addShot(recording::ShotKind::Captured, &ra);
    DeviceOnlyMeta rm;
    rm.swingId    = QFileInfo(ra.swingFolder).fileName();
    rm.swingIndex = rescued ? rescued->swingNumber() : 0;
    rm.standalone = false;   // the rescue records no kind: the content rule reads it
    const bool rescueWritten = rescued && rig.recordings->create(pinpoint::WriteKeysForTests::shot(), rescued->ref(), reading("C16f"), rm).ok();
    ok = failed = -1;
    g_stubCalls = 0;
    ctrl.reanalyse(QVariantList{ rescued ? rescued->folder() : QString() });
    waitFor([&ok] { return ok >= 0; }, 3000);
    check(QStringLiteral("C16f a rescued camera shot (its Shot says captured, its document device-only): not analysed, "
                         "its rows refreshed through the Shot, as before"),
          rescueWritten && rescued->kind() == recording::ShotKind::Captured
              && rig.recordings->isDeviceOnly(rescued->ref()) && ok == 1 && failed == 0 && g_stubCalls == 0
              && door.writeBacks == 3);

    // C16g (round 2, review 1 CN-3b): THE SAME BYTES AS HEAD'S WRITE-BACK. Two shots with the same camera document:
    // A re-analysed through the controller (the Shot's applyAnalysis, through `app`), B written as HEAD wrote it
    // (persistReanalysis straight to the repository's writeAnalysis), with the same result and options. Their
    // documents must be the same, block for block, and the swing files byte for byte.
    Shot *a = shotWithDocument(s, rig);
    Shot *b = shotWithDocument(s, rig);
    if (a && b) {
        g_stubResult = analysis::ReanalyzeResult{};
        g_stubResult.ok = true;
        g_stubResult.analysis.score  = 61;
        g_stubResult.analysis.detail = std::make_shared<analysis::SwingAnalysis>();
        g_stubResult.analysis.detail->timeBase      = analysis::TimeBase::Window;
        g_stubResult.analysis.detail->score.overall = 61;
        CaptureIntegrityVerdict cv;
        cv.camerasChecked = 1;
        g_stubResult.captureIntegrity = cv;   // the IMU verdict unreachable this pass: withdrawn on both
        ok = failed = -1;
        ctrl.reanalyse(QVariantList{ a->folder() });
        waitFor([&ok] { return ok >= 0; }, 5000);
        const ShotRef refB = b->ref();
        const analysis::PersistedReanalysis headWay = analysis::persistReanalysis(
            [&rig, refB](const AnalysisOutcome &o, const PersistOptions &opt) { return rig.recordings->writeAnalysis(pinpoint::WriteKeysForTests::shot(), refB, o, opt); },
            &g_stubResult, PersistOptions{});
        const QJsonObject docA = SwingStore::load(a->folder());
        const QJsonObject docB = SwingStore::load(b->folder());
        QStringList differ;
        for (const QString &k : docA.keys() + docB.keys())
            if (docA.value(k) != docB.value(k) && !differ.contains(k)) differ << k;
        const auto bytes = [](const QString &dir) {
            QFile f(QFile::exists(SwingStore::ppswPath(dir)) ? SwingStore::ppswPath(dir)
                                                             : dir + QStringLiteral("/swing.json"));
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const QByteArray bytesA = bytes(a->folder()), bytesB = bytes(b->folder());
        if (!differ.isEmpty())
            std::printf("    C16g: blocks that differ: %s\n", qPrintable(differ.join(QStringLiteral(", "))));
        check(QStringLiteral("C16g the Shot's write-back writes what HEAD's did: the same document, block for block, "
                             "and the same swing-file bytes"),
              ok == 1 && headWay.ok() && door.writeBacks == 4 && !docA.isEmpty() && differ.isEmpty()
                  && !bytesA.isEmpty() && bytesA == bytesB);
    } else {
        check(QStringLiteral("C16g two shots with the same camera document"), false);
    }

    // C16h (#294): a quit during a re-analysis stops it, and nothing is written.
    Shot *q1 = shotWithDocument(s, rig);
    Shot *q2 = shotWithDocument(s, rig);
    if (!q1 || !q2) {
        check(QStringLiteral("C16h two shots with a camera document"), false);
        return;
    }
    const auto folderBytes = [](const QString &dir) {   // every file of the swing folder, name and bytes
        QByteArray all;
        const QStringList names = QDir(dir).entryList(QDir::Files, QDir::Name);
        for (const QString &n : names) {
            QFile f(dir + QLatin1Char('/') + n);
            all += n.toUtf8() + '\0' + (f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<unreadable>")) + '\0';
        }
        return all;
    };
    const QByteArray before1 = folderBytes(q1->folder()), before2 = folderBytes(q2->folder());
    ReanalysisController quitting;
    quitting.setShotCommands(&door);
    int finishedCalls = 0;
    QObject::connect(&quitting, &ReanalysisController::reanalyseFinished, &quitting,
                     [&finishedCalls](int, int, const QString &) { ++finishedCalls; });
    g_stubResult = analysis::ReanalyzeResult{};
    g_stubResult.ok = true;
    g_stubResult.analysis.score  = 77;
    g_stubResult.analysis.detail = std::make_shared<analysis::SwingAnalysis>();
    g_stubResult.analysis.detail->timeBase      = analysis::TimeBase::Window;
    g_stubResult.analysis.detail->score.overall = 77;
    g_stubCalls = 0;
    g_stubSawStop = false;
    g_stubWaitForStop = true;
    const int writesBefore = door.writeBacks;
    rig.events.clear();
    quitting.reanalyse(QVariantList{ q1->folder(), q2->folder() });
    const bool started = waitFor([] { return g_stubCalls.load() == 1; }, 5000);
    const bool heldBoth = quitting.holds(q1->folder()) && quitting.holds(q2->folder());
    QElapsedTimer stopClock;
    stopClock.start();
    quitting.stopForQuit(3000);
    const qint64 stopMs = stopClock.elapsed();
    waitFor([] { return false; }, 300);   // the event loop turns: a late result must still reach nothing
    g_stubWaitForStop = false;
    std::printf("    C16h: stop returned in %lld ms\n", static_cast<long long>(stopMs));
    check(QStringLiteral("C16h1 the swing in flight saw its stop, and the stop returned once it had (well inside "
                         "its budget)"),
          started && heldBoth && g_stubSawStop.load() && stopMs < 1000);
    check(QStringLiteral("C16h2 nothing written: no write-back, no event, no batch-finished signal, and both swings' "
                         "files byte-identical"),
          door.writeBacks == writesBefore && rig.events.isEmpty() && finishedCalls == 0
              && folderBytes(q1->folder()) == before1 && folderBytes(q2->folder()) == before2 && !before1.isEmpty());
    check(QStringLiteral("C16h3 the queue dropped (the queued swing never read) and neither swing held"),
          g_stubCalls.load() == 1 && !quitting.holds(q1->folder()) && !quitting.holds(q2->folder()));
    quitting.reanalyse(QVariantList{ q2->folder() });
    waitFor([] { return false; }, 100);
    check(QStringLiteral("C16h4 after the stop, nothing more starts"), g_stubCalls.load() == 1 && !quitting.holds(q2->folder()));
}

// ── C36: a re-analysis the golfer asks for keeps what the golfer put on the shot (REQ-LIB-31; #356) ──────────────
// The app's path, as C16: ReanalysisController → persistReanalysis → `app` → Shot::applyAnalysis → writeAnalysis →
// SwingDocWriter::writeDocument; only the analysis half (reanalyzeShot) is the stub above. Every input is set to a value
// the fixture does not hold (its rating is 4, its club the 7 iron, its note empty), so a reset or a re-seed would show.
// The coach's drawn marks (the telestrator, Gui/cameras/AnnotationTool.qml) are held in memory only and never stored,
// so nothing of them is checked here: C36j is the markup truth (FILE-SHOT-12), not the coach's marks.
static void reanalysisKeepsTheGolfersInput()
{
    std::printf("\nC36: a re-analysis keeps every rating, note, club correction, markup truth and reference swing (REQ-LIB-31)\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C36a a session and a camera shot with its document"), shot != nullptr);
    if (!shot) return;
    const ShotRef ref    = shot->ref();
    const QString folder = shot->folder();
    const auto bytes = [](const QString &path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };

    // What the golfer and the coach put on the shot, each through its owner's command.
    const QString note = QStringLiteral("thin, felt the trail hip stall");
    const bool reading = shot->completeCapture(::reading("C36")).ok();   // a reading, so the board's club means something
    const bool rated   = shot->rate(2).ok();
    const bool noted   = shot->note(note).ok();
    const bool club    = shot->setDeclaredClub(QStringLiteral("6 IRON")).ok();   // review.club
    const bool board   = shot->correctClub(QStringLiteral("5 IRON")).ok();      // review.clubOverride
    const bool exclude = shot->excludeReading(true).ok();
    const bool intent  = shot->setShotIntent(QStringLiteral("fade")).ok();
    LabelCorrectionNote why;
    why.family = QStringLiteral("direction"); why.detected = QStringLiteral("push"); why.corrected = QStringLiteral("pull");
    const bool label = shot->correctLabel({ LabelCorrection{ QStringLiteral("direction"), QStringLiteral("push"),
                                                             QStringLiteral("pull") } }, why).ok();
    const QJsonObject truthFo{ { QStringLiteral("meta"), QJsonObject{ { QStringLiteral("source"), QStringLiteral("hand") } } },
                               { QStringLiteral("events"), QJsonArray{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("impact") },
                                                                                    { QStringLiteral("frame"), 121 } } } } };
    QJsonObject truthDtl = truthFo;
    truthDtl[QStringLiteral("events")] = QJsonArray{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("top") },
                                                                  { QStringLiteral("frame"), 88 } } };
    const bool marked = shot->setMarkupTruth(TruthView::FaceOn, truthFo).ok()
                        && shot->setMarkupTruth(TruthView::DownTheLine, truthDtl).ok();
    AthleteRecord record = rig.athlete->record();
    record.wristReference = ref;
    const bool referenced = rig.athlete->editRecord(record).ok();
    check(QStringLiteral("C36b every input saved through its owner (reading %1, rating %2, note %3, club %4, board's club %5, "
                         "exclusion %6, intent %7, label %8, markup truth %9, reference swing %10)")
              .arg(int(reading)).arg(int(rated)).arg(int(noted)).arg(int(club)).arg(int(board)).arg(int(exclude))
              .arg(int(intent)).arg(int(label)).arg(int(marked)).arg(int(referenced)),
          reading && rated && noted && club && board && exclude && intent && label && marked && referenced);

    // What the shot holds before the re-analysis.
    const QString truthFoPath  = folder + QLatin1Char('/') + SwingStoreRecordingRepository::truthFileName(TruthView::FaceOn);
    const QString truthDtlPath = folder + QLatin1Char('/') + SwingStoreRecordingRepository::truthFileName(TruthView::DownTheLine);
    const QString athleteFile  = AthleteFiles::athleteFile(rig.athlete->folder());
    const QJsonObject reviewBefore   = reviewOf(rig, ref);
    const QJsonObject analysisBefore = SwingStore::load(folder).value(QStringLiteral("analysis")).toObject();
    const QByteArray  truthFoBefore  = bytes(truthFoPath), truthDtlBefore = bytes(truthDtlPath);
    const QByteArray  athleteBefore  = bytes(athleteFile);
    const QByteArray  tuningBefore   = bytes(rig.tuningLog());
    const int scoreBefore = analysisBefore.value(QStringLiteral("score")).toObject().value(QStringLiteral("overall")).toInt();
    check(QStringLiteral("C36c the review on disk before: rating 2, the note, the 6 iron, the board's 5 iron"),
          reviewBefore.value(QStringLiteral("rating")).toInt() == 2
              && reviewBefore.value(QStringLiteral("note")).toString() == note
              && reviewBefore.value(QStringLiteral("club")).toString() == QStringLiteral("6 IRON")
              && reviewBefore.value(QStringLiteral("clubOverride")).toString() == QStringLiteral("5 IRON"));
    check(QStringLiteral("C36c …both views' markup truth, and the reference swing on athlete.json's record"),
          !truthFoBefore.isEmpty() && !truthDtlBefore.isEmpty()
              && QJsonDocument::fromJson(athleteBefore).object().value(QStringLiteral("record")).toObject()
                         .value(QStringLiteral("wristReference")).toString() == ref.toString());

    // The re-analysis the golfer asks for: the carousel's funnel, the Shot's write-back through `app`.
    QObject::connect(shot, &Shot::reanalysed, shot,
                     [&rig](const ShotRef &r) { rig.events << QStringLiteral("EVT-02 ") + r.toString(); },
                     Qt::DirectConnection);
    WriteBackCountingApp door([&rig] { return rig.athlete; });
    ReanalysisController ctrl;
    ctrl.setShotCommands(&door);
    int ok = -1, failed = -1;
    QObject::connect(&ctrl, &ReanalysisController::reanalyseFinished, &ctrl,
                     [&ok, &failed](int a, int b, const QString &) { ok = a; failed = b; });
    const int kScore = 37;
    g_stubResult = analysis::ReanalyzeResult{};
    g_stubResult.ok = true;
    g_stubResult.analysis.score  = kScore;
    g_stubResult.analysis.detail = std::make_shared<analysis::SwingAnalysis>();
    g_stubResult.analysis.detail->timeBase      = analysis::TimeBase::Window;
    g_stubResult.analysis.detail->score.overall = kScore;
    g_stubWaitForStop = false;
    g_stubCalls = 0;
    rig.events.clear();
    ctrl.reanalyse(QVariantList{ folder });
    waitFor([&ok] { return ok >= 0; }, 5000);

    // It ran, and it changed the analysis: a pass that wrote nothing could not pass the checks below by default.
    const QJsonObject analysisAfter = SwingStore::load(folder).value(QStringLiteral("analysis")).toObject();
    const int scoreAfter = analysisAfter.value(QStringLiteral("score")).toObject().value(QStringLiteral("overall")).toInt();
    check(QStringLiteral("C36d the re-analysis ran and was written back by the Shot: one read, one write-back, EVT-02 once"),
          ok == 1 && failed == 0 && g_stubCalls == 1 && g_stubReadShot == ref && door.writeBacks == 1
              && rig.events == QStringList{ ev("EVT-02", ref) });
    check(QStringLiteral("C36e …and the analysis on disk is the new one (score %1 → %2, want %3)").arg(scoreBefore).arg(scoreAfter).arg(kScore),
          scoreBefore != kScore && scoreAfter == kScore && analysisAfter != analysisBefore);

    // Each input, on disk and through its owner.
    const QJsonObject reviewAfter = reviewOf(rig, ref);
    const ShotSummary &sum = shot->summary();
    check(QStringLiteral("C36f the rating kept: review.rating %1, the Shot's summary %2 (want 2)")
              .arg(reviewAfter.value(QStringLiteral("rating")).toInt()).arg(sum.rating),
          reviewAfter.value(QStringLiteral("rating")).toInt() == 2 && sum.ok && sum.rating == 2);
    check(QStringLiteral("C36g the note kept: on disk and in the Shot's summary"),
          reviewAfter.value(QStringLiteral("note")).toString() == note && sum.note == note);
    const ShotReview held = rig.recordings->readReview(ref);
    check(QStringLiteral("C36h the club corrections kept: the declared club (review.club %1, summary %2) and the board's "
                         "(review.clubOverride %3, summary %4, the review read %5)")
              .arg(reviewAfter.value(QStringLiteral("club")).toString(), sum.club,
                   reviewAfter.value(QStringLiteral("clubOverride")).toString(), sum.lmClubOverride, held.lmClubOverride),
          reviewAfter.value(QStringLiteral("club")).toString() == QStringLiteral("6 IRON") && sum.club == QStringLiteral("6 IRON")
              && reviewAfter.value(QStringLiteral("clubOverride")).toString() == QStringLiteral("5 IRON")
              && sum.lmClubOverride == QStringLiteral("5 IRON") && held.ok && held.lmClubOverride == QStringLiteral("5 IRON"));
    check(QStringLiteral("C36i every other golfer input kept: the whole review block as it was (exclusion, intent, label "
                         "corrections), and the tuning log's correction line untouched"),
          reviewAfter == reviewBefore && held.lmExcluded && held.shotIntent == QStringLiteral("fade")
              && held.labelCorrections.size() == 1 && !tuningBefore.isEmpty() && bytes(rig.tuningLog()) == tuningBefore);
    check(QStringLiteral("C36j the hand marks kept: the markup truth (FILE-SHOT-12) of both views byte-identical, and read "
                         "back through the Shot as set"),
          bytes(truthFoPath) == truthFoBefore && bytes(truthDtlPath) == truthDtlBefore
              && shot->markupTruth(TruthView::FaceOn) == truthFo && shot->markupTruth(TruthView::DownTheLine) == truthDtl);
    Session *refSession = rig.athlete->session(ref.session());
    Shot    *refShot    = refSession ? refSession->shot(ref) : nullptr;
    check(QStringLiteral("C36k the reference swing kept: the Athlete's record names this shot, athlete.json byte-identical, "
                         "and the reference still reaches this shot's folder"),
          rig.athlete->record().wristReference == ref && bytes(athleteFile) == athleteBefore
              && refShot == shot && refShot && QDir::cleanPath(refShot->folder()) == QDir::cleanPath(folder)
              && QFileInfo::exists(folder));
}

// C17 (refactor step 5.1; J-67 1: a session belongs to its athlete whoever is current): a late reading — the launch
// monitor's, a phone clip's, a re-analysis' — that lands after End and a switch of golfer reaches its own session through
// the door, and is saved there, never refused or written elsewhere.
static void lateWriteAfterASwitch()
{
    std::printf("\nC17 a late reading after End and a switch of golfer: its own session's Shot\n");
    Rig rig;
    rig.app->setAthletes([&rig] { return rig.athletes->heldAthletes(); });   // main.cpp's
    Athlete *first = rig.athlete;
    Session *s = first ? first->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C17a the first golfer's session and shot"), shot != nullptr);
    if (!shot) return;
    const ShotRef ref = shot->ref();
    const QString folder = s->entry()->folder;
    check(QStringLiteral("C17b End"), s->end().ok());
    AthleteRecord other;
    other.name = QStringLiteral("Next Golfer");
    rig.athlete = rig.athletes->create(pinpoint::WriteKeysForTests::athlete(), other).athlete;   // the switch: `app`'s current athlete is now the next golfer
    check(QStringLiteral("C17c the next golfer is current"), rig.athlete && rig.athlete != first);
    rig.events.clear();
    bool replaced = false;
    const ForwardResult f = rig.app->completeCapture(folder, ref, reading("c17"), QJsonObject(), &replaced);
    check(QStringLiteral("C17d the late reading reaches the first golfer's Shot and is saved (EVT-22 once)"),
          f.reached && f.result.ok() && rig.events == QStringList{ ev("EVT-22", ref) });
    const ForwardResult r = rig.app->rate(folder, ref, 3);
    check(QStringLiteral("C17e …and so does a late edit: saved in its own session's swing"),
          r.reached && r.result.ok() && reviewOf(rig, ref).value(QStringLiteral("rating")).toInt() == 3);
    check(QStringLiteral("C17f the next golfer holds no session for that folder (nothing written elsewhere)"),
          rig.athlete->sessionAt(folder) == nullptr && rig.athlete->index().isEmpty());
}

// ── C18: the Shot's measurements follow its late part and its re-analysis (refactor 6.1a; R-INS-2, EVT-22) ──────

static void measurementsFollowTheShot()
{
    std::printf("\nC18: the Shot's one set of measurements: a late reading lands in it, before the event\n");
    using analysis::Instrument;
    using analysis::MeasurementKind;
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C18a a session and a camera shot"), shot != nullptr);
    if (!shot) return;
    const ShotRef ref = shot->ref();
    auto lmSpeed = [shot] {
        return shot->measurements().values(Instrument::LaunchMonitor, MeasurementKind::Reading)
                   .value(QStringLiteral("lm.clubheadSpeed"), -1.0);
    };
    check(QStringLiteral("C18b before any reading: no launch monitor reading in its set"), lmSpeed() == -1.0);

    WriteResult w = shot->completeCapture(reading("c18"));
    check(QStringLiteral("C18c a reading lands: the set holds it, tagged the monitor's reading (80 mph)"),
          w.ok() && lmSpeed() == 80.0);
    const analysis::Measurement *m = shot->measurements().byKey(QStringLiteral("lm.ballSpeed"));
    check(QStringLiteral("C18d …each value with its metric, source and kind"),
          m && m->metric == QStringLiteral("ballSpeed") && m->source.instrument == Instrument::LaunchMonitor
              && m->kind == MeasurementKind::Reading && m->value && *m->value == 112.0);

    // The set is KEPT now. A fuller reading follows (the late club data): inside the EVT-22 listener the set is the new one.
    double seenInEvent = -2.0;
    const auto c = QObject::connect(shot, &Shot::captureCompleted, shot,
                                    [&](const ShotRef &) { seenInEvent = lmSpeed(); }, Qt::DirectConnection);
    lm::LaunchMonitorReading fuller = reading("c18");
    fuller.clubheadSpeed = 85.5;
    w = shot->completeCapture(fuller);
    QObject::disconnect(c);
    check(QStringLiteral("C18e a later reading: the Shot dropped its kept set BEFORE EVT-22 (the listener reads 85.5, got %1)")
              .arg(seenInEvent),
          w.changed() && seenInEvent == 85.5);

    // A re-analysis: the set is read again with it, and the carried reading stays in it.
    bool sameAsDocument = false;
    const auto c2 = QObject::connect(shot, &Shot::reanalysed, shot, [&](const ShotRef &) {
        const analysis::MeasurementSet disk = rig.recordings->readMeasurements(ref);
        const analysis::MeasurementSet &kept = shot->measurements();
        sameAsDocument = disk.items.size() == kept.items.size();
        for (size_t i = 0; sameAsDocument && i < disk.items.size(); ++i)
            sameAsDocument = disk.items[i].key == kept.items[i].key && disk.items[i].value == kept.items[i].value;
    }, Qt::DirectConnection);
    analysis::SwingAnalysis fresh;
    fresh.timeBase      = analysis::TimeBase::Window;
    fresh.score.overall = 41;
    AnalysisOutcome outcome;
    outcome.analysis = &fresh;
    w = shot->applyAnalysis(outcome);
    QObject::disconnect(c2);
    check(QStringLiteral("C18f a re-analysis (EVT-02): the set is the document's again, read before the event"),
          w.changed() && sameAsDocument);
    check(QStringLiteral("C18g …and the monitor's reading is still in it (re-analysis carries what it cannot recompute)"),
          lmSpeed() == 85.5);

    // Not reached: a late reading for a folder no Session holds is refused, and nothing is written.
    bool replaced = false;
    const ForwardResult f = rig.app->completeCapture(rig.dir.path() + QStringLiteral("/nobody/2026-01-01_session_01"),
                                                     ref, reading("c18x"), QJsonObject(), &replaced);
    check(QStringLiteral("C18h a folder no Session holds: not reached (the controller refuses it: no write of its own)"),
          !f.reached && lmSpeed() == 85.5);
}

// ── C19: a reading spelled another way still reaches its Shot (refactor 6.1a fix round; Windows is the primary platform) ──
//
// A caller that names the swing by its folder (a path string) translates it at the edge: RecordingRepository::shotOfFolder,
// then the door's Athlete::sessionAt. (The launch monitor holds the capture service's ShotRef since #396 step 92, and
// names the session by its folder only.) A trailing separator, a doubled one,
// a "." step, and on Windows a backslash or another case (C:\ against c:/) is the SAME folder, and must never refuse
// a reading (sameFolder: cleaned, and case-insensitive on Windows).
static void spellingsReachTheShot()
{
    std::printf("\nC19: a late reading whose folder is spelled another way still reaches its Shot\n");
    using analysis::Instrument;
    using analysis::MeasurementKind;
    // The rule itself, both platforms' cases, on any machine.
    check(QStringLiteral("C19a one folder: a trailing slash, a doubled one, a \".\" step"),
          sameFolder(QStringLiteral("/lib/golfer/s1/"), QStringLiteral("/lib//golfer/./s1"))
              && !sameFolder(QStringLiteral("/lib/golfer/s1"), QStringLiteral("/lib/golfer/s2")));
    check(QStringLiteral("C19b Windows' rule: another case (and drive letter) is the same folder"),
          sameFolder(QStringLiteral("C:/Users/Golfer/Lib/S1"), QStringLiteral("c:/users/golfer/lib/s1/"), Qt::CaseInsensitive));
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity platformCase = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity platformCase = Qt::CaseSensitive;
#endif
    check(QStringLiteral("C19c this platform's rule (%1)")
              .arg(kFolderNameCase == Qt::CaseInsensitive ? QStringLiteral("case-insensitive") : QStringLiteral("case-sensitive")),
          kFolderNameCase == platformCase);

    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C19d a session and a camera shot"), shot != nullptr);
    if (!shot) return;
    const ShotRef ref = shot->ref();
    const QString folder = rig.recordings->swingFolder(ref);
    QString dotted = folder;
    dotted.insert(dotted.lastIndexOf(QLatin1Char('/')), QStringLiteral("/."));
    QString doubled = folder;
    doubled.insert(doubled.lastIndexOf(QLatin1Char('/')), QLatin1Char('/'));
    QStringList spellings{ folder + QLatin1Char('/'), dotted, doubled };
#ifdef Q_OS_WIN
    // Windows: backslashes, and the library's path in another case (the swing folder's own name is ours, as allocated).
    const int cut = folder.lastIndexOf(QLatin1Char('/'));
    const QString above = folder.left(cut), swingName = folder.mid(cut);
    spellings << QDir::toNativeSeparators(folder) << above.toUpper() + swingName
              << QDir::toNativeSeparators(above.toLower() + swingName) + QLatin1Char('\\');
#endif
    double speed = 80.0;
    for (const QString &spelt : spellings) {
        // The repository's edge, then the door.
        speed += 1.0;
        lm::LaunchMonitorReading r = reading("c19");
        r.clubheadSpeed = speed;
        const ShotRef found = rig.recordings->shotOfFolder(spelt);
        bool replaced = false;
        const ForwardResult f = rig.app->completeCapture(sessionFolderOf(spelt), found, r, QJsonObject(), &replaced);
        const double got = shot->measurements().values(Instrument::LaunchMonitor, MeasurementKind::Reading)
                               .value(QStringLiteral("lm.clubheadSpeed"), -1.0);
        check(QStringLiteral("C19e \"%1\": the same Shot, reached and saved (club speed %2)").arg(spelt).arg(got),
              found == ref && f.reached && f.result.ok() && got == speed);
    }
}

// ── C20: a shot capture wrote nothing for gets its first document from its reading, through its Shot (#396 step 92) ──
//
// The launch monitor writes no shot file. A reading into a Shot with no document is refused (NoDocument) unless the
// caller hands the device-only facts: then the Shot writes the device-only Recording (R-REC-8) through the repository,
// with its own golfer (its Session's athlete, whatever the caller says) and that golfer's handedness (J-101), its
// identity from its ShotRef and folder, and its kind from how it was added;
// its Session announces it (EVT-01, once; never EVT-22), and a later reading is a late part (EVT-22). A device-only
// document with no handedness (one written before it was recorded) reads "", and nothing is guessed.
static void firstDocumentFromTheReading()
{
    std::printf("\nC20: a shot with no document: its first document from its reading, through its Shot\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    check(QStringLiteral("C20a a session"), s != nullptr);
    if (!s) return;
    QStringList added;
    QObject::connect(s, &Session::shotAdded, s, [&](const ShotRef &r) { added << ev("EVT-01", r); }, Qt::DirectConnection);
    AthleteRecord lefty = rig.athlete->record();
    lefty.handedness = QStringLiteral("Left");
    check(QStringLiteral("C20a2 the session's golfer is left-handed"), rig.athlete->editRecord(lefty).ok());

    SwingAllocation a;
    Shot *shot = s->addShot(recording::ShotKind::Captured, &a);   // a camera shot that saved nothing
    check(QStringLiteral("C20b an allocated camera shot, no document"), shot && !QFile::exists(a.swingFolder + QStringLiteral("/swing.json")));
    if (!shot) return;
    rig.listen(shot);
    const ShotRef ref = shot->ref();

    WriteResult w = shot->completeCapture(reading("d20"));
    check(QStringLiteral("C20c without the device-only facts: refused (NoDocument), nothing written, no event"),
          w.status == WriteResult::Status::NoDocument && SwingStore::load(a.swingFolder).isEmpty() && rig.events.isEmpty()
              && added.isEmpty());

    DeviceOnlyMeta meta;
    meta.athleteName = QStringLiteral("Someone Else");   // the caller's golfer is not the shot's: never written
    meta.athleteUuid = AthleteId(QUuid::createUuid()).toString();
    meta.handedness  = QStringLiteral("Right");
    meta.club        = QStringLiteral("7I");
    meta.sessionType = 0;
    w = shot->completeCapture(reading("d20"), QJsonObject(), nullptr, &meta);
    const QJsonObject root = SwingStore::load(a.swingFolder);
    check(QStringLiteral("C20d with them: the device-only document is written (%1)").arg(w.error),
          w.changed() && root[QStringLiteral("capture")].toObject()[QStringLiteral("shotSource")].toString() == QStringLiteral("launchMonitor"));
    check(QStringLiteral("C20e …its own golfer, the session's athlete, with that golfer's handedness (not the caller's)"),
          root[QStringLiteral("athlete")].toObject()[QStringLiteral("handedness")].toString() == QStringLiteral("Left")
              && root[QStringLiteral("athlete")].toObject()[QStringLiteral("name")].toString() == QStringLiteral("Command Golfer")
              && root[QStringLiteral("athlete")].toObject()[QStringLiteral("uuid")].toString() == rig.athlete->id().toString());
    check(QStringLiteral("C20f …its identity its own: %1 #%2 in %3")
              .arg(root[QStringLiteral("swing")].toObject()[QStringLiteral("id")].toString())
              .arg(root[QStringLiteral("swing")].toObject()[QStringLiteral("index")].toInt())
              .arg(root[QStringLiteral("session")].toObject()[QStringLiteral("dir")].toString()),
          root[QStringLiteral("swing")].toObject()[QStringLiteral("id")].toString() == a.swingName
              && root[QStringLiteral("swing")].toObject()[QStringLiteral("index")].toInt() == ref.swingNumber()
              && root[QStringLiteral("session")].toObject()[QStringLiteral("dir")].toString() == QFileInfo(s->entry()->folder).fileName());
    check(QStringLiteral("C20g …no kind recorded for a camera shot rescued (a phone clip may still join it); device-only by its document"),
          !root.contains(QStringLiteral("shotKind")) && shot->documentIsDeviceOnly());
    check(QStringLiteral("C20h its Session announces it once (EVT-01), and the Shot emits no EVT-22"),
          added == QStringList{ ev("EVT-01", ref) } && rig.events.isEmpty());
    check(QStringLiteral("C20i its summary reads the reading's device, and the handedness"),
          shot->summary().ok && !shot->summary().lmDevice.isEmpty());
    check(QStringLiteral("C20j a saved shot is never withdrawn"), !s->withdrawShot(ref).ok());

    lm::LaunchMonitorReading later = reading("d20");
    later.clubheadSpeed = 84.0;
    w = shot->completeCapture(later, QJsonObject(), nullptr, &meta);
    check(QStringLiteral("C20k a later reading is a late part: EVT-22, no second EVT-01"),
          w.changed() && rig.events == QStringList{ ev("EVT-22", ref) } && added.size() == 1);

    // A standalone shot: added for the reading alone, so its document records its kind.
    SwingAllocation b;
    Shot *standalone = s->addShot(recording::ShotKind::DeviceOnly, &b);
    w = standalone ? standalone->completeCapture(reading("d21"), QJsonObject(), nullptr, &meta) : WriteResult{};
    check(QStringLiteral("C20l a standalone shot records its kind (shotKind deviceOnly)"),
          w.changed() && SwingStore::load(b.swingFolder)[QStringLiteral("shotKind")].toString() == QStringLiteral("deviceOnly"));

    // Backwards compatible: a device-only document with no handedness (as the store wrote it before step 92) reads "".
    SwingAllocation c;
    Shot *older = s->addShot(recording::ShotKind::Captured, &c);
    DeviceOnlyMeta none = meta;
    none.handedness.reset();
    w = older ? rig.recordings->create(pinpoint::WriteKeysForTests::shot(), older->ref(), reading("d22"), none) : WriteResult{};
    const PersistedShot back = SwingDocReader::readSwingJson(c.swingFolder);
    check(QStringLiteral("C20m an older device-only document with no handedness reads \"\" (\"%1\")").arg(back.handedness),
          w.changed() && !SwingStore::load(c.swingFolder)[QStringLiteral("athlete")].toObject().contains(QStringLiteral("handedness"))
              && back.ok && back.handedness.isEmpty());

    // Its club and session type are the ones it carried at its trigger (ShotTriggerFacts), never the caller's.
    SwingAllocation e;
    Shot *hit = s->addShot(recording::ShotKind::Captured, &e, ShotTriggerFacts{ QStringLiteral("7 IRON"), 2 });
    DeviceOnlyMeta later7 = meta;
    later7.club        = QStringLiteral("DRIVER");   // the app's club by the time the reading lands: never written
    later7.sessionType = 0;
    w = hit ? hit->completeCapture(reading("d24"), QJsonObject(), nullptr, &later7) : WriteResult{};
    const QJsonObject r24 = SwingStore::load(e.swingFolder);
    check(QStringLiteral("C20o the club and the session type it was hit with: \"%1\", %2")
              .arg(r24[QStringLiteral("review")].toObject()[QStringLiteral("club")].toString())
              .arg(r24[QStringLiteral("capture")].toObject()[QStringLiteral("sessionType")].toInt(-99)),
          w.changed() && r24[QStringLiteral("review")].toObject()[QStringLiteral("club")].toString() == QStringLiteral("7 IRON")
              && r24[QStringLiteral("capture")].toObject()[QStringLiteral("sessionType")].toInt(-99) == 2);
    // With follow-club, the club the device named for this reading is the shot's.
    SwingAllocation f5;
    Shot *followed = s->addShot(recording::ShotKind::Captured, &f5, ShotTriggerFacts{ QStringLiteral("7 IRON"), 2 });
    w = followed ? followed->completeCapture(reading("d25"), QJsonObject{ { QStringLiteral("name"), QStringLiteral("5 IRON") } },
                                             nullptr, &later7)
                 : WriteResult{};
    check(QStringLiteral("C20p follow-club: the club the device named for the reading"),
          w.changed() && SwingStore::load(f5.swingFolder)[QStringLiteral("review")].toObject()[QStringLiteral("club")].toString()
                             == QStringLiteral("5 IRON"));

    // Through the door, as the launch monitor reaches it: the same.
    SwingAllocation d;
    Shot *viaDoor = s->addShot(recording::ShotKind::Captured, &d);
    const ForwardResult f = viaDoor ? rig.app->completeCapture(s->entry()->folder, viaDoor->ref(), reading("d23"),
                                                               QJsonObject(), nullptr, &meta)
                                    : ForwardResult{};
    check(QStringLiteral("C20n through the door: reached, written, announced"),
          f.reached && f.result.changed() && added.contains(ev("EVT-01", viaDoor->ref())));
}


// ── C21: a phone-only shot's first document is its Shot's, with its own facts (#379 step 15; F2) ──────────────────
//
// A camera-less shot that the phone saw: its first document comes with its clip, and the Shot writes it with the facts
// it carried at its trigger — its golfer (its Session's athlete) and that golfer's handedness, its club and its session
// type. A launch-monitor reading that lands after the clip is a late part of that document, so the shot keeps all four.
static void phoneOnlyShotKeepsItsFacts()
{
    std::printf("\nC21: a phone-only shot keeps its golfer, handedness, club and session type\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    check(QStringLiteral("C21a a session"), s != nullptr);
    if (!s) return;
    AthleteRecord lefty = rig.athlete->record();
    lefty.handedness = QStringLiteral("Left");
    check(QStringLiteral("C21b the session's golfer is left-handed"), rig.athlete->editRecord(lefty).ok());
    QStringList added;
    QObject::connect(s, &Session::shotAdded, s, [&](const ShotRef &r) { added << ev("EVT-01", r); }, Qt::DirectConnection);

    SwingAllocation a;
    Shot *shot = s->addShot(recording::ShotKind::Captured, &a, ShotTriggerFacts{ QStringLiteral("7 IRON"), 2 });
    check(QStringLiteral("C21c a camera-less shot, hit with the 7 iron in a session of type 2"), shot != nullptr);
    if (!shot) return;

    // The phone's clip lands: the shot's first document, through its Shot.
    StreamArrival arrival;
    arrival.alias            = QStringLiteral("iphone-wide-1");
    arrival.origin.transport = QStringLiteral("ppcp");
    arrival.origin.peerId    = QStringLiteral("peer:phone-1");
    arrival.origin.captureId = QStringLiteral("cap:1");
    arrival.origin.transfer  = QStringLiteral("absent");
    // Through the door, as the phone filer reaches it: the Shot writes its first document with the clip on it. (Before
    // #379 step 15 the filer wrote a placeholder itself, with none of the shot's facts: seen red on 29 Nov 2026.)
    const ForwardResult clip = rig.app->completeCapture(s->entry()->folder, shot->ref(), arrival, /*firstIfNone=*/true);
    check(QStringLiteral("C21d the clip's arrival is the shot's first document, announced once"),
          clip.reached && clip.result.ok() && added == QStringList{ ev("EVT-01", shot->ref()) });

    // A reading lands after it, with the app's club and type changed since: a late part.
    DeviceOnlyMeta now;
    now.club        = QStringLiteral("DRIVER");
    now.sessionType = 0;
    const WriteResult w = shot->completeCapture(reading("p21"), QJsonObject(), nullptr, &now);
    const QJsonObject root = SwingStore::load(a.swingFolder);
    const QJsonObject who  = root.value(QStringLiteral("athlete")).toObject();
    const QString club = root.value(QStringLiteral("review")).toObject().value(QStringLiteral("club")).toString();
    const int type = root.value(QStringLiteral("capture")).toObject().value(QStringLiteral("sessionType")).toInt(-99);
    check(QStringLiteral("C21e the late reading keeps the golfer (\"%1\"), the handedness (\"%2\"), the club (\"%3\") and the "
                         "session type (%4)")
              .arg(who.value(QStringLiteral("name")).toString(), who.value(QStringLiteral("handedness")).toString(), club)
              .arg(type),
          w.ok() && who.value(QStringLiteral("name")).toString() == rig.athlete->record().name
              && who.value(QStringLiteral("handedness")).toString() == QStringLiteral("Left")
              && club == QStringLiteral("7 IRON") && type == 2
              && root.contains(QStringLiteral("launchMonitor")));
    check(QStringLiteral("C21f still one EVT-01"), added.size() == 1);
}


// ── C22: the first write is the Shot's, once (#379 step 15; R-REC-1) ────────────────────────────────────────────────
//
// Capture hands its Shot what it captured; the Shot writes its media (recordMedia) and its first document
// (recordFirstDocument) on the caller's pool, and delivers each back on its own thread exactly once — from the queued
// post, or sooner from settleCapture(), whichever comes first. EVT-01 fires once, when the first document lands; a
// second first write is refused (R-REC-1), and later parts are late parts. The worker holds no Shot: a Shot deleted while
// its worker runs emits nothing, and `done` is still called. A teardown's wait (waitForCapture) delivers nothing, and a
// document that landed in it is announced by the queued delivery when the event loop runs (or at the next load).
namespace {
// A video writer that writes one small file into the shot's folder (as the real one writes a camera's video), and
// blocks until `gate` opens when one is set.
struct FakeVideo {
    std::shared_ptr<QSemaphore> gate;
    std::shared_ptr<std::atomic<int>> runs = std::make_shared<std::atomic<int>>(0);
    CaptureWriters writers()
    {
        CaptureWriters w;
        auto g = gate;
        auto n = runs;
        w.video = [g, n](const SwingWindow &, const SwingExportJob &job) {
            if (g) g->acquire();
            ++*n;
            SwingExportResult r;
            QFile f(job.swingDir + QStringLiteral("/Cam.mp4"));
            r.ok = f.open(QIODevice::WriteOnly) && f.write("video") == 5;
            r.videoStreams = QJsonArray{ QJsonObject{ { "kind", "video" }, { "alias", "Cam" }, { "file", "Cam.mp4" },
                                                       { "frames", QJsonObject{ { "t_us", QJsonArray{ 0, 10000 } } } } } };
            return r;
        };
        w.sensors = [](const SwingWindow &, const SwingExportJob &, QStringList *) { return QJsonArray{}; };
        return w;
    }
};

FirstDocument firstDocumentOf(const MediaWritten &media)
{
    FirstDocument doc;
    auto job = std::make_shared<SwingExportJob>();
    job->swingId = QStringLiteral("swing_0001");
    job->wallclockAnchorUtc = QDateTime::currentDateTimeUtc();
    doc.capture.job = job;
    doc.capture.windowStartUs = 1000000;
    doc.capture.windowEndUs   = 1200000;
    doc.media = media;
    return doc;
}
} // namespace

static void firstWriteIsTheShots()
{
    std::printf("\nC22: the first write is the Shot's, delivered once\n");
    Rig rig;
    FakeVideo video;
    rig.recordings->setCaptureWriters(video.writers());
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    check(QStringLiteral("C22a a session"), s != nullptr);
    if (!s) return;
    QStringList added;
    QObject::connect(s, &Session::shotAdded, s, [&](const ShotRef &r) { added << ev("EVT-01", r); }, Qt::DirectConnection);
    QThreadPool pool;
    // A stand-in window: the fake video writer never reads it, and no sensor writer is asked without one being there.
    alignas(SwingWindow) static unsigned char windowBytes[sizeof(SwingWindow)];
    const SwingWindow *window = reinterpret_cast<const SwingWindow *>(windowBytes);

    // (1) The queued delivery: media, then the document, then EVT-01 once.
    SwingAllocation a;
    Shot *shot = s->addShot(recording::ShotKind::Captured, &a);
    check(QStringLiteral("C22b a camera shot"), shot != nullptr);
    if (!shot) return;
    rig.listen(shot);
    CapturedMedia media;
    media.window = window;
    media.job    = std::make_shared<SwingExportJob>();
    int mediaDone = 0, docDone = 0, before = 0;
    MediaWritten gotMedia;
    WriteLater<MediaWritten> mediaLater;
    mediaLater.pool = &pool;
    mediaLater.done = [&](const MediaWritten &m) { ++mediaDone; gotMedia = m; };
    shot->recordMedia(media, mediaLater);
    check(QStringLiteral("C22c the media half runs on the pool: nothing delivered yet"), mediaDone == 0);
    pool.waitForDone();
    check(QStringLiteral("C22d …and the worker is done, still undelivered until the event loop runs"), mediaDone == 0);
    QCoreApplication::processEvents();
    check(QStringLiteral("C22e the queued delivery: the media, once, with the camera's video in the shot's folder"),
          mediaDone == 1 && gotMedia.ok && QFile::exists(a.swingFolder + QStringLiteral("/Cam.mp4")) && added.isEmpty());
    WriteLater<DocumentWritten> docLater;
    docLater.pool = &pool;
    docLater.beforeLanding = [&]() { before = added.size() + 1; };
    docLater.done = [&](const DocumentWritten &d) { ++docDone; check(QStringLiteral("C22f the document written"), d.result.ok()); };
    shot->recordFirstDocument(firstDocumentOf(gotMedia), PersistOptions{}, docLater);
    pool.waitForDone();
    QCoreApplication::processEvents();
    check(QStringLiteral("C22g delivered once: beforeLanding, then EVT-01 once, then done"),
          docDone == 1 && before == 1 && added == QStringList{ ev("EVT-01", shot->ref()) });
    QCoreApplication::processEvents();
    check(QStringLiteral("C22h a second delivery never comes"), docDone == 1 && mediaDone == 1 && added.size() == 1);

    // (2) A second first write is refused: the document stays as it is, and nothing is announced again.
    const QByteArray bytes = [&] { QFile f(a.swingFolder + QStringLiteral("/swing.ppsw")); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }();
    DocumentWritten again;
    WriteLater<DocumentWritten> nowLater;
    nowLater.done = [&](const DocumentWritten &d) { again = d; };
    shot->recordFirstDocument(firstDocumentOf(gotMedia), PersistOptions{}, nowLater);
    // Read and closed at once: an open handle would make Windows refuse the late part's replace below (C22j).
    const bool untouched = [&] { QFile f(a.swingFolder + QStringLiteral("/swing.ppsw")); return f.open(QIODevice::ReadOnly) && f.readAll() == bytes; }();
    check(QStringLiteral("C22i a second first document is refused, the first untouched, no second EVT-01"),
          !again.result.ok() && untouched && added.size() == 1);
    // …and a reading after it is a late part (EVT-22), not a first document.
    DeviceOnlyMeta meta;
    const WriteResult late = shot->completeCapture(reading("c22"), QJsonObject(), nullptr, &meta);
    check(QStringLiteral("C22j a late reading is a late part: EVT-22, no second EVT-01"),
          late.changed() && added.size() == 1 && rig.events.contains(ev("EVT-22", shot->ref())));

    // (3) settleCapture first: it delivers now, and the queued post then finds nothing to do.
    SwingAllocation b;
    Shot *second = s->addShot(recording::ShotKind::Captured, &b);
    int settledMedia = 0;
    WriteLater<MediaWritten> settleLater;
    settleLater.pool = &pool;
    settleLater.done = [&](const MediaWritten &) { ++settledMedia; };
    second->recordMedia(media, settleLater);
    second->settleCapture();
    check(QStringLiteral("C22k settleCapture delivers now, on this thread, once"), settledMedia == 1 && !second->captureInFlight());
    QCoreApplication::processEvents();
    check(QStringLiteral("C22l …and the queued delivery that follows finds nothing to do"), settledMedia == 1);

    // (4) THE WORKER HOLDS NO Shot: the Shot deleted while its worker runs. Nothing is emitted; `done` is still told.
    video.gate = std::make_shared<QSemaphore>(0);
    rig.recordings->setCaptureWriters(video.writers());
    SwingAllocation c;
    Shot *doomed = s->addShot(recording::ShotKind::Captured, &c);
    const ShotRef doomedRef = doomed->ref();
    int orphanDone = 0;
    WriteLater<MediaWritten> orphanLater;
    orphanLater.pool = &pool;
    orphanLater.done = [&](const MediaWritten &) { ++orphanDone; };
    doomed->recordMedia(media, orphanLater);
    QPointer<Shot> watch(doomed);
    check(QStringLiteral("C22m a shot whose first write is running is neither withdrawn nor trashed under it"),
          !s->withdrawShot(doomedRef).ok() && !s->trashShot(doomedRef).ok() && !watch.isNull());
    delete static_cast<QObject *>(doomed);   // the Shot gone while its worker waits (as its Session's teardown would)
    check(QStringLiteral("C22n …and the Shot deleted while its worker waits"), watch.isNull());
    video.gate->release();
    pool.waitForDone();
    QCoreApplication::processEvents();
    check(QStringLiteral("C22o the worker finished with no Shot to reach: `done` told once, no event"),
          orphanDone == 1 && !added.contains(ev("EVT-01", doomedRef)));
    video.gate.reset();
    rig.recordings->setCaptureWriters(video.writers());

    // (5) A TEARDOWN BETWEEN THE MEDIA AND THE DOCUMENT: the media have landed, undelivered; the wait hands them back,
    // the document is written and waited for, and nothing is delivered from the wait — the queued deliveries run when
    // the event loop does, and the shot is announced once.
    SwingAllocation d;
    Shot *quitting = s->addShot(recording::ShotKind::Captured, &d);
    int quitMedia = 0, quitDoc = 0;
    WriteLater<MediaWritten> qm;
    qm.pool = &pool;
    qm.done = [&](const MediaWritten &) { ++quitMedia; };
    quitting->recordMedia(media, qm);
    MediaWritten landed;
    check(QStringLiteral("C22p the teardown's wait hands back the media, delivering nothing"),
          quitting->waitForCapture(&landed) && landed.ok && quitMedia == 0);
    WriteLater<DocumentWritten> qd;
    qd.pool = &pool;
    qd.done = [&](const DocumentWritten &) { ++quitDoc; };
    quitting->recordFirstDocument(firstDocumentOf(landed), PersistOptions{}, qd);
    DocumentWritten written;
    check(QStringLiteral("C22q …the document is written in the wait, before anything is announced"),
          quitting->waitForCapture(nullptr, &written) && written.result.ok() && SwingStore::hasDocument(d.swingFolder)
              && !added.contains(ev("EVT-01", quitting->ref())));
    QCoreApplication::processEvents();
    check(QStringLiteral("C22r …and when the event loop runs it is announced once"),
          added.count(ev("EVT-01", quitting->ref())) == 1 && quitDoc == 1 && quitMedia == 1);
}


// ── C23: a writer that throws is a failed write, never the end of the app (#379 step 15; the review's finding 1) ────────
//
// The video writer (an allocation failure, an OpenCV error) or the document's writer may throw on the worker. The Shot's
// barrier turns the throw into a failed result for that half: the worker's part still ends (`finished`, so a teardown's
// wait returns), the result is delivered once with the reason, and the next half (the document) can still be written.
// Without it the throw leaves the pool thread and ends the process, and the shot, analysed in memory, is lost.
static void aWriterThatThrowsIsAFailedWrite()
{
    std::printf("\nC23: a writer that throws is a failed write\n");
    Rig rig;
    CaptureWriters throwing;
    throwing.video = [](const SwingWindow &, const SwingExportJob &) -> SwingExportResult {
        throw std::runtime_error("out of memory in the encode (a stand-in throw)");
    };
    throwing.sensors = [](const SwingWindow &, const SwingExportJob &, QStringList *) { return QJsonArray{}; };
    rig.recordings->setCaptureWriters(throwing);
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    check(QStringLiteral("C23a a session"), s != nullptr);
    if (!s) return;
    QStringList added;
    QObject::connect(s, &Session::shotAdded, s, [&](const ShotRef &r) { added << ev("EVT-01", r); }, Qt::DirectConnection);
    alignas(SwingWindow) static unsigned char windowBytes[sizeof(SwingWindow)];
    CapturedMedia media;
    media.window = reinterpret_cast<const SwingWindow *>(windowBytes);
    media.job    = std::make_shared<SwingExportJob>();
    QThreadPool pool;
    for (const bool onPool : { true, false }) {
        const QString how = onPool ? QStringLiteral("on the pool") : QStringLiteral("made now");
        SwingAllocation a;
        Shot *shot = s->addShot(recording::ShotKind::Captured, &a);
        if (!shot) { check(QStringLiteral("C23b a camera shot ") + how, false); continue; }
        int mediaDone = 0;
        MediaWritten got;
        got.ok = true;
        WriteLater<MediaWritten> later;
        later.pool = onPool ? &pool : nullptr;
        later.done = [&](const MediaWritten &m) { ++mediaDone; got = m; };
        shot->recordMedia(media, later);
        MediaWritten waited;
        if (onPool)
            shot->waitForCapture(&waited);   // returns: the worker's part ended, though it threw
        pool.waitForDone();
        QCoreApplication::processEvents();
        check(QStringLiteral("C23b the throw, %1: a failed media result, delivered once, with the reason (\"%2\")").arg(how, got.error),
              mediaDone == 1 && !got.ok && got.error.contains(QStringLiteral("out of memory in the encode"))
                  && !shot->captureInFlight());
        // The document half still writes the shot: its header, its sensors and its analysis (none here) with no video.
        WriteLater<DocumentWritten> docLater;
        docLater.pool = later.pool;
        DocumentWritten doc;
        docLater.done = [&](const DocumentWritten &d) { doc = d; };
        shot->recordFirstDocument(firstDocumentOf(got), PersistOptions{}, docLater);
        pool.waitForDone();
        QCoreApplication::processEvents();
        check(QStringLiteral("C23c …and the document is still written after it, %1, and announced once").arg(how),
              doc.result.ok() && SwingStore::hasDocument(a.swingFolder) && added.count(ev("EVT-01", shot->ref())) == 1);
    }
    // The document's writer throwing is a failed document, the same way (no video writer is asked for one).
    CaptureWriters throwingSensors;
    throwingSensors.video = [](const SwingWindow &, const SwingExportJob &) { return SwingExportResult{}; };
    throwingSensors.sensors = [](const SwingWindow &, const SwingExportJob &, QStringList *) -> QJsonArray {
        throw std::bad_alloc();
    };
    rig.recordings->setCaptureWriters(throwingSensors);
    SwingAllocation b;
    Shot *third = s->addShot(recording::ShotKind::Captured, &b);
    if (!third) { check(QStringLiteral("C23d a third shot"), false); return; }
    FirstDocument doc = firstDocumentOf(MediaWritten{});
    doc.capture.window = media.window;   // so the sensor writer is asked
    DocumentWritten written;
    int docDone = 0;
    WriteLater<DocumentWritten> docLater;
    docLater.pool = &pool;
    docLater.done = [&](const DocumentWritten &d) { ++docDone; written = d; };
    third->recordFirstDocument(doc, PersistOptions{}, docLater);
    pool.waitForDone();
    QCoreApplication::processEvents();
    check(QStringLiteral("C23d a document writer that throws: a failed document, delivered once, nothing announced (\"%1\")")
              .arg(written.result.error),
          docDone == 1 && !written.result.ok() && !written.result.error.isEmpty() && !third->captureInFlight()
              && !added.contains(ev("EVT-01", third->ref())));
}

// C24 A SHOT'S SIDECARS ARE ITS OWN, WRITTEN UNDER THE SESSION'S LOCK AND OUTSIDE THE ARCHIVE WINDOW (the shot-ownership
// plan's phase 5, item 1; FILE-SHOT-09, R-PERS-6): reading a JSON-era shot's summary parses its document, and the summary
// sidecar that read rebuilt is kept by the Shot — never by the repository's read itself, never while another writer
// holds the session's lock, never once the session's archive marker is there (the archive thins it, keeping no cache).
// C24e's record of the lock() calls this thread made on one folder (FolderLock's test seam): the wait asked, the answer.
static std::vector<std::pair<int, FolderLock::Result>> &c24eAsked()
{
    static std::vector<std::pair<int, FolderLock::Result>> asked;
    return asked;
}
static QString &c24eFolder()
{
    static QString folder;
    return folder;
}
static std::thread::id &c24eThread()
{
    static std::thread::id id = std::this_thread::get_id();   // the test's own (GUI) thread
    return id;
}
static void c24eObserve(const QString &folder, int waitMs, FolderLock::Result result)
{
    if (std::this_thread::get_id() == c24eThread() && QDir::cleanPath(folder) == QDir::cleanPath(c24eFolder()))
        c24eAsked().emplace_back(waitMs, result);
}

static void sidecarsAreTheShots()
{
    std::printf("\nC24: a JSON-era shot's summary sidecar is the Shot's, under the lock and outside the archive window\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *held = s ? shotWithDocument(s, rig) : nullptr;
    Shot *archived = s ? shotWithDocument(s, rig) : nullptr;
    Shot *plain = s ? shotWithDocument(s, rig) : nullptr;
    Shot *direct = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C24 a session with four JSON-era shots"), held && archived && plain && direct);
    if (!held || !archived || !plain || !direct) return;
    const auto sidecarOf = [](Shot *shot) { return SwingStore::legacySummaryPath(shot->folder()); };
    const QString sessionDir = QFileInfo(held->folder()).absolutePath();

    // (a) Another writer (another thread: a hold this thread could join is not another writer) holds the session's lock.
    {
        QSemaphore taken, letGo;
        bool       had = false;
        std::thread other([&] {
            FolderLock lock(sessionDir);
            had = lock.lock(2000) == FolderLock::Result::Acquired;
            taken.release();
            letGo.acquire();   // the lock is let go here, before the thread ends (the lock file closed: Windows)
        });
        taken.acquire();
        const bool ok = held->rereadSummary().ok;
        letGo.release();
        other.join();
        check(QStringLiteral("C24a the other writer held the session's lock"), had);
        check(QStringLiteral("C24a the summary reads while another writer holds the lock"), ok);
        check(QStringLiteral("C24a …and no sidecar is written under another writer's lock"), !QFile::exists(sidecarOf(held)));
    }
    // (b) The session's archive marker is there: the library keeps no cache of a session being, or already, archived.
    {
        const QString marker = SessionFiles::archiveMarker(sessionDir);
        {
            QFile f(marker);
            check(QStringLiteral("C24b the archive marker staged"), f.open(QIODevice::WriteOnly) && f.write("{}") == 2);
        }   // closed before anything reads or renames beside it (Windows)
        const bool ok = archived->rereadSummary().ok;
        QFile::remove(marker);
        check(QStringLiteral("C24b the summary reads with the archive marker there"), ok);
        check(QStringLiteral("C24b …and no sidecar is written into a session being archived"), !QFile::exists(sidecarOf(archived)));
    }
    // (c) Neither: the Shot keeps the sidecar its read rebuilt, so the next list read is cheap.
    {
        const bool ok = plain->rereadSummary().ok;
        check(QStringLiteral("C24c the summary reads"), ok);
        check(QStringLiteral("C24c …and the Shot keeps the sidecar it rebuilt"), QFile::exists(sidecarOf(plain)));
    }
    // (d) The repository's read alone writes nothing: the write is the Shot's.
    {
        const bool ok = rig.recordings->readSummary(direct->ref()).ok;
        check(QStringLiteral("C24d the repository reads the summary"), ok);
        check(QStringLiteral("C24d …and its read writes no sidecar"), !QFile::exists(sidecarOf(direct)));
    }
    // (e) THE GUI THREAD NEVER WAITS FOR A CACHE: the Shot's own read, on its own thread, tries the session's lock once and
    // does not wait for another writer (the keep's short wait is for a worker's job only). The cache is left for the
    // next read, which keeps it once the lock is free. Checked by what the read ASKED the lock for (FolderLock's test
    // seam), not by a clock: with another writer holding the session's lock, its one lock() on the session asks a 0 ms
    // wait and is answered Locked.
    {
        Shot *busy = shotWithDocument(s, rig);
        check(QStringLiteral("C24e one more JSON-era shot"), busy != nullptr);
        if (!busy) return;
        QSemaphore taken, letGo;
        std::thread other([&] {
            FolderLock lock(sessionDir);
            (void)lock.lock(2000);
            taken.release();
            letGo.acquire();
        });
        taken.acquire();
        c24eAsked().clear();
        c24eFolder() = sessionDir;
        (void)c24eThread();   // fixed to this (the test's) thread before the seam is set
        FolderLock::setWaitObserverForTest(&c24eObserve);
        const bool busyOk = busy->rereadSummary().ok;
        FolderLock::setWaitObserverForTest(nullptr);
        const std::vector<std::pair<int, FolderLock::Result>> asked = c24eAsked();
        const bool keptWhileHeld = QFile::exists(sidecarOf(busy));
        letGo.release();
        other.join();
        QStringList askedText;
        for (const auto &[waitMs, result] : asked)
            askedText << QStringLiteral("%1 ms -> %2").arg(waitMs).arg(result == FolderLock::Result::Locked ? QStringLiteral("Locked")
                                                                       : result == FolderLock::Result::Acquired ? QStringLiteral("Acquired")
                                                                                                                 : QStringLiteral("Failed"));
        check(QStringLiteral("C24e the Shot's read tries the held session lock once without waiting, and still reads (asked: %1)")
                  .arg(askedText.isEmpty() ? QStringLiteral("nothing") : askedText.join(QStringLiteral(", "))),
              busyOk && asked.size() == 1 && asked.front().first == 0 && asked.front().second == FolderLock::Result::Locked);
        check(QStringLiteral("C24e …and keeps no cache while the lock is held"), !keptWhileHeld);
        check(QStringLiteral("C24e …the next read, with the lock free, keeps it"),
              busy->rereadSummary().ok && QFile::exists(sidecarOf(busy)));
    }
}

// C25 AN ARCHIVE AND A RESTORE WRITE INTO A SWING ONLY THROUGH ITS SHOT, AND THE RESTORE ANNOUNCES WHAT IT CHANGED (the
// shot-ownership plan's phase 5, item 2; FILE-SHOT-10, FILE-SHOT-02, R-PERS-8, EVT-21). The Session collects its Shots'
// commands (Shot::archiveCommands) and the archiver runs them inside its own hold: the stub, the conversion before it, the
// review merged by the restore. A club changed on the stub while archived — by another computer, a second repository here —
// is merged by the restore, and the Shot raises EVT-21 for it, as setDeclaredClub would. The data comes back whole: every
// full document identical apart from the merged review, the raw frames kept. A swing whose Shot handed no commands is left
// whole; a restore missing one is refused before anything moves. The job holds no Shot: it runs after they are gone.
static QByteArray bytesOf(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
static QJsonObject withoutReview(const QString &swingDir)
{
    QJsonObject root = SwingStore::load(swingDir);
    root.remove(QStringLiteral("review"));
    root.remove(QStringLiteral("summary"));   // the summary block carries the review's facts too
    return root;
}
static bool isStubDoc(const QString &swingDir)
{
    return SwingStore::loadParts(swingDir, QStringList()).contains(QStringLiteral("archive"));
}
static void archiveThroughTheShots()
{
    std::printf("\nC25: the archive and the restore write into a swing only through its Shot; the restore announces a club change\n");
    Rig rig;
    const QString archiveRoot = rig.dir.path() + QStringLiteral("/archive");
    QDir().mkpath(archiveRoot);
    const SessionArchiveOptions opt{ archiveRoot, /*keepRaw=*/true };
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *a = s ? shotWithDocument(s, rig) : nullptr;
    Shot *b = s ? shotWithDocument(s, rig) : nullptr;
    Shot *c = s ? shotWithDocument(s, rig) : nullptr;   // left JSON-era: the archive converts it first, through its Shot
    check(QStringLiteral("C25 a session with three shots"), a && b && c);
    if (!a || !b || !c) return;
    check(QStringLiteral("C25 two of them converted to swing.ppsw (so their bytes can be compared after the round trip)"),
          rig.recordings->convert(pinpoint::WriteKeysForTests::shot(), a->ref(), true).outcome == ConversionResult::Outcome::Converted
              && rig.recordings->convert(pinpoint::WriteKeysForTests::shot(), b->ref(), true).outcome == ConversionResult::Outcome::Converted);
    const QString rawPath = a->folder() + QStringLiteral("/Face-On.raw");
    {
        QFile raw(rawPath);
        check(QStringLiteral("C25 a raw sidecar beside a's document"), raw.open(QIODevice::WriteOnly) && raw.write("RAWFRAMES-0123") == 14);
    }   // closed before the archive moves it (Windows)
    const QByteArray aDocBefore = bytesOf(SwingStore::ppswPath(a->folder()));
    const QJsonObject aBefore   = withoutReview(a->folder());
    const QByteArray bDocBefore = bytesOf(SwingStore::ppswPath(b->folder()));
    const QByteArray rawBefore  = bytesOf(rawPath);
    check(QStringLiteral("C25 the session ended"), s->end().ok());
    const QString clubBefore = canonicalClubId(a->summary().club);   // what a knows of its club
    const QString clubAfter  = clubBefore == canonicalClubId(QStringLiteral("9 IRON")) ? QStringLiteral("5 IRON")
                                                                                       : QStringLiteral("9 IRON");

    const SessionArchiveResult archived = s->archive(opt);
    check(QStringLiteral("C25a archived through the Session: every swing thinned by its Shot's command (%1)").arg(archived.error),
          archived.ok && archived.swings == 3 && archived.leftUntouched.isEmpty() && isStubDoc(a->folder())
              && isStubDoc(b->folder()) && isStubDoc(c->folder()));
    check(QStringLiteral("C25a the JSON-era swing converted first, through its Shot"),
          SwingStore::info(c->folder()).format == SwingStore::Format::Ppsw);
    check(QStringLiteral("C25a the raw frames left the library for the archive, whole"),
          !QFile::exists(rawPath) && bytesOf(archived.archivePath + QLatin1Char('/') + QFileInfo(a->folder()).fileName()
                                             + QStringLiteral("/Face-On.raw")) == rawBefore);

    // Another computer edits a's club on the stub while the session is archived (its own store and swing door).
    {
        SessionStore other;
        other.setOsTrashForTest(false);
        SwingStoreRecordingRepository otherDoor(other);
        ReviewEdit e;
        e.club = clubAfter;
        check(QStringLiteral("C25 another computer changes a's club on its stub"),
              otherDoor.editReview(pinpoint::WriteKeysForTests::shot(), otherDoor.shotOfFolder(a->folder()), e).ok());
    }
    rig.events.clear();
    // c's own edit on its stub while archived: announced once, by its own command, and never again by the restore.
    const QString cClub = canonicalClubId(c->summary().club) == canonicalClubId(QStringLiteral("7 IRON")) ? QStringLiteral("8 IRON")
                                                                                                           : QStringLiteral("7 IRON");
    check(QStringLiteral("C25 c's club changed by its own command while archived"), c->setDeclaredClub(cClub).ok());
    const SessionArchiveJob restore = s->restoreJob();
    check(QStringLiteral("C25 the restore is asked"), bool(restore));
    if (!restore) return;
    const SessionArchiveResult restored = restore.run({});
    s->restoreLanded(restored);
    check(QStringLiteral("C25b restored (%1)").arg(restored.error), restored.ok && !isStubDoc(a->folder()));
    check(QStringLiteral("C25c THE RESTORE ANNOUNCES THE CLUB IT MERGED: EVT-21 once for a, none for b, and c's own edit "
                         "once only, by its command (heard: %1)").arg(rig.events.join(QStringLiteral(", "))),
          rig.events.count(ev("EVT-21", a->ref())) == 1 && !rig.events.contains(ev("EVT-21", b->ref()))
              && rig.events.count(ev("EVT-21", c->ref())) == 1
              && canonicalClubId(c->summary().club) == canonicalClubId(cClub));
    check(QStringLiteral("C25d …and a's club is the one merged"), canonicalClubId(a->summary().club) == canonicalClubId(clubAfter));
    check(QStringLiteral("C25e b's document comes back byte for byte"), bytesOf(SwingStore::ppswPath(b->folder())) == bDocBefore);
    check(QStringLiteral("C25e a's document comes back whole, apart from the merged review"),
          withoutReview(a->folder()) == aBefore && bytesOf(SwingStore::ppswPath(a->folder())) != aDocBefore);
    check(QStringLiteral("C25e a's raw frames come back byte for byte"), bytesOf(rawPath) == rawBefore);

    // A swing whose Shot handed no commands is left untouched (not copied, not thinned); a restore that lacks a stub's
    // commands is refused before anything moves.
    {
        const QString root2 = rig.dir.path() + QStringLiteral("/archive2");
        QDir().mkpath(root2);
        ShotArchiveCommandSet withoutB;
        withoutB << a->archiveCommands() << c->archiveCommands();
        const SessionArchiveJob partial = rig.store.archiveJob(pinpoint::WriteKeysForTests::session(), s->id(), SessionArchiveOptions{ root2, true }, withoutB);
        const SessionArchiveResult pr = partial ? partial.run({}) : partial.refused;
        rig.store.archiveLanded(s->id());
        const QString bName = QFileInfo(b->folder()).fileName();
        check(QStringLiteral("C25f a swing with no Shot's commands is left untouched, named, not copied (%1)").arg(pr.error),
              pr.ok && pr.leftUntouched == QStringList{ bName } && !isStubDoc(b->folder())
                  && bytesOf(SwingStore::ppswPath(b->folder())) == bDocBefore && isStubDoc(a->folder())
                  && !QFileInfo::exists(pr.archivePath + QLatin1Char('/') + bName));
        ShotArchiveCommandSet withoutA;
        withoutA << b->archiveCommands() << c->archiveCommands();
        const SessionArchiveJob refused = rig.store.restoreJob(pinpoint::WriteKeysForTests::session(), s->id(), withoutA);
        const SessionArchiveResult rr = refused ? refused.run({}) : refused.refused;
        check(QStringLiteral("C25g a restore missing a stub's commands is refused, nothing moved (%1)").arg(rr.error),
              !rr.ok && isStubDoc(a->folder()) && isStubDoc(c->folder())
                  && QFile::exists(SessionFiles::archiveMarker(QFileInfo(a->folder()).absolutePath())));
        const SessionArchiveJob whole = s->restoreJob();
        const SessionArchiveResult wr = whole ? whole.run({}) : whole.refused;
        s->restoreLanded(wr);
        check(QStringLiteral("C25g …and through the Session, every Shot's, it is restored (%1)").arg(wr.error),
              wr.ok && !isStubDoc(a->folder()) && bytesOf(SwingStore::ppswPath(b->folder())) == bDocBefore);
    }

    // The job holds no Shot: the Athlete, its Sessions and their Shots gone while it waits, it still archives through the
    // commands it carries.
    {
        const QString root3 = rig.dir.path() + QStringLiteral("/archive3");
        QDir().mkpath(root3);
        const QString sessionDir = QFileInfo(a->folder()).absolutePath();
        const SessionArchiveJob job = s->archiveJob(SessionArchiveOptions{ root3, true });
        check(QStringLiteral("C25h the archive is asked"), bool(job));
        rig.app.reset();
        rig.athletes.reset();   // every Athlete, Session and Shot deleted
        rig.athlete = nullptr;
        const SessionArchiveResult jr = job ? job.run({}) : job.refused;
        bool allStubs = true;
        for (const QString &name : SwingPaths::swingFolders(sessionDir))
            allStubs = allStubs && isStubDoc(sessionDir + QLatin1Char('/') + name);
        check(QStringLiteral("C25h …its Shots deleted meanwhile, the job still archives through their commands (%1)").arg(jr.error),
              jr.ok && jr.swings == 3 && allStubs);
    }
}

// THE ARCHIVE AND THE RESTORE, REVIEWED (the shot-ownership plan's phase 5, item 2: the independent review of stage 5.2).
// A shared rig for C26–C30: an ended session of `n` JSON-era shots, converted to swing.ppsw unless `keepJson`.
struct ArchiveRig {
    Rig                   rig;
    Session              *s = nullptr;
    QList<Shot *>         shots;
    QString               sessionDir;
    SessionArchiveOptions opt;
    explicit ArchiveRig(int n, int keepJsonFrom = 0)   // shots numbered >= keepJsonFrom (1-based) stay JSON-era
    {
        const QString archiveRoot = rig.dir.path() + QStringLiteral("/archive");
        QDir().mkpath(archiveRoot);
        opt = SessionArchiveOptions{ archiveRoot, true };
        s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
        for (int i = 0; s && i < n; ++i) {
            Shot *shot = shotWithDocument(s, rig);
            if (!shot) { shots.clear(); return; }
            if (!(keepJsonFrom > 0 && i + 1 >= keepJsonFrom))
                (void)rig.recordings->convert(pinpoint::WriteKeysForTests::shot(), shot->ref(), true);
            shots << shot;
        }
        if (s && shots.size() == n && s->end().ok())
            sessionDir = QFileInfo(shots.first()->folder()).absolutePath();
    }
    bool ok() const { return !sessionDir.isEmpty(); }
    SessionArchiveResult restore()
    {
        const SessionArchiveJob job = s->restoreJob();
        const SessionArchiveResult r = job ? job.run({}) : job.refused;
        if (job) s->restoreLanded(r);
        return r;
    }
};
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
static QString otherClub(const QString &club, const char *a, const char *b)
{
    return canonicalClubId(club) == canonicalClubId(QString::fromLatin1(a)) ? QString::fromLatin1(b) : QString::fromLatin1(a);
}

// C26 A RESTORE PUTS BACK ONLY THE SWINGS THAT ARE STUBS IN THE LIBRARY.
static void restorePutsBackOnlyStubs()
{
    std::printf("\nC26: a restore puts back only the library's stubs: a trashed swing stays deleted, a whole document is never "
                "overwritten\n");
    // (a) A stub trashed while archived: the restore completes; the trashed swing is not put back, its archive copy
    //     exactly as it was, and it is named.
    {
        ArchiveRig ar(2);
        check(QStringLiteral("C26a setup"), ar.ok());
        if (!ar.ok()) return;
        Shot *a = ar.shots[0];
        Shot *b = ar.shots[1];
        const QString aFolder = a->folder(), bName = QFileInfo(b->folder()).fileName();
        const SessionArchiveResult archived = ar.s->archive(ar.opt);
        const QString bCopy = archived.archivePath + QLatin1Char('/') + bName;
        check(QStringLiteral("C26a archived, then b (a stub) trashed while archived"),
              archived.ok && ar.s->trashShot(b->ref()).ok() && !QFileInfo::exists(ar.sessionDir + QLatin1Char('/') + bName));
        const QMap<QString, QString> bCopyBefore = treeOf(bCopy);
        const SessionArchiveResult r = ar.restore();
        check(QStringLiteral("C26a the restore completes (%1), a is back whole").arg(r.error), r.ok && !isStubDoc(aFolder));
        check(QStringLiteral("C26a …b is not put back (the delete stands), and is named"),
              !QFileInfo::exists(ar.sessionDir + QLatin1Char('/') + bName) && r.notPutBack == QStringList{ bName });
        check(QStringLiteral("C26a …b's archive copy exactly as it was"), !bCopyBefore.isEmpty() && treeOf(bCopy) == bCopyBefore);
    }
    // (b) Archive, restore, trash a swing, archive again to the same place, restore: the archive's older copy of the
    //     trashed swing never blocks the restore.
    {
        ArchiveRig ar(2);
        check(QStringLiteral("C26b setup"), ar.ok());
        if (!ar.ok()) return;
        Shot *a = ar.shots[0];
        Shot *b = ar.shots[1];
        const QString aFolder = a->folder(), bName = QFileInfo(b->folder()).fileName();
        check(QStringLiteral("C26b archived and restored once"), ar.s->archive(ar.opt).ok && ar.restore().ok);
        check(QStringLiteral("C26b b trashed from the library"), ar.s->trashShot(b->ref()).ok());
        const SessionArchiveResult again = ar.s->archive(ar.opt);
        check(QStringLiteral("C26b archived again to the same place (%1)").arg(again.error), again.ok && isStubDoc(aFolder));
        const SessionArchiveResult r = ar.restore();
        check(QStringLiteral("C26b the second restore completes (%1); b not put back, named").arg(r.error),
              r.ok && !isStubDoc(aFolder) && !QFileInfo::exists(ar.sessionDir + QLatin1Char('/') + bName)
                  && r.notPutBack == QStringList{ bName });
    }
    // (c) A WHOLE DOCUMENT IS NEVER OVERWRITTEN: archived and restored once, b is then edited and given a truth; archived
    //     again with b left untouched (no Shot's commands for it), the archive's older copy of b must not come back over it.
    {
        ArchiveRig ar(2);
        check(QStringLiteral("C26c setup"), ar.ok());
        if (!ar.ok()) return;
        Shot *a = ar.shots[0];
        Shot *b = ar.shots[1];
        check(QStringLiteral("C26c archived and restored once"), ar.s->archive(ar.opt).ok && ar.restore().ok);
        check(QStringLiteral("C26c b edited after the restore"), b->note(QStringLiteral("newer than the archive's copy")).ok());
        const QString truth = b->folder() + QStringLiteral("/truth.json");
        {
            QFile t(truth);
            check(QStringLiteral("C26c …and a truth written into it"), t.open(QIODevice::WriteOnly) && t.write("{\"hand\":1}") > 0);
        }
        const QMap<QString, QString> bBefore = treeOf(b->folder());
        const QByteArray bDoc = bytesOf(SwingStore::ppswPath(b->folder()));
        ShotArchiveCommandSet onlyA;
        onlyA << a->archiveCommands();
        const SessionArchiveJob partial = ar.rig.store.archiveJob(pinpoint::WriteKeysForTests::session(), ar.s->id(), ar.opt, onlyA);
        const SessionArchiveResult pr = partial ? partial.run({}) : partial.refused;
        ar.rig.store.archiveLanded(ar.s->id());
        check(QStringLiteral("C26c archived again, b left untouched (%1)").arg(pr.error),
              pr.ok && isStubDoc(a->folder()) && treeOf(b->folder()) == bBefore);
        const SessionArchiveResult r = ar.restore();
        check(QStringLiteral("C26c the restore leaves b's newer document and its truth exactly as they were (%1)").arg(r.error),
              r.ok && bytesOf(SwingStore::ppswPath(b->folder())) == bDoc && treeOf(b->folder()) == bBefore
                  && QFileInfo::exists(truth));
    }
    // (d) A JSON-era swing with no Shot's commands is left untouched: not copied, so a restore never puts a swing.json
    //     back, and an edit made to it while the session is archived is kept.
    {
        ArchiveRig ar(2, /*keepJsonFrom=*/2);
        check(QStringLiteral("C26d setup (b JSON-era)"), ar.ok());
        if (!ar.ok()) return;
        Shot *a = ar.shots[0];
        Shot *j = ar.shots[1];
        ShotArchiveCommandSet onlyA;
        onlyA << a->archiveCommands();
        const SessionArchiveJob partial = ar.rig.store.archiveJob(pinpoint::WriteKeysForTests::session(), ar.s->id(), ar.opt, onlyA);
        const SessionArchiveResult pr = partial ? partial.run({}) : partial.refused;
        ar.rig.store.archiveLanded(ar.s->id());
        const QString jName = QFileInfo(j->folder()).fileName();
        check(QStringLiteral("C26d the JSON-era swing left untouched, not copied (%1)").arg(pr.error),
              pr.ok && pr.leftUntouched == QStringList{ jName } && QFile::exists(SwingStore::jsonPath(j->folder()))
                  && !QFileInfo::exists(pr.archivePath + QLatin1Char('/') + jName));
        check(QStringLiteral("C26d …converted and edited while archived"),
              ar.rig.recordings->convert(pinpoint::WriteKeysForTests::shot(), j->ref(), true).outcome == ConversionResult::Outcome::Converted
                  && j->note(QStringLiteral("kept")).ok());
        const QByteArray jDoc = bytesOf(SwingStore::ppswPath(j->folder()));
        const SessionArchiveResult r = ar.restore();
        check(QStringLiteral("C26d the restore keeps its edit and puts no swing.json beside it (%1)").arg(r.error),
              r.ok && bytesOf(SwingStore::ppswPath(j->folder())) == jDoc && !QFile::exists(SwingStore::jsonPath(j->folder())));
    }
    // (e) A numbered swing folder that appeared after the Session listed its Shots gets its Shot, and is archived through
    //     it; a swing_* folder with no number is not a shot, and archive and restore alike leave it exactly as it is.
    {
        ArchiveRig ar(1);
        check(QStringLiteral("C26e setup"), ar.ok());
        if (!ar.ok()) return;
        (void)ar.s->shots();   // listed now
        const QString late = ar.sessionDir + QStringLiteral("/swing_0009");
        const QString extra = ar.sessionDir + QStringLiteral("/swing_extra");
        QDir().mkpath(late);
        QDir().mkpath(extra);
        check(QStringLiteral("C26e a swing written by another computer, and a folder that is not a shot"),
              QFile::copy(QDir(QLatin1String(PP_LIVE_SWINGS_DIR)).filePath(QStringLiteral("rich_7iron/swing.json")),
                          late + QStringLiteral("/swing.json"))
                  && [&] { QFile f(extra + QStringLiteral("/notes.txt")); return f.open(QIODevice::WriteOnly) && f.write("mine") == 4; }());
        const QMap<QString, QString> extraBefore = treeOf(extra);
        const SessionArchiveResult a = ar.s->archive(ar.opt);
        check(QStringLiteral("C26e the late swing archived through its new Shot (%1)").arg(a.error),
              a.ok && isStubDoc(late) && a.leftUntouched == QStringList{ QStringLiteral("swing_extra") });
        check(QStringLiteral("C26e …the folder that is not a shot untouched, and not copied"),
              treeOf(extra) == extraBefore && !QFileInfo::exists(a.archivePath + QStringLiteral("/swing_extra")));
        const SessionArchiveResult r = ar.restore();
        check(QStringLiteral("C26e the restore puts the late swing back and leaves the folder that is not a shot as it was (%1)")
                  .arg(r.error),
              r.ok && !isStubDoc(late) && treeOf(extra) == extraBefore);
    }
}

// C27 AN EDIT IN THE RESTORE WINDOW IS ANNOUNCED ONCE: by its own command, never again by the restore — whether it lands on
// the stub before the copy-back or on the restored document after it.
static void restoreWindowEdits()
{
    std::printf("\nC27: an edit made while the restore is out is announced once\n");
    for (const bool afterCopyBack : { false, true }) {
        const QString when = afterCopyBack ? QStringLiteral("on the restored document, after the copy-back")
                                           : QStringLiteral("on the stub, before the copy-back");
        ArchiveRig ar(1);
        check(QStringLiteral("C27 setup (%1)").arg(when), ar.ok());
        if (!ar.ok()) return;
        Shot *a = ar.shots[0];
        check(QStringLiteral("C27 archived (%1)").arg(when), ar.s->archive(ar.opt).ok);
        const QString to = otherClub(a->summary().club, "7 IRON", "8 IRON");
        const SessionArchiveJob job = ar.s->restoreJob();
        ar.rig.events.clear();
        if (!afterCopyBack)
            check(QStringLiteral("C27 the edit lands (%1)").arg(when), a->setDeclaredClub(to).ok());
        const SessionArchiveResult r = job ? job.run({}) : job.refused;
        if (afterCopyBack)
            check(QStringLiteral("C27 the edit lands (%1)").arg(when), a->setDeclaredClub(to).ok());
        ar.s->restoreLanded(r);
        check(QStringLiteral("C27 %1: EVT-21 once (heard: %2)").arg(when, ar.rig.events.join(QStringLiteral(", "))),
              r.ok && ar.rig.events.count(ev("EVT-21", a->ref())) == 1
                  && canonicalClubId(a->summary().club) == canonicalClubId(to));
    }
}

// C28 THE APP'S PATH FOR A FOLDER NO SESSION HOLDS: an archive and a restore with no Shot's commands are refused, and the
// library and the archive are left exactly as they were (every path, size and mtime).
static void noCommandsMoveNothing()
{
    std::printf("\nC28: an archive or a restore with no Shot's commands moves nothing\n");
    ArchiveRig ar(2);
    check(QStringLiteral("C28 setup"), ar.ok());
    if (!ar.ok()) return;
    const QMap<QString, QString> before = treeOf(ar.rig.dir.path());
    const SessionArchiveResult a = SessionArchiveRun::archiveInOwnRun(pinpoint::WriteKeysForTests::session(), ar.sessionDir, ar.opt, ShotArchiveCommandSet{});
    check(QStringLiteral("C28 the archive is refused (%1), nothing touched").arg(a.error),
          !a.ok && treeOf(ar.rig.dir.path()) == before);
    check(QStringLiteral("C28 archived through the Session"), ar.s->archive(ar.opt).ok);
    const QMap<QString, QString> before2 = treeOf(ar.rig.dir.path());
    const SessionArchiveResult r = SessionArchiveRun::restoreInOwnRun(pinpoint::WriteKeysForTests::session(), ar.sessionDir, ShotArchiveCommandSet{});
    check(QStringLiteral("C28 the restore is refused (%1), nothing touched").arg(r.error),
          !r.ok && treeOf(ar.rig.dir.path()) == before2);
    // A run asked for one session that names its folder as another (the store's jobs pass the Session's own id) is
    // refused before anything moves.
    ShotArchiveCommandSet all;
    for (Shot *x : ar.s->shots()) all << x->archiveCommands();
    const SessionArchiveResult wrong = SessionArchiveRun::restoreInOwnRun(pinpoint::WriteKeysForTests::session(), ar.sessionDir, all, {}, SessionId::create());
    check(QStringLiteral("C28 a run asked for another session's id is refused (%1), nothing touched").arg(wrong.error),
          !wrong.ok && treeOf(ar.rig.dir.path()) == before2);
}

// C29 A FRESH RUN (the Session released after the archive, as housekeeping does, and loaded again): a club changed on the
// stub by another computer is announced once by the restore, the unchanged shot raises nothing.
static void restoreInAFreshRun()
{
    std::printf("\nC29: a restore in a fresh run announces the club changed on the stub, once\n");
    ArchiveRig ar(2);
    check(QStringLiteral("C29 setup"), ar.ok());
    if (!ar.ok()) return;
    const QString aFolder = ar.shots[0]->folder();
    check(QStringLiteral("C29 archived"), ar.s->archive(ar.opt).ok);
    QString why;
    check(QStringLiteral("C29 the Session released (%1)").arg(why), ar.rig.athlete->releaseSession(ar.s->id(), &why));
    ar.s = nullptr;
    QCoreApplication::processEvents();   // the released Session is deleted later
    Session *s2 = ar.rig.athlete->sessionAt(ar.sessionDir);
    check(QStringLiteral("C29 loaded again"), s2 != nullptr);
    if (!s2) return;
    for (Shot *x : s2->shots()) ar.rig.listen(x);
    Shot *a2 = s2->shotAtFolder(aFolder);
    const QString to = otherClub(a2 ? a2->summary().club : QString(), "9 IRON", "5 IRON");
    {
        SessionStore other;
        other.setOsTrashForTest(false);
        SwingStoreRecordingRepository otherDoor(other);
        ReviewEdit e;
        e.club = to;
        check(QStringLiteral("C29 another computer edits a's stub"), otherDoor.editReview(pinpoint::WriteKeysForTests::shot(), otherDoor.shotOfFolder(aFolder), e).ok());
    }
    ar.rig.events.clear();
    const SessionArchiveJob job = s2->restoreJob();
    const SessionArchiveResult r = job ? job.run({}) : job.refused;
    s2->restoreLanded(r);
    check(QStringLiteral("C29 EVT-21 once for a, nothing else (heard: %1)").arg(ar.rig.events.join(QStringLiteral(", "))),
          r.ok && a2 && ar.rig.events.count(ev("EVT-21", a2->ref())) == 1 && ar.rig.events.size() == 1);
}

// C30 A SHOT'S ARCHIVE COMMANDS WRITE ITS OWN SWING ONLY: handed another swing's ref — the same session's other swing, or
// another session's swing of the same number — each refuses and writes nothing.
static void commandsWriteTheirOwnShotOnly()
{
    std::printf("\nC30: a shot's archive commands refuse another shot's swing\n");
    ArchiveRig ar(2);
    check(QStringLiteral("C30 setup"), ar.ok());
    if (!ar.ok()) return;
    Shot *a = ar.shots[0];
    Shot *b = ar.shots[1];
    // Another session of the same golfer, open, whose first shot has a's number.
    Session *s2 = ar.rig.athlete->startSession(kSwing, kPat);
    Shot *twin = s2 ? shotWithDocument(s2, ar.rig) : nullptr;
    check(QStringLiteral("C30 another session's shot of the same number"), twin && twin->swingNumber() == a->swingNumber()
                                                                             && twin->ref().session() != a->ref().session());
    if (!twin) return;
    const QString twinDir = QFileInfo(twin->folder()).absolutePath();
    const ShotArchiveCommands cmd = a->archiveCommands();
    const QMap<QString, QString> before = treeOf(ar.sessionDir), twinBefore = treeOf(twinDir);
    for (const ShotRef &wrong : { b->ref(), twin->ref() }) {
        const QString what = wrong.session() == a->ref().session() ? QStringLiteral("the same session's other swing")
                                                                   : QStringLiteral("another session's swing of the same number");
        ReviewEdit e;
        e.note = QStringLiteral("not mine");
        const WriteResult stub   = cmd.writeStub(*ar.rig.recordings, wrong, QJsonObject{ { QStringLiteral("archive"), QJsonObject{} } });
        const WriteResult merged = cmd.mergeReview(*ar.rig.recordings, wrong, e);
        const ConversionResult conv = cmd.convertFirst(*ar.rig.recordings, wrong);
        check(QStringLiteral("C30 handed %1: every command refuses").arg(what),
              !stub.ok() && !merged.ok() && conv.outcome == ConversionResult::Outcome::Failed);
    }
    check(QStringLiteral("C30 …and nothing in either session was written"),
          treeOf(ar.sessionDir) == before && treeOf(twinDir) == twinBefore);
}

// C31 A RESTORE STOPPED PART-WAY LOSES NOTHING (the review of stage 5.2, RV5): within each swing the document is put back
// LAST, so a library document that reads whole means every file of that swing is back. Stopped just after a swing's first
// file, or just after its document, the next restore brings back every archived file byte for byte, and the marker goes
// only then.
static void restoreStoppedPartWay()
{
    std::printf("\nC31: a restore stopped part-way, then run again, brings back every file\n");
    for (const bool afterDocument : { false, true }) {
        const QString when = afterDocument ? QStringLiteral("after a's document") : QStringLiteral("after a's first file");
        ArchiveRig ar(2);
        check(QStringLiteral("C31 setup (%1)").arg(when), ar.ok());
        if (!ar.ok()) return;
        const QString aF = ar.shots[0]->folder();
        for (const char *name : { "truth.json", "truth_dtl.json" }) {
            QFile t(aF + QLatin1Char('/') + QLatin1String(name));
            check(QStringLiteral("C31 a hand-marked %1 (%2)").arg(QLatin1String(name), when),
                  t.open(QIODevice::WriteOnly) && t.write("{\"marked\":\"by hand\"}") > 0);
        }
        const SessionArchiveResult archived = ar.s->archive(ar.opt);
        const QString aCopy = archived.archivePath + QLatin1Char('/') + QFileInfo(aF).fileName();
        check(QStringLiteral("C31 archived (%1)").arg(when), archived.ok && !QFile::exists(aF + QStringLiteral("/truth.json")));
        const SessionArchiveJob first = ar.s->restoreJob();
        const SessionArchiveResult r1 = first ? first.run([&](int, int) {
            return afterDocument ? isStubDoc(aF) : !QFile::exists(aF + QStringLiteral("/truth.json"));
        }) : first.refused;
        if (first) ar.s->restoreLanded(r1);
        check(QStringLiteral("C31 stopped %1: not restored, still archived").arg(when),
              !r1.ok && SessionArchiver::isArchived(ar.sessionDir));
        const SessionArchiveResult r2 = ar.restore();
        bool allBack = true;
        QDirIterator it(aCopy, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        int files = 0;
        while (it.hasNext()) {
            const QString copy = it.next();
            const QString rel  = QDir(aCopy).relativeFilePath(copy);
            ++files;
            allBack = allBack && QFileInfo::exists(aF + QLatin1Char('/') + rel)
                      && (rel == QLatin1String("swing.ppsw") || bytesOf(aF + QLatin1Char('/') + rel) == bytesOf(copy));
        }
        check(QStringLiteral("C31 stopped %1, restored again: every archived file of a back, byte for byte (%2 files; %3)")
                  .arg(when).arg(files).arg(r2.error),
              r2.ok && files >= 3 && allBack && !isStubDoc(aF) && !SessionArchiver::isArchived(ar.sessionDir)
                  && !QFile::exists(aF + QStringLiteral("/.pinpoint-stub-review.json")));
    }
}

// C32 A STUB THAT CANNOT BE READ IS NEVER OVERWRITTEN AND NEVER COUNTED AS RESTORED (the review of stage 5.2, RV6): kept as
// it is for someone to look at, named with the reason, and the session stays archived — the full copy stays in the archive.
static void unreadableStubStaysArchived()
{
    std::printf("\nC32: a stub that cannot be read keeps the session archived\n");
    ArchiveRig ar(2);
    check(QStringLiteral("C32 setup"), ar.ok());
    if (!ar.ok()) return;
    const QString aF = ar.shots[0]->folder(), bF = ar.shots[1]->folder();
    check(QStringLiteral("C32 archived"), ar.s->archive(ar.opt).ok);
    {
        QFile f(SwingStore::ppswPath(aF));
        check(QStringLiteral("C32 a's stub torn"), f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write("torn") == 4);
    }
    const SessionArchiveResult r = ar.restore();
    check(QStringLiteral("C32 not reported restored (%1); the session stays archived").arg(r.error),
          !r.ok && SessionArchiver::isArchived(ar.sessionDir));
    check(QStringLiteral("C32 …a's document kept exactly as it was, and named"),
          bytesOf(SwingStore::ppswPath(aF)) == QByteArray("torn") && r.unreadable == QStringList{ QFileInfo(aF).fileName() });
    check(QStringLiteral("C32 …b put back whole"), !isStubDoc(bF) && SwingStore::hasDocument(bF));
}

// C33 A STUB THAT HAS GONE IS PUT BACK FROM THE ARCHIVE (the review of stage 5.2, RV8): the archive copy holds a document and
// the library's swing folder has none (deleted by hand — the obvious response to "cannot be read" — or lost), so the swing
// was thinned and its stub lost: every file of it comes back, and only then does the marker go.
static void lostStubComesBack()
{
    std::printf("\nC33: a swing whose stub has gone is put back from the archive\n");
    ArchiveRig ar(2);
    check(QStringLiteral("C33 setup"), ar.ok());
    if (!ar.ok()) return;
    const QString aF = ar.shots[0]->folder();
    {
        QFile t(aF + QStringLiteral("/truth.json"));
        check(QStringLiteral("C33 a hand-marked truth"), t.open(QIODevice::WriteOnly) && t.write("{\"marked\":1}") > 0);
    }
    const QByteArray truth = bytesOf(aF + QStringLiteral("/truth.json"));
    const SessionArchiveResult archived = ar.s->archive(ar.opt);
    const QString aCopy = archived.archivePath + QLatin1Char('/') + QFileInfo(aF).fileName();
    check(QStringLiteral("C33 archived, then a's stub deleted by hand"),
          archived.ok && QFile::remove(SwingStore::ppswPath(aF)) && !SwingStore::info(aF).exists());
    const SessionArchiveResult r = ar.restore();
    check(QStringLiteral("C33 restored (%1): a's document back whole, from its archive copy").arg(r.error),
          r.ok && SwingStore::info(aF).exists() && !isStubDoc(aF)
              && bytesOf(SwingStore::ppswPath(aF)) == bytesOf(aCopy + QStringLiteral("/swing.ppsw")));
    check(QStringLiteral("C33 …its truth back byte for byte, and only then the marker gone"),
          bytesOf(aF + QStringLiteral("/truth.json")) == truth && !SessionArchiver::isArchived(ar.sessionDir));
}

// C34 (header).
static void moveGoesThroughTheSession()
{
    std::printf("\nC34: a session moved to a golfer goes through its Session, and rewrites only its athleteId\n");
    Rig rig;
    WriteResult made;
    Athlete *u = rig.athletes->unassigned(/*create=*/pinpoint::WriteKeysForTests::athlete(), true, &made);
    Session *s = u ? u->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    const QString swingDir = shot ? rig.recordings->swingFolder(shot->ref()) : QString();
    {
        QFile media(swingDir + QStringLiteral("/Face-On.mp4"));   // its video beside the document
        if (media.open(QIODevice::WriteOnly)) media.write(QByteArray(4096, 'v'));
    }
    check(QStringLiteral("C34 setup: a session with no golfer chosen, a swing with its document and video, ended"),
          shot && QFileInfo::exists(swingDir + QStringLiteral("/Face-On.mp4")) && s->end().ok());
    if (!shot) return;
    const SessionId id   = s->id();
    const QString   from = s->entry()->folder;

    // The golfer's review edit saved on a worker (the panel's SaveLater), queued behind other work: the move waits for it.
    QThreadPool pool;
    pool.setMaxThreadCount(1);
    QSemaphore busy;
    pool.start([&busy] { busy.acquire(); });
    int saved = 0;
    shot->setShotIntent(QStringLiteral("draw"), false, SaveLater{ &pool, [&saved](const WriteResult &) { ++saved; } });
    QString moved;
    const WriteResult refused = u->moveSessionTo(id, *rig.athlete, &moved);
    check(QStringLiteral("C34a refused while the swing's edit is still being saved: nothing moved, the session as it was"),
          !refused.ok() && QFileInfo::exists(from) && moved.isEmpty() && u->loadedSession(id) == s
              && refused.error.contains(QStringLiteral("still being saved")));
    busy.release();
    check(QStringLiteral("C34b the edit lands"), waitFor([&saved] { return saved == 1; }));

    // What every file holds before the move (relative to the session's folder).
    QMap<QString, QByteArray> before;
    QDirIterator it(from, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString p = it.next();
        before.insert(QDir(from).relativeFilePath(p), bytesOf(p));
    }
    const WriteResult r = u->moveSessionTo(id, *rig.athlete, &moved);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check(QStringLiteral("C34c …then it moves, into the golfer's folder"),
          r.ok() && !QFileInfo::exists(from) && QDir::cleanPath(QFileInfo(moved).path()) == QDir::cleanPath(rig.athlete->folder()));
    QMap<QString, QByteArray> after;
    QDirIterator at(moved, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (at.hasNext()) {
        const QString p = at.next();
        after.insert(QDir(moved).relativeFilePath(p), bytesOf(p));
    }
    QJsonObject fileBefore = QJsonDocument::fromJson(before.take(QStringLiteral("session.json"))).object();
    QJsonObject fileAfter  = QJsonDocument::fromJson(after.take(QStringLiteral("session.json"))).object();
    const bool renamed = fileAfter.value(QStringLiteral("athleteId")).toString() == rig.athlete->id().toString()
                         && fileBefore.value(QStringLiteral("athleteId")).toString() != fileAfter.value(QStringLiteral("athleteId")).toString();
    fileBefore.remove(QStringLiteral("athleteId"));
    fileAfter.remove(QStringLiteral("athleteId"));
    check(QStringLiteral("C34d session.json: field by field only its athleteId changed (to the golfer's)"),
          renamed && fileBefore == fileAfter && !fileAfter.isEmpty());
    check(QStringLiteral("C34e every other file — the swing's document and its video — byte-identical"),
          !before.isEmpty() && before == after && before.contains(QStringLiteral("swing_0001/Face-On.mp4")));
    Session *there = rig.athlete->sessionAt(moved);
    check(QStringLiteral("C34f the golfer holds it, under the same id"), there && there->id() == id && !u->loadedSession(id));
}

// ── C35: every view of a shot shows its edit ──────────────────────────────────────────────────────────────────

static void everyViewShowsAnEdit()
{
    std::printf("\nC35: two views of one Session — an edit through one is on disk, and the other shows it (#206)\n");
    Rig rig;
    Session *s = rig.athlete ? rig.athlete->startSession(kSwing, kPat) : nullptr;
    Shot *shot = s ? shotWithDocument(s, rig) : nullptr;
    check(QStringLiteral("C35a a session and a shot with its document"), shot != nullptr);
    if (!shot) return;
    pinpoint::SessionTestAccess::announce(*s, shot->ref());
    const ShotRef ref = shot->ref();

    // Two views of the same Session, each through its own port (the live carousel and the review's): after the Rig,
    // so both let go of the Session before it goes.
    ShotListModel a, b;
    a.setSource(shotSourceOf(s));
    b.setSource(shotSourceOf(s));
    const int idA = a.idOfShotRef(ref), idB = b.idOfShotRef(ref);
    const int rowB = b.rowCount() == 1 ? 0 : -1;
    check(QStringLiteral("C35a both views list the shot"), idA > 0 && idB > 0 && rowB == 0 && a.rowCount() == 1);
    if (rowB < 0) return;
    const auto shownB = [&b, rowB](int role) { return b.data(b.index(rowB), role); };
    QSignalSpy changedA(&a, &QAbstractItemModel::dataChanged);
    QSignalSpy changedB(&b, &QAbstractItemModel::dataChanged);
    QSignalSpy resetB(&b, &QAbstractItemModel::modelReset);
    // B said its row changed, for this role (an empty role list is "every role").
    const auto toldB = [&changedB, rowB](int role) {
        for (const QList<QVariant> &args : changedB) {
            const QModelIndex from = args.at(0).value<QModelIndex>(), to = args.at(1).value<QModelIndex>();
            const QList<int> roles = args.at(2).value<QList<int>>();
            if (from.row() <= rowB && rowB <= to.row() && (roles.isEmpty() || roles.contains(role)))
                return true;
        }
        return false;
    };

    // The rating: the fixture's is 4, so 2 is an edit.
    check(QStringLiteral("C35b the fixture's rating is not the edit's"), shownB(ShotListModel::RatingRole).toInt() != 2);
    a.setRating(idA, 2);
    check(QStringLiteral("C35b the rating through view A: on disk"),
          reviewOf(rig, ref).value(QStringLiteral("rating")).toInt() == 2);
    check(QStringLiteral("C35b …view A says its row changed"), changedA.count() == 1);
    check(QStringLiteral("C35b …view B's row reads the new rating (%1)").arg(shownB(ShotListModel::RatingRole).toInt()),
          shownB(ShotListModel::RatingRole).toInt() == 2);
    check(QStringLiteral("C35b …and view B says its row changed (dataChanged %1)").arg(changedB.count()),
          toldB(ShotListModel::RatingRole));
    changedA.clear();
    changedB.clear();

    // The note.
    const QString note = QStringLiteral("a second view should see this");
    a.setNote(idA, note);
    check(QStringLiteral("C35c the note through view A: on disk"),
          reviewOf(rig, ref).value(QStringLiteral("note")).toString() == note);
    check(QStringLiteral("C35c …view A says its row changed"), changedA.count() == 1);
    check(QStringLiteral("C35c …view B's row reads the new note"), shownB(ShotListModel::NoteRole).toString() == note);
    check(QStringLiteral("C35c …and view B says its row changed (dataChanged %1)").arg(changedB.count()),
          toldB(ShotListModel::NoteRole));
    changedA.clear();
    changedB.clear();

    // The club, the control: EVT-21 reaches view B today. The fixture's is the 7 iron, so the 6 iron is an edit.
    const QString club = QStringLiteral("6 IRON");
    check(QStringLiteral("C35d the fixture's club is not the edit's"),
          shownB(ShotListModel::RecordedClubRole).toString() != club && ShotListModel::clubOptions().contains(club));
    a.setClub(idA, club);
    check(QStringLiteral("C35d the club through view A: on disk"),
          reviewOf(rig, ref).value(QStringLiteral("club")).toString() == club);
    check(QStringLiteral("C35d …view A says its row changed"), changedA.count() == 1);
    check(QStringLiteral("C35d …view B's row reads the new club"), shownB(ShotListModel::ClubRole).toString() == club);
    check(QStringLiteral("C35d …and view B says its row changed (dataChanged %1)").arg(changedB.count()),
          toldB(ShotListModel::ClubRole));
    check(QStringLiteral("C35e view B never reloaded"), resetB.isEmpty() && b.rowCount() == 1);
}

int main(int argc, char **argv)
{
    // ppSettings() is IniFormat/UserScope: pointed at a scratch folder before the first QSettings (never the live INI).
    pinpoint::test::IsolatedStores stores;   // #187
    QCoreApplication app(argc, argv);
    pinpoint::installProcessRuleData();   // the model's packs and norms (refactor step 3.2)
    std::printf("shot_commands_test\n");
    if (qEnvironmentVariableIsEmpty("PINPOINT_CORE_PACK")) {
        std::printf("PINPOINT_CORE_PACK is unset — run this through ctest, which sets the shipped content.\n");
        return 1;
    }
    shotCommands();
    sessionIntent();
    doorAndCarousel();
    analysisAndSummary();
    rowsOverShots();
    carouselView();
    lateClipOnTheCard();
    reanalysisThroughTheShot();
    reanalysisKeepsTheGolfersInput();
    lateWriteAfterASwitch();
    measurementsFollowTheShot();
    spellingsReachTheShot();
    firstDocumentFromTheReading();
    phoneOnlyShotKeepsItsFacts();
    firstWriteIsTheShots();
    aWriterThatThrowsIsAFailedWrite();
    sidecarsAreTheShots();
    archiveThroughTheShots();
    restorePutsBackOnlyStubs();
    restoreWindowEdits();
    noCommandsMoveNothing();
    restoreInAFreshRun();
    commandsWriteTheirOwnShotOnly();
    restoreStoppedPartWay();
    unreadableStubStaysArchived();
    lostStubComesBack();
    moveGoesThroughTheSession();
    everyViewShowsAnEdit();
    std::printf("\n%s: %d of %d checks failed\n", g_fail ? "FAIL" : "PASS", g_fail, g_run);
    return g_fail ? 1 : 0;
}
