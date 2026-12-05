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

#include "shot.h"
#include "session.h"
#include "recording_repository.h"

#include "../Core/pp_debug.h"
#include "../Vocabulary/Club/club_vocabulary.h"   // canonicalClubId: the restore's club comparison (phase 5)
#include "../Core/post_shot_trace.h"   // [PostShot]: EVT-01's listeners, timed (refactor 3.7-S)

#include <QCoreApplication>

#include <algorithm>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>

#include <condition_variable>
#include <exception>
#include <mutex>
#include <utility>

namespace pinpoint {

namespace {
WriteResult noDoor()
{
    return { WriteResult::Status::Failed, QStringLiteral("no recording repository") };
}
} // namespace

Shot::Shot(const ShotRef &ref, std::optional<recording::ShotKind> kind, const ShotDoors &doors, Session *parent)
    : QObject(parent), m_ref(ref), m_doors(doors), m_kind(kind)
{
}

bool Shot::documentIsDeviceOnly() const
{
    return m_doors.recordings && m_doors.recordings->isDeviceOnly(m_ref);
}

recording::ShotKind Shot::kind() const
{
    // Read once, then kept: the kind never changes (CLS-SHOT). Without a door it is not known to be
    // device-only, which is what the classification answers for a shot it cannot find.
    if (!m_kind)
        m_kind = (m_doors.recordings && m_doors.recordings->isDeviceOnly(m_ref)) ? recording::ShotKind::DeviceOnly
                                                                                : recording::ShotKind::Captured;
    return *m_kind;
}

// ── Its diagnostics (refactor 4-b): a view over its Session's owner, never a copy ─────────────────────────────

ShotDiagnostics Shot::diagnostics() const
{
    // Its parent is its Session (P10: Session is the one friend that makes it). No owner: no value ("-").
    const auto *session = static_cast<const Session *>(parent());
    return ShotDiagnostics(session ? session->diagnostics() : nullptr, swingNumber());
}

// ── The summary (refactor step 3.4b-ii: the carousel's rows over the Shots) ─────────────────────────────────

const ShotSummary &Shot::summary()
{
    return m_summaryRead ? m_summary : rereadSummary();
}

const ShotSummary &Shot::rereadSummary(bool parseIfUnindexed)
{
    // The cheap read, through the repository (never the multi-MB analysis). A read that finds no document (capture
    // still writing it, or gone) is not kept: the next ask reads again.
    // A JSON-era summary the read had to parse is this Shot's to keep (FILE-SHOT-09; phase 5): the read wrote nothing.
    ShotCaches rebuilt;
    m_summary     = m_doors.recordings ? m_doors.recordings->readSummary(m_ref, parseIfUnindexed, &rebuilt) : ShotSummary{};
    m_summaryRead = m_summary.ok;
    if (rebuilt.any())
        keepNow(rebuilt);   // on this thread: one try at the lock, never a wait
    m_measurementsRead = false;   // the document is the truth: the measurements are read again with it (6.1a)
    return m_summary;
}

// ── Its measurements (refactor 6.1a; OBJ-MEASUREMENT, R-INS-2): the one set, through its repository ─────────────────

const analysis::MeasurementSet &Shot::measurements()
{
    if (!m_measurementsRead) {
        m_measurements     = m_doors.recordings ? m_doors.recordings->readMeasurements(m_ref) : analysis::MeasurementSet{};
        m_measurementsRead = !m_measurements.isEmpty();   // none found (no document yet): asked again next time
    }
    return m_measurements;
}

void Shot::keepInSummary(const ReviewEdit &edit)
{
    // The summary follows the saves (shot.h): the field the save wrote, as readSummary would now read it.
    if (edit.rating)       m_summary.rating         = std::clamp(*edit.rating, 0, 5);
    if (edit.note)         m_summary.note           = *edit.note;
    if (edit.club)         m_summary.club           = *edit.club;
    if (edit.club)         m_summary.legacyClubStub = false;   // a golfer's pick is a declaration, not the seed (J-106)
    if (edit.excluded)     m_summary.lmExcluded     = *edit.excluded;
    if (edit.clubOverride) m_summary.lmClubOverride = *edit.clubOverride;
}

// ── The commands for its own facts (refactor step 3.4b-i) ────────────────────────────────────────────────
//
// Each: one save through the repository by ShotRef (the session's lock taken for that write: step 2.8b), then
// the event once, on this thread, when the save changed the fact (DEC-69, DEC-103). A failed save emits nothing;
// its WriteResult goes back to the caller and the log says so (DEC-126).

void Shot::emitEvent(Event event)
{
    switch (event) {
    case Event::None:             return;
    case Event::DeclaredClub:     emit declaredClubChanged(m_ref); return;   // EVT-21
    case Event::ClubCorrected:    emit clubCorrected(m_ref);       return;   // EVT-04
    case Event::ReadingExcluded:  emit readingExcluded(m_ref);     return;   // EVT-05
    case Event::LabelCorrected:   emit labelCorrected(m_ref);      return;   // EVT-06
    case Event::ShotIntent:       emit shotIntentChanged(m_ref);   return;   // EVT-07
    case Event::CaptureCompleted: emit captureCompleted(m_ref);    return;   // EVT-22
    case Event::Reanalysed:       emit reanalysed(m_ref);          return;   // EVT-02
    case Event::Reviewed:         emit reviewed(m_ref);            return;   // EVT-25
    }
}

WriteResult Shot::finish(const WriteResult &result, Event event, const char *command)
{
    if (!result.ok()) {
        ppWarn() << "[Shot]" << command << "not saved for" << m_ref.toString() << "-" << result.error;
        return result;   // nothing changed: no event
    }
    // A late part or a re-analysis rewrote what the summary block holds: read it again when next asked.
    // So did its measurements: a late launch monitor reading lands in the set on the next read (6.1a).
    if (result.changed() && (event == Event::CaptureCompleted || event == Event::Reanalysed)) {
        m_summaryRead      = false;
        m_measurementsRead = false;
    }
    if (result.changed())
        emitEvent(event);
    return result;
}

WriteResult Shot::saveReview(const ReviewEdit &edit, Event event, const char *command)
{
    const WriteResult w = m_doors.recordings ? m_doors.recordings->editReview(ShotWriteKey(), m_ref, edit) : noDoor();
    if (w.ok() && m_summaryRead)
        keepInSummary(edit);   // before the event, so a listener reads the saved value
    if (w.ok())
        noteOwnReviewEdit(edit);   // announced by its own event: never again by a restore (phase 5)
    return finish(w, event, command);
}

void Shot::saveReviewLater(const ReviewEdit &edit, Event event, const char *command, const SaveLater &later,
                           const std::optional<LabelCorrectionNote> &note)
{
    if (!later.pool) {
        if (note)
            m_lastCorrection = *note;
        const WriteResult w = saveReview(edit, event, command);
        if (later.done)
            later.done(w);
        return;
    }
    // The rewrite on the caller's worker (today's thread for this edit: D25, DEC-183), the event and `done` back
    // on this thread once it has landed. The repository's editReview is safe from a worker (it resolves the
    // folder from the session repository's published folders). A Shot trashed meanwhile emits nothing; `done`
    // is still told.
    RecordingRepository *repo = m_doors.recordings;
    const ShotRef        ref  = m_ref;
    const QPointer<Shot> self(this);
    const auto           done = later.done;
    const std::shared_ptr<std::atomic_int> out = m_writesOut;
    const ShotWriteKey   key;   // the Shot's key, carried to the worker (write_keys.h)
    ++*out;   // out from now until it has landed (hasWriteOut)
    later.pool->start([repo, ref, edit, event, command, self, done, note, out, key]() {
        const WriteResult w = repo ? repo->editReview(key, ref, edit) : noDoor();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, w, edit, event, command, done, note, ref, out]() {
            --*out;
            if (self) {
                if (note && w.ok())
                    self->m_lastCorrection = *note;
                if (w.ok() && self->m_summaryRead)
                    self->keepInSummary(edit);
                if (w.ok())
                    self->noteOwnReviewEdit(edit);
                self->finish(w, event, command);
            } else if (!w.ok()) {
                ppWarn() << "[Shot]" << command << "not saved for" << ref.toString() << "-" << w.error;
            }
            if (done)
                done(w);
        }, Qt::QueuedConnection);
    });
}

WriteResult Shot::rate(int stars)
{
    ReviewEdit e;
    e.rating = stars;
    return saveReview(e, Event::Reviewed, "rate");      // EVT-25: every view shows it (GU-15, which changed DEC-70)
}

WriteResult Shot::note(const QString &text)
{
    ReviewEdit e;
    e.note = text;
    return saveReview(e, Event::Reviewed, "note");      // EVT-25: every view shows it (GU-15, which changed DEC-70)
}

WriteResult Shot::setDeclaredClub(const QString &club)
{
    ReviewEdit e;
    e.club = club;
    return saveReview(e, Event::DeclaredClub, "setDeclaredClub");
}

WriteResult Shot::correctClub(const QString &club)
{
    ReviewEdit e;
    e.clubOverride = club;
    return saveReview(e, Event::ClubCorrected, "correctClub");
}

WriteResult Shot::excludeReading(bool excluded)
{
    ReviewEdit e;
    e.excluded = excluded;
    return saveReview(e, Event::ReadingExcluded, "excludeReading");
}

WriteResult Shot::setShotIntent(const QString &intent, bool keepEmpty)
{
    ReviewEdit e;
    e.shotIntent           = intent;
    e.keepEmptyGolferInput = keepEmpty;
    return saveReview(e, Event::ShotIntent, "setShotIntent");
}

void Shot::setShotIntent(const QString &intent, bool keepEmpty, const SaveLater &later)
{
    ReviewEdit e;
    e.shotIntent           = intent;
    e.keepEmptyGolferInput = keepEmpty;
    saveReviewLater(e, Event::ShotIntent, "setShotIntent", later, std::nullopt);
}

WriteResult Shot::correctLabel(const QVector<LabelCorrection> &corrections, const LabelCorrectionNote &note,
                               bool keepEmpty)
{
    ReviewEdit e;
    e.labelCorrections     = corrections;
    e.keepEmptyGolferInput = keepEmpty;
    const LabelCorrectionNote before = m_lastCorrection;
    m_lastCorrection = note;   // read by the Athlete while EVT-06 is emitted (DEC-43)
    const WriteResult w = saveReview(e, Event::LabelCorrected, "correctLabel");
    if (!w.ok())
        m_lastCorrection = before;
    return w;
}

void Shot::correctLabel(const QVector<LabelCorrection> &corrections, const LabelCorrectionNote &note,
                        bool keepEmpty, const SaveLater &later)
{
    if (!later.pool) {
        const WriteResult w = correctLabel(corrections, note, keepEmpty);
        if (later.done)
            later.done(w);
        return;
    }
    ReviewEdit e;
    e.labelCorrections     = corrections;
    e.keepEmptyGolferInput = keepEmpty;
    saveReviewLater(e, Event::LabelCorrected, "correctLabel", later, note);
}

// ── The one first-document path's shared steps (#379 step 15) ────────────────────────────────────────────────────

DeviceOnlyMeta Shot::ownFacts(const DeviceOnlyMeta &base) const
{
    DeviceOnlyMeta meta = base;
    meta.standalone = m_kind && *m_kind == recording::ShotKind::DeviceOnly;   // added for the reading alone
    // THE GOLFER IS THE SHOT'S: its Session's athlete, bound when it was hit (the session capture allocated it in at its
    // trigger), never whoever is current when a late part lands. Its name, its id and its handedness (J-101), from its
    // record, as a camera shot records them; none for the Unassigned owner, which records no golfer (J-67).
    meta.athleteName.clear();
    meta.athleteUuid.clear();
    meta.handedness.reset();
    // ITS CLUB, SESSION TYPE AND RIG ARE ITS OWN TOO: as they were at its trigger (ShotTriggerFacts), never the app's
    // state when a late part lands (a club changed, or the session ended, since). A shot that carried none (listed from
    // disk) records none.
    meta.club        = m_trigger ? m_trigger->club : QString();
    meta.sessionType = m_trigger ? m_trigger->sessionType : -1;
    meta.rig         = m_trigger ? m_trigger->rig : rig::RigReference();
    const auto *session = qobject_cast<const Session *>(parent());
    if (const Athlete *golfer = session ? session->athlete() : nullptr; golfer && !golfer->isUnassigned()) {
        meta.athleteName = golfer->record().name;
        meta.athleteUuid = golfer->id().toString();
        meta.handedness  = golfer->record().handedness;
    }
    return meta;
}

void Shot::firstDocumentLanded()
{
    // The document is the truth: its summary and measurements are read again when next asked.
    m_summaryRead      = false;
    m_measurementsRead = false;
    // EVT-01 is its Session's, once (D19): the shot's first document has landed.
    if (auto *session = qobject_cast<Session *>(parent())) {
        PostShotTrace::Scope t("evt01");
        session->shotDocumentWritten(m_ref);
    }
}

WriteResult Shot::completeCapture(const lm::LaunchMonitorReading &reading, const QJsonObject &followedClub,
                                  bool *clubReplaced, const DeviceOnlyMeta *ifNoDocument)
{
    if (clubReplaced)
        *clubReplaced = false;
    if (!m_doors.recordings)
        return finish(noDoor(), Event::CaptureCompleted, "completeCapture");
    const WriteResult w = m_doors.recordings->completeCapture(ShotWriteKey(), m_ref, reading, followedClub, clubReplaced);
    if (w.status != WriteResult::Status::NoDocument || !ifNoDocument)
        return finish(w, Event::CaptureCompleted, "completeCapture");

    // The shot's first document, from its reading alone (#396 step 92; R-REC-8), with the Shot's own facts. With
    // follow-club the club the device named for this very reading is the shot's (R-REC-2(a)).
    DeviceOnlyMeta meta = ownFacts(*ifNoDocument);
    if (const QString named = followedClub.value(QStringLiteral("name")).toString().trimmed(); !named.isEmpty())
        meta.club = named;
    const WriteResult created = m_doors.recordings->create(ShotWriteKey(), m_ref, reading, meta);
    if (!created.ok()) {
        ppWarn() << "[Shot] completeCapture: the device-only document not saved for" << m_ref.toString() << "-"
                 << created.error;
        return created;
    }
    ppInfo() << "[Shot] completeCapture: the device-only document written for" << m_ref.toString();
    firstDocumentLanded();
    return created;
}

WriteResult Shot::completeCapture(const StreamArrival &arrival, bool firstIfNone)
{
    if (!m_doors.recordings)
        return finish(noDoor(), Event::CaptureCompleted, "completeCapture");
    const WriteResult w = m_doors.recordings->completeCapture(ShotWriteKey(), m_ref, arrival);
    if (w.status != WriteResult::Status::NoDocument || !firstIfNone)
        return finish(w, Event::CaptureCompleted, "completeCapture");

    // THE PHONE-ONLY SHOT'S FIRST DOCUMENT (#379 step 15; F2): its own facts and no stream, then the clip recorded on it
    // as its first part, then EVT-01 (once; not EVT-22), so a listener reads a document that names the clip.
    const WriteResult created = m_doors.recordings->create(ShotWriteKey(), m_ref, ownFacts(DeviceOnlyMeta{}));
    if (!created.ok()) {
        ppWarn() << "[Shot] completeCapture: the phone-only document not saved for" << m_ref.toString() << "-"
                 << created.error;
        return created;
    }
    ppInfo() << "[Shot] completeCapture: the phone-only document written for" << m_ref.toString();
    const WriteResult recorded = m_doors.recordings->completeCapture(ShotWriteKey(), m_ref, arrival);
    if (!recorded.ok())
        ppWarn() << "[Shot] completeCapture: the clip not recorded on" << m_ref.toString() << "-" << recorded.error;
    firstDocumentLanded();
    return recorded.ok() ? created : recorded;
}

WriteResult Shot::storeClip(const QString &fileName, const QByteArray &bytes)
{
    const WriteResult w = m_doors.recordings ? m_doors.recordings->writeClipFile(ShotWriteKey(), m_ref, fileName, bytes) : noDoor();
    if (!w.ok())
        ppWarn() << "[Shot] storeClip not saved for" << m_ref.toString() << "-" << w.error;
    return w;
}

// ── The first write (#379 step 15; R-REC-1) ──────────────────────────────────────────────────────────────────────

// A write handed to a worker. The worker fills it and posts its delivery; whoever delivers first (the post, or
// settleCapture) runs `land` once, on the Shot's thread.
struct ShotPendingWrite {
    std::mutex                      mutex;
    std::condition_variable         doneCv;
    bool                            finished  = false;   // the worker's part is over (under `mutex`)
    bool                            delivered = false;   // `land` has run, or is running (Shot's thread only)
    std::optional<MediaWritten>     media;               // what it did (under `mutex` until `finished`)
    std::optional<DocumentWritten>  document;
    QString                         thrown;              // what the worker's write threw, if it did (under `mutex`)
    std::function<void(Shot *self)> land;                // runs on the Shot's thread; `self` null if it is gone
};

void Shot::startPending(const std::shared_ptr<PendingWrite> &pending, QThreadPool *pool, std::function<void()> work)
{
    // One half at a time: a half still undelivered is delivered first (capture starts the document only once the media
    // are delivered, so this finds nothing in the app).
    if (m_pending && m_pending != pending)
        settleCapture();
    m_pending = pending;
    // ⚠ THE WORKER HOLDS NO Shot*: only `work` (the repository door, the ShotRef, and what capture lent) and the pending
    // record. Its delivery reaches the Shot through a QPointer, on the Shot's thread.
    const QPointer<Shot> self(this);
    auto run = [work = std::move(work), pending, self]() {
        // ⚠ THE BARRIER: a write that throws (an allocation failure, an OpenCV error in the encode) is a FAILED WRITE,
        // never the end of the app. A throw that left this worker would end the process (the pool rethrows it), and the
        // shot, analysed in memory, would be lost. The half is delivered as failed, with the reason, and its part still
        // ends (`finished`), so a teardown's wait returns and the next half (the document) can still be written.
        QString thrown;
        try {
            work();
        } catch (const std::exception &e) {
            thrown = QStringLiteral("the write threw: %1").arg(QString::fromLocal8Bit(e.what()));
        } catch (...) {
            thrown = QStringLiteral("the write threw an unknown exception");
        }
        {
            std::lock_guard<std::mutex> lock(pending->mutex);
            if (!thrown.isEmpty())
                pending->thrown = thrown;
            pending->finished = true;
        }
        pending->doneCv.notify_all();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, pending]() {
            if (self)
                self->deliver(pending);
            else
                deliverWithoutShot(pending);
        }, Qt::QueuedConnection);
    };
    if (!pool) {
        run();
        deliver(pending);   // made now: delivered now (the queued post then finds nothing to do)
        return;
    }
    pool->start(std::move(run));
}

void Shot::deliver(const std::shared_ptr<PendingWrite> &pending)
{
    {
        std::lock_guard<std::mutex> lock(pending->mutex);
        if (!pending->finished || pending->delivered)
            return;
        pending->delivered = true;   // before `land`: its callbacks may start this Shot's next write
    }
    if (m_pending == pending)
        m_pending.reset();
    // Taken out first: `land` holds the record, so leaving it there would keep the two alive for ever.
    const std::function<void(Shot *)> land = std::move(pending->land);
    pending->land = nullptr;
    if (land)
        land(this);
}

void Shot::deliverWithoutShot(const std::shared_ptr<PendingWrite> &pending)
{
    {
        std::lock_guard<std::mutex> lock(pending->mutex);
        if (!pending->finished || pending->delivered)
            return;
        pending->delivered = true;
    }
    const std::function<void(Shot *)> land = std::move(pending->land);
    pending->land = nullptr;
    if (land)
        land(nullptr);
}

bool Shot::hasWriteOut() const
{
    return m_pending != nullptr || m_writesOut->load() > 0;
}

bool Shot::captureInFlight() const
{
    if (!m_pending)
        return false;
    std::lock_guard<std::mutex> lock(m_pending->mutex);
    return !m_pending->finished;
}

void Shot::settleCapture()
{
    const std::shared_ptr<PendingWrite> pending = m_pending;
    if (!pending)
        return;
    {
        std::unique_lock<std::mutex> lock(pending->mutex);
        pending->doneCv.wait(lock, [&] { return pending->finished; });
    }
    deliver(pending);
}

bool Shot::waitForCapture(MediaWritten *media, DocumentWritten *document)
{
    return captureWait().wait(media, document);
}

CaptureWait Shot::captureWait() const
{
    CaptureWait w;
    w.m_pending = m_pending;
    return w;
}

bool CaptureWait::running() const
{
    if (!m_pending)
        return false;
    std::lock_guard<std::mutex> lock(m_pending->mutex);
    return !m_pending->finished;
}

bool CaptureWait::wait(MediaWritten *media, DocumentWritten *document) const
{
    const std::shared_ptr<ShotPendingWrite> pending = m_pending;
    if (!pending)
        return false;
    std::unique_lock<std::mutex> lock(pending->mutex);
    pending->doneCv.wait(lock, [&] { return pending->finished; });
    if (media) {
        if (pending->media)
            *media = *pending->media;
        else if (!pending->thrown.isEmpty()) {
            *media       = MediaWritten{};
            media->error = pending->thrown;
        }
    }
    if (document) {
        if (pending->document)
            *document = *pending->document;
        else if (!pending->thrown.isEmpty())
            document->result = WriteResult{ WriteResult::Status::Failed, pending->thrown };
    }
    return true;
}

void Shot::recordMedia(const CapturedMedia &media, const WriteLater<MediaWritten> &later)
{
    auto pending = std::make_shared<PendingWrite>();
    RecordingRepository *repo = m_doors.recordings;
    const ShotRef        ref  = m_ref;
    pending->land = [pending, later, ref](Shot *) {
        // No event: the media are not the shot's document. Told to the caller, whether or not the Shot still exists.
        MediaWritten r;
        {
            std::lock_guard<std::mutex> lock(pending->mutex);
            r = pending->media.value_or(MediaWritten{});
            if (!pending->media && !pending->thrown.isEmpty()) {
                r.ok    = false;
                r.error = pending->thrown;
            }
        }
        if (!r.ok && !r.error.isEmpty())
            ppWarn() << "[Shot] recordMedia: not every camera was written for" << ref.toString() << "-" << r.error;
        if (later.done)
            later.done(r);
    };
    const ShotWriteKey key;   // the Shot's key, carried to capture's worker (write_keys.h)
    startPending(pending, later.pool, [repo, ref, media, pending, key]() {
        MediaWritten r;
        if (repo)
            r = repo->writeMedia(key, ref, media);
        else
            r.error = QStringLiteral("no recording repository");
        std::lock_guard<std::mutex> lock(pending->mutex);
        pending->media = std::move(r);
    });
}

void Shot::recordFirstDocument(const FirstDocument &document, const PersistOptions &options,
                               const WriteLater<DocumentWritten> &later)
{
    auto pending = std::make_shared<PendingWrite>();
    RecordingRepository *repo = m_doors.recordings;
    const ShotRef        ref  = m_ref;
    pending->land = [pending, later, ref](Shot *self) {
        DocumentWritten r;
        {
            std::lock_guard<std::mutex> lock(pending->mutex);
            r = pending->document.value_or(DocumentWritten{});
            if (!pending->document && !pending->thrown.isEmpty())
                r.result = WriteResult{ WriteResult::Status::Failed, pending->thrown };
        }
        if (later.beforeLanding)
            later.beforeLanding();
        if (r.result.ok()) {
            ppInfo() << "[Shot] recordFirstDocument: the first document written for" << ref.toString();
            if (self)
                self->firstDocumentLanded();   // EVT-01, once, by its Session
        } else {
            ppWarn() << "[Shot] recordFirstDocument not saved for" << ref.toString() << "-" << r.result.error;
        }
        if (later.done)
            later.done(r);
    };
    const ShotWriteKey key;   // the Shot's key, carried to capture's worker (write_keys.h)
    startPending(pending, later.pool, [repo, ref, document, options, pending, key]() {
        DocumentWritten r;
        if (repo)
            r = repo->createFromCapture(key, ref, document, options);
        else
            r.result = noDoor();
        std::lock_guard<std::mutex> lock(pending->mutex);
        pending->document = std::move(r);
    });
}

WriteResult Shot::setMarkupTruth(TruthView view, const QJsonObject &truth, const TruthReplaceRule &rule, bool *keptExisting)
{
    if (keptExisting) *keptExisting = false;
    return finish(m_doors.recordings ? m_doors.recordings->writeTruth(ShotWriteKey(), m_ref, view, truth, rule, keptExisting) : noDoor(),
                  Event::None, "setMarkupTruth");   // no event (DEC-187: IM-S3-9)
}

QJsonObject Shot::markupTruth(TruthView view) const
{
    return m_doors.recordings ? m_doors.recordings->truth(m_ref, view) : QJsonObject();
}

WriteResult Shot::applyAnalysis(const AnalysisOutcome &outcome, const PersistOptions &options)
{
    const WriteResult w = m_doors.recordings ? m_doors.recordings->writeAnalysis(ShotWriteKey(), m_ref, outcome, options) : noDoor();
    // A DRY RUN wrote nothing: its Written means "would be", so nothing was reanalysed and nothing is kept again.
    if (options.dryRun)
        return w;
    return finish(w, Event::Reanalysed, "applyAnalysis");   // EVT-02 (DEC-103)
}

std::optional<analysis::SwingPhaseGrid> Shot::phaseGrid(const analysis::PhaseGridConfig &config, SidecarPolicy policy) const
{
    if (!m_doors.reader)
        return std::nullopt;
    ShotCaches rebuilt;
    std::optional<analysis::SwingPhaseGrid> grid =
        m_doors.reader->phaseGrid(m_ref, config, policy, mayWriteSidecar(policy) ? &rebuilt : nullptr);
    if (rebuilt.any())
        keepNow(rebuilt);   // on this thread: one try at the lock, never a wait
    return grid;
}

Shot::GridRead Shot::phaseGridReader() const
{
    const std::shared_ptr<RecordingReader> reader = m_doors.reader;
    const ShotRef                          ref    = m_ref;
    const ShotCacheKeeper                  keep   = cacheKeeper();
    return [reader, ref, keep](const analysis::PhaseGridConfig &config) -> std::optional<analysis::SwingPhaseGrid> {
        if (!reader)
            return std::nullopt;
        ShotCaches rebuilt;
        std::optional<analysis::SwingPhaseGrid> grid = reader->phaseGrid(ref, config, SidecarPolicy::ParseAndWrite, &rebuilt);
        if (rebuilt.any() && keep)
            keep(rebuilt);
        return grid;
    };
}

// THE SHOT KEEPS ITS OWN CACHES (header). The one caller of RecordingRepository::writeShotCaches. A cache is best-effort:
// a refusal (archived, rewritten since) is quiet, a held lock or a failed write only logged. `key`: the Shot's, from the
// member that calls it (a free function cannot make one).
static void keepCaches(ShotWriteKey key, RecordingRepository *repo, const ShotRef &ref, const ShotCaches &caches,
                       RecordingRepository::CacheLockWait wait)
{
    if (!repo || !caches.any())
        return;
    const WriteResult w = repo->writeShotCaches(key, ref, caches, wait);
    if (w.status == WriteResult::Status::Failed || w.status == WriteResult::Status::Locked)
        ppInfo() << "[Shot] the caches of" << ref.toString() << "were not kept:" << w.error;
}

// On a worker (values only, so a job may hold it): a brief wait for another writer is allowed there.
ShotCacheKeeper Shot::cacheKeeper() const
{
    RecordingRepository *repo = m_doors.recordings;
    const ShotRef        ref  = m_ref;
    const std::shared_ptr<std::atomic_int> out = m_writesOut;
    const ShotWriteKey   key;   // the Shot's key, carried to the job's worker (write_keys.h)
    return [repo, ref, out, key](const ShotCaches &caches) {
        ++*out;   // a write out while it runs (hasWriteOut)
        keepCaches(key, repo, ref, caches, RecordingRepository::CacheLockWait::Brief);
        --*out;
    };
}

// ── The archive and the restore (header; the shot-ownership plan's phase 5) ─────────────────────────────────

ShotArchiveCommands Shot::archiveCommands() const
{
    ShotArchiveCommands c;
    c.shot = m_ref;
    // This shot and no other: the whole identity, its session's id and its swing's number (the run names the same shot).
    const ShotRef self = m_ref;
    const auto    mine = [self](const ShotRef &at) { return !at.isNull() && at == self; };
    const auto notMine = [](const ShotRef &at) {
        return QStringLiteral("%1 is not this shot's swing").arg(at.toString());
    };
    // The Shot's key, made here and carried by each write command: the archiver that runs them holds none of its own.
    const ShotWriteKey key;
    c.convertFirst = [mine, notMine, key](RecordingRepository &via, const ShotRef &at) {
        if (!mine(at)) {
            ConversionResult refused;
            refused.error = notMine(at);
            return refused;
        }
        return via.convert(key, at, /*deleteJson=*/true);
    };
    c.writeStub = [mine, notMine, key](RecordingRepository &via, const ShotRef &at, const QJsonObject &stub) {
        return mine(at) ? via.writeArchiveStub(key, at, stub) : WriteResult{ WriteResult::Status::Failed, notMine(at) };
    };
    c.mergeReview = [mine, notMine, key](RecordingRepository &via, const ShotRef &at, const ReviewEdit &edit) {
        return mine(at) ? via.editReview(key, at, edit) : WriteResult{ WriteResult::Status::Failed, notMine(at) };
    };
    c.keepReview = [mine, notMine, key](RecordingRepository &via, const ShotRef &at, const KeptStubReview &kept) {
        return mine(at) ? via.keepStubReview(key, at, kept) : WriteResult{ WriteResult::Status::Failed, notMine(at) };
    };
    c.keptReview = [mine](RecordingRepository &via, const ShotRef &at) -> std::optional<KeptStubReview> {
        return mine(at) ? via.keptStubReview(at) : std::nullopt;
    };
    c.releaseReview = [mine, notMine, key](RecordingRepository &via, const ShotRef &at) {
        return mine(at) ? via.releaseStubReview(key, at) : WriteResult{ WriteResult::Status::Failed, notMine(at) };
    };
    return c;
}

void Shot::archiveLanded()
{
    m_summaryRead      = false;
    m_measurementsRead = false;
    // The facts as archived (the stub's, or the document kept whole): what a restore compares with, updated only by this
    // Shot's own edits (noteOwnReviewEdit), so an edit made on the stub by anything else is announced when it is merged.
    const ShotSummary &now = rereadSummary();
    m_archivedFacts = now.ok ? std::optional<ShotRestoreMark>(factsOf(now)) : std::nullopt;
}

ShotRestoreMark Shot::factsOf(const ShotSummary &sum)
{
    ShotRestoreMark m;
    if (!sum.ok)
        return m;
    m.known        = true;
    m.club         = canonicalClubId(sum.club);
    m.clubOverride = canonicalClubId(sum.lmClubOverride);
    m.excluded     = sum.lmExcluded;
    return m;
}

void Shot::noteOwnReviewEdit(const ReviewEdit &edit)
{
    if (!m_archivedFacts)
        return;
    if (edit.club)         m_archivedFacts->club         = canonicalClubId(*edit.club);
    if (edit.clubOverride) m_archivedFacts->clubOverride = canonicalClubId(*edit.clubOverride);
    if (edit.excluded)     m_archivedFacts->excluded     = *edit.excluded;
}

void Shot::beginRestore()
{
    // The facts as this Shot archived them, its own edits since applied; for a session archived before this run, its
    // summary as it reads now (the stub's: kept, else read).
    if (!m_archivedFacts) {
        const ShotSummary &sum = summary();
        if (sum.ok)
            m_archivedFacts = factsOf(sum);
    }
}

void Shot::restoreLanded(bool ok)
{
    const std::optional<ShotRestoreMark> facts = std::exchange(m_archivedFacts, std::nullopt);
    m_summaryRead      = false;
    m_measurementsRead = false;
    const ShotSummary &now = rereadSummary();
    if (!ok && now.ok)
        m_archivedFacts = factsOf(now);   // a restore that stopped part-way: the next compares with what is there now
    if (!facts || !now.ok)
        return;
    const ShotRestoreMark &before = *facts;
    if (canonicalClubId(now.club) != before.club) {
        ppInfo() << "[Shot] restore: the club of" << m_ref.toString() << "changed while archived:" << before.club << "->"
                 << canonicalClubId(now.club);
        emitEvent(Event::DeclaredClub);   // EVT-21
    }
    if (canonicalClubId(now.lmClubOverride) != before.clubOverride)
        emitEvent(Event::ClubCorrected);     // EVT-04
    if (now.lmExcluded != before.excluded)
        emitEvent(Event::ReadingExcluded);   // EVT-05
}

// On this Shot's own thread (the GUI thread in the app): one try at the lock, never a wait.
void Shot::keepNow(const ShotCaches &caches) const
{
    keepCaches(ShotWriteKey(), m_doors.recordings, m_ref, caches, RecordingRepository::CacheLockWait::None);
}

QString Shot::mediaPath(const QString &stream, MediaPart part, QString *error) const
{
    if (!m_doors.reader) {
        if (error) *error = QStringLiteral("the shot %1 has no reader").arg(m_ref.toString());
        return {};
    }
    return m_doors.reader->mediaPath(m_ref, stream, part, error);
}

QByteArray Shot::documentText(QString *error) const
{
    if (!m_doors.reader) {
        if (error) *error = QStringLiteral("the shot %1 has no reader").arg(m_ref.toString());
        return {};
    }
    return m_doors.reader->documentText(m_ref, error);
}

DocumentStamp Shot::documentStamp() const
{
    return m_doors.reader ? m_doors.reader->documentStamp(m_ref) : DocumentStamp{};
}

} // namespace pinpoint
