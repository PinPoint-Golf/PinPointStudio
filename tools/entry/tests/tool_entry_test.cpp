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

// THE TOOLS' ONE ENTRY (tools/entry/tool_entry.h; the shot-ownership plan's phase 3), on a temporary library and corpus:
//   E1 the corpus layout opens: a session folder with no session.json in a folder of golfers' sessions (athletes.json, no
//      athlete.json) → its Athlete (athletes.json's golfer), its Session, its Shot; a library session the same, its
//      athlete a folder-named one.
//   E2 Shot::documentText: a JSON-era document's bytes as they are; a .ppsw's plain tree with the int / double distinction
//      kept (an integral double keeps its ".0"), and equal to the store's own read.
//   E3 READ WRITES NOTHING: every file's name, size and time are the same after opening sessions and shots, reading their
//      documents and truth and asking for their sessions, and after every write command is refused (applyAnalysis,
//      setMarkupTruth, rate): no lock file, and an older report record is NOT split (FILE-SESS-13: only the app splits it).
//   E4 WRITE: the Shot's commands write (the truth, through setMarkupTruth); the report record is still not split.
//   E5 a session in progress is refused, to read and to write, and the reason names --allow-in-progress; with
//      allowInProgress it opens.
//   E6 a folder that is not swing_NNNN in a session folder is refused, and says so.
//   E7 sessionsUnder: a session folder, an athlete folder (the corpus's swings/) and a library root.
//   E8 A SWEPT RUN JUDGED IN MEMORY (analysisRun; diag_uncertainty_report --run): a run holding each shot's own analysis
//      gives the stored diagnosis exactly; one holding another shot's analysis a different one; a shot the run did not
//      reach is not read (the session's diagnosis holds the other shot alone); and nothing in the session is written.
//   E9 THE TRUNK CEREMONY THROUGH ITS SESSION (Session::readTrunkCeremony; swinglab_run --trunk-calib-from): the session's
//      trunk_ceremony.json, one kept aside by its name; any other name refused; a session with none says so; nothing
//      written.
//
//   cmake --build build/tests --target tool_entry_test -j 6
//   ctest --test-dir build/tests -R '^tool_entry_test$' --output-on-failure

#include "../tool_entry.h"

#include "../../../src/DomainModel/athlete.h"
#include "../../../src/DomainModel/session.h"
#include "../../../src/DomainModel/shot.h"
#include "../../../src/Stores/swing_store.h"
#include "../../../src/DomainModel/session_diagnostics.h"
#include "../../../src/Gui/diagnostics/diag_parallel_run.h"   // parallel::formOf, differences: the diagnosis as a form
#include "../../../src/Core/tests/isolated_stores.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cstdio>

using namespace pinpoint;
using pinpoint::tools::ToolEntry;
using pinpoint::tools::ToolEntryOptions;

static int g_fail = 0;
static void check(bool c, const char *label)
{
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", label);
    if (!c) ++g_fail;
}

namespace {

void put(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly);
    f.write(bytes);
}

QByteArray get(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Every file under a folder with its size and modification time: what a read must leave as it was.
QStringList snapshot(const QString &root)
{
    QStringList out;
    QDirIterator it(root, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo fi(it.next());
        out << QStringLiteral("%1 %2 %3").arg(QDir(root).relativeFilePath(fi.filePath())).arg(fi.size())
                   .arg(fi.lastModified().toMSecsSinceEpoch());
    }
    out.sort();
    return out;
}

const QByteArray kJsonDoc = R"({"schema":"pinpoint.swing/2","streams":[],"clock":{"t0_us":0},"x":37.0,"n":37})";

} // namespace

int main(int argc, char **argv)
{
    pinpoint::test::IsolatedStores stores;   // #187
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    const QString root = tmp.path();

    // The corpus: a folder of golfers' sessions with athletes.json and no athlete.json; no session.json.
    const QString corpus    = root + QStringLiteral("/corpus/swings");
    const QString cSession  = corpus + QStringLiteral("/2026-10-20_Ann-Example_Wrist_01");
    const QString cSwing    = cSession + QStringLiteral("/swing_0001");
    const QString cSwingPpsw = cSession + QStringLiteral("/swing_0002");
    put(corpus + QStringLiteral("/athletes.json"), R"({"schema":"pinpoint.athletes/1","athletes":[
        {"athleteId":"11111111-1111-4111-8111-111111111111","name":"Ann Example","sex":"female","dob":""}]})");
    put(cSwing + QStringLiteral("/swing.json"), kJsonDoc);
    QDir().mkpath(cSwingPpsw);
    QJsonObject ppswRoot = QJsonDocument::fromJson(kJsonDoc).object();
    ppswRoot.insert(QStringLiteral("arr"), QJsonArray{ 1.5, 37, 2.25 });   // a real-valued array holding a whole number
    check(SwingStore::save(cSwingPpsw, ppswRoot), "setup: a .ppsw document written by the store");

    // A library session, in progress, with an older report record (report_meta.json holding a source fact).
    const QString lib       = root + QStringLiteral("/lib");
    const QString lSession  = lib + QStringLiteral("/Bob-Example/2026-11-01_Bob-Example_Wrist_01");
    const QString lSwing    = lSession + QStringLiteral("/swing_0001");
    put(lSession + QStringLiteral("/session.json"), R"({"schema":"pinpoint.session/1","sessionId":"44444444-4444-4444-8444-444444444444",
        "athleteId":"55555555-5555-4555-8555-555555555555","type":"Wrist","status":"inProgress",
        "startedAt":"2026-11-01T10:00:00Z"})");
    put(lSwing + QStringLiteral("/swing.json"), kJsonDoc);
    put(lSession + QStringLiteral("/report/report_meta.json"), R"({"schema":1,"note":"an older record"})");

    std::printf("E1, E2, E3, E6: a tool's read\n");
    {
        const QStringList before = snapshot(root);
        ToolEntry entry;   // read
        QString why;
        Shot *shot = entry.shot(cSwing, &why);
        Session *session = entry.session(cSession, &why);
        check(shot && session && entry.athleteSource(session) == QLatin1String("athletes.json")
                  && entry.athleteOf(session) && entry.athleteOf(session)->id().toString().contains(QLatin1String("11111111")),
              "E1a a corpus swing opens: athletes.json's golfer, its Session, its Shot");
        check(shot && shot->documentText() == kJsonDoc, "E2a a JSON-era document's text is its bytes, as they are");
        Shot *pp = entry.shot(cSwingPpsw, &why);
        const QByteArray text = pp ? pp->documentText(&why) : QByteArray();
        check(text.contains("[1.5,37.0,2.25]") && text.contains("\"n\":37") && !text.contains("\"n\":37.0")
                  && QJsonDocument::fromJson(text).object() == SwingStore::load(cSwingPpsw),
              "E2b a .ppsw's text keeps int and double apart (a real array's 37 is 37.0, an integer stays 37), equal to the "
              "store's read");

        // Every write is refused, and refused before any lock is taken.
        if (shot) {
            AnalysisOutcome none;
            check(!shot->applyAnalysis(none).ok() && !shot->setMarkupTruth(TruthView::FaceOn, QJsonObject{ { "a", 1 } }).ok()
                      && !shot->rate(4).ok(),
                  "E3a every write command refuses (applyAnalysis, setMarkupTruth, rate)");
        }
        check(entry.session(lSession, &why) == nullptr && why.contains(QLatin1String("--allow-in-progress")),
              "E5a a session in progress is not opened to read, and the reason names --allow-in-progress");
        QString why2;
        check(entry.shot(cSession, &why2) == nullptr && why2.contains(QLatin1String("not a swing folder"))
                  && entry.shot(root + QStringLiteral("/corpus/loose"), &why2) == nullptr,
              "E6 a folder that is not swing_NNNN in a session folder is refused, and says so");
        QStringList skipped;
        const QList<Session *> under = entry.sessionsUnder(corpus, &skipped);
        check(under.size() == 1, "E7a the corpus's swings/ (an athlete folder): its one session");
        check(entry.sessionsUnder(cSession).size() == 1, "E7b a session folder: itself");
        check(snapshot(root) == before && !QFileInfo::exists(cSession + QStringLiteral("/.pinpoint-lock")),
              "E3b READ WRITES NOTHING: every file as it was, no lock file");
    }
    {
        ToolEntryOptions o;
        o.allowInProgress = true;
        const QStringList before = snapshot(root);
        ToolEntry entry(o);
        QString why;
        Session *s = entry.session(lSession, &why);
        check(s != nullptr, "E5b with allowInProgress a session in progress opens");
        check(snapshot(root) == before && !QFileInfo::exists(lSession + QStringLiteral("/report/report_input.json")),
              "E3c …and, read only, its older report record is NOT split (FILE-SESS-13: only the app splits it)");
        QStringList skipped;
        check(entry.sessionsUnder(lib, &skipped).size() == 1, "E7c a library root: each athlete folder's sessions");
    }

    std::printf("E4: a tool's write\n");
    {
        ToolEntryOptions o;
        o.write           = true;
        o.allowInProgress = true;
        ToolEntry entry(o);
        QString why;
        Session *s = entry.session(lSession, &why);
        check(s && !QFileInfo::exists(lSession + QStringLiteral("/report/report_input.json")),
              "E4a even writing, a tool does not split the older report record: only the app's open does (FILE-SESS-13)");
        Shot *shot = entry.shot(cSwing, &why);
        const WriteResult w = shot ? shot->setMarkupTruth(TruthView::FaceOn, QJsonObject{ { "meta", QJsonObject{ { "source", "instrumented" } } } })
                                   : WriteResult{};
        check(w.ok() && QJsonDocument::fromJson(get(cSwing + QStringLiteral("/truth.json"))).object().value(QStringLiteral("meta"))
                                .toObject().value(QStringLiteral("source")).toString() == QLatin1String("instrumented")
                  && shot->markupTruth(TruthView::FaceOn).contains(QStringLiteral("meta")),
              "E4b the truth written through Shot::setMarkupTruth, and read back through the Shot");
        check(!QFileInfo::exists(cSession + QStringLiteral("/.pinpoint-lock")), "E4c the session's lock let go after the write");
    }

    std::printf("E8: a swept run judged in memory\n");
    {
        const QString fixtures = QStringLiteral(PP_SRC_DIR "/Diagnostics/tests/data/live_swings/");
        const QString name     = QStringLiteral("2026-10-21_Ann-Example_Wrist_02");
        const QString sSession = corpus + QLatin1Char('/') + name;
        const QStringList kinds{ QStringLiteral("rich_7iron"), QStringLiteral("lm_7iron") };
        QList<QJsonObject> analyses;
        for (int i = 0; i < kinds.size(); ++i) {
            const QByteArray doc = get(fixtures + kinds[i] + QStringLiteral("/swing.json"));
            put(sSession + QStringLiteral("/swing_%1/swing.json").arg(i + 1, 4, 10, QLatin1Char('0')), doc);
            analyses << QJsonDocument::fromJson(doc).object().value(QStringLiteral("analysis")).toObject();
        }
        check(!analyses[0].isEmpty() && !analyses[1].isEmpty() && analyses[0] != analyses[1], "setup: two shots, two analyses");
        // A run tree as swinglab_run's sweep writes it: <run>/<session>__<swing>/result.json, its "analysis".
        const auto run = [&](const QString &id, const QList<int> &analysisOfShot) {
            const QString r = root + QStringLiteral("/runs/") + id;
            for (int i = 0; i < analysisOfShot.size(); ++i)
                if (analysisOfShot[i] >= 0)
                    put(r + QStringLiteral("/%1__swing_%2/result.json").arg(name).arg(i + 1, 4, 10, QLatin1Char('0')),
                        QJsonDocument(QJsonObject{ { "analysis", analyses[analysisOfShot[i]] } }).toJson());
            return r;
        };
        const auto formWith = [&](const QString &runRoot) {
            ToolEntryOptions o;
            o.ruleData    = true;
            o.diagnostics = ToolEntryOptions::Diagnostics::InMemory;
            o.rebuild     = true;
            o.analysisRun = runRoot;
            ToolEntry entry(o);
            QString why;
            Session *s = entry.session(sSession, &why);
            const QJsonObject f = s && s->diagnostics() ? parallel::formOf(*s->diagnostics(), false) : QJsonObject();
            entry.release(s);
            return f;
        };
        const QString own = run(QStringLiteral("own"), { 0, 1 }), other = run(QStringLiteral("other"), { 1, 1 }),
                      half = run(QStringLiteral("half"), { 0, -1 });
        const QStringList before = snapshot(sSession);
        const QJsonObject stored = formWith({});
        check(stored.value(QStringLiteral("shots")).toArray().size() == 2, "E8a the stored diagnosis: both shots");
        check(parallel::differences(stored, formWith(own)).isEmpty(),
              "E8b each shot's own analysis from the run: the stored diagnosis, exactly");
        check(!parallel::differences(stored, formWith(other)).isEmpty(), "E8c another shot's analysis: a different diagnosis");
        check(formWith(half).value(QStringLiteral("shots")).toArray().size() == 1,
              "E8d a shot the run did not reach is not read: the diagnosis holds the other shot alone");
        check(snapshot(sSession) == before, "E8e nothing in the session written (no sidecar, no lock, no diagnostics)");
    }

    std::printf("E9: the trunk ceremony through its Session\n");
    {
        const QByteArray now = R"({"schema":"pinpoint.trunk_ceremony/1","n":1})", kept = R"({"schema":"pinpoint.trunk_ceremony/1","n":0})";
        put(cSession + QStringLiteral("/trunk_ceremony.json"), now);
        put(cSession + QStringLiteral("/trunk_ceremony_2.json"), kept);
        put(cSession + QStringLiteral("/notes.json"), "{}");
        const QStringList before = snapshot(root);
        ToolEntry entry;
        QString why;
        Session *s = entry.session(cSession, &why);
        QString w1, w2, w3;
        check(s && s->readTrunkCeremony({}, &w1) == now, "E9a the session's trunk_ceremony.json");
        check(s && s->readTrunkCeremony(QStringLiteral("trunk_ceremony_2.json"), &w2) == kept, "E9b one kept aside, by its name");
        check(s && s->readTrunkCeremony(QStringLiteral("notes.json"), &w3).isEmpty() && w3.contains(QLatin1String("not a trunk")),
              "E9c any other name is refused, and says why");
        entry.release(s);
        check(snapshot(root) == before, "E9d nothing written");
    }

    std::printf("\n%s (%d failure%s)\n", g_fail == 0 ? "PASS" : "FAIL", g_fail, g_fail == 1 ? "" : "s");
    return g_fail == 0 ? 0 : 1;
}
