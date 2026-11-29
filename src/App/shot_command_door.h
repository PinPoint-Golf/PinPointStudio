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

#pragma once

// ShotCommandDoor — HOW TODAY'S WRITERS OF A SHOT'S FACTS REACH THE SHOT'S COMMANDS (refactor step 3.4b-i;
// build/refactor/step-3/BRIEF.md §3.3, §4.3, §4.10, §4.12; information_model.md CLS-SHOT, CLS-SESSION, P10,
// DEC-94, DEC-103, DEC-187; D1: DEC-164). Application ring (src/App).
//
// The carousel's model (ShotListModel: the rating, note and declared club; the launch monitor board's club and
// exclusion), the launch monitor's late reading, the phone-clip filer's late part, the markup tool's truth and the
// diagnostics model's golfer commands (a shot's intent and label correction; the session's focus, miss, screen
// answers and intent run) still hold a FOLDER until step 4 (R-QML-1). Each FORWARDS to the Shot's or the Session's
// command through this door and writes nothing itself, so every fact has one writer (P10; DEC-94). The door is
// `app` (App implements it): it translates the folder at the edge through the current Athlete (App::sessionAt;
// DEC-90) and runs the command on the Session's own Shot, which is reachable only through its Session (P10).
//
// NOT REACHED (`reached` false; for setShotIntent / correctLabel the call answers false and `later.done` is not
// called): no athlete of the library holds the shot's session — a folder no athlete lists (a corpus folder the markup
// tool opened, an athlete this machine does not list) — or the session holds no such shot. A session belongs to its
// athlete whoever is current (J-67): the door finds it through whichever athlete's folder holds it, the Unassigned
// owner's included (a session captured with no golfer: information_model.md §5.11, DEC-198). Since step 5.1 the
// carousel, the phone-clip filer, re-analysis and capture keep NO path of their own for a session not reached (N1 is
// gone): they refuse the write and say so; since step 5.7d the markup tool too, for its reads as for its writes. (The LM
// board and the diagnostics model still keep theirs for a folder no athlete lists, or no door.)
//
// THE ROWS AND THE READERS (refactor step 3.4b-ii): the carousel's rows read a held shot's facts from its Shot
// (shotSummary, sessionShots — the Shot's summary, never a copy the view made), trash it through its Session
// (trashShot, EVT-03), and re-analysis reads it through the Shot's RecordingSource and writes back through the
// Shot (recordingSourceOf, applyAnalysis, EVT-02). Not reached: today's path, as above.
//
// The adapters take this header only (no Session, Shot or App code), so the many test and tool targets that
// compile them link nothing new.

// The commands' values (and, with them, WriteResult, StreamArrival, TruthView, LabelCorrection, AnalysisOutcome,
// PersistOptions and ShotSummary: the Shot's command vocabulary). No repository is named here: the door reaches the objects, never a repository (P11).
#include "../DomainModel/shot_command_values.h"    // LabelCorrectionNote, SaveLater, SessionIntentEdit
#include "../DomainModel/recording_source.h"       // RecordingSource (the readers: refactor step 3.4b-ii)
#include "../Vocabulary/Identity/identity.h"

#include <QDir>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <optional>

namespace pinpoint::lm { struct LaunchMonitorReading; }

namespace pinpoint {

// What a forwarded command did. `reached` false: no Session holds the shot, nothing was done (the caller keeps
// today's path). `reached` true: the command ran; `result` is its save's (a failed one emitted nothing).
struct ForwardResult {
    bool        reached = false;
    WriteResult result;
};

// One shot a Session holds, as a carousel row lists it (sessionShots): its ref, its folder (a property: the row's
// media and the swingDir it still carries until step 4) and the Shot's summary.
struct HeldShot {
    ShotRef     ref;
    QString     swingDir;
    ShotSummary summary;
};

// How a row asks for a Shot's summary (shotSummary).
enum class SummaryRead {
    KeptOnly,     // the summary the Shot keeps, if it has read one; else ok = false — nothing is read (a reviewed
                  // session's rows, made from the controller's own parallel parse of the same documents: #173)
    Kept,         // Shot::summary(): kept, else read once (after an edit)
    Again,        // Shot::rereadSummary(): read again (a refresh; the document is the truth)
    AgainCheap,   // the same, never parsing a whole document (a shot just captured: J5)
};

// A swing folder's session folder (its parent), as App::sessionAt takes it.
inline QString sessionFolderOf(const QString &swingFolder)
{
    return swingFolder.isEmpty() ? QString() : QDir::cleanPath(swingFolder + QStringLiteral("/.."));
}

class ShotCommandDoor
{
public:
    virtual ~ShotCommandDoor() = default;

    // The Shot's commands, for the shot `shot` of the session at `sessionFolder` (Shot::rate … setMarkupTruth).
    virtual ForwardResult rate(const QString &sessionFolder, const ShotRef &shot, int stars) = 0;
    virtual ForwardResult note(const QString &sessionFolder, const ShotRef &shot, const QString &text) = 0;
    virtual ForwardResult setDeclaredClub(const QString &sessionFolder, const ShotRef &shot, const QString &club) = 0;
    virtual ForwardResult correctClub(const QString &sessionFolder, const ShotRef &shot, const QString &club) = 0;
    virtual ForwardResult excludeReading(const QString &sessionFolder, const ShotRef &shot, bool excluded) = 0;
    // A reading into its Shot (Shot::completeCapture): a late part, or with `ifNoDocument` the first document of a shot
    // capture wrote none for (the device-only Recording, EVT-01; #396 step 92).
    virtual ForwardResult completeCapture(const QString &sessionFolder, const ShotRef &shot,
                                          const lm::LaunchMonitorReading &reading, const QJsonObject &followedClub,
                                          bool *clubReplaced, const DeviceOnlyMeta *ifNoDocument = nullptr) = 0;
    // The same for a caller that names the shot by its ShotRef alone (the launch monitor: #396 step 92): its Session is
    // found by the ref's SessionId, through whichever library athlete holds it (J-67). No folder is named.
    virtual ForwardResult completeCapture(const ShotRef &shot, const lm::LaunchMonitorReading &reading,
                                          const QJsonObject &followedClub, bool *clubReplaced,
                                          const DeviceOnlyMeta *ifNoDocument = nullptr) = 0;
    virtual ForwardResult completeCapture(const QString &sessionFolder, const ShotRef &shot,
                                          const StreamArrival &arrival, bool firstIfNone = false) = 0;
    // A phone clip's bytes into its Shot's folder (Shot::storeClip, FILE-SHOT-06; #379 step 15): the filer writes
    // nothing itself. `fileName` is the clip's name in the folder.
    virtual ForwardResult storeClip(const QString &sessionFolder, const ShotRef &shot, const QString &fileName,
                                    const QByteArray &bytes) = 0;
    virtual ForwardResult setMarkupTruth(const QString &sessionFolder, const ShotRef &shot, TruthView view,
                                         const QJsonObject &truth) = 0;
    // The markup truth as the Shot reads it now (Shot::markupTruth; refactor 5.7d). nullopt: not reached.
    virtual std::optional<QJsonObject> markupTruth(const QString &sessionFolder, const ShotRef &shot, TruthView view) = 0;
    // True: the Shot took it; its save is made as `later` says and `later.done` is called once it has landed.
    virtual bool setShotIntent(const QString &sessionFolder, const ShotRef &shot, const QString &intent,
                               bool keepEmpty, const SaveLater &later) = 0;
    virtual bool correctLabel(const QString &sessionFolder, const ShotRef &shot,
                              const QVector<LabelCorrection> &corrections, const LabelCorrectionNote &note,
                              bool keepEmpty, const SaveLater &later) = 0;

    // The tuning log's "flag" line for a shot of the session (Athlete::flagForTuning; no event): the session's Athlete
    // appends it, so the log has one writer (review 1 of 3.4b-i).
    virtual ForwardResult flagForTuning(const QString &sessionFolder, const ShotRef &shot,
                                        const TuningFlagNote &note) = 0;

    // ── The rows and the readers (refactor step 3.4b-ii) ─────────────────────────────────────────────────────
    // The Shot's summary, read as `how` says. nullopt: not reached (N1).
    virtual std::optional<ShotSummary> shotSummary(const QString &sessionFolder, const ShotRef &shot,
                                                   SummaryRead how) = 0;
    // Every shot of the session at `sessionFolder` whose summary reads, by swing number, each summary read again
    // (the carousel's session load: the document is the truth). nullopt: no Session holds the folder (N1).
    virtual std::optional<QVector<HeldShot>> sessionShots(const QString &sessionFolder) = 0;
    // The carousel's delete: Session::trashShot (EVT-03; its number never reissued). `where`: where it went.
    virtual ForwardResult trashShot(const QString &sessionFolder, const ShotRef &shot, QString *where) = 0;
    // Re-analysis's read (the Shot's RecordingSource) and its write-back (Shot::applyAnalysis, EVT-02). Whether
    // the shot is launch-monitor-only is NOT asked here: that is the document's classification
    // (RecordingRepository::isDeviceOnly, R-REC-8), which a rescued camera shot changes (review 1: CN-1).
    virtual std::optional<RecordingSource> recordingSourceOf(const QString &sessionFolder, const ShotRef &shot) = 0;
    virtual ForwardResult applyAnalysis(const QString &sessionFolder, const ShotRef &shot,
                                        const AnalysisOutcome &outcome, const PersistOptions &options) = 0;
    // THE EDGE (DEC-90) for a caller that still holds a swing folder: its Shot's ref, through the Session that holds it
    // (Session::shotAtFolder). Null: not reached. GUI thread.
    virtual ShotRef shotOfFolder(const QString &swingFolder) = 0;
    // Whether the shot's DOCUMENT says the launch monitor alone recorded it (Shot::documentIsDeviceOnly, R-REC-8; review
    // 1 of 3.4b-ii: CN-1, a rescued camera shot is device-only by its document). nullopt: not reached.
    virtual std::optional<bool> isDeviceOnly(const QString &sessionFolder, const ShotRef &shot) = 0;

    // The Session's commands for its intent (Session::setSessionIntent, setIntentRun).
    virtual ForwardResult setSessionIntent(const QString &sessionFolder, const SessionIntentEdit &edit,
                                           const SessionInput &held) = 0;
    virtual ForwardResult setIntentRun(const QString &sessionFolder, const QVector<IntentRun> &runs,
                                       const SessionInput &held) = 0;
};

} // namespace pinpoint
