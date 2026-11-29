// regrade_ledger — re-reduce a session's diagnostics.json under the CURRENT pack, headlessly.
//
// The session diagnostics panel persists per-shot ROWS (diagnostic_ledger.h) and re-reduces the
// verdicts from them on review, so a gate that moves in a later build re-grades an old session
// honestly. What it does NOT do is re-run detection on shots already in the file: activateSession()
// reconciles the ledger against the swing_* directories and back-fills only the shots it has never
// reduced. So when the CONTENT moves — a norm mirrored, a measure retired to noProducer, a signal's
// tail swapped — every ledger already on disk keeps quoting the pack that wrote it, and the only
// way to see what the new pack says about an old session is to set the file aside and let the
// model back-fill every shot again. That is the whole of this tool:
//
//   1. diagnostics.json is read through its one reader (Stores/session_diagnostics_files.h). One that
//      cannot be read, or that a newer build saved, is left exactly as it is and the session is SKIPPED.
//   2. diagnostics.json is COPIED to diagnostics.json.<tag> (default tag pre-regrade; never overwritten:
//      refuses if present) — Session::backupDiagnostics, through the session's own repository. The
//      live file stays where it is: there is no moment without one.
//   3. THE GOLFER'S INPUT IS NOT IN THE CACHE (refactor step 2.5, audit H-04). It lives in session_input.json
//      and on each shot's review, which this tool never touches. A session written before step 2.5 still has
//      its input in diagnostics.json's older keys (intent, screens, shotIntent, intentFrom, corrections): the
//      model reads them as the fallback and every write of the file carries them over unchanged, so the
//      regrade keeps them without a seed (step 2.5 deleted the seed) — the lead's call J-33; migration M3
//      moves them. The tool checks it: the older keys after must equal those before, or it WARNs and exits 1.
//   4. The regrade itself: each session's own SessionDiagnostics, headless, every shot fired again (below). A session
//      with no swing_* folders, or whose every write failed, keeps its original untouched. (`--engine old`, the old
//      engine, was removed with it in refactor 5.4b.)
//   0. A SESSION IN PROGRESS IS REFUSED (D11: DEC-158; H-14): one whose session.json says inProgress — being
//      recorded here or on the other machine — is SKIPPED untouched (exit 1), unless --allow-in-progress (for one
//      a crash left open).
//   5. one line per session on stdout: shots, stage, patterns, coverage, and what was carried —
//      with a WARN, and exit 1, if the rebuilt file does not say the same as the old one did
//
// It does NOT close the session — a session's End is its Session's (EVT-09), and a sweep is a
// re-reading of evidence, not a session ending — and it does
// not touch swing.json, pose, ball or shaft. No pose re-analysis is involved; the reduction reads
// the metrics already in each document.
//
// Content comes from the same environment the test suites use, so the sweep grades against the
// checkout rather than whatever the installed app carries:
//
//   export PINPOINT_CORE_PACK=src/Resources/diagnostics/core.json   (and NORMS, CONTEXTS, SCREENS,
//                                                                    DRILLS, REFERENCES likewise)
//   rsync -a --exclude '*.mp4' --exclude '*.f32' --exclude '*.raw' --exclude '*.jpg'
//         /mnt/swingdata/corpus/swings/ /mnt/swingdata/scratch/<label>/swings/   (one line: a scratch copy without the
//         video, athletes.json with it; then each file's modification time restored from the original, as
//         tools/session-report-mock/fixtures.sh does, since the share keeps whole seconds)
//   ./build/tests/Analysis/regrade_ledger --tag pre-headsway-fix /mnt/swingdata/scratch/<label>/swings/*/
//
// (The new engine, the default: each session's athlete must be known, see below. The corpus's golfers are in
// corpus/swings/athletes.json.)
//
// NOT A TEST, and not registered with ctest — it writes into the sessions it is given. One ctest drives its refusals,
// which write nothing, and its athlete sources over a scratch folder: regrade_ledger_new_needs_ini_test (a session whose
// athlete no source names is refused, with and without --engine; 3.10 review B1, re-worded in refactor 4-c and 5.3).
//
// --dump <out.json> — THE PARITY DUMP (refactor Step G; since 3.5-ii the parallel run's form). After the regrade above,
// one JSON file over every session named, written by parity_json.h's canonical writer (keys sorted, numbers "%.17g", no
// timestamps, folders as "<session>"/"<athlete>") so two runs diff clean, in THE PARALLEL RUN'S FORM ("P",
// dumpVersion 2: src/Gui/diagnostics/diag_parallel_run.h — ids and numbers both engines own; no words, no view state),
// read off the engine that just ran. tools/parity/parity_diff.py compares two dumps (parity_baseline.py's diagnostics
// half, which runs --engine new since 3.10). Until
// 3.10 a plain regrade dumped the old engine's own form v1 (every ConditionRow field, the composed outcome's words, the
// card order, the coverage line); 3.10 deleted that form (J-59), so a v1 baseline does not compare with a dump from
// this build.
//
// --engine new — the only engine (the default since refactor 5.3[^1]; `old` removed in 5.4b): each session's own
// SessionDiagnostics, headless, every shot
// fired again (DiagnosticsDoors::rebuild), writing diagnostics.json (each shot's findings and derived data) and
// work_ons.json (the typed summary, DEC-192), and freezing each session's club_baseline.json at first need from ITS
// ATHLETE'S earlier sessions' summaries (DEC-46, DEC-172) — a recorded input, never rewritten once current. So `new`
// must tell the golfers apart (and know each one's sex and date of birth for the norm cohort, D6). THE ATHLETE COMES
// FROM THE LIBRARY (refactor 4-c, J-61): the session's athlete folder's athlete.json (FILE-ATH-01), read through its
// owner, AthleteRepository (AthleteStore over the folder that holds the athlete folder, as the app reads it); the
// Session is that store's Athlete's. A folder with no athlete.json — the corpus, whose sessions from several golfers sit
// in one folder — is read from athletes.json BESIDE THE SESSION (`pinpoint.athletes/1`; athleteFromGolferFile below):
// the entry whose name is in the session folder's name; such a session freezes NO club baseline (NoFreezeSessions below:
// its Athlete finds no earlier session of its own in a flat folder, and a frozen baseline is never recomputed), and the
// tool prints "club baseline not frozen: corpus run". --athletes-ini <a COPY of the app's settings> stays only as the
// last FALLBACK, for a library M1 has not migrated: its [athletes] record matched by the athlete folder's or the session
// folder's name. This machine's own settings are never read for a record. A SESSION WHOSE ATHLETE NO SOURCE NAMES IS
// REFUSED (SKIP, exit 1, nothing read past its folder, nothing written): without a record every session of a folder
// such as corpus/swings would be one athlete, and one golfer's club usuals would be frozen into another's sessions
// (3.10 review B1), so a golfer is never pooled. Until 4-c, `new` refused to run without the ini and named a session the
// ini did not know after its folder; since the 22 Nov migrations the ini holds no athletes, so that pooled every one.
// `new` also prints, per session, D7's check: the club baseline from the
// earlier sessions' SUMMARIES against the one from their LEDGERS (refactor 3.5-ii; build/refactor/step-3/BRIEF.md §4.9,
// §5.3).
//
// [^1]: Until refactor 5.3 the default was `old` (J-59: the old engine stayed run P's reference to step 5, after M1); refactor
// 5.4b deleted it.
// [^alias]: Refactor 5.3's review (REVIEW-5.3 R1) found that nine corpus sessions' swings record a second id for one golfer,
// `52ff45d8-…`, not the library's `b389a703-…`; refactor 5.3c recorded it as that golfer's alias, 22 Nov 2026.
//
// Dump mode needs every PINPOINT_CORE_* the diagnostics read (parity_json.h contentVariables(): the flight
// table and the gate words too, which a plain regrade can do without), because a dump graded without the
// flight table would read no flight on any shot and say so silently.

#include "Gui/diagnostics/session_diagnostics_model.h"
#include "Gui/diagnostics/diag_parallel_run.h"
#include "Diagnostics/derived/session_results.h"
#include "Core/work_pool.h"
#include "DomainModel/athlete.h"
#include "DomainModel/rule_data.h"
#include "DomainModel/session.h"
#include "DomainModel/session_diagnostics.h"
#include "DomainModel/shot.h"
#include "DomainModel/tool_files_port.h"
#include "Gui/diagnostics/diag_parallel_run.h"   // parallel::formOf: the dump's form P
#include "../entry/tool_entry.h"                 // the sessions, their athletes and their owners (phase 3)
#include "Diagnostics/derived/shot_factors.h"
#include "Core/PpMessageLog.h"
#include "parity_json.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStringList>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>

namespace {

// ── The parity dump (--dump) ─────────────────────────────────────────────────────────────────

using namespace pinpoint::analysis;


// One session's entry, its folders tokenised.
struct DumpEntry { QString athlete, session; QVariantMap body; };

DumpEntry dumpEntry(const QString &dir, const QString &status, QVariantMap body, const QString &skipReason = QString())
{
    parity::PathTokens tokens;
    parity::addPathToken(tokens, dir, QStringLiteral("<session>"));
    parity::addPathToken(tokens, QFileInfo(dir).absolutePath(), QStringLiteral("<athlete>"));
    body.insert(QStringLiteral("status"), status);
    if (!skipReason.isEmpty()) body.insert(QStringLiteral("skipReason"), skipReason);
    DumpEntry e;
    e.athlete = QFileInfo(QFileInfo(dir).absolutePath()).fileName();
    e.session = QFileInfo(dir).fileName();
    body.insert(QStringLiteral("athlete"), e.athlete);
    body.insert(QStringLiteral("session"), e.session);
    e.body = parity::scrub(body, tokens).toMap();
    return e;
}

// ── --engine new: the new owner, headless, over a scratch library ──────────────────────────────────────────────

// THE IDS A CORPUS GOLFER'S SWINGS RECORD (refactor 5.3c; REVIEW-5.3 R1): each swing document's `athlete.uuid`, read
// through its Shot, set against the golfer athletes.json names — its own id, or one of its `aliases` (the same golfer
// captured under another machine's record), or neither (matched by name). In words, for the graded line; empty when all
// record the golfer's own id. Read only.
QString recordedWords(pinpoint::Session &s, const pinpoint::AthleteId &id, const QString &name, const QStringList &aliases)
{
    QStringList recorded;
    for (pinpoint::Shot *shot : s.shots()) {
        const QString r = QJsonDocument::fromJson(shot->documentText()).object().value(QStringLiteral("athlete")).toObject()
                              .value(QStringLiteral("uuid")).toString();
        if (!pinpoint::AthleteId::fromString(r).isNull() && !recorded.contains(r)) recorded << r;
    }
    recorded.sort();
    QStringList viaAlias, unlisted;
    for (const QString &r : recorded)
        if (r != id.toString()) (aliases.contains(r) ? viaAlias : unlisted) << r;
    QStringList words;
    if (!viaAlias.isEmpty())
        words << QStringLiteral("its swings record %1, an alias of %2 in athletes.json: the same golfer")
                     .arg(viaAlias.join(QStringLiteral(", ")), name);
    if (!unlisted.isEmpty())
        words << QStringLiteral("its swings record %1, which athletes.json does not list for %2 (matched by name)")
                     .arg(unlisted.join(QStringLiteral(", ")), name);
    return words.join(QStringLiteral("; "));
}

// D7's check (DEC-172), per athlete: each session's earlier sessions, from their summaries and from their ledgers.
struct D7Session {
    QString athleteKey, name;
    pinpoint::analysis::SessionPlace place;
    std::vector<pinpoint::analysis::ClubWindow> windows;   // the summary its owner keeps (work_ons.json's content)
    pinpoint::analysis::ClubDistanceSession ledger;      // the rows as diagnostics.json holds them, the corrections
};

QString baselineText(const QHash<QString, pinpoint::analysis::ClubBaselineEntry> &b)
{
    QStringList keys = b.keys();
    keys.sort();
    QStringList parts;
    for (const QString &k : keys) {
        const auto &e = b.value(k);
        parts << QStringLiteral("%1 n%2 carry %3±%4 ball %5 speed %6 smash %7 p4 %8").arg(k).arg(e.n)
                     .arg(e.carryMean, 0, 'g', 12).arg(e.carrySd, 0, 'g', 12).arg(e.ballSpeedMean, 0, 'g', 12)
                     .arg(e.speedMean, 0, 'g', 12).arg(e.smashMean, 0, 'g', 12).arg(e.shaftAngleP4Mean, 0, 'g', 12);
    }
    return parts.join(QStringLiteral("; "));
}

void printUsage(FILE *to)
{
    std::fprintf(to,
        "usage: regrade_ledger [--engine new] [--athletes-ini <f>] [--tag <backup-suffix>] [--dump <out.json>]\n"
        "                     [--allow-in-progress] [--parallel-reader] <session-dir>...\n"
        "\n"
        "Re-reduces each session's diagnostics.json under the CURRENT pack (PINPOINT_CORE_* at the checkout's\n"
        "src/Resources/diagnostics/*.json). The old file is kept as diagnostics.json.<tag> (default pre-regrade;\n"
        "refuses if that exists). WRITES INTO THE SESSION: run it on scratch copies unless a library regrade\n"
        "is what you mean.\n"
        "\n"
        "  --tag <suffix>     the backup's suffix\n"
        "  --dump <out.json>  after the regrade, write the PARITY DUMP in the parallel run's form (P, dumpVersion\n"
        "                     2): per session the stage, patterns and ledger figures, per shot its rows, outcome\n"
        "                     facts and three factors, read off the engine that ran. Canonical JSON (keys\n"
        "                     sorted, %%.17g numbers, no timestamps, folders as <session>/<athlete>), so two\n"
        "                     runs diff byte for byte. Needs every PINPOINT_CORE_*\n"
        "                     (PACK NORMS FLIGHT_NORMS CONTEXTS SCREENS DRILLS GATE_WORDS REFERENCES).\n"
        "  --allow-in-progress  also regrade a session whose session.json says it is in progress (one a crash\n"
        "                     left open); without it such a session is skipped untouched (D11)\n"
        "  --engine new       (the default, and the only engine: `old` was removed in refactor 5.4b) each\n"
        "                     session's own SessionDiagnostics, headless, writing diagnostics.json,\n"
        "                     work_ons.json and a missing club_baseline.json\n"
        "                     The new engine reads each session's athlete (who it is, sex and date of birth\n"
        "                     for the norm cohort, D6) from its athlete folder's athlete.json, else from\n"
        "                     athletes.json beside the session (pinpoint.athletes/1, the corpus: the entry whose\n"
        "                     name is in the session folder's name; swings recording one of its `aliases` are\n"
        "                     said to be the same golfer); a session whose athlete no source names\n"
        "                     is SKIPPED untouched, so no golfer is pooled into another's club baseline\n"
        "  --athletes-ini <f> (new engine; the last FALLBACK, for a library not yet migrated) a COPY of the\n"
        "                     app's settings: its [athletes] record matched by the athlete folder's or the\n"
        "                     session folder's name\n"
        "  --parallel-reader  (new engine; refactor 3.7-0) read the shots with the app's parallel-run reader\n"
        "                     (parallel::doors): a missing or stale sidecar is parsed and NO sidecar is written\n"
        "  --help             this text\n");
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    // A headless tool echoes the app log (PpMessageLog.h): the model reports through ppWarn — an
    // unreadable club baseline, a ledger set aside — and nothing else in this process reads it.
    PpMessageLog::instance()->setEchoToStderr(true);

    QString     tag = QStringLiteral("pre-regrade");
    QString     dumpPath;
    QStringList dirs;
    bool        allowInProgress = false;
    QString     engine = QStringLiteral("new");   // each session's own SessionDiagnostics (the only engine since 5.4b)
    QString     athletesIni;
    bool        parallelReader = false;   // 3.7-0: the app's parallel-run reader (--parallel-reader)
    for (int i = 1; i < argc; ++i) {
        const QString a = QString::fromLocal8Bit(argv[i]);
        if (a == QLatin1String("--engine") && i + 1 < argc) { engine = QString::fromLocal8Bit(argv[++i]); continue; }
        if (a.startsWith(QLatin1String("--engine="))) { engine = a.mid(9); continue; }
        if (a == QLatin1String("--athletes-ini") && i + 1 < argc) { athletesIni = QString::fromLocal8Bit(argv[++i]); continue; }
        if (a == QLatin1String("--parallel-reader")) { parallelReader = true; continue; }
        if (a == QLatin1String("--help") || a == QLatin1String("-h")) { printUsage(stdout); return 0; }
        if (a == QLatin1String("--tag") && i + 1 < argc) { tag = QString::fromLocal8Bit(argv[++i]); continue; }
        if (a == QLatin1String("--dump") && i + 1 < argc) { dumpPath = QString::fromLocal8Bit(argv[++i]); continue; }
        if (a == QLatin1String("--allow-in-progress")) { allowInProgress = true; continue; }
        if (a.startsWith(QLatin1String("--"))) {
            std::fprintf(stderr, "regrade_ledger: unknown option %s\n", argv[i]);
            printUsage(stderr);
            return 2;
        }
        dirs << a;
    }
    if (engine == QLatin1String("old")) {
        std::fprintf(stderr, "regrade_ledger: --engine old was removed in refactor 5.4b with the old diagnostics engine; "
                             "every session is regraded by its own owner (--engine new, the default). Nothing was read "
                             "or written.\n");
        return 2;
    }
    if (dirs.isEmpty() || engine != QLatin1String("new")) {
        printUsage(stderr);
        return 2;
    }
    const bool newEngine = true;   // the only engine since refactor 5.4b
    // THE NEW ENGINE NEEDS THE ATHLETES (3.10 review B1): it freezes each session's club baseline from its athlete's
    // earlier sessions, and without a record every session of one folder is one athlete — one golfer's usuals frozen
    // into another's sessions, for good. Since refactor 4-c (J-61) they come from the library's athlete.json files, then
    // (5.3) athletes.json beside the session, the ini only as the last fallback; a session none names is refused below,
    // before its folder is written. An ini named but missing is refused here, before any folder is read or written.
    // THE TOOLS' ONE ENTRY (phase 3), twice: one opens each session to back its ledger up (writes, no diagnostics); the
    // other is the regrade, each session's own SessionDiagnostics, headless, every shot fired again and its files written
    // (persist), a corpus golfer's club baseline closed. Both refuse a session in progress (D11) unless
    // --allow-in-progress, and a session whose athlete no source names (3.10 review B1). The packs and norms: this
    // process's one RuleData (the PINPOINT_CORE_* seams), made by the entry on the main thread before anything grades.
    pinpoint::tools::ToolEntryOptions bo;
    bo.write               = true;
    bo.allowInProgress     = allowInProgress;
    bo.requireKnownAthlete = true;
    bo.athletesIni         = athletesIni;
    bo.ruleData            = true;
    pinpoint::tools::ToolEntryOptions ro = bo;
    ro.diagnostics              = pinpoint::tools::ToolEntryOptions::Diagnostics::Persist;
    ro.rebuild                  = true;   // every shot fired again, the ratchet replayed from Cold
    ro.writeSummary             = true;   // work_ons.json (the typed summary, DEC-192): its one writer (step 3.6)
    ro.closeGolferListBaselines = true;   // a corpus golfer freezes no club baseline (refactor 5.3)
    pinpoint::tools::ToolEntry backupEntry(bo);
    pinpoint::tools::ToolEntry regrade(ro);
    const pinpoint::ToolFilesPort &files = backupEntry.files();
    Q_UNUSED(parallelReader)   // the parallel run's reader (no sidecar written) is the entry's, always, since phase 3
    if (newEngine && !athletesIni.isEmpty() && !files.inputExists(athletesIni)) {
        std::fprintf(stderr, "regrade_ledger: --athletes-ini %s is not a file. Nothing was read or written.\n",
                     qPrintable(athletesIni));
        return 2;
    }
    std::vector<D7Session> d7;
    if (!dumpPath.isEmpty()) {
        if (const QStringList missing = parity::missingContent(); !missing.isEmpty()) {
            std::fprintf(stderr, "regrade_ledger: --dump needs every content file; unset or unreadable: %s\n",
                         qPrintable(missing.join(QLatin1Char(' '))));
            return 2;
        }
    }
    std::vector<DumpEntry> dump;
    if (qEnvironmentVariableIsEmpty("PINPOINT_CORE_PACK")) {
        std::fprintf(stderr, "regrade_ledger: PINPOINT_CORE_PACK is unset — export PINPOINT_CORE_{PACK,NORMS,"
                             "CONTEXTS,SCREENS,DRILLS,REFERENCES} at src/Resources/diagnostics/*.json so the "
                             "sweep grades against the checkout, not an empty pack.\n");
        return 2;
    }

    int failures = 0;
    for (const QString &raw : dirs) {
        const QString dir = QFileInfo(raw).absoluteFilePath();
        if (!files.inputExists(dir, /*folder=*/true)) {
            std::printf("%-48s SKIP  no such directory\n", qPrintable(QFileInfo(dir).fileName()));
            dump.push_back(dumpEntry(dir, QStringLiteral("skipped"), {}, QStringLiteral("no such directory")));
            ++failures;
            continue;
        }
        using pinpoint::DiagnosticsRead;
        const QString name = QFileInfo(dir).fileName();
        // THE SESSION, THROUGH ITS OWNER (the entry): refused in progress (D11) or when the golfer is not known (3.10
        // review B1), before its ledger is backed up or anything is written.
        QString why;
        pinpoint::Session *pre = backupEntry.session(dir, &why);
        if (!pre) {
            const bool inProgress = why.contains(QLatin1String("in progress"));
            std::printf("%-48s SKIP  %s\n", qPrintable(name), qPrintable(why));
            dump.push_back(dumpEntry(dir, QStringLiteral("skipped"), {},
                                     inProgress ? QStringLiteral("in progress (D11)") : QStringLiteral("its athlete is not known")));
            ++failures;
            continue;
        }
        bool hadLedger = false;
        QString backup;
        QJsonObject carried;          // the older golfer keys of the file, as they stood (J-33)
        const DiagnosticsRead before = pre->readDiagnostics();
        if (before.exists()) {
            if (before.state != DiagnosticsRead::State::Read) {
                const QString w = before.state == DiagnosticsRead::State::Newer
                                      ? QStringLiteral("diagnostics.json was %1").arg(before.error)
                                      : QStringLiteral("diagnostics.json cannot be read (%1)").arg(before.error);
                std::printf("%-48s SKIP  %s — left as it is\n", qPrintable(name), qPrintable(w));
                dump.push_back(dumpEntry(dir, QStringLiteral("skipped"), {},
                                         before.state == DiagnosticsRead::State::Newer
                                             ? QStringLiteral("diagnostics.json is a newer build's")
                                             : QStringLiteral("diagnostics.json cannot be read")));
                backupEntry.release(pre);
                ++failures;
                continue;
            }
            // The ledger set aside first, by its Session (Session::backupDiagnostics; the owner, 29 Nov 2026).
            const pinpoint::WriteResult b = pre->backupDiagnostics(tag, &backup);
            if (!b.ok()) {
                const bool exists = b.error.contains(QLatin1String("already exists"));
                std::printf("%-48s SKIP  %s\n", qPrintable(name),
                            exists ? qPrintable(b.error.chopped(1) + QStringLiteral(" — pick another --tag"))
                                   : qPrintable(QStringLiteral("could not back the ledger up (%1)").arg(b.error)));
                dump.push_back(dumpEntry(dir, QStringLiteral("skipped"), {},
                                         exists ? QStringLiteral("backup already exists")
                                                : QStringLiteral("could not back the ledger up")));
                backupEntry.release(pre);
                ++failures;
                continue;
            }
            hadLedger = true;
            carried = before.envelope.legacyGolferInput;
        }
        backupEntry.release(pre);

        // ── The new owner (run P) ──
        pinpoint::Session *s = regrade.session(dir, &why);
        pinpoint::SessionDiagnostics *d = s ? s->diagnostics() : nullptr;
        if (!d) {
            std::printf("%-48s SKIP  the new owner could not open the session\n", qPrintable(name));
            dump.push_back(dumpEntry(dir, QStringLiteral("skipped"), {}, QStringLiteral("the new owner could not open it")));
            ++failures;
            continue;
        }
        d->flush();
        pinpoint::Athlete *athlete = regrade.athleteOf(s);
        const pinpoint::AthleteRecord who = athlete ? athlete->record() : pinpoint::AthleteRecord{};
        const QString from = regrade.athleteSource(s);
        const pinpoint::analysis::SessionDiagnosis *dg = d->diagnosis();
        std::printf("%-48s %s  shots %2d  stage %-11s patterns %2d  (new owner: %llu asks, %llu reductions, %lld ms, "
                    "cohort %s %s, athlete from %s)\n",
                    qPrintable(name), hadLedger ? "REGRADED" : "GRADED  ", int(d->keptShots().size()),
                    dg ? qPrintable(pinpoint::parallel::formOf(*d).value(QStringLiteral("stage")).toString()) : "-",
                    dg ? int(dg->patterns.size()) : 0, (unsigned long long)d->asks().size(),
                    (unsigned long long)d->counts().reductions, (long long)d->lastReductionMs(),
                    who.sex.isEmpty() ? "-" : qPrintable(who.sex), who.dob.isEmpty() ? "-" : qPrintable(who.dob),
                    qPrintable(from));
        if (dg && !dg->patterns.isEmpty())
            std::printf("%-48s   patterns: %s\n", "", qPrintable(dg->patterns.join(QLatin1Char(' '))));
        if (from == QLatin1String("athletes.json")) {
            if (const QString recorded = recordedWords(*s, athlete ? athlete->id() : pinpoint::AthleteId(), who.name,
                                                       regrade.athleteAliases(s));
                !recorded.isEmpty())
                std::printf("%-48s   %s\n", "", qPrintable(recorded));
            if (!d->holdsClubBaseline())
                std::printf("%-48s   club baseline not frozen: corpus run (graded with no baseline)\n", "");
        }
        const DiagnosticsRead now = s->readDiagnostics();
        const bool wrote = d->counts().writes > 0 && now.parsed() && !now.envelope.ledger.isEmpty();
        if (!wrote) {
            std::printf("%-48s WARN  no diagnostics.json was written by the new owner\n", qPrintable(name));
            ++failures;
        } else if (!carried.isEmpty() && now.envelope.legacyGolferInput != carried) {
            std::printf("%-48s WARN  the golfer's input did not survive the new owner's write\n", qPrintable(name));
            ++failures;
        }
        // D7: the summary its owner keeps (work_ons.json's content, DEC-192), and the ledger it sits beside.
        {
            D7Session e;
            e.athleteKey = (athlete ? athlete->id().toString() : QString()) + QLatin1Char('|') + QFileInfo(dir).absolutePath();
            e.name = name;
            const auto entry = s->entry();
            e.place = pinpoint::analysis::SessionPlace{ name, entry ? entry->identity.localDay() : QDate(), 0 };
            const pinpoint::analysis::SessionResults back = d->summary();
            if (!back.hasGrowth)
                std::printf("%-48s WARN  the session's summary carries no DEC-192 growth keys\n", qPrintable(name));
            e.windows = back.clubWindows;
            e.ledger.folder = name;
            e.ledger.day    = e.place.day;
            e.ledger.shots  = now.parsed() ? pinpoint::analysis::fromJson(now.envelope.ledger)
                                           : std::vector<pinpoint::analysis::ShotRecord>{};
            for (const int swing : d->keptShots())
                if (const pinpoint::KeptShot *k = d->kept(swing); k && k->derived && !k->derived->corrections.empty())
                    e.ledger.corrections.insert(swing, k->derived->corrections);
            d7.push_back(std::move(e));
        }
        if (!dumpPath.isEmpty()) {
            QVariantMap body = pinpoint::parallel::formOf(*d).toVariantMap();
            body.insert(QStringLiteral("ledgerWritten"), wrote);
            dump.push_back(dumpEntry(dir, hadLedger ? QStringLiteral("regraded") : QStringLiteral("graded"), body));
        }
        regrade.release(s);   // what it kept is written first; a sweep holds one at a time (Q-18)
    }

    // D7's check (DEC-172; run P case 7): for every session, the club baseline as of its day from the earlier
    // sessions' summaries, against the one from their ledgers (clubBaselineAsOf, today's freeze path).
    if (newEngine) {
        const pinpoint::analysis::FlightNorms flight = pinpoint::RuleData::installed() && pinpoint::RuleData::installed()->snapshot()->flightNorms
                                                           ? *pinpoint::RuleData::installed()->snapshot()->flightNorms
                                                           : pinpoint::analysis::FlightNorms{};
        for (const D7Session &me : d7) {
            std::vector<pinpoint::analysis::SummaryClubWindows> summaries;
            std::vector<pinpoint::analysis::ClubDistanceSession> ledgers;
            for (const D7Session &o : d7) {
                if (o.athleteKey != me.athleteKey) continue;
                summaries.push_back(pinpoint::analysis::SummaryClubWindows{ o.place, o.windows });
                ledgers.push_back(o.ledger);
            }
            const auto fromSummaries = pinpoint::analysis::clubBaselineFromSummaries(summaries, me.place.day);
            const auto fromLedgers   = pinpoint::analysis::clubBaselineAsOf(ledgers, me.place.day, flight);
            const QString a = baselineText(fromSummaries), b = baselineText(fromLedgers);
            if (a == b) std::printf("D7  %-44s baseline from summaries == from ledgers (%d club(s))\n", qPrintable(me.name), int(fromSummaries.size()));
            else {
                std::printf("D7  %-44s DIFFERS\n      summaries: %s\n      ledgers:   %s\n", qPrintable(me.name), qPrintable(a), qPrintable(b));
                ++failures;
            }
        }
    }

    if (!dumpPath.isEmpty()) {
        // By athlete then session folder: the order the dirs were named in is the caller's, not the data's.
        std::stable_sort(dump.begin(), dump.end(), [](const DumpEntry &a, const DumpEntry &b) {
            return a.athlete != b.athlete ? a.athlete < b.athlete : a.session < b.session;
        });
        QVariantList sessions;
        for (const DumpEntry &e : dump) sessions.append(e.body);
        const QVariantMap root{
            { QStringLiteral("tool"),        QStringLiteral("regrade_ledger --dump") },
            { QStringLiteral("dumpVersion"), 2 },
            { QStringLiteral("form"),        QStringLiteral("P") },
            { QStringLiteral("engine"),      engine },
            { QStringLiteral("content"),     parity::contentHashes(files) },
            { QStringLiteral("sessions"),    sessions },
        };
        QString why;
        if (!parity::writeFile(files, dumpPath, parity::toCanonicalJson(root), &why)) {
            std::fprintf(stderr, "regrade_ledger: could not write the dump %s (%s)\n", qPrintable(dumpPath), qPrintable(why));
            return 1;
        }
        std::printf("dump: %d session(s) -> %s\n", int(dump.size()), qPrintable(dumpPath));
    }
    return failures == 0 ? 0 : 1;
}
