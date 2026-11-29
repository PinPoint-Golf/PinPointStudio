// athlete_dump — the athlete-level PARITY DUMP (refactor Step G, build/refactor/step-G/BRIEF.md §2 item 3):
// run the athlete level headlessly over one or more athlete folders of a SCRATCH library, and write what it leaves behind
// — the athlete's tendencies with the per-club distances, its themes and work-ons, and every session's work_ons.json and
// club_baseline.json as its Session reads them — as one canonical JSON file (parity_json.h: keys sorted, numbers "%.17g",
// no timestamps or cache fingerprints, folders as "<athlete>"/"<session>"), so two runs diff byte for byte.
//
// THE NEW OWNERS, THROUGH THE TOOLS' ONE ENTRY (tools/entry/tool_entry.h; the shot-ownership plan's phase 3): the catch-up
// service (src/App/athlete_catch_up.h) over the athlete's Sessions and their SessionDiagnostics (headless, synchronous,
// persisting; with --fresh every shot fired again, DiagnosticsDoors::rebuild; each session's club baseline frozen from its
// predecessors' summaries when it has none or an older rule's), oldest session first, each released after; then
// AthleteDiagnostics (src/DomainModel/athlete_diagnostics.h), which reads the summaries only: its tendencies (with the
// distances, from the club windows), its themes and its athlete work-ons (the summaries' compact per-shot facts: DEC-192 as
// Mark amended it, 16 Nov "b"). The athlete is the folder's own: its id is the one its sessions' session.json files name,
// read through the session store (refactor 5.3c; ToolEntry::athleteOfFolder), with a name-only record. A folder that holds
// sessions but leaves 0 counted is a FAILURE (exit 1, with words): until 5.3c a migrated library gave an empty dump that
// exited 0. (`--engine old`, Home's WorkOnsController over the same owners, was retired in phase 3, as the other OLD halves
// were.)
//
// --fresh: A REBUILD, AND NOTHING DELETED (the owner, 29 Nov 2026). It sets the doors' rebuild, which fires every shot
// again and rewrites each session's summary; and the doors' freshAthleteLevel, under which the athlete level reads none of its
// stored themes or tendencies either (AthleteDiagnostics honours it), so the records are re-derived by the code under test and not read
// back from a file an older build wrote under the same fingerprint (a code change moves no content stamp). The ledgers are
// not forced: for a parity run, regrade each session with `regrade_ledger --dump` FIRST, then run this with --fresh.
// club_baseline.json is a frozen record, not a cache, and is kept.
//
// SCRATCH ONLY. The catch-up writes into every session it derives (diagnostics.json, work_ons.json, club_baseline.json)
// and into the athlete folder (tendencies.json, swing_themes*.json), so the tool refuses any folder whose real path has
// no `scratch` component: never the live library, never the corpus.
//
// Content comes from the environment, as for regrade_ledger, and EVERY PINPOINT_CORE_* must be set
// (parity_json.h contentVariables()): the tool carries no Qt resources, so a missing flight table would
// read no flight on any shot, silently.
//
//   export PINPOINT_CORE_PACK=src/Resources/diagnostics/core.json   (NORMS, FLIGHT_NORMS, CONTEXTS, SCREENS,
//                                                                    DRILLS, GATE_WORDS, REFERENCES likewise)
//   ./build/tests/Analysis/athlete_dump --fresh --out athlete.json /mnt/swingdata/scratch/<run>/<Athlete>
//
// Shape:
//   { "tool": "athlete_dump", "dumpVersion": 1, "content": { PINPOINT_CORE_<X>: sha1 },
//     "athletes": [ by folder name:
//       { "athlete", "settled", "sessionsFound", "sessionCount", "tendenciesReady", "engine": "new",
//         "tendencies":    the tendencies without their clubDistances (null + "tendenciesWhy" when absent),
//         "clubDistances": their clubDistances (the per-club distances Home shows),
//         "themes", "athleteWorkOns",
//         "sessions": [ by folder name: { "session", "boardAnnotations", "workOns": work_ons.json,
//                                         "clubBaseline": club_baseline.json,
//                                         "workOnsWhy"/"clubBaselineWhy" when either is absent } ] } ] }
//
// NOT A TEST, and not registered with ctest — it writes into the folders it is given. athlete_dump_ids_test drives its
// athlete ids and its --fresh (nothing deleted, and the dump equal to a rebuild from empty).

#include "../../src/App/athlete_catch_up.h"
#include "../../src/App/app.h"                       // AthleteCallables
#include "../../src/DomainModel/athlete.h"
#include "../../src/DomainModel/athlete_diagnostics.h"
#include "../../src/DomainModel/rule_data.h"
#include "../../src/DomainModel/session.h"
#include "../../src/DomainModel/session_diagnostics.h"
#include "../../src/DomainModel/shot.h"
#include "../../src/DomainModel/tool_files_port.h"
#include "../entry/tool_entry.h"                     // the athlete, its sessions and their owners (phase 3)
#include "Core/PpMessageLog.h"
#include "parity_json.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSemaphore>
#include <QStringList>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cstdio>

namespace {

void printUsage(FILE *to)
{
    std::fprintf(to,
        "usage: athlete_dump [--fresh] [--timeout <seconds>] --out <out.json> <athlete-dir>...\n"
        "\n"
        "Runs the athlete level (the catch-up service and the new owners, headless) over each athlete folder of a SCRATCH\n"
        "library and writes the PARITY DUMP: the tendencies, the per-club distances, the themes and athlete work-ons,\n"
        "and every session's work_ons.json and club_baseline.json, as canonical JSON (keys sorted, %%.17g numbers, no\n"
        "timestamps or fingerprints, folders as <athlete>/<session>), so two runs diff byte for byte.\n"
        "WRITES INTO THE FOLDERS: refuses any whose real path has no 'scratch' component.\n"
        "Each athlete's id is the one its sessions' session.json files name (refused when they name more than one);\n"
        "a folder holding sessions that leaves 0 counted fails the run (exit 1).\n"
        "\n"
        "  --out <file>       where the dump goes (required)\n"
        "  --fresh            a rebuild: every cache ignored (each session's summary rewritten, the athlete level's\n"
        "                     stored themes and tendencies not read), nothing deleted (for a parity run: regrade_ledger\n"
        "                     --dump each session first, then this with --fresh)\n"
        "  --timeout <s>      how long one athlete's catch-up may take (default 1800)\n"
        "  --help             this text\n"
        "\n"
        "Needs every PINPOINT_CORE_* (PACK NORMS FLIGHT_NORMS CONTEXTS SCREENS DRILLS GATE_WORDS REFERENCES).\n");
}

// The athlete work-ons (DEC-138) as the dump holds them: ids, status and counts, in the aggregate's order.
QVariantList athleteWorkOnsDump(const std::vector<pinpoint::analysis::PrioritySummary> &list)
{
    QVariantList out;
    for (const pinpoint::analysis::PrioritySummary &w : list)
        out.append(QVariantMap{ { QStringLiteral("id"), w.id },
                                { QStringLiteral("status"), pinpoint::analysis::priorityStatusToString(w.status) },
                                { QStringLiteral("score"), w.score },
                                { QStringLiteral("sessionsListed"), w.sessionsListed },
                                { QStringLiteral("sessionsPattern"), w.sessionsPattern },
                                { QStringLiteral("swingsFired"), w.swingsFired },
                                { QStringLiteral("swingsAssessable"), w.swingsAssessable } });
    return out;
}

// How many of a session's shots the launch monitor board annotated (review.excluded / review.clubOverride), each Shot's
// own summary read: Stage 0.5's follow-up has something to change only there.
int boardAnnotations(pinpoint::Session &s)
{
    int n = 0;
    for (pinpoint::Shot *shot : s.shots()) {
        const pinpoint::ShotSummary &sum = shot->summary();
        if (sum.ok && (sum.lmExcluded || !sum.lmClubOverride.trimmed().isEmpty())) ++n;
    }
    return n;
}

// The athlete's session folders: the ones holding swings or a ledger, by name (a listing of the folder, nothing opened).
QStringList sessionDirs(const pinpoint::ToolFilesPort &files, const QString &athleteDir)
{
    QStringList out;
    for (const QString &d : files.inputFolders(athleteDir)) {
        bool swings = false;
        for (const QString &k : files.inputFolders(d)) swings = swings || QFileInfo(k).fileName().startsWith(QLatin1String("swing_"));
        if (swings || !files.inputFiles(d, { QStringLiteral("diagnostics.json"), QStringLiteral("work_ons.json") }).isEmpty())
            out << d;
    }
    return out;
}

// A session file as its Session read it, canonically (the dump's bytes must not depend on which JSON reader took it in).
QVariant fileOf(const pinpoint::JsonFileRead &f, QString *why)
{
    if (!f.exists) {
        if (why) *why = QStringLiteral("absent");
        return QVariant();
    }
    if (!f.ok) {
        if (why) *why = QStringLiteral("unreadable: %1").arg(f.error);
        return QVariant();
    }
    return f.root.toVariantMap();
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    PpMessageLog::instance()->setEchoToStderr(true);

    QString     outPath;
    bool        fresh = false;
    int         timeoutS = 1800;
    QStringList dirs;
    for (int i = 1; i < argc; ++i) {
        const QString a = QString::fromLocal8Bit(argv[i]);
        if (a == QLatin1String("--help") || a == QLatin1String("-h")) { printUsage(stdout); return 0; }
        if (a == QLatin1String("--fresh")) { fresh = true; continue; }
        if (a == QLatin1String("--out") && i + 1 < argc) { outPath = QString::fromLocal8Bit(argv[++i]); continue; }
        if (a == QLatin1String("--timeout") && i + 1 < argc) { timeoutS = QString::fromLocal8Bit(argv[++i]).toInt(); continue; }
        if (a.startsWith(QLatin1String("--"))) {
            std::fprintf(stderr, "athlete_dump: unknown option %s\n", argv[i]);
            printUsage(stderr);
            return 2;
        }
        dirs << QFileInfo(a).absoluteFilePath();
    }
    if (dirs.isEmpty() || outPath.isEmpty() || timeoutS <= 0) {
        printUsage(stderr);
        return 2;
    }
    if (const QStringList missing = parity::missingContent(); !missing.isEmpty()) {
        std::fprintf(stderr, "athlete_dump: every content file is needed; unset or unreadable: %s\n",
                     qPrintable(missing.join(QLatin1Char(' '))));
        return 2;
    }

    // THE TOOLS' ONE ENTRY: the catch-up's (writes: persisting, synchronous, every shot fired again; --fresh also has the
    // athlete level read no stored cache), and a reader for the dump's session files afterwards (reads only).
    pinpoint::tools::ToolEntryOptions wo;
    wo.write        = true;
    wo.ruleData     = true;
    wo.diagnostics  = pinpoint::tools::ToolEntryOptions::Diagnostics::Persist;
    wo.writeSummary = true;   // work_ons.json: the owner is its one writer (step 3.6)
    wo.rebuild      = fresh;  // --fresh: every shot fired again, the ratchet replayed from Cold…
    wo.freshAthleteLevel = fresh;   // …and the athlete level reads none of its stored themes or tendencies
    pinpoint::tools::ToolEntry reader;
    const pinpoint::ToolFilesPort &files = reader.files();

    for (const QString &dir : std::as_const(dirs)) {
        if (!files.inputExists(dir, /*folder=*/true)) {
            std::fprintf(stderr, "athlete_dump: no such folder %s\n", qPrintable(dir));
            return 2;
        }
        // Is the folder's REAL path on a scratch copy? Its real path, so a symlink, or on Windows a directory junction,
        // under a scratch folder that points at a live athlete is judged by where it lands (#243).
        const QString real = files.realPath(dir);
        if (real.isEmpty() || !real.split(QLatin1Char('/'), Qt::SkipEmptyParts).contains(QStringLiteral("scratch"))) {
            std::fprintf(stderr, "athlete_dump: %s is not on a scratch copy (no 'scratch' in its real path) — "
                                 "the catch-up writes into it; copy the athlete under the share's scratch folder first\n",
                         qPrintable(dir));
            return 2;
        }
    }

    int failures = 0;
    QVariantList athletes;
    std::sort(dirs.begin(), dirs.end(), [](const QString &a, const QString &b) {
        return QFileInfo(a).fileName() < QFileInfo(b).fileName();
    });
    for (const QString &dir : std::as_const(dirs)) {
        const QString name = QFileInfo(dir).fileName();

        bool settled = false;
        int sessionsFound = 0, sessionCount = 0;
        QVariantList athleteWorkOns;
        QVariantMap newTendencies;
        QVariant themes;
        const QStringList sessions = sessionDirs(files, dir);   // the athlete's session folders, by name
        {
            pinpoint::tools::ToolEntry entry(wo);
            QString idFrom, idWhy;
            pinpoint::Athlete *a = entry.athleteOfFolder(dir, &idFrom, &idWhy);
            if (!a) {
                std::fprintf(stderr, "athlete_dump: %s: %s\n", qPrintable(name), qPrintable(idWhy));
                std::printf("%-40s REFUSED  %s\n", qPrintable(name), qPrintable(idWhy));
                ++failures;
                continue;
            }
            if (fresh)
                std::printf("%-40s fresh: a rebuild, every cache ignored and nothing deleted\n", qPrintable(name));
            pinpoint::AthleteCallables callables;
            callables.listAthletes = [&entry] {
                QList<pinpoint::AthleteId> out;
                for (pinpoint::Athlete *m : entry.madeAthletes()) out << m->id();
                return out;
            };
            callables.loadAthlete = [&entry](const pinpoint::AthleteId &id) -> pinpoint::Athlete * {
                for (pinpoint::Athlete *m : entry.madeAthletes())
                    if (m->id() == id) return m;
                return nullptr;
            };
            pinpoint::AthleteCatchUp catchUp(callables);
            QElapsedTimer clock;
            clock.start();
            catchUp.run(a->id());   // synchronous doors: every session in hand, one at a time, inside this call
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // the released sessions go
            const pinpoint::AthleteCatchUp::Report &r = catchUp.report();
            settled = !catchUp.running() && r.blocked == 0;
            pinpoint::AthleteDiagnostics *ad = pinpoint::AthleteDiagnostics::of(a);
            sessionsFound = r.sessions - r.skipped;
            sessionCount  = int(ad->records().size());
            athleteWorkOns = athleteWorkOnsDump(ad->workOns());
            newTendencies = pinpoint::analysis::tendencySetToJson(ad->tendencies()).toVariantMap();
            QThreadPool *pool = QThreadPool::globalInstance();
            const pinpoint::analysis::ThemeParallelFor parallel = [pool](int n, const std::function<void(int)> &body) {
                std::atomic<int> next{ 0 };
                const auto drain = [&]() { for (int i = next.fetch_add(1); i < n; i = next.fetch_add(1)) body(i); };
                const int helpers = std::max(0, std::min(n - 1, pool->maxThreadCount() - 1));
                QSemaphore done;
                for (int h = 0; h < helpers; ++h) pool->start([&]() { drain(); done.release(); });
                drain();
                done.acquire(helpers);
            };
            themes = pinpoint::analysis::toJson(ad->themes(parallel)).toVariantMap();
            std::printf("%-40s catch-up: %d session(s), %d written, %d skipped, %d blocked, %d released, %lld ms; "
                        "athlete level: %llu summary read(s), %llu recompute(s)\n",
                        qPrintable(name), r.sessions, r.written, r.skipped, r.blocked, r.released, (long long)clock.elapsed(),
                        (unsigned long long)ad->counts().summaryReads, (unsigned long long)ad->counts().recomputes);
            for (const QString &w : r.why) std::printf("%-40s   %s\n", "", qPrintable(w));
            if (!settled) ++failures;
            std::printf("%-40s %s  sessions %d/%d  tendencies %s  (athlete id from %s)\n", qPrintable(name),
                        settled ? "SETTLED" : "TIMEOUT", sessionCount, sessionsFound, "not built (new engine: F1)",
                        qPrintable(idFrom));
        }   // the catch-up's entry destroyed here: its pools drain before the files are read
        if (!sessions.isEmpty() && sessionCount == 0) {
            std::fprintf(stderr, "athlete_dump: %s holds %d session folder(s) but 0 sessions were counted: the dump has "
                                 "nothing of them (are they this athlete's? the log names each session refused)\n",
                         qPrintable(name), int(sessions.size()));
            std::printf("%-40s FAILED  %d session folder(s), 0 sessions counted\n", qPrintable(name), int(sessions.size()));
            ++failures;
        }

        parity::PathTokens tokens;
        parity::addPathToken(tokens, dir, QStringLiteral("<athlete>"));

        QVariantMap athlete{
            { QStringLiteral("athlete"),         name },
            { QStringLiteral("settled"),         settled },
            { QStringLiteral("sessionsFound"),   sessionsFound },
            { QStringLiteral("sessionCount"),    sessionCount },
            { QStringLiteral("tendenciesReady"), true },   // computed from the summaries when read (DEC-60)
            { QStringLiteral("engine"),          QStringLiteral("new") },
        };
        athlete.insert(QStringLiteral("themes"), themes);
        athlete.insert(QStringLiteral("athleteWorkOns"), athleteWorkOns);
        // the tendencies' own keys (rule, schema) as the file holds them; no fingerprint
        newTendencies.remove(QStringLiteral("fingerprint"));
        if (newTendencies.isEmpty()) {
            athlete.insert(QStringLiteral("tendencies"), QVariant());
            athlete.insert(QStringLiteral("tendenciesWhy"), QStringLiteral("empty"));
            athlete.insert(QStringLiteral("clubDistances"), QVariantList());
        } else {
            athlete.insert(QStringLiteral("clubDistances"), newTendencies.take(QStringLiteral("clubDistances")));
            athlete.insert(QStringLiteral("tendencies"), newTendencies);
        }

        // Each session's files as its own Session reads them (read only).
        QVariantList sessionList;
        for (const QString &s : std::as_const(sessions)) {
            parity::PathTokens st = tokens;
            parity::addPathToken(st, s, QStringLiteral("<session>"));
            QString openWhy;
            pinpoint::Session *session = reader.session(s, &openWhy);
            QVariantMap entry{ { QStringLiteral("session"), QFileInfo(s).fileName() },
                               { QStringLiteral("boardAnnotations"), session ? boardAnnotations(*session) : 0 } };
            QString w;
            const QVariant rec = session ? fileOf(session->readWorkOns(), &w) : QVariant();
            if (!session) w = openWhy;
            entry.insert(QStringLiteral("workOns"), parity::scrub(rec, st));
            if (!rec.isValid()) entry.insert(QStringLiteral("workOnsWhy"), w);
            const QVariant base = session ? fileOf(session->readClubBaseline(), &w) : QVariant();
            entry.insert(QStringLiteral("clubBaseline"), parity::scrub(base, st));
            if (!base.isValid()) entry.insert(QStringLiteral("clubBaselineWhy"), w);
            sessionList.append(entry);
            if (session) reader.release(session);
        }
        athlete.insert(QStringLiteral("sessions"), sessionList);
        athletes.append(parity::scrub(athlete, tokens));
    }

    const QVariantMap root{
        { QStringLiteral("tool"),        QStringLiteral("athlete_dump") },
        { QStringLiteral("dumpVersion"), 1 },
        { QStringLiteral("content"),     parity::contentHashes(files) },
        { QStringLiteral("athletes"),    athletes },
    };
    QString why;
    if (!parity::writeFile(files, outPath, parity::toCanonicalJson(root), &why)) {
        std::fprintf(stderr, "athlete_dump: could not write %s (%s)\n", qPrintable(outPath), qPrintable(why));
        return 1;
    }
    std::printf("dump: %d athlete(s) -> %s\n", int(athletes.size()), qPrintable(outPath));
    return failures == 0 ? 0 : 1;
}
