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

#include "session.h"
#include "athlete.h"
#include "shot.h"

#include "../Core/pp_debug.h"

#include <QDir>

#include <optional>
#include <utility>

namespace pinpoint {

namespace {
WriteResult failedWith(const QString &why) { return { WriteResult::Status::Failed, why }; }
}

Session::Session(Athlete *athlete, SessionRepository *sessions, const ShotDoors &doors, const SessionId &id,
                 bool startedHere, bool onDemand)
    : QObject(athlete), m_athlete(athlete), m_sessions(sessions), m_doors(doors), m_id(id),
      m_startedHere(startedHere), m_runningHere(startedHere), m_onDemand(onDemand)
{
}

std::optional<SessionIndexEntry> Session::entry() const
{
    return m_sessions ? m_sessions->open(m_id) : std::nullopt;
}

SessionStatus Session::status() const
{
    const auto e = entry();
    return e ? e->status : SessionStatus::Ended;
}

// ── The collection ───────────────────────────────────────────────────────────────────────────────

WriteResult Session::moveTo(const SessionOwner &to, QString *newFolder, bool *released)
{
    if (released)
        *released = false;
    if (!m_sessions)
        return { WriteResult::Status::Failed, QStringLiteral("No session repository.") };
    for (Shot *s : std::as_const(m_shots))
        if (s && s->hasWriteOut())
            return { WriteResult::Status::Failed,
                     QStringLiteral("A swing of this session is still being saved; it was not moved. Try again in a moment.") };
    if (released)
        *released = true;
    emit releasing();   // its views and diagnostics let go first: nothing is written into the old folder after the move
    return m_sessions->moveToAthlete(SessionWriteKey(), m_id, to, newFolder);
}

Shot *Session::hold(const ShotRef &ref, const std::optional<recording::ShotKind> &kind)
{
    if (Shot *s = m_shots.value(ref.swingNumber()))
        return s;
    Shot *s = new Shot(ref, kind, m_doors, this);
    m_shots.insert(ref.swingNumber(), s);
    hear(s);
    emit shotHeld(ref);   // its diagnostics, if any, hear it too (step 3.5-i)
    return s;
}

void Session::hear(Shot *shot)
{
    // P10 (DEC-69): the Session hears every change to its shots, synchronously and in order, and logs it. Its
    // SessionDiagnostics (step 3.5-i), when it has one, hears each Shot itself (shotHeld) and re-asks on it.
    // Each is then re-emitted as shotChanged (refactor 5.7a: the one session list reads the row again).
    const auto heard = [this](const char *event) {
        return [this, event](const ShotRef &ref) {
            ppInfo() << "[Session] heard" << event << "for" << ref.toString();
            emit shotChanged(ref);
        };
    };
    connect(shot, &Shot::declaredClubChanged, this, heard("EVT-21"), Qt::DirectConnection);
    connect(shot, &Shot::clubCorrected,       this, heard("EVT-04"), Qt::DirectConnection);
    connect(shot, &Shot::readingExcluded,     this, heard("EVT-05"), Qt::DirectConnection);
    connect(shot, &Shot::labelCorrected,      this, heard("EVT-06"), Qt::DirectConnection);
    connect(shot, &Shot::shotIntentChanged,   this, heard("EVT-07"), Qt::DirectConnection);
    connect(shot, &Shot::captureCompleted,    this, heard("EVT-22"), Qt::DirectConnection);
    connect(shot, &Shot::reanalysed,          this, heard("EVT-02"), Qt::DirectConnection);   // refactor step 3.4b-ii
    connect(shot, &Shot::reviewed,            this, heard("EVT-25"), Qt::DirectConnection);   // a rating or a note (GU-15)
    // EVT-06's tuning log is the Athlete's (DEC-43): it hears the Shot itself.
    if (m_athlete)
        m_athlete->hearLabelCorrections(shot);
}

// A swing folder on disk with no Shot yet — allocated by another computer since this Session listed its Shots — gets its
// Shot (the archive and the restore write into a swing only through its Shot: phase 5).
void Session::takeUpNewShots()
{
    if (!m_sessions)
        return;
    if (!m_shotsLoaded) {
        loadShots();
        return;
    }
    for (const ShotRef &ref : m_sessions->shots(m_id))
        hold(ref, std::nullopt);
}

void Session::loadShots()
{
    if (m_shotsLoaded || !m_sessions)
        return;
    m_shotsLoaded = true;
    // The swings on disk now, each a Shot of unknown kind until asked (a document read). A swing whose
    // document capture is still writing is listed too: it is in the collection from its allocation
    // (LC-SHOT: "capturing"), whoever allocated it.
    for (const ShotRef &ref : m_sessions->shots(m_id))
        hold(ref, std::nullopt);
}

QList<Shot *> Session::shots()
{
    loadShots();
    return m_shots.values();   // QMap: by swing number
}

Shot *Session::shot(const ShotRef &ref)
{
    if (ref.isNull() || ref.session() != m_id)
        return nullptr;
    loadShots();
    return m_shots.value(ref.swingNumber());
}

Shot *Session::shotAtFolder(const QString &swingFolder)
{
    if (swingFolder.isEmpty())
        return nullptr;
    const QString clean = QDir::cleanPath(swingFolder);
    for (Shot *s : shots())
        if (QDir::cleanPath(s->folder()) == clean)
            return s;
    return nullptr;
}

bool Session::folderPresent() const
{
    return m_sessions && m_sessions->folderPresent(m_id);
}

// ── The commands ─────────────────────────────────────────────────────────────────────────────────

Shot *Session::addShot(WriteResult *result)
{
    return addShot(recording::ShotKind::Captured, result);
}

Shot *Session::addShot(recording::ShotKind kind, WriteResult *result)
{
    SwingAllocation a;
    Shot *s = addShot(kind, &a);
    if (result)
        *result = a.result;
    return s;
}

Shot *Session::addShot(recording::ShotKind kind, SwingAllocation *allocation, const ShotTriggerFacts &trigger)
{
    SwingAllocation none;
    SwingAllocation &out = allocation ? *allocation : none;
    if (!m_sessions) {
        out = SwingAllocation{};
        out.result = failedWith(QStringLiteral("No session store."));
        return nullptr;
    }
    // DEC-142's order. 1. ALLOCATE: the next swing number past the high-water, its folder made, the
    // high-water raised — one write under the session's lock (SessionRepository::allocateSwing, today's
    // allocator, so the folders and numbers are today's). 2. CREATE the Shot, in the collection from now
    // (LC-SHOT: capturing). 3. RETURN it; capture writes the document into it next. No event yet: EVT-01
    // is the document write's (D19), shotDocumentWritten.
    out = m_sessions->allocateSwing(SessionWriteKey(), m_id);
    const SwingAllocation &a = out;
    if (!a.ok())
        return nullptr;
    loadShots();   // the listing (if first) sees the new folder; hold() keeps the one instance either way
    Shot *s = hold(a.shot, kind);
    s->m_kind = kind;   // the caller says what it allocated for
    s->m_trigger = trigger;   // what it carried at its trigger, until its document records it
    return s;
}

bool Session::shotDocumentWritten(const ShotRef &ref)
{
    Shot *s = shot(ref);
    if (!s || m_announced.contains(ref.swingNumber()))
        return false;
    m_announced.insert(ref.swingNumber());
    ppInfo() << "[Session] EVT-01 shot added:" << ref.toString();
    emit shotAdded(ref);   // EVT-01
    return true;
}

WriteResult Session::trashShot(const ShotRef &ref, QString *where)
{
    Shot *s = shot(ref);
    if (!s)
        return failedWith(QStringLiteral("That shot is not in this session."));
    // Its first write still running (#379 step 15): its worker reads what capture lent it until it is delivered, so the
    // Shot is not taken away under it. Wait for the save, then trash it.
    if (s->captureInFlight())
        return failedWith(QStringLiteral("That shot is still being saved."));
    const WriteResult r = m_sessions->trashShot(SessionWriteKey(), ref, where);
    if (!r.ok())
        return r;   // nothing changed: no event
    m_shots.remove(ref.swingNumber());
    m_announced.remove(ref.swingNumber());
    ppInfo() << "[Session] EVT-03 shot trashed:" << ref.toString();
    emit shotTrashed(ref);   // EVT-03
    s->deleteLater();        // a view still bound to it reads a live object until the event loop runs
    return r;
}

WriteResult Session::withdrawShot(const ShotRef &ref)
{
    Shot *s = shot(ref);
    if (!s)
        return failedWith(QStringLiteral("That shot is not in this session."));
    if (m_announced.contains(ref.swingNumber()))
        return failedWith(QStringLiteral("That shot was saved; it can be trashed, not withdrawn."));
    if (s->captureInFlight())   // #379 step 15: never under a first write still running
        return failedWith(QStringLiteral("That shot is still being saved; it is not withdrawn under its save."));
    const WriteResult r = m_sessions->withdrawSwing(SessionWriteKey(), ref);
    if (!r.ok())
        return r;   // kept (it holds files, or the lock is held): still in the collection, as on disk
    m_shots.remove(ref.swingNumber());
    ppInfo() << "[Session] allocation withdrawn (no event):" << ref.toString();
    s->deleteLater();        // a view still bound to it reads a live object until the event loop runs
    return r;
}

DiagnosticsRead Session::readDiagnostics() const
{
    if (!m_sessions) {
        DiagnosticsRead r;
        r.state = DiagnosticsRead::State::Unopenable;
        r.error = QStringLiteral("no session store");
        return r;
    }
    return m_sessions->readDiagnostics(m_id);
}

QByteArray Session::readTrunkCeremony(const QString &fileName, QString *why) const
{
    if (!m_sessions) {
        if (why) *why = QStringLiteral("no session repository");
        return {};
    }
    return m_sessions->readTrunkCeremony(m_id, fileName, why);
}

JsonFileRead Session::readWorkOns() const
{
    return m_sessions ? m_sessions->readWorkOns(m_id) : JsonFileRead{};
}

JsonFileRead Session::readClubBaseline() const
{
    return m_sessions ? m_sessions->readClubBaseline(m_id) : JsonFileRead{};
}

WriteResult Session::copyTo(const QString &destAthleteFolder, const SessionCopyOptions &options, QString *copied,
                            QVector<FileStamp> *sources) const
{
    if (!m_sessions) return { WriteResult::Status::Failed, QStringLiteral("no session repository") };
    return m_sessions->copySessionTo(SessionWriteKey(), m_id, destAthleteFolder, options, copied, sources);
}

WriteResult Session::backupDiagnostics(const QString &tag, QString *backupPath)
{
    if (!m_sessions) return { WriteResult::Status::Failed, QStringLiteral("no session repository") };
    return m_sessions->backupDiagnostics(SessionWriteKey(), m_id, tag, backupPath);
}

WriteResult Session::end()
{
    return endSession(/*discardIfEmpty=*/true);
}

WriteResult Session::endSession(bool discardIfEmpty)
{
    if (!m_sessions)
        return failedWith(QStringLiteral("No session store."));
    const auto e = entry();
    if (!e)
        return failedWith(QStringLiteral("That session is not known."));
    if (e->status != SessionStatus::InProgress) {
        m_runningHere = false;
        return { WriteResult::Status::Unchanged, {} };
    }
    // ⚠ THE EMPTY DISCARD TAKES ONLY WHAT THIS RUN'S START MADE, and only while it holds no swing (DEC-93,
    // unchanged; DEC-143). A resumed session is somebody's earlier work, whatever it holds; a session started
    // on demand for a swing outside a session is never discarded (today's rule).
    const bool empty = discardIfEmpty && m_startedHere && !m_onDemand && m_sessions->shots(m_id).isEmpty();

    // Ended first, with its end time (FILE-SESS-01): Athlete::trashSession refuses a session in progress
    // (J-46), so the empty session is ended, then trashed.
    const WriteResult r = m_sessions->end(SessionWriteKey(), m_id);   // the repository ends it; it never discards
    if (!r.ok())
        return r;   // still in progress, as its file says (DEC-73): no event
    m_startedHere = false;
    m_runningHere = false;

    if (empty && m_athlete) {
        QString where;
        const WriteResult t = m_athlete->trashSession(m_id, &where);   // EVT-20, from the Athlete (DEC-71, DEC-143)
        if (t.ok()) {
            ppInfo() << "[Session] discarded the empty session" << m_id.toString() << "(to" << where << ")";
            return t;   // this Session is deleted later; touch nothing more
        }
        // As today: a discard that cannot be made leaves the session ended, and says so in the log.
        ppWarn() << "[Session] could not trash the empty session" << m_id.toString() << "-" << t.error;
    }
    ppInfo() << "[Session] EVT-09 session ended:" << m_id.toString();
    emit sessionEnded(m_id);   // EVT-09
    return r;
}

// ── The session's intent (refactor step 3.4b-i; OBJ-SESSION-INTENT, FILE-SESS-02) ─────────────────────────────

SessionInput Session::inputWith(const SessionInput &held) const
{
    // FIELD BY FIELD, against the file as it stands now (step 2.5's rule, moved here unchanged from the
    // diagnostics model's write): every field keeps what the file holds — another model on the session may have
    // written it since the caller read — and a field the file does not hold yet is the caller's, which it resolved
    // from diagnostics.json's older keys (J-33). So after the first write all four fields are in the file.
    const SessionInputRead disk = m_sessions->readSessionInput(m_id);
    SessionInput out = disk.state == SessionInputRead::State::Read ? disk.input : SessionInput();
    if (!out.declaredFocus) out.declaredFocus = held.declaredFocus;
    if (!out.declaredMiss)  out.declaredMiss  = held.declaredMiss;
    if (!out.screenAnswers) out.screenAnswers = held.screenAnswers;
    if (!out.intentRuns)    out.intentRuns    = held.intentRuns;
    return out;
}

SessionInputRead Session::readSessionIntent() const
{
    if (!m_sessions)
        return {};
    return m_sessions->readSessionInput(m_id);
}

WriteResult Session::setSessionIntent(const SessionIntentEdit &edit, const SessionInput &held)
{
    if (!m_sessions)
        return failedWith(QStringLiteral("No session store."));
    SessionInput out = inputWith(held);
    if (edit.focus)
        out.declaredFocus = *edit.focus;
    if (edit.miss)
        out.declaredMiss = *edit.miss;
    if (!edit.screenId.isEmpty()) {
        if (!out.screenAnswers)
            out.screenAnswers = QMap<QString, bool>();
        out.screenAnswers->insert(edit.screenId, edit.screenPresent);
    }
    const WriteResult w = m_sessions->writeSessionInput(SessionWriteKey(), m_id, out);
    if (!w.ok()) {
        ppWarn() << "[Session] the session's intent was not saved for" << m_id.toString() << "-" << w.error;
        return w;   // nothing changed: no event
    }
    if (w.changed()) {
        ppInfo() << "[Session] EVT-10 session intent changed:" << m_id.toString();
        emit sessionIntentChanged(m_id);   // EVT-10
    }
    return w;
}

WriteResult Session::setIntentRun(const QVector<IntentRun> &runs, const SessionInput &held)
{
    if (!m_sessions)
        return failedWith(QStringLiteral("No session store."));
    SessionInput out = inputWith(held);
    out.intentRuns = runs;
    const WriteResult w = m_sessions->writeSessionInput(SessionWriteKey(), m_id, out);
    if (!w.ok()) {
        ppWarn() << "[Session] the intent run was not saved for" << m_id.toString() << "-" << w.error;
        return w;   // nothing changed: no event
    }
    if (w.changed()) {
        ppInfo() << "[Session] EVT-08 intent run changed:" << m_id.toString();
        emit intentRunChanged(m_id);   // EVT-08
    }
    return w;
}

// ── The club baseline freeze (refactor step 3.6; DEC-46) ──────────────────────────────────────────────────────

WriteResult Session::freezeClubBaseline(const QJsonObject &root, bool rewrite)
{
    const WriteResult w = m_sessions ? m_sessions->writeClubBaseline(SessionWriteKey(), m_id, root)
                                     : WriteResult{ WriteResult::Status::Failed, QStringLiteral("no session repository") };
    if (!w.ok()) {
        ppWarn() << "[Session] the club baseline was not frozen for" << m_id.toString() << "-" << w.error;
        return w;
    }
    ppInfo() << "[Session] club baseline" << (rewrite ? "rewritten (an older rule's file)" : "frozen") << "for" << m_id.toString();
    if (rewrite)
        emit clubBaselineRewritten(m_id);   // EVT-16, after the write returned ok (DEC-69)
    return w;
}

TrunkCeremonyWrite Session::saveTrunkCeremony(const QByteArray &bytes)
{
    const TrunkCeremonyWrite w = m_sessions ? m_sessions->writeTrunkCeremony(SessionWriteKey(), m_id, bytes)
                                            : TrunkCeremonyWrite{ { WriteResult::Status::Failed, QStringLiteral("no session repository") }, {}, {} };
    if (!w.ok())
        ppWarn() << "[Session] the trunk calibration's recording was not saved for" << m_id.toString() << "-" << w.result.error;
    return w;
}

// ── The report (refactor step 5.6a; FILE-SESS-07, 09, 13; DEC-201, J-66) ─────────────────────────────────────────────

namespace {
WriteResult noStore() { return { WriteResult::Status::Failed, QStringLiteral("no session repository") }; }
}

ReportRead Session::readReport() const
{
    return m_sessions ? m_sessions->readReport(m_id) : ReportRead{};
}

WriteResult Session::recordReportMake(const QString &note, const QVariantMap &options, qint64 preparedMs)
{
    if (!m_sessions) return noStore();
    const ReportRead r = m_sessions->readReport(m_id);
    if (!r.inputWritable()) {
        ppWarn() << "[Session] the report's note and options were not saved for" << m_id.toString() << "-" << r.error;
        return { WriteResult::Status::ReadOnly, r.error };
    }
    ReportInput in = r.input;   // an older report_meta.json's, until it is migrated (read as the input)
    in.note    = note;
    in.options = options;
    in.preparedHistory.append(preparedMs);
    const WriteResult w = m_sessions->writeReportInput(SessionWriteKey(), m_id, in);
    if (!w.ok()) ppWarn() << "[Session] the report's note and options were not saved for" << m_id.toString() << "-" << w.error;
    return w;
}

WriteResult Session::recordReportSend(const QString &method, qint64 ms)
{
    if (!m_sessions) return noStore();
    const ReportRead r = m_sessions->readReport(m_id);
    if (!r.hasRecord())
        return { WriteResult::Status::Failed, QStringLiteral("The session has no report to send.") };
    if (!r.inputWritable()) {
        ppWarn() << "[Session] the send was not logged for" << m_id.toString() << "-" << r.error;
        return { WriteResult::Status::ReadOnly, r.error };
    }
    ReportInput in = r.input;
    in.sends.append({ ms, method, r.record.sha256 });
    const WriteResult w = m_sessions->writeReportInput(SessionWriteKey(), m_id, in);
    if (!w.ok()) ppWarn() << "[Session] the send was not logged for" << m_id.toString() << "-" << w.error;
    return w;
}

WriteResult Session::saveReport(const ReportRecord &record)
{
    if (!m_sessions) return noStore();
    const WriteResult w = m_sessions->writeReportRecord(SessionWriteKey(), m_id, record, /*removeReplacedPdf=*/true);
    if (!w.ok()) ppWarn() << "[Session] the report's record was not saved for" << m_id.toString() << "-" << w.error;
    return w;
}

QString Session::reportStillsFolder(const QString &fingerprint) const
{
    return m_sessions ? m_sessions->reportStillsFolder(m_id, fingerprint) : QString();
}

ReportStillWriter Session::reportStillsWriter(const QString &fingerprint) const
{
    return m_sessions ? m_sessions->reportStillsWriter(SessionWriteKey(), m_id, fingerprint) : ReportStillWriter();
}

QString Session::reportPrintTarget(const QString &pdfName)
{
    return m_sessions ? m_sessions->reportPrintTarget(SessionWriteKey(), m_id, pdfName) : QString();
}

// THE REPORT COMMAND (OBJ-REPORT: "the report is a Session command"; refactor step 5.6b): FILE-SESS-08, 13 and 07 of one
// make, in that order. The PDF first: a make whose PDF cannot be put in place is refused, and nothing of the session's
// report changes (its previous PDF and records stand). The records' failures are said, as each command says them; the
// make stands with its PDF.
WriteResult Session::makeReport(const ReportMake &make)
{
    if (!m_sessions) return { WriteResult::Status::Failed, QStringLiteral("No session store.") };
    const WriteResult pdf = m_sessions->placeReportPdf(SessionWriteKey(), m_id, make.printedPdf, make.record.pdfName);
    if (!pdf.ok()) {
        ppWarn() << "[Session] the report's PDF was not saved for" << m_id.toString() << "-" << pdf.error;
        return pdf;
    }
    (void)recordReportMake(make.note, make.options, make.preparedMs);   // FILE-SESS-13 (it says a failure)
    (void)saveReport(make.record);                                      // FILE-SESS-07 (likewise)
    return pdf;
}

WriteResult Session::migrateReport()
{
    if (!m_sessions) return noStore();
    if (const auto e = entry(); e && e->readOnly)
        return { WriteResult::Status::Unchanged, {} };   // a newer build's session: never written here
    bool migrated = false;
    const WriteResult w = m_sessions->migrateReport(SessionWriteKey(), m_id, &migrated);
    if (!w.ok())
        ppWarn() << "[Session] the report's older record was not split for" << m_id.toString() << "-" << w.error
                 << "(it is still read as it was)";
    else if (migrated)
        ppInfo() << "[Session] the report's older record split: report_input.json written and read back, report_meta.json"
                 << "rewritten as derived only, for" << m_id.toString();
    return w;
}

// ── The archive (refactor step 3.8; LC-SESSION, DEC-22, DEC-65) ────────────────────────────────────────────────

SessionArchiveJob Session::archiveJob(const SessionArchiveOptions &options, const ReportFingerprintFn &keepReport)
{
    SessionArchiveJob job;
    if (!m_sessions) {
        job.refused.error = QStringLiteral("No session store.");
        return job;
    }
    // A session still being recorded is never thinned under its capture (LC-SESSION: InProgress → Ended → Archived).
    if (inProgress()) {
        job.refused.error = QStringLiteral("The session is still in progress.");
        ppWarn() << "[Session] archive refused: in progress:" << m_id.toString();
        return job;
    }
    // EVERY WRITE INTO A SWING IS ITS SHOT'S (the shot-ownership plan's phase 5): each Shot's commands, collected here —
    // a swing folder that appeared since its Shots were listed (another computer's) gets its Shot first.
    takeUpNewShots();
    ShotArchiveCommandSet commands;
    for (Shot *shot : shots())
        if (shot) commands << shot->archiveCommands();
    job = m_sessions->archiveJob(SessionWriteKey(), m_id, options, commands);
    if (!job) {
        ppWarn() << "[Session] archive refused:" << m_id.toString() << "-" << job.refused.error;
        return job;
    }
    armReportRestamp(keepReport);
    // Out until it lands (archiveLanded): its diagnostics ask and write nothing meanwhile (3.7-a, review B2).
    m_archiving = true;
    emit archiveOut();
    return job;
}

void Session::archiveLanded(const SessionArchiveResult &result)
{
    if (m_sessions)
        m_sessions->archiveLanded(m_id);   // the record reads the marker again, whatever happened
    restampReport(result.ok);              // before EVT-18: a listener reads a report that is still current
    if (m_archiving) {
        m_archiving = false;
        emit archiveBack(result.ok);
    }
    // Each Shot reads its document again when next asked: a stub now, or kept whole (phase 5). Whatever happened: a run
    // that stopped part-way thinned some.
    for (Shot *shot : shots())
        if (shot) shot->archiveLanded();
    if (!result.leftUntouched.isEmpty())
        ppWarn() << "[Session] archived with" << result.leftUntouched.size() << "swing folder(s) left untouched (no shot's"
                 << "commands):" << result.leftUntouched.join(QStringLiteral(", "));
    if (!result.ok) {
        ppWarn() << "[Session] not archived:" << m_id.toString() << "-" << result.error;
        return;   // nothing changed for good: no event
    }
    ppInfo() << "[Session] EVT-18 session archived:" << m_id.toString() << "to" << result.archivePath;
    emit sessionArchived(m_id);   // EVT-18, after the archive landed (DEC-69)
}

SessionArchiveJob Session::restoreJob(const ReportFingerprintFn &keepReport)
{
    SessionArchiveJob job;
    if (!m_sessions) {
        job.refused.error = QStringLiteral("No session store.");
        return job;
    }
    // Each Shot's commands (its review merged through it: phase 5); each Shot keeps what it knows now of the facts a
    // restore may change, kept up to date by its own edits until the landing (Shot::beginRestore, restoreLanded).
    takeUpNewShots();
    ShotArchiveCommandSet commands;
    for (Shot *shot : shots())
        if (shot) commands << shot->archiveCommands();
    job = m_sessions->restoreJob(SessionWriteKey(), m_id, commands);
    if (!job) {
        ppWarn() << "[Session] restore refused:" << m_id.toString() << "-" << job.refused.error;
        return job;
    }
    for (Shot *shot : shots())
        if (shot) shot->beginRestore();
    armReportRestamp(keepReport);
    // Out until it lands, as an archive is: its diagnostics ask and write nothing while the restore rewrites the files
    // (a session loaded only to restore it would otherwise judge its stubs).
    m_archiving = true;
    emit archiveOut();
    return job;
}

void Session::restoreLanded(const SessionArchiveResult &result)
{
    if (m_sessions)
        m_sessions->archiveLanded(m_id);   // the record reads the marker again, whatever happened
    restampReport(result.ok);
    if (m_archiving) {
        m_archiving = false;
        // Never "made of the files as they were" (that is an archive's success): what the hold owed is asked again, from
        // the documents as the restore left them.
        emit archiveBack(false);
    }
    // EACH SHOT ANNOUNCES WHAT THE RESTORE CHANGED (phase 5): a review fact merged from an edit made while archived (on
    // the stub by another computer, say) raises its event, after the hold is back so its listeners act on it. Part-way
    // too: the swings already put back are merged.
    for (Shot *shot : shots())
        if (shot) shot->restoreLanded(result.ok);
    if (!result.notPutBack.isEmpty())
        ppWarn() << "[Session] restore: not put back, no longer in the library (their copies stay in the archive):"
                 << result.notPutBack.join(QStringLiteral(", "));
    if (!result.ok) {
        ppWarn() << "[Session] not restored:" << m_id.toString() << "-" << result.error;
        return;
    }
    ppInfo() << "[Session] EVT-19 session restored:" << m_id.toString() << "-" << result.swings << "swings back in the library";
    emit sessionRestored(m_id);   // EVT-19, after the restore landed (DEC-69)
}

// THE RESTAMP (S-D6; refactor step 5.6b, option a): whether the report is current now, before the rewrite, by the report's
// own fingerprint; then, after a rewrite that succeeded, FILE-SESS-07's fingerprint re-stamped (restampedRecord) through this
// Session's repository — FILE-SESS-07's one writer.
void Session::armReportRestamp(const ReportFingerprintFn &keepReport)
{
    m_keepReport = keepReport;
    m_reportWasCurrent = false;
    const std::optional<SessionIndexEntry> e = entry();
    if (keepReport && e && m_sessions)
        m_reportWasCurrent = reportIsCurrent(m_sessions->readReport(m_id), keepReport(e->folder));
}

void Session::restampReport(bool rewriteOk)
{
    const ReportFingerprintFn keep = std::exchange(m_keepReport, ReportFingerprintFn());
    const bool wasCurrent = std::exchange(m_reportWasCurrent, false);
    const std::optional<SessionIndexEntry> e = entry();
    if (!rewriteOk || !wasCurrent || !keep || !e || !m_sessions)
        return;
    const std::optional<ReportRecord> rec = restampedRecord(m_sessions->readReport(m_id), keep(e->folder));
    if (!rec)
        return;
    const WriteResult w = m_sessions->writeReportRecord(SessionWriteKey(), m_id, *rec);
    if (!w.ok()) ppWarn() << "[Session] the report could not be kept current for" << m_id.toString() << "-" << w.error;
    else         ppInfo() << "[Session] the report kept current:" << m_id.toString();
}

SessionArchiveResult Session::archive(const SessionArchiveOptions &options, const SessionArchiveProgress &progress)
{
    const SessionArchiveJob job = archiveJob(options);
    if (!job)
        return job.refused;
    const SessionArchiveResult r = job.run(progress);
    archiveLanded(r);
    return r;
}

} // namespace pinpoint
