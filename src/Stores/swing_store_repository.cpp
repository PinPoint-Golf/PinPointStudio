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

#include "swing_store_repository.h"

#include "recording_header.h"   // readShotKind; captureHeaderJson (the first document's header)
#include "ball_track_writer.h"  // the ball tracks' own writer (#379 step 15)
#include "swing_doc.h"
#include "swing_store.h"
#include "tool_files.h"         // the --out guard's rule (writeOutsideLibrary)
#include "phase_grid_store.h"   // the phase grid's file door (FILE-SHOT-07): writeShotCaches
#include "session_files.h"      // the archive marker (FILE-SESS-06): writeShotCaches

#include "athlete_files.h"      // AthleteFiles::read: a legacy session's owner (J-39)

#include "../Core/atomic_write.h"
#include "../Core/folder_lock.h"
#include "../Core/post_shot_trace.h"   // [PostShot] (refactor 3.7-S): the lock wait and the document write
#include "../Core/pp_debug.h"
#include "../Vocabulary/Analysis/swing_analysis.h"   // SwingAnalysis: the analysis a document is written with
#include "../DomainModel/session_repository.h"
#include "../DomainModel/recording_reader.h"   // ShotCaches: what a read rebuilt, for the Shot to keep

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QThread>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>

namespace pinpoint {

namespace {

WriteResult status(WriteResult::Status s, const QString &error = QString())
{
    WriteResult r;
    r.status = s;
    r.error  = error;
    return r;
}

// A tool's own output (writeOutsideLibrary, not a shot) over a document that is already there still refuses one a
// newer build saved.
bool refusesExisting(const QString &swingDir, WriteResult *out)
{
    if (!SwingStore::hasDocument(swingDir))
        return false;
    const QJsonObject existing = SwingStore::load(swingDir);
    return !existing.isEmpty() && SwingDocWriter::refusesWrite(existing, out);
}

// A SHOT'S FIRST WRITE NEVER REPLACES A DOCUMENT (R-REC-1; #379 step 15): whoever wrote the one there, and whatever this
// build makes of it (one it cannot read included), it is refused and left as it is. A later part is a late part
// (completeCapture). One a newer build saved says so (ReadOnly), as every write does.
bool refusesAnyExisting(const QString &swingDir, WriteResult *out)
{
    if (!SwingStore::hasDocument(swingDir))
        return false;
    if (refusesExisting(swingDir, out))
        return true;
    *out = status(WriteResult::Status::Failed,
                  QStringLiteral("a swing document is already there (%1): a first write never replaces one").arg(swingDir));
    return true;
}

} // namespace

// ── The session's lock, per write (step 2.8b; J-36, J-47) ───────────────────────────────────────

// A swing file is guarded by its SESSION's advisory lock (brief §4.9), taken for this one write and let go
// after it (J-11): lockOrJoin, so a write made inside the archiver's own hold of the session (the stub, the
// review merged after a restore, the conversion) joins it rather than waiting for itself (J-47). Only a lock
// HELD by another writer refuses the write (Locked, in the lock's words); a session folder where no lock file
// can be made at all (FolderLock's Failed: a read-only or vanished folder) is left to the write itself, which
// decides and reports — SessionStore::allocateSwing's rule, so nothing that wrote before the lock existed
// fails now for the lock alone.
bool SwingStoreRecordingRepository::refusedByLock(FolderLock &lock, WriteResult *refused) const
{
    if (m_readOnly) {   // a tool's read: refused before the lock is taken, so no lock file is made either
        *refused = status(WriteResult::Status::ReadOnly,
                          QStringLiteral("this tool reads only: the session %1 is not written").arg(lock.folder()));
        return true;
    }
    if (lock.lockOrJoin(m_lockWaitMs < 0 ? FolderLock::kWaitMs : m_lockWaitMs) != FolderLock::Result::Locked)
        return false;
    *refused = status(WriteResult::Status::Locked,
                      QStringLiteral("The session %1 is being changed by %2; the shot was not saved.")
                          .arg(lock.folder(), lock.holder().isEmpty() ? QStringLiteral("another program") : lock.holder()));
    return true;
}

QString SwingStoreRecordingRepository::sessionFolderOf(const QString &swingDir)
{
    return QFileInfo(QDir::cleanPath(swingDir)).path();
}

// ── The shot's folder ────────────────────────────────────────────────────────────────────────────

QString SwingStoreRecordingRepository::folderOf(const ShotRef &shot, QString *why) const
{
    if (shot.isNull()) {
        *why = QStringLiteral("no shot was named (its folder is not a swing of a known session)");
        return {};
    }
    const QString dir = m_sessions->swingFolder(shot);
    if (dir.isEmpty())
        *why = QStringLiteral("the shot %1 was not found: its session is not open").arg(shot.toString());
    return dir;
}

ShotRef SwingStoreRecordingRepository::shotOfFolder(const QString &swingDir, const AthleteId &legacyAthlete)
{
    const ShotRef ref = m_sessions->openSwingFolder(swingDir, legacyAthlete);
    if (!ref.isNull() || !legacyAthlete.isNull() || swingDir.isEmpty())
        return ref;
    // A session without a session file (or not held), and no athlete from the caller: D3 names it from
    // the athlete who OWNS its folder (J-39; Mark, 15 Nov 2026) — the resolver's (the app's current
    // athlete), else the athlete folder's athlete.json — and only when no owner can be found, from the
    // athlete the swing records it was captured for (`athlete.uuid`, the document's root alone). The
    // swings' uuids were minted on the machine that captured them and need not be the owner's (H-09).
    const QString athleteDir = QFileInfo(QFileInfo(QDir::cleanPath(swingDir)).path()).path();
    const AthleteId owner = legacyOwnerOf(athleteDir, swingDir);
    return owner.isNull() ? ShotRef() : m_sessions->openSwingFolder(swingDir, owner);
}

AthleteId SwingStoreRecordingRepository::legacyOwnerOf(const QString &athleteDir, const QString &swingDir) const
{
    if (athleteDir.isEmpty())
        return {};
    AthleteId owner = m_ownerOf ? m_ownerOf(athleteDir) : AthleteId();
    if (owner.isNull())
        owner = AthleteFiles::read(athleteDir).id;   // the athlete.json's owner: the one reader (J-40)
    if (!owner.isNull())
        return owner;
    if (swingDir.isEmpty())
        return {};
    return AthleteId::fromString(SwingStore::loadParts(swingDir, {}).value(QStringLiteral("athlete")).toObject()
                                     .value(QStringLiteral("uuid")).toString());
}

QDateTime SwingStoreRecordingRepository::captureEndOf(const QString &swingDir)
{
    return captureEndUtcOf(SwingStore::loadParts(swingDir, {}));
}

QString SwingStoreRecordingRepository::swingFolder(const ShotRef &shot) const
{
    return shot.isNull() ? QString() : m_sessions->swingFolder(shot);
}

// ── The writes ───────────────────────────────────────────────────────────────────────────────────

WriteResult SwingStoreRecordingRepository::create(ShotWriteKey, const ShotRef &shot, const NewRecording &recording,
                                                  const PersistOptions &options)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    return create(swingDir, recording, options);
}

WriteResult SwingStoreRecordingRepository::create(const QString &swingDir, const NewRecording &recording,
                                                  const PersistOptions &options)
{
    WriteResult refused;
    if (refusesAnyExisting(swingDir, &refused))
        return refused;
    return SwingDocWriter::writeDocument(swingDir, recording.header, recording.analysis,
                                         recording.reviewClub);
}

WriteResult SwingStoreRecordingRepository::writeOutsideLibrary(const QString &folder, const NewRecording &recording,
                                                               const PersistOptions &options)
{
    if (folder.isEmpty())
        return status(WriteResult::Status::Failed, QStringLiteral("no output folder"));
    // THE --out GUARD (the shot-ownership plan's phase 3): a tool's output never goes into a swing folder. Before this,
    // swinglab_run --out <its own swing folder> rewrote the swing's document and then removed it.
    if (QString why; ToolFiles::insideSwingFolder(folder, &why))
        return status(WriteResult::Status::Failed, why);
    WriteResult refused;
    if (refusesExisting(folder, &refused))
        return refused;
    return SwingDocWriter::writeDocument(folder, recording.header, recording.analysis,
                                         recording.reviewClub);
}

WriteResult SwingStoreRecordingRepository::create(ShotWriteKey, const ShotRef &shot,
                                                  const lm::LaunchMonitorReading &reading,
                                                  const DeviceOnlyMeta &meta)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    // The shot's identity is its own (#396 step 92): its folder's name, its swing number and its session folder's name,
    // wherever the caller left one empty.
    DeviceOnlyMeta m = meta;
    if (m.swingId.isEmpty())
        m.swingId = QFileInfo(QDir::cleanPath(swingDir)).fileName();
    if (m.swingIndex == 0)
        m.swingIndex = shot.swingNumber();
    if (m.sessionId.isEmpty())
        m.sessionId = QFileInfo(sessionFolderOf(swingDir)).fileName();
    return create(swingDir, reading, m);
}

WriteResult SwingStoreRecordingRepository::create(const QString &swingDir,
                                                  const lm::LaunchMonitorReading &reading,
                                                  const DeviceOnlyMeta &meta)
{
    WriteResult refused;
    if (refusesAnyExisting(swingDir, &refused))
        return refused;
    return SwingDocWriter::writeDeviceOnlySwing(swingDir, reading, meta);
}

WriteResult SwingStoreRecordingRepository::create(ShotWriteKey, const ShotRef &shot, const DeviceOnlyMeta &facts)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    if (refusesAnyExisting(swingDir, &refused))
        return refused;
    // The shot's identity is its own, as the device-only create's.
    DeviceOnlyMeta m = facts;
    if (m.swingId.isEmpty())
        m.swingId = QFileInfo(QDir::cleanPath(swingDir)).fileName();
    if (m.swingIndex == 0)
        m.swingIndex = shot.swingNumber();
    if (m.sessionId.isEmpty())
        m.sessionId = QFileInfo(sessionFolderOf(swingDir)).fileName();
    return SwingDocWriter::writeHeaderOnlySwing(swingDir, m);
}

// ── The captured shot's first write (#379 step 15; R-REC-1) ───────────────────────────────────────────────────────

MediaWritten SwingStoreRecordingRepository::writeMedia(ShotWriteKey, const ShotRef &shot, const CapturedMedia &media)
{
    MediaWritten out;
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty()) {
        out.error = why;
        return out;
    }
    if (m_readOnly) {
        out.error = QStringLiteral("this tool reads only: no media is written");
        return out;
    }
    if (!media.window || !media.job) {
        out.error = QStringLiteral("no window or job to write the media from");
        return out;
    }
    if (!m_writers.video) {
        out.error = QStringLiteral("no video writer (the composition root hands it in: liveCaptureWriters)");
        return out;
    }
    // ⚠ NO SESSION LOCK ACROSS THE ENCODE: it takes seconds, and every other write to the session would wait on it or be
    // refused. The media go only into this shot's own folder, which its allocation made and only this command writes,
    // and the video writer refuses a file that is already there.
    SwingExportJob job = *media.job;
    job.swingDir = swingDir;   // the shot's own folder, whatever path the job was built with
    const SwingExportResult r = m_writers.video(*media.window, job);
    out.ok             = r.ok;
    out.error          = r.error;
    out.videoStreams   = r.videoStreams;
    out.camerasWritten = r.camerasWritten;
    out.thumbnailPath  = r.thumbnailPath;
    out.thumbnailTUs   = r.thumbnailTUs;
    return out;
}

namespace {

// The card's view of a captured shot's document (the data warning, the analysis detail): the one projection.
void cardDetailOf(DocumentWritten &out, const analysis::SwingAnalysis *a, qint64 t0Us)
{
    CardDetailOfCapture card = cardDetailOfCapture(out.manifest, a, t0Us);
    out.dataWarningDetail = std::move(card.dataWarningDetail);
    out.analysisDetail    = std::move(card.analysisDetail);
}

void logVerdicts(const analysis::IntegrityVerdicts &v)
{
    const auto &imu = v.imu;
    const auto &cap = v.capture;
    if (imu && imu->warns())
        ppInfo() << "[ShotProcessor] IMU re-fusion parity FAILED — worst" << imu->worstMaxDeg << "deg over"
                 << imu->sourcesChecked << "source(s); shot flagged not re-analysable";
    if (cap && cap->camerasChecked > 0) {
        if (cap->holes > 0)
            ppWarn() << "[ShotProcessor] capture lost" << cap->framesLost << "frame(s) in" << cap->holes
                     << "hole(s), worst" << cap->worstHoleMs << "ms,"
                     << (cap->preImpact ? "before impact" : "after impact")
                     << "— shot flagged and excluded from the session assessment";
        if (cap->clipped())
            ppWarn() << "[ShotProcessor] capture cut short —" << cap->missingStartMs
                     << "ms missing at the start," << cap->missingEndMs << "ms at the end,"
                     << cap->framesBeforeImpact << "frame(s) before impact on the worst camera"
                     << (cap->startsAfterImpact ? "— no swing on it: shot flagged and excluded from the session assessment"
                                                : "— shot flagged, still assessed");
    }
}

} // namespace

DocumentWritten SwingStoreRecordingRepository::createFromCapture(ShotWriteKey key, const ShotRef &shot, const FirstDocument &doc,
                                                                 const PersistOptions &options)
{
    DocumentWritten out;
    // THE DOCUMENT, through the one first write (it refuses a document already there), with the Shot's key it was handed
    // (forwarded, never made here).
    const auto writeDocument = [&](qint64 t0) {
        NewRecording rec;
        rec.header   = out.manifest;
        rec.analysis = doc.analysis.get();
        out.result   = create(key, shot, rec, options);
        cardDetailOf(out, doc.analysis.get(), t0);
        return out;
    };
    if (!doc.wholeDocument.isEmpty()) {   // a tool's fixture, written as it is, through the same first write
        out.manifest = doc.wholeDocument;
        out.streams  = out.manifest.value(QStringLiteral("streams")).toArray().size();
        return writeDocument(doc.capture.windowStartUs);
    }
    if (!doc.capture.job) {
        out.result = status(WriteResult::Status::Failed, QStringLiteral("no capture job to write the document from"));
        return out;
    }
    const SwingExportJob &job = *doc.capture.job;
    // EACH PART BY ITS OWN WRITER: the video's entries as the video writer wrote them; every sensor lane with samples by
    // the sensor-stream writer; the ball tracks by theirs. None depends on another having worked.
    CaptureStreams in;
    in.video          = doc.media.videoStreams;
    in.camerasWritten = doc.media.camerasWritten;
    if (!doc.media.thumbnailPath.isEmpty()) {
        in.thumbnailFile = QStringLiteral("thumb.jpg");
        in.thumbnailTUs  = doc.media.thumbnailTUs;
    }
    if (doc.capture.window && m_writers.sensors)
        in.sensors = m_writers.sensors(*doc.capture.window, job, &in.sensorSerials);
    else if (doc.capture.window)
        ppWarn() << "[SwingDoc] no sensor-stream writer: the shot's sensor streams are not written" << shot.toString();
    in.ballTracks = BallTrackWriter::streams(job);
    const qint64 t0 = doc.capture.windowStartUs;
    out.manifest = captureHeaderJson(job, t0, doc.capture.windowEndUs - t0, in);
    // The Recording's integrity verdicts, by the one rule, into the header: a verdict that checked nothing (or none
    // reached) writes no block.
    if (doc.verdicts) {
        const analysis::IntegrityVerdicts v = doc.verdicts();
        applyImuIntegrity(out.manifest, v.imu ? &*v.imu : nullptr);
        applyCaptureIntegrity(out.manifest, v.capture ? &*v.capture : nullptr);
        logVerdicts(v);
    }
    out.streams = out.manifest.value(QStringLiteral("streams")).toArray().size();
    return writeDocument(t0);   // the document last
}

WriteResult SwingStoreRecordingRepository::writeClipFile(ShotWriteKey, const ShotRef &shot, const QString &fileName,
                                                         const QByteArray &bytes)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    if (m_readOnly)
        return status(WriteResult::Status::ReadOnly, QStringLiteral("this tool reads only: no clip is written"));
    if (fileName.isEmpty() || fileName.contains(QLatin1Char('/')) || fileName.contains(QLatin1Char('\\'))
        || fileName == QLatin1String(".") || fileName == QLatin1String(".."))
        return status(WriteResult::Status::Failed, QStringLiteral("not a file name in the swing folder: %1").arg(fileName));
    const QString path = swingDir + QLatin1Char('/') + fileName;
    if (QFileInfo::exists(path)) {
        // THE SAME CLIP AGAIN (a re-send after a crash between its write and the ledger's save): its bytes are already
        // here, so it is stored — Unchanged, and the caller records and commits it. Different bytes are never written over.
        QFile there(path);
        if (there.open(QIODevice::ReadOnly) && there.size() == bytes.size()
            && QCryptographicHash::hash(there.readAll(), QCryptographicHash::Sha256)
                   == QCryptographicHash::hash(bytes, QCryptographicHash::Sha256))
            return status(WriteResult::Status::Unchanged);
        return status(WriteResult::Status::Failed,
                      QStringLiteral("%1 is already there with other bytes: a clip is never written over a file").arg(path));
    }
    // Atomic (src/Core/atomic_write.h): a clip torn in half by a crash would be a file the document names and the replay
    // cannot open. Into the swing folder, which must already be there (a trashed folder is not made again).
    AtomicFile f(path, AtomicWriteOptions::intoExistingFolder());
    if (const AtomicWriteResult opened = f.open(); !opened.ok)
        return status(WriteResult::Status::Failed, QStringLiteral("cannot write %1: %2").arg(path, opened.detail));
    f.write(bytes);   // a short write is remembered: commit() then refuses and keeps nothing
    if (const AtomicWriteResult committed = f.commit(); !committed.ok)
        return status(WriteResult::Status::Failed, QStringLiteral("cannot commit %1: %2").arg(path, committed.detail));
    return status(WriteResult::Status::Written);
}

WriteResult SwingStoreRecordingRepository::completeCapture(ShotWriteKey, const ShotRef &shot,
                                                           const lm::LaunchMonitorReading &reading,
                                                           const QJsonObject &followedClub,
                                                           bool *clubReplaced)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    {
        PostShotTrace::Scope trace("lock");   // the session folder's lock: 0 unless another holder has it
        if (refusedByLock(lock, &refused))
            return refused;
    }
    PostShotTrace::Scope trace("doc");        // the document read, rewritten and synced (SwingDocWriter)
    return completeCapture(swingDir, reading, followedClub, clubReplaced);
}

WriteResult SwingStoreRecordingRepository::completeCapture(const QString &swingDir,
                                                           const lm::LaunchMonitorReading &reading,
                                                           const QJsonObject &followedClub,
                                                           bool *clubReplaced)
{
    return SwingDocWriter::updateLaunchMonitor(swingDir, reading, followedClub, clubReplaced);
}

WriteResult SwingStoreRecordingRepository::completeCapture(ShotWriteKey, const ShotRef &shot,
                                                           const StreamArrival &arrival)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    return completeCapture(swingDir, arrival);
}

WriteResult SwingStoreRecordingRepository::completeCapture(const QString &swingDir,
                                                           const StreamArrival &arrival)
{
    return SwingDocWriter::updateStreamOrigin(swingDir, arrival);
}

WriteResult SwingStoreRecordingRepository::writeAnalysis(ShotWriteKey, const ShotRef &shot,
                                                         const AnalysisOutcome &outcome,
                                                         const PersistOptions &options)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (!options.dryRun && refusedByLock(lock, &refused))
        return refused;
    return writeAnalysis(swingDir, outcome, options);
}

WriteResult SwingStoreRecordingRepository::writeAnalysis(const QString &swingDir,
                                                         const AnalysisOutcome &outcome,
                                                         const PersistOptions &options)
{
    // No new analysis: the analysis stays as it is and the launch monitor rows are derived again
    // from the recorded reading — what re-analysing a launch-monitor-only shot means.
    if (!outcome.analysis)
        return SwingDocWriter::refreshLaunchMonitorRows(swingDir, options.dryRun);

    // The write-back preserves everything the analysis does not own (capture, streams, review, the
    // launch monitor's block and rows): it is the document on disk with its analysis replaced.
    //
    // THE EMPTY-DOCUMENT GUARD: an empty read means the document went missing or could not be read
    // between the analysis and now (the folder was trashed mid-batch, or a transient failure).
    // Writing then would replace the whole document with only {schema, analysis}, destroying its
    // streams, capture and review. Nothing is written.
    QString err;
    QJsonObject manifest = SwingStore::load(swingDir, &err);
    if (manifest.isEmpty())
        return status(WriteResult::Status::NoDocument,
                      err.isEmpty() ? QStringLiteral("no swing document in %1").arg(swingDir) : err);
    WriteResult refused;
    if (SwingDocWriter::refusesWrite(manifest, &refused))
        return refused;
    if (options.dryRun)
        return status(WriteResult::Status::Written);   // WOULD be written

    // The integrity verdicts are the one manifest key that must NOT simply ride through: each is a
    // verdict about this recording that this pass has just re-reached (or found it cannot reach, in
    // which case nullptr removes the block). Carrying the capture-time block forward is what made a
    // false ⚠ survive every re-analysis (swing_doc.h).
    applyImuIntegrity(manifest, outcome.imuIntegrity);
    applyCaptureIntegrity(manifest, outcome.captureIntegrity);

    // No review club: the document's own review rides through untouched.
    return SwingDocWriter::writeDocument(swingDir, manifest, outcome.analysis, QString());
}

WriteResult SwingStoreRecordingRepository::underSessionLock(const ShotRef &shot,
                                                            const std::function<WriteResult(const QString &swingDir)> &write)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    return write(swingDir);
}

WriteResult SwingStoreRecordingRepository::editReview(ShotWriteKey, const ShotRef &shot, const ReviewEdit &edit)
{
    return underSessionLock(shot, [&](const QString &swingDir) { return editReview(swingDir, edit); });
}

WriteResult SwingStoreRecordingRepository::editReview(const QString &swingDir, const ReviewEdit &edit)
{
    return SwingDocWriter::editReview(swingDir, edit);
}

ShotReview SwingStoreRecordingRepository::readReview(const ShotRef &shot)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty()) {
        ShotReview none;
        none.error = why;
        return none;
    }
    return SwingDocWriter::readReview(swingDir);
}

// The carousel's cheap read (SwingDocReader::readSwingSummary), the same fields with the same values, by ShotRef
// (refactor step 3.4b-ii: the Shot's summary; the carousel's rows over the Shots).
ShotSummary SwingStoreRecordingRepository::readSummary(const ShotRef &shot, bool parseIfUnindexed, ShotCaches *rebuilt)
{
    ShotSummary out;
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return out;
    // THE READ WRITES NOTHING (the shot-ownership plan's phase 5): a JSON-era summary it had to parse is handed back in
    // `rebuilt`, stamped by that parse, for the Shot to keep (writeShotCaches). A tool's read (setReadOnly) hands nothing.
    const SwingSummary s = SwingDocReader::readSwingSummaryRebuilding(swingDir, parseIfUnindexed, m_readOnly ? nullptr : rebuilt);
    if (!s.ok)
        return out;
    out.ok                = true;
    out.devices           = s.devices;
    out.ordinal           = s.ordinal;
    out.timestampLabel    = s.timestampLabel;
    out.club              = s.club;
    out.hasVideo          = s.hasVideo;
    out.thumbnailPath     = s.thumbnailPath;
    out.score             = s.score;
    out.metrics           = s.metrics;
    out.rating            = s.rating;
    out.note              = s.note;
    out.lmDevice          = s.lmDevice;
    out.dataWarning       = s.dataWarning;
    out.dataWarningDetail = s.dataWarningDetail;
    out.lmExcluded        = s.excluded;
    out.lmClubOverride    = s.clubOverride;
    out.legacyClubStub    = s.legacyClubStub;
    return out;
}

// The shot's measurements (refactor 6.1a; OBJ-MEASUREMENT): the set parsed from the analysis block as stored, by the
// store's analysis read (the root chunk and /analysis/metrics; never the pose blob). What the launch monitor board read
// for itself before (SwingDocReader::readLaunchMonitorDetail), now the Shot's.
analysis::MeasurementSet SwingStoreRecordingRepository::readMeasurements(const ShotRef &shot)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return {};
    return analysis::measurementSetFromAnalysis(
        SwingStore::loadAnalysis(swingDir).value(QStringLiteral("analysis")).toObject());
}

ConversionResult SwingStoreRecordingRepository::convert(ShotWriteKey, const ShotRef &shot, bool deleteJson)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty()) {
        ConversionResult r;
        r.error = why;
        return r;   // Failed
    }
    FolderLock lock(sessionFolderOf(swingDir));
    if (WriteResult refused; refusedByLock(lock, &refused)) {
        ConversionResult r;
        r.error = refused.error;
        return r;   // Failed: another writer holds the session
    }
    return convert(swingDir, deleteJson);
}

ConversionResult SwingStoreRecordingRepository::convert(const QString &swingDir, bool deleteJson)
{
    ConversionResult r;
    const SwingStore::ConvertResult c = SwingDocWriter::convertToPpsw(swingDir, deleteJson);
    switch (c.outcome) {
        case SwingStore::ConvertResult::Outcome::Converted:   r.outcome = ConversionResult::Outcome::Converted; break;
        case SwingStore::ConvertResult::Outcome::AlreadyPpsw: r.outcome = ConversionResult::Outcome::AlreadyConverted; break;
        case SwingStore::ConvertResult::Outcome::NoDocument:  r.outcome = ConversionResult::Outcome::NoDocument; break;
        case SwingStore::ConvertResult::Outcome::Failed:      r.outcome = ConversionResult::Outcome::Failed; break;
    }
    r.jsonBytes = c.jsonBytes;
    r.ppswBytes = c.ppswBytes;
    r.error     = c.error;
    return r;
}

// THE SHOT'S CACHES (recording_repository.h; the shot-ownership plan's phase 5): the one writer of FILE-SHOT-07 and
// FILE-SHOT-09, called only through the shot's Shot (Shot::cacheKeeper), from any thread. Best-effort, so the wait is
// short on a worker and NONE on the Shot's own thread (a cache never holds up the GUI, capture, a review edit or the
// archive) and nothing is written unless all of it holds:
// the session's lock had (a hold of this thread's own is joined: J-47); no archive marker (the archiver writes it under
// this same lock before it thins the first swing, so a write that finds none lands in a swing not yet thinned, which
// the thinning then clears with the other caches; with the marker there the library keeps no cache of the session:
// refactor 3.8-ii, R1-m6, J-58); and the document still the one the caches were built from (never old content under a
// new document's guard).
namespace {
constexpr int kCacheLockWaitMs = 250;
}

WriteResult SwingStoreRecordingRepository::writeShotCaches(ShotWriteKey, const ShotRef &shot, const ShotCaches &caches, CacheLockWait wait)
{
    if (!caches.any())
        return status(WriteResult::Status::Unchanged);
    if (m_readOnly)
        return status(WriteResult::Status::ReadOnly, QStringLiteral("this tool reads only: no cache is written"));
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    const QString sessionDir = sessionFolderOf(swingDir);
    FolderLock lock(sessionDir);
    switch (lock.lockOrJoin(wait == CacheLockWait::None ? 0 : kCacheLockWaitMs)) {   // None: one try, never a wait
    case FolderLock::Result::Acquired:
        break;
    case FolderLock::Result::Locked:
        return status(WriteResult::Status::Locked,
                      QStringLiteral("the session %1 is held by %2: the caches are left for the next read")
                          .arg(sessionDir, lock.holder().isEmpty() ? QStringLiteral("another writer") : lock.holder()));
    case FolderLock::Result::Failed:   // no lock can be made there (read-only media, a folder gone): no cache, quietly
        return status(WriteResult::Status::Unchanged, lock.errorString());
    }
    if (QFileInfo::exists(SessionFiles::archiveMarker(sessionDir)))
        return status(WriteResult::Status::Unchanged, QStringLiteral("the session is being, or has been, archived"));
    const SwingStore::DocInfo now = SwingStore::info(swingDir);
    if (!now.exists() || now.size != caches.stamp.size || now.mtimeMs != caches.stamp.mtimeMs)
        return status(WriteResult::Status::Unchanged, QStringLiteral("the document was rewritten since it was read"));
    bool    wrote = false;
    QString failed;
    if (caches.grid) {
        if (PhaseGridStore::write(swingDir, *caches.grid, caches.stamp.size, caches.stamp.mtimeMs))
            wrote = true;
        else
            failed = QStringLiteral("the phase grid of %1 could not be written").arg(swingDir);
    }
    if (!caches.summary.isEmpty() && now.format == SwingStore::Format::Json) {
        QString err;
        if (SwingDocReader::writeSummarySidecarBody(swingDir, caches.summary, &err))
            wrote = true;
        else
            failed = err;
    }
    if (!failed.isEmpty())
        return status(WriteResult::Status::Failed, failed);
    return status(wrote ? WriteResult::Status::Written : WriteResult::Status::Unchanged);
}

WriteResult SwingStoreRecordingRepository::writeArchiveStub(ShotWriteKey, const ShotRef &shot, const QJsonObject &stub)
{
    return underSessionLock(shot, [&](const QString &swingDir) { return SwingDocWriter::writeArchiveStub(swingDir, stub); });
}

// ── The stub's review kept aside during a restore (the shot-ownership plan's phase 5) ────────────────────────────

QString SwingStoreRecordingRepository::stubReviewFileName() { return QStringLiteral(".pinpoint-stub-review.json"); }

namespace {
constexpr const char *kStubReviewSchema = "pinpoint.stubreview/1";
}

WriteResult SwingStoreRecordingRepository::keepStubReview(ShotWriteKey, const ShotRef &shot, const KeptStubReview &kept)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));   // joins the restore's own hold (J-47)
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    const QJsonObject file{
        { QStringLiteral("schema"), QString::fromLatin1(kStubReviewSchema) },
        { QStringLiteral("review"), kept.review } };
    const AtomicWriteResult w = atomicWrite(swingDir + QLatin1Char('/') + stubReviewFileName(),
                                            QJsonDocument(file).toJson(QJsonDocument::Compact),
                                            AtomicWriteOptions::intoExistingFolder());
    return w.ok ? status(WriteResult::Status::Written) : status(WriteResult::Status::Failed, w.error);
}

std::optional<KeptStubReview> SwingStoreRecordingRepository::keptStubReview(const ShotRef &shot)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return std::nullopt;
    QFile f(swingDir + QLatin1Char('/') + stubReviewFileName());
    if (!f.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    if (o.value(QStringLiteral("schema")).toString() != QLatin1String(kStubReviewSchema))
        return std::nullopt;
    KeptStubReview k;
    k.review = o.value(QStringLiteral("review")).toObject();
    return k;
}

WriteResult SwingStoreRecordingRepository::releaseStubReview(ShotWriteKey, const ShotRef &shot)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    const QString path = swingDir + QLatin1Char('/') + stubReviewFileName();
    if (!QFileInfo::exists(path))
        return status(WriteResult::Status::Unchanged);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    return QFile::remove(path) ? status(WriteResult::Status::Written)
                               : status(WriteResult::Status::Failed, QStringLiteral("cannot remove %1").arg(path));
}

// ── The markup truth (FILE-SHOT-12) ──────────────────────────────────────────────────────────────

QString SwingStoreRecordingRepository::truthFileName(TruthView view)
{
    return view == TruthView::DownTheLine ? QStringLiteral("truth_dtl.json") : QStringLiteral("truth.json");
}

namespace {

QJsonObject readTruthFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    return pe.error == QJsonParseError::NoError && doc.isObject() ? doc.object() : QJsonObject();
}

// A TEST'S HOLD (pps_truth_test P7): with PINPOINT_TEST_TRUTH_HOLD set, the write stops here, after the replace rule's
// check and under the session's lock, until that file exists (<file>.held says it has stopped; 30 s at most). Inert
// unless the variable is set.
void holdForTest()
{
    const QString hold = qEnvironmentVariable("PINPOINT_TEST_TRUTH_HOLD");
    if (hold.isEmpty()) return;
    QFile held(hold + QStringLiteral(".held"));
    if (!held.open(QIODevice::WriteOnly)) return;   // no marker, no hold: the test then fails, never the write
    for (int i = 0; i < 600 && !QFile::exists(hold); ++i) QThread::msleep(50);
}

} // namespace

WriteResult SwingStoreRecordingRepository::writeTruth(ShotWriteKey, const ShotRef &shot, TruthView view, const QJsonObject &json,
                                                      const TruthReplaceRule &rule, bool *keptExisting)
{
    if (keptExisting) *keptExisting = false;
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (refusedByLock(lock, &refused))
        return refused;
    // The replace rule, checked under the lock with the write: nothing lands between the two.
    if (rule.onlySources) {
        const QJsonObject now = readTruthFile(swingDir + QLatin1Char('/') + truthFileName(view));
        const QString source = now.value(QStringLiteral("meta")).toObject().value(QStringLiteral("source")).toString();
        if (!now.isEmpty() && !rule.sources.contains(source)) {
            if (keptExisting) *keptExisting = true;
            return status(WriteResult::Status::Failed,
                          QStringLiteral("refusing to replace the %1 of %2: its source is %3, not %4 (hand labels?)")
                              .arg(truthFileName(view), swingDir, source.isEmpty() ? QStringLiteral("not given") : source,
                                   rule.sources.join(QStringLiteral(" or "))));
        }
    }
    holdForTest();
    // Indented, as the markup tool always wrote it (SwingLab's label.py / score.py read it). Into the
    // swing folder as it is: a folder that has gone is not made again around a lone truth file.
    const AtomicWriteResult w = atomicWrite(swingDir + QLatin1Char('/') + truthFileName(view),
                                            QJsonDocument(json).toJson(QJsonDocument::Indented),
                                            AtomicWriteOptions::intoExistingFolder());
    return w.ok ? status(WriteResult::Status::Written)
                : status(WriteResult::Status::Failed, w.detail.isEmpty() ? w.error : w.error + QStringLiteral(" (") + w.detail + QLatin1Char(')'));
}

QJsonObject SwingStoreRecordingRepository::truth(const ShotRef &shot, TruthView view)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return {};
    return readTruthFile(swingDir + QLatin1Char('/') + truthFileName(view));
}

// ── The one-off migration, and the shot kind ─────────────────────────────────────────────────────

WriteResult SwingStoreRecordingRepository::backfillAnalysisContext(ShotWriteKey, const ShotRef &shot,
                                                                   const AthleteRecordFacts &facts,
                                                                   const PersistOptions &options)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return status(WriteResult::Status::Failed, why);
    FolderLock lock(sessionFolderOf(swingDir));
    WriteResult refused;
    if (!options.dryRun && refusedByLock(lock, &refused))
        return refused;
    return backfillAnalysisContext(swingDir, facts, options);
}

WriteResult SwingStoreRecordingRepository::backfillAnalysisContext(const QString &swingDir,
                                                                   const AthleteRecordFacts &facts,
                                                                   const PersistOptions &options)
{
    return SwingDocWriter::recordBackfilledContext(swingDir, facts, options.dryRun);
}

bool SwingStoreRecordingRepository::isDeviceOnly(const ShotRef &shot)
{
    QString why;
    const QString swingDir = folderOf(shot, &why);
    if (swingDir.isEmpty())
        return false;   // not found: not known to be device-only (every write would refuse it anyway)
    return isDeviceOnly(swingDir);
}

bool SwingStoreRecordingRepository::isDeviceOnly(const QString &swingDir)
{
    // The one classification (recording_header.h): the recorded shot kind, else, for a document
    // older than the field, today's content rule. No document reads as captured (not device-only).
    return readShotKind(SwingStore::load(swingDir)).kind == recording::ShotKind::DeviceOnly;
}

} // namespace pinpoint
