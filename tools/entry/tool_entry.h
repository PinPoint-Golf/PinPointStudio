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

// THE TOOLS' ONE ENTRY TO THE LIBRARY (the shot-ownership plan's phase 3; R-REC-1: tools reach a shot's, a session's and
// an athlete's files only through Athlete, Session and Shot, opening the library through one shared entry).
//
// A tool hands it a folder and gets back the owning object, as owner_harness.h did for the diagnostics tools: an Athlete
// over the session's athlete folder (its athlete.json's record when it has one; for a folder of several golfers' sessions
// with no athlete.json, the corpus, the golfer athletes.json beside the session names; else an athlete of the folder's
// name), then Athlete::sessionAt, then the Session's Shot (Session::shotAtFolder). Every read and write after that is the
// object's own: Shot::documentText, Shot::applyAnalysis, Shot::completeCapture, Shot::setMarkupTruth, ….
//
// Its .cpp is the tools' ONE composition root (the owner, 29 Nov 2026), named in architecture_lint_test's A13 beside
// Gui/main.cpp: it constructs the stores and does nothing else. This header names no store type.
//
//   READ (the default): the stores refuse EVERY write (SessionStore::ToolAccess, the swing door's read-only switch), the
//     report's split on first open included, and diagnostics, when asked for, run in memory and write nothing. So a tool
//     pointed at the corpus or the library writes nothing there, a lock file included.
//   WRITE: the objects' commands write, each through its owner, under the session's lock.
//   Either way a session whose file says it is IN PROGRESS is not opened (D11: DEC-158), for reads and writes alike,
//     unless allowInProgress (--allow-in-progress, for a session a crash left marked).
//
// Only a swing_NNNN folder inside a session folder is a shot; anything else is refused, and *why says so.
//
// A tool's own inputs and outputs are through files() (src/DomainModel/tool_files_port.h, made over src/Stores/tool_files.h).

#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

namespace pinpoint {
class Athlete;
class RuleData;
class Session;
class Shot;
class ToolFilesPort;
}

namespace pinpoint::tools {

struct ToolEntryOptions {
    bool write           = false;   // false: the tool reads only, and every store refuses every write
    bool allowInProgress = false;   // --allow-in-progress: open a session a crash left marked in progress
    bool normFiles       = false;   // install the norm slot's file factory (no RuleData: swinglab_run's analysis; step 7.1)
    bool ruleData        = false;   // install this process's RuleData (the packs and norms, PINPOINT_CORE_*): the tools
                                    // that grade or diagnose
    // Each session's diagnostics owner (SessionDiagnostics), attached when the session is opened: None, or the parallel
    // run's doors (pinpoint::parallel::doors: in memory, ParseNoWrite), run synchronously. `persist` (WRITE only): the
    // owner writes what it keeps (diagnostics.json, work_ons.json, club_baseline.json), as the app does.
    // App (post_shot_bench, WRITE only): the app's own doors (appDiagnosticsDoors: persisting, on the entry's work pool,
    // asynchronous), as main.cpp makes them.
    enum class Diagnostics { None, InMemory, Persist, App };
    Diagnostics         diagnostics = Diagnostics::None;
    bool                rebuild     = false;   // every shot fired again, the session's kept rows and options not read
    bool                freshAthleteLevel = false;   // the athlete level reads none of its stored themes (athlete_dump --fresh)
    bool                writeSummary = false;  // the owner's session summary (work_ons.json) kept (Persist only)
    std::optional<bool> withSigma;             // the measurement-uncertainty switches; unset: tuned
    std::optional<bool> softTier;
    // A SWEPT RUN JUDGED IN MEMORY (diag_uncertainty_report --run; with Diagnostics::InMemory only): every shot is fired
    // with the analysis the sweep made of it (<run>/<session>__<swing>/result.json) in place of its stored one, and a shot
    // the sweep did not reach is not read. The library is only read, as under every read mode.
    QString             analysisRun;
    // WHOSE A SESSION IS (regrade_ledger, athlete_dump): `requireKnownAthlete` refuses a session whose athlete neither
    // its athlete folder's athlete.json, the golfer list athletes.json beside it, nor `athletesIni` (a COPY of the app's
    // settings, the last fallback for an unmigrated library) names, so no golfer is pooled into another's baseline (3.10
    // review B1); without it, an athlete of the folder's own name holds it (owner_harness.h's rule).
    bool    requireKnownAthlete      = false;
    QString athletesIni;
    // A corpus golfer's session (athletes.json, no athlete.json) freezes no club baseline (SessionStore::ToolAccess).
    bool    closeGolferListBaselines = false;
};

class ToolEntry
{
public:
    explicit ToolEntry(ToolEntryOptions options = {});
    ~ToolEntry();
    ToolEntry(const ToolEntry &) = delete;
    ToolEntry &operator=(const ToolEntry &) = delete;

    const ToolEntryOptions &options() const;

    // The Session of a session folder, its Athlete made or found. Null, *why set, when it is not a session folder, is in
    // progress (not allowed), or no Athlete can hold it.
    Session *session(const QString &sessionFolder, QString *why = nullptr);
    // The Shot of a swing folder (swing_NNNN in a session folder), its Session opened. Null, *why set, otherwise.
    Shot *shot(const QString &swingFolder, QString *why = nullptr);

    // THE SESSIONS UNDER A FOLDER, for a tool pointed at a root: the folder itself when it is a session folder; else the
    // sessions of the athlete folder it is (the corpus's swings/ included); else, for a library root, every athlete
    // folder's. In progress ones are left out (and named in *skipped). Sorted by folder.
    QList<Session *> sessionsUnder(const QString &folder, QStringList *skipped = nullptr);

    // A NEW ATHLETE IN A SCRATCH LIBRARY (post_shot_bench; WRITE only): its folder `<library>/<folderName>` made (refused in
    // a swing folder), the athlete held here with the entry's doors. Null, *why set, when not writing or the folder cannot
    // be made.
    Athlete *newAthlete(const QString &library, const QString &folderName, const QString &athleteId, const QString &name,
                        QString *why = nullptr);

    // THE ATHLETE OF AN ATHLETE FOLDER AS ITS SESSIONS' OWN FILES NAME IT (athlete_dump; refactor 5.3c, REVIEW-5.3 R2):
    // the id each session folder's session.json names (read through the session store), else, when none has a session file,
    // an id of the folder's name; a name-only record (no cohort, as athlete_dump has always graded); its caches (tendencies,
    // themes) through the athlete cache repository; the entry's doors. Made once. Null, *why set, when the session files
    // name more than one athlete. `from`: "session.json" or "the folder's name (no session file)".
    Athlete *athleteOfFolder(const QString &athleteDir, QString *from = nullptr, QString *why = nullptr);
    // The athletes athleteOfFolder made (the catch-up's callables), and one by id.
    QList<Athlete *> madeAthletes() const;

    // The athlete that holds a session (the one session() opened it under).
    Athlete *athleteOf(const Session *session) const;
    // Where the athlete came from, for a tool's report: "athlete.json", "athletes.json", "ini" or "folder".
    QString athleteSource(const Session *session) const;
    // For a golfer the corpus's athletes.json names: the other ids its swings may record (the same golfer).
    QStringList athleteAliases(const Session *session) const;

    // THE TOOL'S OWN FILES (src/DomainModel/tool_files_port.h): its inputs, its outputs, the --out guard. A tool does no
    // file I/O itself (the owner, 29 Nov 2026).
    const ToolFilesPort &files() const;

    // The process's RuleData (ToolEntryOptions::ruleData), else null.
    RuleData *ruleData() const;

    // Every diagnostics job asked so far run and landed (diagnostics run synchronously; this pumps what is posted).
    void settle();
    // A Session let go: its Athlete drops it (what its diagnostics kept is written first when persisting).
    void release(Session *session);
    // Every session this entry holds let go (what a long-lived tool does after each request: pps_swingdoc), and how many
    // it holds now.
    void releaseAll();
    int  heldSessions() const;

private:
    QList<Session *> sessionsUnderLevel(const QString &folder, QStringList *skipped, int depth);
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace pinpoint::tools
