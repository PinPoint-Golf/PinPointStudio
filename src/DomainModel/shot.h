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

// Shot — one shot, ITS OWN OBJECT, a child of its Session (refactor step 3.4a; build/refactor/step-3/BRIEF.md
// §4.3; governance/artefacts/information_model.md OBJ-SHOT, CLS-SHOT, LC-SHOT, CLS-SHOT-DIAG; P10, DEC-95,
// DEC-141, DEC-142).
//
//   ref()              its ShotRef (ID-SHOT): its session's id and its swing number. Never a folder
//   kind()             captured or device-only; never changes (CLS-SHOT). Given by Session::addShot; for a shot
//                      the session lists from disk, read ONCE from its document when first asked
//                      (RecordingRepository::isDeviceOnly — the one classification, R-REC-8)
//   summary()          the small summary a carousel row shows (ShotSummary, recording_repository.h): read from
//                      its document through its repository (RecordingRepository::readSummary, the cheap read)
//                      when first asked, then kept, and updated by its own commands' saves (refactor step
//                      3.4b-ii). rereadSummary() reads it again (the carousel's session load and refresh: the
//                      document is the truth, as the carousel has always read it). A read that finds no
//                      document is not kept, so a shot whose document capture is still writing is read again
//   diagnostics()      ShotDiagnostics: a read-only view of its findings and derived data, as its Session's
//                      SessionDiagnostics keeps them (refactor 4-b); no value before they land ("-", never a zero: DEC-96)
//   measurements()     its MEASUREMENTS, the one source-tagged set (OBJ-MEASUREMENT, R-INS-1, R-INS-2; refactor 6.1a):
//                      every reading (the launch monitor's, HackMotion's) and every derived measurement, each with its
//                      source and kind, read through its repository (RecordingRepository::readMeasurements: the analysis
//                      without its tracks) when first asked, then kept — scalars only, never the document — and read
//                      again after a late part or a re-analysis it saved (EVT-22, EVT-02) and with every summary re-read
//                      (the document is the truth). Readers filter it by source and kind; which source wins for a metric
//                      is the one precedence rule's (measurement_precedence.h)
//   recordingSource()  a RecordingSource (recording_source.h): how any thread reads this shot's Recording
//   folder()           its folder, as a property only (its media; a row's swingDir until step 4)
//
// OBTAINABLE ONLY FROM ITS SESSION (P10): its constructor is private and Session is its one friend;
// Session::shot(ref) and Session::shots() hand out the instance the session holds. It is removed by
// Session::trashShot, which deletes it LATER (deleteLater), so a view still bound to it never touches freed
// memory.
//
// "HOLDS ITS RECORDING" (CLS-SHOT) READS AS "OWNS AND REACHES", NOT "KEEPS IN MEMORY" (BRIEF §4.3, J-4): the
// Shot never keeps the parsed swing document (28–33 MB); it reads through its repository when asked.
//
// ITS COMMANDS FOR ITS OWN FACTS (refactor step 3.4b-i; CLS-SHOT; DEC-94, DEC-103, DEC-187; P10):
//   rate(stars), note(text)      the review's rating and note; EVT-25 (GU-15): every view shows them, and no derived
//                                fact reads them, so nothing is recomputed
//   setDeclaredClub(club)        the review's declared club (the popover's pick)          EVT-21
//   correctClub(club)            the launch monitor board's club for the shot ("" = none)  EVT-04
//   excludeReading(excluded)     the board leaves the shot's reading out of its figures    EVT-05
//   correctLabel(list, note)     the shot's label corrections, whole (FILE-SHOT-02)        EVT-06
//                                (its Athlete appends `note` to the tuning log on it: DEC-43)
//   setShotIntent(intent)        the shot intent ("" = none)                               EVT-07
//   completeCapture(part)        a late part: a launch monitor reading (and follow-club), or a phone clip's
//                                stream (R-REC-2)                                         EVT-22
//                                …or, for a reading into a shot capture wrote no document for, and only when the
//                                caller says so (its DeviceOnlyMeta), the shot's first document: the device-only
//                                Recording (R-REC-1, R-REC-8; #396 step 92), announced by its Session  EVT-01
//   recordMedia(media, later)    THE FIRST WRITE, its first half (#379 step 15; R-REC-1): the shot's video, raw-frame
//                                and ball-baseline sidecars and thumbnail, through the video writer, on capture's worker
//   recordFirstDocument(doc, …)  …and its second half: the first document — the sensor streams, the ball tracks and the
//                                video's entries, each from its own writer, then the header with its rig block, the
//                                integrity blocks and the analysis — on capture's worker; announced by its Session  EVT-01
//   storeClip(name, bytes)       a phone clip's bytes into its folder (FILE-SHOT-06); no event
//   completeCapture(arrival, first)  …and the clip's arrival: a late part (EVT-22), or, for a shot with no document yet
//                                and when the caller says so, its first document (the Shot's own facts) with the clip
//                                recorded on it, announced by its Session                 EVT-01
//   setMarkupTruth(view, json)   the video markup's ground truth (FILE-SHOT-12); no event (DEC-187: IM-S3-9);
//                                markupTruth(view) reads it back, kept nowhere (refactor 5.7d)
//   applyAnalysis(outcome)       re-analysis's write-back: the analysis and both integrity verdicts a pass
//                                reached, or (no analysis) a launch-monitor-only shot's rows derived again
//                                (refactor step 3.4b-ii; DEC-103)                          EVT-02
// EACH SAVES THROUGH RecordingRepository BY ITS ShotRef — every write there takes the session's lock for that one
// write (step 2.8b) — THEN EMITS ITS EVENT ONCE, on this thread, carrying only the ShotRef (DEC-69, DEC-103). An
// event says the fact CHANGED: a save that changed nothing (WriteResult Unchanged: the value was already so)
// emits nothing. A FAILED SAVE EMITS NOTHING; its WriteResult goes back to the caller and the app log says which
// command failed and why. The caller shows it to the golfer (DEC-126): the diagnostics panel's write notice; from step
// 3.7-a the carousel's and the launch monitor's notices (their saveFailed, posted by main.cpp); the clip filer still
// logs only (information_model.md §11). A save is made now, on this thread, unless
// the caller names its worker (SaveLater: setShotIntent and correctLabel, the diagnostics panel's, whose save is
// made off the GUI thread today; D25, DEC-183). Its Session hears every event (P10), and its SessionDiagnostics
// re-asks the shot on each (step 3.5-i).
// THE SUMMARY FOLLOWS THE SAVES: a rating, note, declared club, club correction or exclusion saved updates the kept
// summary's field (nothing is read again); a late part or a re-analysis saved marks it to be read again on the next
// summary() (their write changes what the summary block holds). A failed save changes nothing in it.
// ITS FINDINGS (step 3.5-i): fired by its Session's SessionDiagnostics, which keeps them (DEC-135); the Shot holds its
// latest ask number (latestAsk). ShotDiagnostics, the view, reads what the owner keeps (refactor 4-b).
//
// Domain model ring (src/DomainModel): names no store type.

#include "athlete.h"            // ShotDoors
#include "recording_repository.h"   // WriteResult, StreamArrival, TruthView, LabelCorrection
#include "shot_command_values.h"    // LabelCorrectionNote, SaveLater
#include "recording_source.h"   // RecordingSource (its own header: the analysis services take it alone)
#include "recording_reader.h"   // SwingPhaseGrid, PhaseGridConfig, SidecarPolicy (phaseGrid)
#include "../Vocabulary/Identity/identity.h"
#include "../Vocabulary/Recording/recording.h"   // recording::ShotKind

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>
#include <atomic>
#include <memory>
#include <optional>

namespace pinpoint {

class Session;

// ShotDiagnostics (OBJ-SHOT-DIAG, CLS-SHOT-DIAG): a read-only view of the shot's findings and derived data,
// reached through the Shot; owns and caches nothing (refactor 4-b). It names its Session's SessionDiagnostics (the
// owner, DEC-135) and the shot's swing number, and every read goes to what the owner keeps NOW: a value taken from it
// lives only as long as the caller's statement. Before the owner has kept a result for the shot (or with no owner: a
// session nothing judges) it has no value, and a view shows "-" for it, never a zero (DEC-96).
//
// THE READS ARE DEFINED WITH THE OWNER (session_diagnostics.cpp), so only a target that links the owner can call them;
// `attached()` is inline, for the ones that do not.
class SessionDiagnostics;
namespace analysis { struct ShotFactors; struct ShotRecord; struct ShotOutcomePack; }

class ShotDiagnostics
{
public:
    ShotDiagnostics() = default;
    ShotDiagnostics(const SessionDiagnostics *owner, int swingNumber) : m_owner(owner), m_swing(swingNumber) {}

    bool attached() const { return m_owner != nullptr; }   // its Session has a diagnostics owner
    bool fired() const;                                    // the owner keeps findings for the shot
    bool hasLaunchMonitor() const;                         // …and they were read off a launch-monitor reading
    // Its findings as fired (the launch monitor's readings among them: carry, in yards); null before they fire.
    const analysis::ShotRecord  *findings() const;
    // Its derived data's three factors (strike · direction · flight); null until its layer 3 is computed.
    const analysis::ShotFactors *factors() const;
    // The outcome pack the factors' words come from (the owner's snapshot's); null with no owner.
    const analysis::ShotOutcomePack *outcomePack() const;

private:
    const SessionDiagnostics *m_owner = nullptr;
    int                       m_swing = 0;
};

class Shot : public QObject
{
    Q_OBJECT
public:
    ShotRef               ref() const { return m_ref; }
    int                   swingNumber() const { return m_ref.swingNumber(); }
    recording::ShotKind   kind() const;
    // The DOCUMENT's classification as it stands now (RecordingRepository::isDeviceOnly, R-REC-8), read afresh: unlike
    // kind(), a camera shot the launch monitor then filled (the rescue) reads device-only here (re-analysis's question).
    bool                  documentIsDeviceOnly() const;
    // The row's summary (above): read once when first asked, else as kept; rereadSummary() reads it again.
    const ShotSummary    &summary();
    const ShotSummary    &rereadSummary(bool parseIfUnindexed = true);   // RecordingRepository::readSummary's flag
    bool                  summaryKept() const { return m_summaryRead; }   // a read summary is kept (no read needed)
    ShotDiagnostics       diagnostics() const;   // a view over its Session's owner, made on each call (4-b)
    // Its measurements (above): read once when first asked (a read that finds none is not kept), then kept.
    const analysis::MeasurementSet &measurements();
    RecordingSource       recordingSource() const { return RecordingSource(m_ref, m_doors.reader); }
    // Its folder, AS A PROPERTY (its media; the swingDir a carousel row still carries until step 4), through its
    // repository (RecordingRepository::swingFolder); "" when its session is not open. Never its key (CLS-SHOT).
    QString               folder() const { return m_doors.recordings ? m_doors.recordings->swingFolder(m_ref) : QString(); }

    // ── The commands for its own facts (refactor step 3.4b-i; above) ─────────────────────────────────────
    WriteResult rate(int stars);                        // 0–5, clamped by the repository
    WriteResult note(const QString &text);
    WriteResult setDeclaredClub(const QString &club);   // EVT-21
    WriteResult correctClub(const QString &club);       // EVT-04; "" restores the default
    WriteResult excludeReading(bool excluded);          // EVT-05
    // EVT-07. `keepEmpty`: a cleared intent is written as an explicit empty value while diagnostics.json's
    // older copy still holds an answer for the shot (step 2.5's J-33; ReviewEdit::keepEmptyGolferInput).
    WriteResult setShotIntent(const QString &intent, bool keepEmpty = false);
    void        setShotIntent(const QString &intent, bool keepEmpty, const SaveLater &later);
    // EVT-06. `corrections` is the shot's whole list after the correction (empty = none); `note` the correction
    // just made, for the tuning log; `keepEmpty` as setShotIntent's.
    WriteResult correctLabel(const QVector<LabelCorrection> &corrections, const LabelCorrectionNote &note,
                             bool keepEmpty = false);
    void        correctLabel(const QVector<LabelCorrection> &corrections, const LabelCorrectionNote &note,
                             bool keepEmpty, const SaveLater &later);
    // EVT-22, on a late part (R-REC-2). The reading's `followedClub` and `clubReplaced` as
    // RecordingRepository::completeCapture's (follow-club, DEC-82).
    // A SHOT WITH NO DOCUMENT (#396 step 92): capture wrote none (a camera-less shot, a failed one) or the shot was added
    // for the reading alone (the standalone shot). With `ifNoDocument` the reading is then the shot's whole Recording:
    // the device-only document is written through RecordingRepository::create (R-REC-8) — `ifNoDocument` the reading's
    // wall clock; the Shot adds its kind (standalone when it was added device-only), its golfer (its Session's athlete:
    // name, id and handedness) and its club and session type as they were at its trigger (ShotTriggerFacts; the club
    // the device named, `followedClub`, when follow-club names one: the reading's own fact) — and its Session announces it (EVT-01, once), not EVT-22. Without it, a shot with no
    // document refuses the reading (NoDocument), as before: a late part is never a first document by accident. The
    // caller holds a reading until capture's own write has landed or failed (the launch monitor's pairing), and the
    // repository's create refuses a shot that already has a document (R-REC-1), so a first document is never written
    // twice, whatever the order its parts arrive in.
    WriteResult completeCapture(const lm::LaunchMonitorReading &reading, const QJsonObject &followedClub = {},
                                bool *clubReplaced = nullptr, const DeviceOnlyMeta *ifNoDocument = nullptr);
    // A phone clip's arrival (R-REC-2(b)): a late part (EVT-22). With `firstIfNone`, a shot with no document yet (capture
    // saved nothing for it: the phone-only shot) gets its first document from its own facts — its golfer and handedness,
    // its club and session type as at its trigger, the rig as at its trigger — with the arrival recorded on it, and its
    // Session announces it (EVT-01, once), not EVT-22. Without it a shot with no document refuses it (NoDocument).
    WriteResult completeCapture(const StreamArrival &arrival, bool firstIfNone = false);
    // A phone clip's bytes (FILE-SHOT-06), written as `fileName` into the shot's folder, atomically; a file already
    // there is refused. No event: the arrival above records it.
    WriteResult storeClip(const QString &fileName, const QByteArray &bytes);

    // ── THE FIRST WRITE (#379 step 15; R-REC-1): capture hands its Shot what it captured, and the Shot writes it ─────
    // Two halves, each on `later.pool` (capture's worker: the 28–33 MB document never on the GUI thread) and delivered
    // back on this thread: recordMedia (the shot's media files, no event), then — capture's join deciding, on this
    // thread, whether the shot has anything to keep — recordFirstDocument (the document; EVT-01 when it lands).
    // THE WORKER HOLDS NO Shot: it reaches the shot's data through the repository by the ShotRef, and the window and
    // the job capture lent it (capture keeps them alive until the write is delivered, or waited for). A Shot deleted
    // while its worker runs emits nothing; `later.done` is still called, on this thread.
    // DELIVERY, ONCE: from the queued post the worker makes when it is done, or sooner from settleCapture() (a caller
    // on this thread that must have it now: End anyway), whichever comes first; the other finds nothing to do.
    // waitForCapture() waits for the write without delivering it (a teardown: the delivery is left to the event loop,
    // and a document that landed is announced then, or at the next load), and hands back what it did.
    void recordMedia(const CapturedMedia &media, const WriteLater<MediaWritten> &later);
    void recordFirstDocument(const FirstDocument &document, const PersistOptions &options,
                             const WriteLater<DocumentWritten> &later);
    void settleCapture();
    bool waitForCapture(MediaWritten *media = nullptr, DocumentWritten *document = nullptr);
    bool captureInFlight() const;   // a half of the first write whose worker has not finished yet
    // A WRITE OUT (the shot-ownership plan's phase 5: its Session is not moved under one): the first write not delivered
    // yet, a review edit saved on a worker (SaveLater) not landed yet, or a cache its keeper is writing on a worker now.
    // Its other writes (a truth, a review edit in line) run on this thread, so none is out while the Session acts here.
    bool hasWriteOut() const;
    CaptureWait captureWait() const;   // the half last started, waitable after this Shot is gone (CaptureWait)
    // The markup truth (FILE-SHOT-12), written whole; no event (DEC-187: IM-S3-9).
    // `rule`: when an existing truth may be replaced, checked by the store under the session's lock in the same write
    // (TruthReplaceRule); `keptExisting` set when the rule kept the one there.
    WriteResult setMarkupTruth(TruthView view, const QJsonObject &truth, const TruthReplaceRule &rule = {},
                               bool *keptExisting = nullptr);
    // …and read back through the same repository, as it is stored NOW (OBJ-MARKUP-TRUTH: the Shot its one reader and
    // its one writer; refactor 5.7d). Nothing is kept: the truth has no event, so a truth written by any path is seen
    // at the next read. {} when there is none.
    QJsonObject markupTruth(TruthView view) const;
    // THE DOCUMENT AS ITS PLAIN TREE, AS TEXT (FILE-SHOT-01; the shot-ownership plan's phase 3): compact JSON, the int /
    // double distinction the file holds kept (RecordingReader::documentText). What a tool or pp_swingdoc.py reads of the
    // shot's document: they read it only through its Shot. Read only, nothing kept. Empty, *error set, on no document.
    QByteArray  documentText(QString *error = nullptr) const;
    // Its document's stamp now (size and mtime; RecordingReader::documentStamp): what a tool compares to tell a rewrite.
    // Read only. exists false when there is no document (or no reader).
    DocumentStamp documentStamp() const;
    // A STREAM'S MEDIA FILE, READ-ONLY, FOR THE PYTHON TOOLS ONLY (pps_swingdoc; the owner, 29 Nov 2026: Q7 — not a
    // precedent for the app, which reaches media through the store; A13 fails on any other caller): `stream` one of its
    // own streams, by camera (alias) or view (perspectiveName); `part` its video, raw sidecar or ball baseline, or the
    // thumbnail (RecordingReader::mediaPath). Empty, *error set, otherwise.
    QString     mediaPath(const QString &stream, MediaPart part, QString *error = nullptr) const;
    // ITS PHASE GRID (FILE-SHOT-07), through its reader (RecordingReader::phaseGrid), for a tool: the Python tools read the
    // grid only through pp_swingdoc (the owner, 29 Nov 2026: Q8). nullopt when the reader has no phase-grid door. Under
    // ParseAndWrite a grid the read had to parse is kept by this Shot (cacheKeeper's write), in line.
    std::optional<analysis::SwingPhaseGrid> phaseGrid(const analysis::PhaseGridConfig &config = {},
                                                      SidecarPolicy policy = SidecarPolicy::ParseNoWrite) const;
    // The same read, for a job OFF this Shot's thread (the model browser's swing on screen: diagnosticmodel/
    // shot_grid_door.h): values only (its reader, its repository and its ShotRef; no Shot is held), ParseAndWrite, the
    // grid it rebuilds kept as phaseGrid's is. Safe from any thread; nullopt when the session has closed since.
    using GridRead = std::function<std::optional<analysis::SwingPhaseGrid>(const analysis::PhaseGridConfig &config)>;
    GridRead phaseGridReader() const;
    // ITS CACHES ARE ITS OWN (FILE-SHOT-07, FILE-SHOT-09; the shot-ownership plan's phase 5, item 1): no reader writes a
    // sidecar. A read that rebuilt one hands it back (ShotCaches), and this Shot keeps it through its repository
    // (RecordingRepository::writeShotCaches: under the session's lock, outside the archive window, only while the document
    // is still the one the caches were built from). summary()/rereadSummary() and phaseGrid() keep theirs in line, ON
    // THIS THREAD WITH NO WAIT: the session's lock is tried once, and with another writer holding it nothing is kept (the
    // next read keeps it), so a cache never stalls the GUI thread. A job that reads this shot on a worker (a firing read,
    // the summary's day readings, the review load's index, phaseGridReader) is handed cacheKeeper(), values only (its
    // repository and its ShotRef; no Shot is held), whose keep may wait briefly there. Empty with no repository.
    ShotCacheKeeper cacheKeeper() const;

    // ITS WRITES IN ITS SESSION'S ARCHIVE AND RESTORE (FILE-SHOT-10, FILE-SHOT-02; the shot-ownership plan's phase 5): the
    // stub, the conversion before it and the review a restore merges, as commands its Session collects on this thread
    // (Session::archiveJob, restoreJob) for the archiver to run on its worker, inside its own hold of the session's lock.
    // Values only (this ShotRef; no Shot is held), so the job is safe whatever becomes of this Shot meanwhile.
    ShotArchiveCommands archiveCommands() const;
    // The archive landed (Session::archiveLanded): the document is a stub now (or kept whole), so its summary and
    // measurements are read again when next asked. No event: an archive changes no fact of the shot.
    void archiveLanded();
    // THE RESTORE ANNOUNCES WHAT IT CHANGED (the owner, phase 5): the review facts that raise an event when changed — as
    // the document was archived (archiveLanded), or, for a session archived before this run, as its stub reads when the
    // restore is asked (beginRestore) — kept up to date by this Shot's own edits until the landing (they raise their own
    // events, before, during or after the copy-back), and compared with its document as the restore left it
    // (restoreLanded): a club merged from an edit made by anything else — on the stub by another computer, say — raises
    // EVT-21, as setDeclaredClub would; the board's correction EVT-04 and its exclusion EVT-05 likewise. Each change is
    // announced exactly once. `ok`: the restore completed (else the facts as the document now reads are kept for the next).
    void beginRestore();
    void restoreLanded(bool ok);
    // EVT-02 (refactor step 3.4b-ii; DEC-103): re-analysis's write-back through RecordingRepository::writeAnalysis —
    // the pass's analysis and verdicts (a verdict it could not reach withdrawn), or with no analysis a
    // launch-monitor-only shot's rows derived again; the repository's empty-document guard and `options` (Save pose
    // keypoints) as before. Made on the caller's thread (the GUI thread in the app, as the write-back always was).
    // A dry run (PersistOptions::dryRun) writes nothing and raises no event: its Written means "would be".
    WriteResult applyAnalysis(const AnalysisOutcome &outcome, const PersistOptions &options = {});

    // ITS ASK NUMBER (refactor step 3.5-i; BRIEF.md §4.4 step 3): each ask of its findings or derived data takes the
    // next number of the one process-wide counter (nextWorkNumber, src/Core/work_pool.h) and records it here as the
    // Shot's LATEST; a result is kept only when its number is exactly this. Recorded by its Session's
    // SessionDiagnostics, which assembles the job (it holds the snapshot and the doors); 0 = never asked.
    quint64 latestAsk() const { return m_latestAsk; }
    void    recordAsk(quint64 number) { m_latestAsk = number; }

    // The label correction this Shot last saved: what its Athlete appends to the tuning log on EVT-06 (DEC-43).
    const LabelCorrectionNote &lastLabelCorrection() const { return m_lastCorrection; }

signals:
    void declaredClubChanged(const pinpoint::ShotRef &shot);   // EVT-21 ShotDeclaredClubChanged
    void clubCorrected(const pinpoint::ShotRef &shot);         // EVT-04 ShotClubCorrected
    void readingExcluded(const pinpoint::ShotRef &shot);       // EVT-05 ShotReadingExcluded
    void labelCorrected(const pinpoint::ShotRef &shot);        // EVT-06 LabelCorrected
    void shotIntentChanged(const pinpoint::ShotRef &shot);     // EVT-07 ShotIntentChanged
    void captureCompleted(const pinpoint::ShotRef &shot);      // EVT-22 ShotCaptureCompleted
    void reanalysed(const pinpoint::ShotRef &shot);            // EVT-02 ShotReanalysed
    void reviewed(const pinpoint::ShotRef &shot);              // EVT-25 ShotReviewed: a rating or a note saved (GU-15)

private:
    friend class Session;   // P10: made, held and removed by its Session only
    // `kind` known (addShot) or not (a shot listed from disk: read from its document when first asked).
    Shot(const ShotRef &ref, std::optional<recording::ShotKind> kind, const ShotDoors &doors, Session *parent);

    // Keeps the caches a read on this thread rebuilt: one try at the session's lock, never a wait (cacheKeeper's header).
    void keepNow(const ShotCaches &caches) const;
    // The restore's facts (archiveLanded, beginRestore, restoreLanded; phase 5): those of the document as archived, and this
    // Shot's own review edits since (announced by their own events), so a restore announces only what it merged.
    static ShotRestoreMark          factsOf(const ShotSummary &summary);
    void                            noteOwnReviewEdit(const ReviewEdit &edit);
    std::optional<ShotRestoreMark>  m_archivedFacts;

    enum class Event { None, DeclaredClub, ClubCorrected, ReadingExcluded, LabelCorrected, ShotIntent,
                       CaptureCompleted, Reanalysed, Reviewed };
    // A save's result: logged when it failed, the event emitted once when it changed the fact.
    WriteResult finish(const WriteResult &result, Event event, const char *command);
    WriteResult saveReview(const ReviewEdit &edit, Event event, const char *command);
    // THE ONE FIRST-DOCUMENT PATH's two shared steps (#379 step 15): the Shot's own facts for a first document that has
    // no capture of its own (device-only, phone-only), and the landing of any first document (EVT-01, once).
    DeviceOnlyMeta ownFacts(const DeviceOnlyMeta &base) const;
    void           firstDocumentLanded();
    // A write handed to a worker, and its delivery (above).
    using PendingWrite = ShotPendingWrite;
    void           deliver(const std::shared_ptr<PendingWrite> &pending);
    static void    deliverWithoutShot(const std::shared_ptr<PendingWrite> &pending);
    void           startPending(const std::shared_ptr<PendingWrite> &pending, QThreadPool *pool,
                                std::function<void()> work);
    // A saved review edit's fields into the kept summary (the summary follows the saves).
    void        keepInSummary(const ReviewEdit &edit);
    void        saveReviewLater(const ReviewEdit &edit, Event event, const char *command, const SaveLater &later,
                                const std::optional<LabelCorrectionNote> &note);
    void        emitEvent(Event event);

    ShotRef                                    m_ref;
    ShotDoors                                  m_doors;
    mutable std::optional<recording::ShotKind> m_kind;
    // What it carried at its trigger (Session::addShot): its club and the session's type. Unset for a shot listed from
    // disk, whose document (if any) records them; a device-only document written for one then records none.
    std::optional<ShotTriggerFacts>            m_trigger;
    ShotSummary                                m_summary;
    bool                                       m_summaryRead = false;   // m_summary holds a read (ok) summary
    analysis::MeasurementSet                   m_measurements;
    bool                                       m_measurementsRead = false;   // m_measurements holds a read set
    LabelCorrectionNote                        m_lastCorrection;
    quint64                                    m_latestAsk = 0;
    std::shared_ptr<PendingWrite>              m_pending;   // the first write's half in flight, until delivered
    // Its writes out on a worker (hasWriteOut): a SaveLater edit from its start to its landing, a cache keeper's write
    // while it runs. Shared with the jobs, so a job that outlives this Shot still counts down.
    std::shared_ptr<std::atomic_int>           m_writesOut = std::make_shared<std::atomic_int>(0);
};

} // namespace pinpoint
