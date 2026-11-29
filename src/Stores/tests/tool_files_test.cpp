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

// A TOOL'S OWN FILES AND THE --out GUARD (src/Stores/tool_files.h; the shot-ownership plan's phase 3), on a temporary
// folder:
//   T1 the guard: a swing folder (one holding a document), a path inside one, and an allocated swing_NNNN folder in a
//      session folder are swing folders; a run tree's swing_NNNN folder and an ordinary folder are not.
//   T2 the output folder: refused in or under a swing folder, nothing made there; elsewhere made, written atomically,
//      streamed, removed; a single output file likewise.
//   T3 writeOutsideLibrary (swinglab_run's result.json and --doc-blocks) refuses a swing folder and a folder inside one,
//      and leaves the swing's document as it was (before phase 3 it was rewritten and then removed); a plain folder is
//      written. ToolOutput::analysisDocument gives back the document the store writes and leaves no scratch behind.
//   T4 a tool's input inside a swing folder is refused; elsewhere read.
//   T5 the corpus's golfer list: the one golfer athletes.json names for a session, by its folder name; none or two named
//      say so.
//   T7 A SESSION'S OWN FILES ARE READ ONLY THROUGH ITS SESSION: a file directly in a session folder (one holding
//      session.json, or swing_NNNN folders) is refused as a tool's input; a loose copy elsewhere is the tool's own.
//   T6 THE READ RULE (insideShotFolder) against the --out guard: an older run folder holding its own document is a swing
//      folder to the guard (nothing is written there) but not a shot, so its result.json and its run document are read;
//      a shot's folder (swing_NNNN holding a document) refuses both reads; a shot's own document is not a run's.
//
//   cmake --build build/tests --target tool_files_test -j 6
//   ctest --test-dir build/tests -R '^tool_files_test$' --output-on-failure

#include "../tool_files.h"
#include "../swing_store.h"
#include "../swing_store_repository.h"

#include "../../Core/tests/isolated_stores.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <cstdio>

using namespace pinpoint;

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

const QByteArray kDoc = R"({"schema":"pinpoint.swing/2","streams":[],"clock":{"t0_us":0},"analysis":{"score":{"overall":3}}})";

} // namespace

int main()
{
    pinpoint::test::IsolatedStores stores;   // #187
    QTemporaryDir tmp;
    const QString root    = tmp.path();
    const QString session = root + QStringLiteral("/lib/Golfer/2026-01-01_Golfer_Wrist_01");
    const QString swing   = session + QStringLiteral("/swing_0001");
    const QString empty   = session + QStringLiteral("/swing_0002");   // allocated, not written yet
    put(session + QStringLiteral("/session.json"), R"({"schema":"pinpoint.session/1"})");
    put(swing + QStringLiteral("/swing.json"), kDoc);
    QDir().mkpath(empty);
    const QString runSwing = root + QStringLiteral("/runs/2026-01-01_Golfer_Wrist_01/swing_0001");   // a run tree's
    QDir().mkpath(runSwing);
    put(runSwing + QStringLiteral("/result.json"), "{}");

    std::printf("T1 the guard\n");
    QString why;
    check(ToolFiles::insideSwingFolder(swing, &why) && why.contains(QStringLiteral("swing folder")),
          "T1a a folder holding a swing document is a swing folder, and the reason says so");
    check(ToolFiles::insideSwingFolder(swing + QStringLiteral("/out")) && ToolFiles::insideSwingFolder(swing + QStringLiteral("/a/b")),
          "T1b a path inside one (there or not yet) is inside a swing folder");
    check(ToolFiles::insideSwingFolder(empty), "T1c an allocated swing_NNNN folder in a session folder is a swing folder");
    check(!ToolFiles::insideSwingFolder(runSwing) && !ToolFiles::insideSwingFolder(root + QStringLiteral("/runs/x"))
              && !ToolFiles::insideSwingFolder(session),
          "T1d a run tree's swing_NNNN folder, an ordinary folder and the session folder itself are not");

    std::printf("T2 the output folder\n");
    check(!ToolOutput::open(swing, &why).isValid() && !ToolOutput::open(swing + QStringLiteral("/out")).isValid()
              && !QFileInfo::exists(swing + QStringLiteral("/out")),
          "T2a refused in a swing folder and under one, and nothing is made there");
    const ToolOutput out = ToolOutput::open(root + QStringLiteral("/runs/r1/swing_0001"), &why);
    check(out.isValid() && QFileInfo(out.folder()).isDir(), "T2b elsewhere it is made (a run tree's swing_NNNN included)");
    check(out.write(QStringLiteral("result.json"), "{\"a\":1}") && get(out.path(QStringLiteral("result.json"))) == "{\"a\":1}"
              && out.write(QStringLiteral("sub/x.txt"), "x") && out.exists(QStringLiteral("sub/x.txt")),
          "T2c files written whole, a sub-folder made");
    if (auto s = out.openStream(QStringLiteral("trace.jsonl"))) {
        s->write("line1\n");
        s->write("line2\n");
    }
    check(get(out.path(QStringLiteral("trace.jsonl"))) == "line1\nline2\n", "T2d a streamed file holds what was written");
    check(out.remove(QStringLiteral("sub")) && !out.exists(QStringLiteral("sub/x.txt")), "T2e a sub-folder removed whole");
    check(!ToolFiles::writeOutputFile(swing + QStringLiteral("/dag.json"), "{}") && !QFileInfo::exists(swing + QStringLiteral("/dag.json"))
              && ToolFiles::writeOutputFile(root + QStringLiteral("/runs/dag.json"), "{}"),
          "T2f a single output file: refused in a swing folder, written elsewhere");

    std::printf("T3 writeOutsideLibrary and the analysis document\n");
    NewRecording rec;
    rec.header = QJsonDocument::fromJson(R"({"schema":"pinpoint.swinglab/1","source":{}})").object();
    const WriteResult intoSwing = SwingStoreRecordingRepository::writeOutsideLibrary(swing, rec);
    const WriteResult under     = SwingStoreRecordingRepository::writeOutsideLibrary(swing + QStringLiteral("/out"), rec);
    check(!intoSwing.ok() && !under.ok() && get(swing + QStringLiteral("/swing.json")) == kDoc
              && !QFileInfo::exists(swing + QStringLiteral("/swing.ppsw")),
          "T3a refused in a swing folder and inside one; the swing's document is left exactly as it was");
    const QString plain = root + QStringLiteral("/runs/plain");
    QDir().mkpath(plain);
    check(SwingStoreRecordingRepository::writeOutsideLibrary(plain, rec).ok() && SwingStore::hasDocument(plain),
          "T3b a plain folder is written");
    const QJsonObject doc = out.analysisDocument(rec, {}, &why);
    check(doc.contains(QStringLiteral("source")) && doc.value(QStringLiteral("schema")).toString() == QLatin1String("pinpoint.swing/2")
              && !QFileInfo::exists(out.path(QStringLiteral(".analysis-document"))) && !SwingStore::hasDocument(out.folder()),
          "T3c analysisDocument: the document the store writes, read back; no scratch and no document left behind");

    std::printf("T4 a tool's inputs\n");
    put(root + QStringLiteral("/in/params.json"), "{\"k\":2}");
    check(!ToolFiles::readInput(swing + QStringLiteral("/swing.json"), &why).has_value(),
          "T4a a file inside a swing folder is refused: a shot's files are read through its Shot");
    const auto in = ToolFiles::readInput(root + QStringLiteral("/in/params.json"));
    check(in && *in == "{\"k\":2}", "T4b a tool's own input is read");

    std::printf("T5 the corpus's golfer list\n");
    const QString corpus = root + QStringLiteral("/corpus/swings");
    put(corpus + QStringLiteral("/athletes.json"), R"({"schema":"pinpoint.athletes/1","athletes":[
        {"athleteId":"11111111-1111-4111-8111-111111111111","name":"Ann Example","sex":"female","dob":"",
         "aliases":["22222222-2222-4222-8222-222222222222"]},
        {"athleteId":"33333333-3333-4333-8333-333333333333","name":"Bob Example","sex":"male","dob":""}]})");
    QString problem;
    const auto ann = ToolFiles::golferBeside(corpus + QStringLiteral("/2026-10-20_Ann-Example_Wrist_01"), &problem);
    check(ann && ann->name == QLatin1String("Ann Example") && ann->aliases.size() == 1
              && ann->athleteId == QLatin1String("11111111-1111-4111-8111-111111111111"),
          "T5a the golfer named by the session folder's name, with her aliases");
    check(!ToolFiles::golferBeside(corpus + QStringLiteral("/2026-10-20_Cy-Example_Wrist_01"), &problem) && !problem.isEmpty(),
          "T5b a session no entry names: none, and the reason");
    problem.clear();
    check(!ToolFiles::golferBeside(session, &problem) && problem.isEmpty(), "T5c no athletes.json: none, and no problem");

    std::printf("T6 the read rule\n");
    {
        const QString oldRun = root + QStringLiteral("/runs/2026-01-01_Golfer_Wrist_01__swing_0001");
        put(oldRun + QStringLiteral("/result.json"), "{\"analysis\":{\"k\":1}}");
        put(oldRun + QStringLiteral("/swing.json"), kDoc);
        QString w;
        check(ToolFiles::insideSwingFolder(oldRun) && !ToolFiles::insideShotFolder(oldRun),
              "T6a an older run folder holding its own document: a swing folder to the guard, not a shot");
        check(ToolFiles::readInput(oldRun + QStringLiteral("/result.json")).has_value(), "T6b its result.json is read");
        const RunDocument rd = ToolFiles::readRunDocument(oldRun, true);
        check(rd.exists && rd.mtimeMs > 0 && !rd.text.isEmpty(), "T6c its run document is read, with its stamp");
        check(ToolFiles::insideShotFolder(swing) && ToolFiles::insideShotFolder(swing + QStringLiteral("/swing.json"))
                  && !ToolFiles::readInput(swing + QStringLiteral("/swing.json"), &w).has_value(),
              "T6d a shot's folder, and a file in it, refuse a read");
        const RunDocument shotDoc = ToolFiles::readRunDocument(swing, true);
        check(!shotDoc.exists && !shotDoc.error.isEmpty(), "T6e a shot's own document is not a run's: refused, and says why");
    }

    std::printf("T7 a session's own files\n");
    {
        const QByteArray ceremony = R"({"schema":"pinpoint.trunk_ceremony/1","steps":[]})";
        put(session + QStringLiteral("/trunk_ceremony.json"), ceremony);
        const QString legacy = root + QStringLiteral("/corpus/swings/2026-02-02_Golfer_Wrist_01");   // no session.json
        put(legacy + QStringLiteral("/swing_0001/swing.json"), kDoc);
        put(legacy + QStringLiteral("/trunk_ceremony.json"), ceremony);
        put(root + QStringLiteral("/loose/trunk_ceremony.json"), ceremony);
        QString w1, w2;
        check(!ToolFiles::readInput(session + QStringLiteral("/trunk_ceremony.json"), &w1).has_value() && !w1.isEmpty()
                  && !ToolFiles::readInput(legacy + QStringLiteral("/trunk_ceremony.json"), &w2).has_value(),
              "T7a a file in a session folder (with session.json, or holding swing folders) is refused as an input");
        check(ToolFiles::readInput(root + QStringLiteral("/loose/trunk_ceremony.json")).has_value(),
              "T7b a loose copy outside any session is the tool's own input, and read");
    }

    std::printf("\n%s (%d failure%s)\n", g_fail == 0 ? "PASS" : "FAIL", g_fail, g_fail == 1 ? "" : "s");
    return g_fail == 0 ? 0 : 1;
}
