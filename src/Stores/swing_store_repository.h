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

// SwingStoreRecordingRepository — RecordingRepository (src/DomainModel/recording_repository.h) on
// the swing store: the only code that writes a swing file, its archive stub and its markup truth
// (refactor step 1.4, keyed by ShotRef since step 2.4; information_model.md §8). SwingDocWriter's
// writes are private and this is their friend; SwingStore does the bytes.
//
// Created by the composition root — main.cpp, and each tool's main (lm_repair, pps_convert_library,
// swinglab_run, backfill_analysis_context), the archiver and the library converter for their own runs
// — over THE SessionRepository that names the shots' folders (the app's one SessionStore; a tool's
// own). Stateless apart from the writer's one-entry just-written cache (H-13, unchanged), so one
// instance serves every thread; it is cheap enough that a test makes its own.
//
// What each method does on top of the writer:
//   every method      resolves the shot's folder through SessionRepository::swingFolder (any thread);
//                     a shot it cannot resolve is Failed / empty, never guessed at
//   shotOfFolder      SessionRepository::openSwingFolder, and for a session without a session file and
//                     no athlete from the caller, the athlete who OWNS its folder (J-39; Mark,
//                     15 Nov 2026): setOwnerOf's resolver, else the folder's athlete.json; the swing's own
//                     `athlete.uuid` (its root alone) only when no owner is found
//   create            refuses to overwrite a document a newer build saved (when one is there)
//   writeAnalysis     the re-analysis write-back: reads the document (the empty-document guard),
//                     sets both integrity verdicts on it (nullptr withdraws one), writes the
//                     analysis (the pose tracks always: #379 step 15); a launch-monitor-only shot has its
//                     launch monitor rows derived again instead
//   convert           SwingStore's verified conversion, in the domain's terms
//   writeArchiveStub  the stub as given (no summary rebuild), refused for a read-only document
//   readSummary       the cheap read, writing nothing: a JSON-era summary it parsed handed back for the Shot to keep
//   writeShotCaches   the shot's caches (the phase grid, a JSON-era summary), through its Shot only: a short lock wait on a
//                     worker, one try and no wait on the Shot's own thread (best-effort), never with the archive marker
//                     there, never over a document rewritten since its read
//   writeTruth/truth  truth.json / truth_dtl.json, written whole through atomicWrite (src/Core)
//   backfillAnalysisContext  the step-1 backfill (DEC-34): the writer's recordBackfilledContext
//
// THE SESSION'S LOCK (step 2.8b; brief §4.9, D11; J-36, J-47): every write above takes the advisory lock of
// the shot's SESSION folder (FolderLock, <session>/.pinpoint-lock) for that one write, and lets it go after
// (J-11). A lock another writer holds past the wait (5 s) refuses the write as WriteResult::Status::Locked —
// a tool's write-back meeting the app, or the app meeting a tool, the other machine or the archiver on
// another thread. The lock is joined, not waited for, when THIS thread already holds it (FolderLock::
// lockOrJoin): the archiver's own stub, conversion and review merge, written inside its hold of the session.
// A dry run (writeAnalysis, backfillAnalysisContext) writes nothing and takes no lock, so it leaves no lock
// file in a folder it only read. A folder where no lock can be made at all is left to the write to decide.
//
// A TOOL'S OWN OUTPUT is not a shot: writeOutsideLibrary writes a document into a folder that is no
// session's (SwingLab's research outputs), by path, and is not on the interface.
//
// Adapters ring (src/Stores).

#include "../DomainModel/recording_repository.h"
#include "capture_writers.h"   // CaptureWriters: the video and sensor-stream writers, handed in (#379 step 15)

#include <functional>

namespace pinpoint {

class FolderLock;
class SessionRepository;

class SwingStoreRecordingRepository final : public RecordingRepository {
public:
    explicit SwingStoreRecordingRepository(SessionRepository &sessions) : m_sessions(&sessions) {}

    // THE OWNER OF A LEGACY SESSION (J-39; confirmed by Mark, 15 Nov 2026): D3's id is derived from the athlete who
    // OWNS the session's folder. shotOfFolder asks, in order: the caller's athlete; this resolver (the
    // app's: the current athlete, when the folder is theirs — the athlete the app's session list derives
    // the same id from); the athlete folder's athlete.json (AthleteFiles::read, the one reader); and only then the
    // athlete the swing's own header records. Owner thread, like shotOfFolder.
    using OwnerOf = std::function<AthleteId(const QString &athleteFolder)>;
    void setOwnerOf(OwnerOf ownerOf) { m_ownerOf = std::move(ownerOf); }
    // That chain for an athlete folder (shotOfFolder's, without the caller's athlete): the resolver, then
    // athlete.json, then the athlete `swingDir`'s header records (skipped when it is empty). Null when none
    // does. For a caller that holds the athlete's folder and lists its sessions (SessionStore::enumerateFolder;
    // step 2.7a), which names one of its swings.
    AthleteId legacyOwnerOf(const QString &athleteFolder, const QString &swingDir = {}) const;

    // When a swing's capture ended (recording_header.h's captureEndUtcOf, on the document's root alone);
    // invalid when it records none. What SessionStore infers a crash-left session's end from (J-18): the
    // composition root hands it this, so the session store reads no swing document itself. Any thread.
    static QDateTime captureEndOf(const QString &swingDir);

    // A TOOL'S READ (the shot-ownership plan's phase 3; SessionStore::ToolAccess): set only by the tools' one composition
    // root. Every write refuses (ReadOnly), before any lock is taken, so a read-only tool writes nothing into the corpus or
    // the library, a lock file included. The app never sets it.
    void setReadOnly(bool on) { m_readOnly = on; }

    // Tests: how long a write waits for another writer's lock (default FolderLock::kWaitMs).
    void setLockWaitForTest(int ms) { m_lockWaitMs = ms; }

    // The markup truth's file names (FILE-SHOT-12): "truth.json" (face-on), "truth_dtl.json".
    static QString truthFileName(TruthView view);

    // NOT A SHOT: a document a tool writes into its own output folder (SwingLab's result and
    // --doc-blocks scratch), through the same writer, so it is exactly what a library write would
    // store. Never a library folder: a folder that is a swing folder, or inside one, is refused (Failed; the --out
    // guard's rule, ToolFiles::insideSwingFolder).
    static WriteResult writeOutsideLibrary(const QString &folder, const NewRecording &recording,
                                           const PersistOptions &options = {});

    ShotRef shotOfFolder(const QString &swingDir, const AthleteId &legacyAthlete = {}) override;
    QString swingFolder(const ShotRef &shot) const override;

    WriteResult create(ShotWriteKey, const ShotRef &shot, const NewRecording &recording,
                       const PersistOptions &options = {}) override;
    WriteResult create(ShotWriteKey, const ShotRef &shot, const lm::LaunchMonitorReading &reading,
                       const DeviceOnlyMeta &meta) override;
    WriteResult create(ShotWriteKey, const ShotRef &shot, const DeviceOnlyMeta &facts) override;

    // THE CAPTURE WRITERS (#379 step 15): the video writer and the sensor-stream writer, which read the Buffer's window
    // and so are not in this library; the composition root hands them in (liveCaptureWriters, capture_writers.h). Without
    // them a captured shot's media and sensor streams are not written, and the write says so.
    void setCaptureWriters(CaptureWriters writers) { m_writers = std::move(writers); }
    MediaWritten    writeMedia(ShotWriteKey, const ShotRef &shot, const CapturedMedia &media) override;
    DocumentWritten createFromCapture(ShotWriteKey, const ShotRef &shot, const FirstDocument &document,
                                      const PersistOptions &options = {}) override;
    WriteResult     writeClipFile(ShotWriteKey, const ShotRef &shot, const QString &fileName, const QByteArray &bytes) override;

    WriteResult completeCapture(ShotWriteKey, const ShotRef &shot, const lm::LaunchMonitorReading &reading,
                                const QJsonObject &followedClub = {},
                                bool *clubReplaced = nullptr) override;
    WriteResult completeCapture(ShotWriteKey, const ShotRef &shot, const StreamArrival &arrival) override;

    WriteResult writeAnalysis(ShotWriteKey, const ShotRef &shot, const AnalysisOutcome &outcome,
                              const PersistOptions &options = {}) override;

    WriteResult editReview(ShotWriteKey, const ShotRef &shot, const ReviewEdit &edit) override;
    ShotReview  readReview(const ShotRef &shot) override;
    ShotSummary readSummary(const ShotRef &shot, bool parseIfUnindexed = true, ShotCaches *rebuilt = nullptr) override;
    analysis::MeasurementSet readMeasurements(const ShotRef &shot) override;

    ConversionResult convert(ShotWriteKey, const ShotRef &shot, bool deleteJson) override;

    WriteResult writeShotCaches(ShotWriteKey, const ShotRef &shot, const ShotCaches &caches, CacheLockWait wait) override;

    WriteResult writeArchiveStub(ShotWriteKey, const ShotRef &shot, const QJsonObject &stub) override;
    WriteResult                   keepStubReview(ShotWriteKey, const ShotRef &shot, const KeptStubReview &kept) override;
    std::optional<KeptStubReview> keptStubReview(const ShotRef &shot) override;
    WriteResult                   releaseStubReview(ShotWriteKey, const ShotRef &shot) override;
    // <swing>/.pinpoint-stub-review.json (FILE-SHOT; the shot-ownership plan's phase 5).
    static QString stubReviewFileName();

    WriteResult writeTruth(ShotWriteKey, const ShotRef &shot, TruthView view, const QJsonObject &json, const TruthReplaceRule &rule = {},
                           bool *keptExisting = nullptr) override;
    QJsonObject truth(const ShotRef &shot, TruthView view) override;

    WriteResult backfillAnalysisContext(ShotWriteKey, const ShotRef &shot, const AthleteRecordFacts &facts,
                                        const PersistOptions &options = {}) override;

    bool isDeviceOnly(const ShotRef &shot) override;

private:
    // Each write and read on the folder the ShotRef resolved to: the bodies of the forms above.
    WriteResult create(const QString &swingDir, const NewRecording &recording,
                       const PersistOptions &options);
    WriteResult create(const QString &swingDir, const lm::LaunchMonitorReading &reading,
                       const DeviceOnlyMeta &meta);
    WriteResult completeCapture(const QString &swingDir, const lm::LaunchMonitorReading &reading,
                                const QJsonObject &followedClub, bool *clubReplaced);
    WriteResult completeCapture(const QString &swingDir, const StreamArrival &arrival);
    WriteResult writeAnalysis(const QString &swingDir, const AnalysisOutcome &outcome,
                              const PersistOptions &options);
    WriteResult editReview(const QString &swingDir, const ReviewEdit &edit);
    ConversionResult convert(const QString &swingDir, bool deleteJson);
    WriteResult backfillAnalysisContext(const QString &swingDir, const AthleteRecordFacts &facts,
                                        const PersistOptions &options);
    bool isDeviceOnly(const QString &swingDir);

    // The shot's folder, or "" with *why set.
    QString folderOf(const ShotRef &shot, QString *why) const;
    // A write of the shot's swing under its session's lock (editReview, writeArchiveStub): Failed when the shot cannot be
    // resolved, the lock's refusal when another writer holds the session; else `write` on the swing's folder.
    WriteResult underSessionLock(const ShotRef &shot, const std::function<WriteResult(const QString &swingDir)> &write);
    // The session folder a swing folder is in (its lock guards the swing's files).
    static QString sessionFolderOf(const QString &swingDir);
    // Take (or join) the session's lock for one write; true, with *refused set, when another writer holds it.
    bool refusedByLock(FolderLock &lock, WriteResult *refused) const;

    SessionRepository *m_sessions;
    CaptureWriters     m_writers;
    OwnerOf            m_ownerOf;
    int                m_lockWaitMs = -1;   // -1: FolderLock::kWaitMs
    bool               m_readOnly   = false;   // a tool's read (setReadOnly)
};

} // namespace pinpoint
