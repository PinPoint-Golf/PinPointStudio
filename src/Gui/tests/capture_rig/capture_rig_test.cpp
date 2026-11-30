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

// capture_rig_test: the real ShotProcessor, driven by synthetic streams, with no device and a scratch library
// (#394, step 80; docs/implementation/platform_d_capture_seam.md, T1). Built only in a Debug app tree with
// PP_CAPTURE_RIG=ON (cmake/PinPointCaptureRig.cmake), because it compiles the app's own sources.
//
// The composition is main.cpp's, cut to what a shot passes through: the event buffer, the settings, the session and
// swing stores, the athlete store and its callables, the Rig, the two device managers under the headless switch (no
// camera is enumerated and no Bluetooth scan runs), the carousel model and the shot processor, wired as main.cpp wires
// them. Every store is the scratch one IsolatedStores makes; the library is its library root.
//
// The cases are named in docs/implementation/platform_refactor/duties/DUTIES-shot_processor.md:
//   R1  one camera-less synthetic swing: the trigger and its allocation, the post-roll, the freeze, the analysis
//       (which has nothing to read), the join, the carousel card and the return to capturing;
//   R2  two runs of the same swing come to the same thing, in words that name no time and no absolute path;
//   R3  one synthetic swing saved, with the stand-in camera: exported, its document written and read back (the
//       degraded path: the frames hold no golfer, so the analysis fails and the shot is announced as failed);
//   R4  two saved runs record the same things;
//   R5  a processed shot: a skip-analysis capture, exported and written, announced as processed;
//   D1  a stand-in deferred source is reserved, polled and collected (the gather is reachable);
//   T1  the post-roll per source; T2 the window's bounds frozen at the planned pause (the trigger + the post-roll), and
//       the resume guard during the gather;
//   T3  reserve at detection, collect at the gather; T4 the gather's own deadline, past the library's, Imu and Manual;
//   T5  a GUI stall in the post-roll longer than the post-roll: the window stays anchored to the planned pause;
//   T6  a teardown with the shot's session gone (its Shot with it) while its media are written: the teardown waits;
//   T7  a slow allocation (the session's lock held by another writer): the pause is on time, the shot still allocated
//       in its session with its trigger's facts (#425: allocated after the pause);
//   X1  a video writer that throws: a failed media write, the app goes on, the shot still saved with its sensors;
//   W1  the first write (R-REC-1), W2 the staged writes (allocated after the pause); W3 the Recording read once at the
//       freeze; W4 a session folder that cannot be written (blocked, a card with no document);
//   READY1 the trigger arms only once every device's buffer is active again; ONE1 one shot at a time (#281, by design);
//   DROP1 a device lost mid-session (a camera unplugged) does not hold "not ready";
//   E1  End with a shot in flight: it lands in the session it was hit in (#188; #396 step 90); E2 End in its post-roll,
//       in the app's order (dropped, then End): nothing left, the session's use let go, the empty session discarded;
//   E3  a shot dropped before its document leaves nothing: none allocated in its post-roll, its allocation given back
//       in its analysis, its number not issued again; E4 End anyway on a
//       session's only shot: nothing left, the session discarded; E5 the library re-pointed with a shot in flight (D7);
//   LM1 a launch-monitor reading before the join, LM2 after it: the live row names its device at once, before End (#192);
//   LM3 a camera-less shot that saves nothing, rescued by its reading (the device-only document, with the golfer's
//       handedness; EVT-01; saved); LM4 the same with the reading after the join, and after End;
//   LM5 a dropped shot's reading: nothing written, no notice, and the next shot pairs with its own (#396 step 92);
//   LM6 a late reading after a switch of golfer: the document names the golfer who hit the shot;
//   LM7 a late reading after a change of club and End: the document carries the shot's club and session type;
//   --xfail <issue>: the known bugs, each written to the right behaviour and expected to fail: #53 (a shot whose impact
//       lies before ready is taken).
// The stand-ins (step 81): the camera, VideoInputStandIn, registered with the device enumerator and created only in
// this build; the deferred source, StandInDeferredSource below, handed to the processor beside the sensor manager's;
// and the launch monitor (#396 step 92), StandInLaunchMonitor, which makeLaunchMonitor creates only in this build: the
// rig hands it the readings it delivers to the launch monitor's controller.
//
// Run it: cmake -DPP_CAPTURE_RIG=ON <Debug app tree>; cmake --build <tree> --target capture_rig_test;
//         ctest --test-dir <tree> -R capture_rig -V   (PINPOINT_LOG_STDERR=1 adds the app's log)

#include "../../../Core/tests/isolated_stores.h"
#include "../../../Core/folder_lock.h"   // T7: another writer holds the session's lock

#include "app_settings.h"
#include "athlete_controller.h"
#include "camera_instance.h"
#include "camera_manager.h"
#include "event_buffer.h"
#include "imu_manager.h"
#include "imu_sample.h"
#include "launch_monitor_controller.h"
#include "notification_center.h"
#include "PpMessageLog.h"
#include "session_controller.h"
#include "shot_controller.h"
#include "shot_list_model.h"
#include "shot_processor.h"
#include "deferred_source.h"
#include "device_enumerator.h"
#include "video_input_standin.h"
#include "../../../Stores/swing_doc.h"
#include "../../../Stores/recording_header.h"   // readRigReference: the rig block read back (#379 step 15)
#include "../../../App/app.h"                      // AthleteCallables, and the door to the Shots (App)
#include "../../../App/session_shot_source.h"       // the carousel's port onto a Session, as main.cpp makes it
#include "../../../LaunchMonitor/launch_monitor_standin.h"
#include "../../../Stores/swing_store.h"
#include "../../../DomainModel/athlete.h"
#include "../../../DomainModel/rig.h"
#include "../../../DomainModel/session.h"
#include "../../../Stores/athlete_store.h"
#include "../../../Stores/rig_store.h"
#include "../../../Stores/rule_data_install.h"
#include "../../../Stores/session_store.h"
#include "../../../Stores/swing_store_repository.h"
#include "../../../Stores/capture_writers.h"   // the writers the repository is handed (#379 step 15)
#include "../../../Gui/shot/ppcp_clip_filer.h"
#include "../../../Ppcp/ppcp_import_ledger.h"
#include "../../../Vocabulary/Metrics/metric_catalogue.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSemaphore>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {

int g_fail = 0;
void check(bool ok, const QString &label)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", qPrintable(label));
    std::fflush(stdout);
    if (!ok) ++g_fail;
}

// Runs the event loop until `done` holds or `ms` pass. True when it held.
template <typename Pred> bool waitFor(Pred done, int ms)
{
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed() > ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return true;
}

// A synthetic stream: a 200 Hz inertial lane on the buffer, written from its own thread while the buffer captures
// (a write slot is refused while it is paused, as a real producer's is). No sensor object stands behind it, so no
// analysis binding reads it: it is the window's content, not a swing.
class SyntheticImuLane
{
public:
    explicit SyntheticImuLane(pinpoint::EventBuffer &buffer) : m_buffer(buffer)
    {
        using namespace std::chrono_literals;
        pinpoint::SourceDescriptor d;
        d.name                     = "rig-imu";
        d.identifier               = "rig-imu";   // keys its session-lifetime count, as a real device's is
        d.window_duration          = 5000ms;
        d.expected_interarrival_us = std::chrono::microseconds(5000);
        pinpoint::ImuFormat f;
        f.device         = pinpoint::DeviceKind::IMU_WitMotion;
        f.sample_rate_hz = 200;
        f.packet_bytes   = sizeof(pinpoint::ImuSample);
        d.format.device  = pinpoint::DeviceKind::IMU_WitMotion;
        d.format.format  = f;
        m_id = m_buffer.registerSource(d);
        m_thread = std::thread([this] {
            uint64_t n = 0;
            while (m_running.load(std::memory_order_relaxed)) {
                if (m_silent.load(std::memory_order_relaxed)) {
                    std::this_thread::sleep_for(std::chrono::microseconds(5000));
                    continue;
                }
                auto slot = m_buffer.acquireWriteSlot(m_id);
                if (slot.valid && slot.capacity >= sizeof(pinpoint::ImuSample)) {
                    pinpoint::ImuSample s{};
                    s.accel_z = 1.0f;
                    s.gyro_z  = float(std::sin(double(n) * 0.01));
                    s.quat_w  = 1.0f;
                    std::memcpy(slot.data, &s, sizeof(s));
                    *slot.bytes_written = sizeof(s);
                    *slot.timestamp_us  = pinpoint::EventBuffer::nowMicros();
                    m_buffer.publish(m_id, slot.sequence);
                    ++n;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(5000));
            }
        });
    }
    ~SyntheticImuLane()
    {
        m_running.store(false);
        if (m_thread.joinable()) m_thread.join();
    }
    pinpoint::SourceId id() const { return m_id; }
    // The lane stops sending (it stays registered): a shot after it holds no sensor sample (#379 step 15).
    void silence() { m_silent.store(true); }

private:
    pinpoint::EventBuffer &m_buffer;
    pinpoint::SourceId     m_id = pinpoint::kInvalidSourceId;
    std::atomic_bool       m_running{true};
    std::atomic_bool       m_silent{false};
    std::thread            m_thread;
};

// A STAND-IN DEFERRED SOURCE (DeferredSource; the HackMotion's part in a shot): it records when it is reserved, polled
// and collected, and stays pending for `holdMs` after its reservation (forever when negative), so a test can hold the
// gather open. It returns no block, so nothing is stitched: the window is the ring's, as with a refused pull.
class StandInDeferredSource : public pinpoint::DeferredSource
{
public:
    explicit StandInDeferredSource(int holdMs) : m_holdMs(holdMs) {}

    QString deviceId() const override { return QStringLiteral("standin-deferred-0"); }
    void reserveHistory(qint64 impactUs, qint64 deadlineUs) override
    {
        ++reserves;
        reservedImpactUs   = impactUs;
        reservedDeadlineUs = deadlineUs;
        reservedAtUs       = pinpoint::EventBuffer::nowMicros();
        m_pending          = true;
    }
    bool historyPending() const override
    {
        ++polls;
        if (!m_pending) return false;
        return m_holdMs < 0 || pinpoint::EventBuffer::nowMicros() - reservedAtUs < qint64(m_holdMs) * 1000;
    }
    pinpoint::hm::HistoryResult takeHistoryResult() override
    {
        ++takes;
        takenAtUs = pinpoint::EventBuffer::nowMicros();
        m_pending = false;
        return {};
    }
    pinpoint::SourceId deferredLane(int) const override { return pinpoint::kInvalidSourceId; }

    int            reserves = 0, takes = 0;
    mutable int    polls = 0;
    qint64         reservedImpactUs = -1, reservedDeadlineUs = -1, reservedAtUs = -1, takenAtUs = -1;

private:
    int  m_holdMs;
    bool m_pending = false;
};

// main.cpp's composition, cut to the shot's path. Members are declared in main.cpp's order, so they are destroyed in
// its reverse: the processor first (it joins its workers), the buffer last.
struct Rig {
    // `run`: this run's own folder inside the scratch stores, holding its library and its rig, so two runs share
    // nothing on disk.
    Rig(const pinpoint::test::IsolatedStores &iso, const QString &run)
        : library(iso.libraryRoot() + QLatin1Char('/') + run)
        , athleteStore([this] { return appSettings.athleteLibraryPath(); }, &sessionStore)
        , rigStore(iso.rigDir() + QLatin1Char('/') + run,
                   { RigStore::Group::Cameras, RigStore::Group::ClubLengthPrior, RigStore::Group::Sensors })
        , rig(rigStore)
    {
        // ⚠ NEVER THE SYSTEM TRASH. A session ended with nothing in it is discarded, and the stores move a discard to
        // the system trash where the volume has one: the scratch library is on the boot volume, so without these the
        // rig would put its sessions in the machine's Trash. Off, they go to the library's own .pinpoint-trash.
        sessionStore.setOsTrashForTest(false);
        athleteStore.setOsTrashForTest(false);
        if (!iso.contains(library) || !QDir().mkpath(library) || !QDir().mkpath(rigStore.folder()))
            qFatal("capture_rig_test: the run's folders are not in the scratch stores");
        eventBuffer.start();
        appSettings.setAthleteLibraryPath(library);
        sessionStore.setCaptureEndReader(&pinpoint::SwingStoreRecordingRepository::captureEndOf);
        athleteStore.setShotDoors({ &recordingRepository, {} });
        callables = pinpoint::AthleteCallables{
            [this] { return athleteStore.list(); },
            [this](const pinpoint::AthleteId &id) { return athleteStore.load(id); },
            [this](const pinpoint::AthleteRecord &record, pinpoint::WriteResult *result) {
                const pinpoint::AthleteCreateResult made = pinpoint::Athlete::create(athleteStore, record);
                if (result) *result = made.result;
                return made.athlete;
            },
            [this](const pinpoint::SessionOwner &owner) { return athleteStore.readActivity(owner); },
            [this](bool create, pinpoint::WriteResult *result) { return pinpoint::Athlete::unassigned(athleteStore, create, result); },
        };
        rig.load();
        athleteController.setCallables(callables);

        imuManager    = std::make_unique<ImuManager>(&eventBuffer, &appSettings);
        imuManager->attachRig(&rig, &rig, rig.parts());
        cameraManager = std::make_unique<CameraManager>(&eventBuffer, &appSettings);
        // Told of every change to the Rig, as main.cpp tells them (#379 step 15: a camera's set-up changed through the
        // Rig reaches the live camera, so its stream's set-up and the rig block agree).
        QObject::connect(&rig, &pinpoint::Rig::rigChanged, imuManager.get(), [this] { imuManager->rigStateChanged(rig.parts()); });
        QObject::connect(&rig, &pinpoint::Rig::rigChanged, cameraManager.get(),
                         [this] { cameraManager->rigStateChanged(rig.parts()); });
        cameraManager->attachRig(&rig, rig.parts());
        sessionController = std::make_unique<SessionController>(&athleteController);
        // The shot marker's source, as main.cpp registers it; then the capture intent, as main.cpp applies it.
        shotController = std::make_unique<ShotController>(&eventBuffer, sessionController.get());
        shotController->setDeviceSources([this] {   // as main.cpp hands them
            return cameraManager->deliveringSources() + imuManager->deliveringSources();
        });
        lane           = std::make_unique<SyntheticImuLane>(eventBuffer);
        cameraManager->applyCaptureIntent();

        // The writers that read the frozen window (#379 step 15), as main.cpp hands them to the repository: the Shot's
        // first write calls them; capture holds no repository.
        recordingRepository.setCaptureWriters(writersForTest.video ? writersForTest : pinpoint::liveCaptureWriters());
        processor = std::make_unique<ShotProcessor>(&eventBuffer, cameraManager.get(), imuManager.get(), &appSettings,
                                                    &athleteController, sessionController.get(), &shotModel);
        processor->attachRig(&rig, &rig.parts(), rig.id());
        processor->setUnassignedAthlete(callables.unassigned);
        // As main.cpp hands the sensor manager's, with the test's stand-ins after them.
        processor->setDeferredSources([this] {
            QVector<pinpoint::DeferredSource *> v = imuManager->deferredSources();
            for (StandInDeferredSource *d : standInSources) v.push_back(d);
            return v;
        });
        cameraManager->setShotProcessor(processor.get());
        imuManager->setShotProcessor(processor.get());
        // The shot trigger's wiring, as main.cpp makes it: a sensor's buffer change re-applies the capture intent; every
        // buffer change re-evaluates the trigger; the processor's busy state disarms it; a detected shot drives the
        // processor. (A case may still call the processor's onShotDetected itself, past the trigger's gate.)
        QObject::connect(imuManager.get(), &ImuManager::bufferStateChanged, cameraManager.get(),
                         &CameraManager::applyCaptureIntent);
        QObject::connect(cameraManager.get(), &CameraManager::bufferStateChanged, shotController.get(),
                         &ShotController::reevaluateArmed);
        QObject::connect(shotController.get(), &ShotController::shotDetected, processor.get(),
                         &ShotProcessor::onShotDetected);
        QObject::connect(processor.get(), &ShotProcessor::busyChanged, shotController.get(),
                         [this] { shotController->setProcessorBusy(processor->busy()); });

        QObject::connect(processor.get(), &ShotProcessor::shotProcessed, [this](int id, const QString &dir) {
            ++processed; lastShotId = id; lastSwingDir = dir;
        });
        QObject::connect(processor.get(), &ShotProcessor::shotFailed, [this](const QString &e) { ++failed; lastError = e; });
        QObject::connect(processor.get(), &ShotProcessor::shotOutcome, [this](int, bool exportOk, bool analysisOk) {
            ++outcomes; lastExportOk = exportOk; lastAnalysisOk = analysisOk;
        });
        // Each state the processor passes through, with the buffer's state as it enters it.
        QObject::connect(processor.get(), &ShotProcessor::stateChanged, [this] {
            stateAtUs << pinpoint::EventBuffer::nowMicros();
            stateAtWallMs << QDateTime::currentMSecsSinceEpoch();
            states << processor->stateName();
            bufferAtState << (eventBuffer.state() == pinpoint::BufferState::Paused ? QStringLiteral("paused")
                                                                                     : QStringLiteral("capturing"));
        });
        QObject::connect(processor.get(), &ShotProcessor::shotDocumentAnnounced,
                         [this](const pinpoint::ShotRef &shot) {
                             ++announced; announcedShots << shot; events << QStringLiteral("announced");
                         });
        // The order the shot's stages are announced in.
        QObject::connect(processor.get(), &ShotProcessor::analysisFailed, [this] { events << QStringLiteral("analysisFailed"); });
        QObject::connect(processor.get(), &ShotProcessor::swingSaved, [this] { events << QStringLiteral("mediaSaved"); });
        QObject::connect(processor.get(), &ShotProcessor::shotProcessed, [this] { events << QStringLiteral("processed"); });
        QObject::connect(processor.get(), &ShotProcessor::shotFailed, [this] { events << QStringLiteral("failed"); });
        QObject::connect(processor.get(), &ShotProcessor::shotOutcome, [this] { events << QStringLiteral("outcome"); });
        QObject::connect(processor.get(), &ShotProcessor::shotOutcome, [this](int, bool, bool, bool saved) {
            lastSaved = saved;
        });

        // THE LAUNCH MONITOR (#396 step 92), as main.cpp wires it: its controller over the stand-in connector, the door
        // to the Shots (`app`), the capture service's device-only shot, and the processor's terminal statements.
        app.setAthletes([this] { return athleteStore.heldAthletes(); });
        lm = std::make_unique<LaunchMonitorController>(&appSettings, &shotModel, &athleteController,
                                                       sessionController.get(), cameraManager.get());
        wireLaunchMonitor();
        lm->setMissedSwingNotices(&notices, [] { return false; });
        QObject::connect(processor.get(), &ShotProcessor::busyChanged, lm.get(),
                         [this] { lm->setPipelineBusy(processor->busy()); });
        QObject::connect(lm.get(), &LaunchMonitorController::readingApplied, [this] { ++readingsApplied; });
        QObject::connect(lm.get(), &LaunchMonitorController::deviceOnlyShotSaved, [this] { ++deviceOnlySaved; });
        // THE PHONE FILER (#379 step 15), as main.cpp wires it: its ledger in the run's own folder, the Shots' door, and the
        // processor's terminal statements. It writes nothing itself: the clip's bytes and its arrival are its Shot's.
        ledger.setPath(QDir(rigStore.folder()).filePath(QStringLiteral("ppcp-ledger.json")).toStdString());
        filer.setLedger(&ledger);
        filer.setShotCommands(&app);
        QObject::connect(processor.get(), &ShotProcessor::shotProcessed, &filer,
                         [this](int, const QString &dir) { filer.onSwingReady(dir); });
        QObject::connect(processor.get(), &ShotProcessor::shotFailed, &filer, [this](const QString &) {
            const QString dir = processor->lastSwingDir();
            if (dir.isEmpty()) filer.onSwingFailed();
            else               filer.onSwingReady(dir);
        });
        // The carousel shows the session the app names live, through its port (main.cpp's shotSourceFor).
        shotModel.setSourceFactory([this](const QString &folder) { return pinpoint::shotSourceOf(app.sessionAt(folder)); });
    }
    ~Rig()
    {
        if (processor) processor->finishNowBlocking();
        processor.reset();
        lane.reset();
        shotController.reset();
    }

    // The golfer's Start, as app.state's doors make it (main.cpp): the capture session's folder, then the cameras'
    // capture intent on, which resumes the buffer; the carousel then shows that session, as app.state's live session.
    // A shot with NOTHING CAPTURED (#379 step 15): the synthetic sensor lane falls silent, and the window it ages out of
    // is waited out, so the next shot's window holds no camera frame and no sensor sample. (A camera-less shot that the
    // lane still sends into keeps its sensor streams: R1.)
    void nothingCaptured()
    {
        if (lane) lane->silence();
        waitFor([] { return false; }, 4600);
    }

    void start(bool extend = false)
    {
        processor->beginSessionFolder(/*sessionType=*/0, extend);
        cameraManager->startCapture();
        shotModel.showSession(processor->activeSessionDir());
    }

    // The launch monitor's wiring, as main.cpp's.
    void wireLaunchMonitor();

    // The stand-in connector the controller holds, and a reading delivered through it.
    static void deliver(const pinpoint::lm::LaunchMonitorReading &reading)
    {
        if (auto *m = pinpoint::lm::StandInLaunchMonitor::current())
            m->deliver(reading);
        else
            check(false, "the stand-in launch monitor is the controller's connector");
    }

    // A shot detected NOW (as ShotController::shotDetected reaches the processor and the launch monitor in main.cpp),
    // without waiting for it. True when the processor took it.
    bool trigger(int backMs = 300, int sessionType = 0)
    {
        const qint64 impact = pinpoint::EventBuffer::nowMicros() - qint64(backMs) * 1000;
        lastImpactUs  = impact;
        lastTriggerUs = pinpoint::EventBuffer::nowMicros();
        lastTriggerWallMs = QDateTime::currentMSecsSinceEpoch();
        processor->onShotDetected(ShotController::Source::Manual, impact, sessionType);
        lm->onShotDetected(lastTriggerWallMs - backMs);
        return processor->busy();
    }
    bool idle(int timeoutMs = 60000) { return waitFor([this] { return !processor->busy(); }, timeoutMs); }

    // The stand-in camera, connected and recording, as a golfer's Connect and the session's start make it (the
    // camera manager's setSelected and startAll). main() registered it with the device enumerator, so the manager
    // listed it; it is the only camera listed. Waits until its frames reach the buffer.
    bool connectStandInCamera(int warmUpMs = 1500)
    {
        cameraManager->setSelected(0, true);
        cameraManager->startAll();
        const std::vector<CameraInstance *> live = cameraManager->liveCameraInstances();
        if (live.size() != 1) return false;
        CameraInstance *cam = live.front();
        // ⚠ THE CAMERA'S OWN FRAMES, by its source id: the synthetic inertial lane fills the buffer on its own.
        const bool flowing = waitFor([&] {
            const pinpoint::SourceId id = cam->sourceId();
            if (id == pinpoint::kInvalidSourceId || !eventBuffer.isCapturing()) return false;
            const auto recent = eventBuffer.snapshot(pinpoint::EventBuffer::nowMicros() - 500'000,
                                                     pinpoint::EventBuffer::nowMicros());
            return std::any_of(recent.begin(), recent.end(),
                               [id](const pinpoint::IndexEntry &e) { return e.source_id == id; });
        }, 10000);
        if (!flowing) return false;
        waitFor([] { return false; }, warmUpMs);   // a pre-roll of frames before the swing
        return true;
    }

    // A swing NOW, by the given source: its impact `backMs` before the trigger (a manual press is made after the
    // swing). Waits until the processor is idle again. True when it was.
    bool swing(ShotController::Source source = ShotController::Source::Manual, int backMs = 300, int timeoutMs = 60000)
    {
        const qint64 impact = pinpoint::EventBuffer::nowMicros() - qint64(backMs) * 1000;
        lastImpactUs  = impact;
        lastTriggerUs = pinpoint::EventBuffer::nowMicros();
        lastTriggerWallMs = QDateTime::currentMSecsSinceEpoch();
        processor->onShotDetected(source, impact, /*sessionType=*/0);
        if (lm) lm->onShotDetected(lastTriggerWallMs - backMs);
        if (!processor->busy()) return false;
        return waitFor([this] { return !processor->busy(); }, timeoutMs);
    }

    QString                                  library;
    pinpoint::EventBuffer                    eventBuffer;
    AppSettings                              appSettings;
    pinpoint::SessionStore                   sessionStore;
    pinpoint::SwingStoreRecordingRepository  recordingRepository{ sessionStore };
    pinpoint::AthleteStore                   athleteStore;
    pinpoint::AthleteCallables               callables;
    AthleteController                        athleteController;
    pinpoint::App                            app{ [this] { return athleteController.currentAthlete(); } };
    RigStore                                 rigStore;
    pinpoint::Rig                            rig;
    std::unique_ptr<ImuManager>              imuManager;
    std::unique_ptr<CameraManager>           cameraManager;
    std::unique_ptr<SessionController>       sessionController;
    std::unique_ptr<ShotController>          shotController;
    std::unique_ptr<SyntheticImuLane>        lane;
    ShotListModel                            shotModel;
    std::unique_ptr<ShotProcessor>           processor;
    NotificationCenter                       notices;   // the launch monitor's missed-swing notice goes here
    std::unique_ptr<LaunchMonitorController> lm;
    Ppcp::PpcpImportLedger                   ledger;   // the phone filer's, in the run's folder
    PpcpClipFiler                            filer;    // the phone filer (#379 step 15)
    // A case's own capture writers (a wrapper round the live ones), handed to the repository before the processor.
    static inline pinpoint::CaptureWriters   writersForTest;
    QVector<StandInDeferredSource *>         standInSources;   // the test's, handed to the processor (not owned)
    qint64                                   lastImpactUs = -1, lastTriggerUs = -1;   // the last swing()'s
    qint64                                   lastTriggerWallMs = -1;                  // …and its trigger on the wall clock

    int     processed = 0, failed = 0, outcomes = 0, announced = 0;
    int     readingsApplied = 0, deviceOnlySaved = 0;   // the launch monitor's readingApplied, deviceOnlyShotSaved
    bool    lastSaved = false;                           // shotOutcome's `saved`
    int     lastShotId = -1;
    bool    lastExportOk = false, lastAnalysisOk = false;
    QString lastSwingDir, lastError;
    QStringList states, bufferAtState, events;
    QList<pinpoint::ShotRef> announcedShots;   // each shot whose first document was announced (EVT-01)
    QVector<qint64> stateAtUs, stateAtWallMs;   // when each state was entered: the buffer's clock, the wall clock

    // When the state `name` was first entered (the buffer's clock), or -1.
    qint64 enteredUs(const QString &name) const
    {
        const int i = states.indexOf(name);
        return i < 0 ? -1 : stateAtUs.value(i, -1);
    }
    qint64 enteredWallMs(const QString &name) const
    {
        const int i = states.indexOf(name);
        return i < 0 ? -1 : stateAtWallMs.value(i, -1);
    }
    void clearStates() { states.clear(); bufferAtState.clear(); stateAtUs.clear(); stateAtWallMs.clear(); events.clear(); }
};

// Every swing document under `root` (a run's library), relative to it, sorted.
QStringList swingDocuments(const QString &root)
{
    QStringList out;
    QDirIterator it(root, { QStringLiteral("swing.json"), QStringLiteral("swing.ppsw") }, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) out << QDir(root).relativeFilePath(it.next());
    out.sort();
    return out;
}

// What one camera-less swing came to, in the words a second run can be compared in: no time, no absolute path.
struct SwingRun {
    bool        idleAgain = false, capturingAgain = false;
    int         processed = 0, failed = 0, outcomes = 0, announced = 0, cards = 0;
    bool        exportOk = false, analysisOk = false;   // shotOutcome's flags: the stage did NOT fault
    QString     error;
    QString     sessionDir;   // the session begun at Start, relative to the library
    QString     swingDir;     // the allocation, relative to the library
    bool        swingDirMade = false;
    QStringList documents;    // relative to the library
    QStringList states, bufferAtState;   // the processor's states, and the buffer's as each was entered
    double      progress = 0.0;          // the analysis progress at the end
    // The saved swing, as the swing door reads it back: what it records, less its time and paths.
    bool        docOk = false, docHasVideo = false;
    QStringList docDevices, swingFiles;  // the devices it names; the swing folder's file names
    int         imuStreams = 0;          // its sensor streams (#379 step 15)

    bool operator==(const SwingRun &o) const
    {
        return idleAgain == o.idleAgain && capturingAgain == o.capturingAgain && processed == o.processed
               && failed == o.failed && outcomes == o.outcomes && announced == o.announced && cards == o.cards
               && exportOk == o.exportOk && analysisOk == o.analysisOk && error == o.error && sessionDir == o.sessionDir && swingDir == o.swingDir
               && swingDirMade == o.swingDirMade && documents == o.documents && states == o.states
               && bufferAtState == o.bufferAtState && progress == o.progress && docOk == o.docOk
               && docHasVideo == o.docHasVideo && docDevices == o.docDevices && swingFiles == o.swingFiles;
    }
    QString describe() const
    {
        return QStringLiteral("processed %1, failed %2 (\"%3\"), outcomes %4 (export %5, analysis %6), announced %7, "
                              "cards %8, allocated \"%9\" (made %10), documents [%11], states [%12], buffer [%13], progress %14")
            .arg(processed).arg(failed).arg(error).arg(outcomes).arg(exportOk).arg(analysisOk).arg(announced)
            .arg(cards).arg(swingDir).arg(swingDirMade).arg(documents.join(QStringLiteral(", ")))
            .arg(states.join(QLatin1Char(' '))).arg(bufferAtState.join(QLatin1Char(' '))).arg(progress)
            + QStringLiteral(", document read back %1 (video %2, devices [%3]), files [%4]")
                  .arg(docOk).arg(docHasVideo).arg(docDevices.join(QStringLiteral(", ")))
                  .arg(swingFiles.join(QStringLiteral(", ")));
    }
};

// How a run is set up: the stand-in camera connected or not; the in-window replay after a shot not reviewable on disk
// (the View menu's auto-replay; off saves a case the quarter-speed replay); a corpus capture's skip-analysis export.
struct SwingOptions {
    bool withCamera   = false;
    bool autoReplay   = true;
    bool skipAnalysis = false;
};

// One Start, one manual swing, one End, in a fresh rig on its own folders.
SwingRun oneSwing(const pinpoint::test::IsolatedStores &iso, const QString &runName, SwingOptions opt = {})
{
    const bool withCamera = opt.withCamera;
    Rig r(iso, runName);
    r.appSettings.setAutoReplayAfterCapture(opt.autoReplay);
    r.appSettings.setSaveRawFrames(opt.skipAnalysis);
    r.appSettings.setSkipAnalysisForRawCapture(opt.skipAnalysis);
    r.start();
    if (withCamera)
        check(r.connectStandInCamera(), runName + ": the stand-in camera is connected and its frames reach the buffer");
    check(r.eventBuffer.state() == pinpoint::BufferState::Capturing, runName + ": the buffer captures after the Start");
    check(r.processor->sessionFolderReady() && iso.contains(r.processor->activeSessionDir()),
          runName + ": the session's folder is made at Start, in the scratch library");

    SwingRun out;
    out.sessionDir     = QDir(r.library).relativeFilePath(r.processor->activeSessionDir());
    out.idleAgain      = r.swing();
    out.capturingAgain = r.eventBuffer.state() == pinpoint::BufferState::Capturing;
    out.processed = r.processed; out.failed = r.failed; out.outcomes = r.outcomes; out.announced = r.announced;
    out.exportOk  = r.lastExportOk; out.analysisOk = r.lastAnalysisOk; out.error = r.lastError;
    out.cards     = r.shotModel.rowCount();
    const QString dir = r.processor->lastSwingDir();
    out.swingDir      = dir.isEmpty() ? QString() : QDir(r.library).relativeFilePath(dir);
    out.swingDirMade  = !dir.isEmpty() && QFileInfo(dir).isDir();
    out.documents     = swingDocuments(r.library);
    out.states        = r.states;
    out.bufferAtState = r.bufferAtState;
    out.progress      = r.processor->analysisProgress();
    if (out.swingDirMade) {
        const pinpoint::PersistedShot shot = pinpoint::SwingDocReader::readSwingJson(dir);
        out.docOk       = shot.ok;
        out.docHasVideo = shot.hasVideo;
        out.docDevices  = shot.devices;
        out.swingFiles  = QDir(dir).entryList(QDir::Files, QDir::Name);
        for (const QJsonValue &v : pinpoint::SwingStore::load(dir).value(QStringLiteral("streams")).toArray())
            if (v.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("imu")) ++out.imuStreams;
    }
    r.processor->endSessionFolder();
    return out;
}

// R1 (DUTIES-shot_processor.md rows 7, 11, 21, 22, 27, 34, 36, 37, 40). With no camera and no bound sensor the
// analysis has nothing to read; its sensor lane's samples are still kept, in a document of their own (#379 step 15). The swing
// that is saved needs the stand-in camera (step 81).
void caseOneSwing(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("R1 one camera-less synthetic swing\n");
    const SwingRun run = oneSwing(iso, QStringLiteral("r1"));
    std::printf("    %s\n", qPrintable(run.describe()));
    check(run.idleAgain, "the shot runs to its end: the processor is idle again");
    check(run.capturingAgain, "the buffer captures again after the shot");
    check(run.outcomes == 1, "one terminal statement for the shot");
    check(run.states == QStringList({ "postroll", "processing", "idle" }),
          "post-roll, then processing (no gather: nothing deferred), then idle: " + run.states.join(QLatin1Char(' ')));
    check(run.bufferAtState.value(1) == QStringLiteral("paused"), "the buffer is paused while the window is processed");
    check(run.progress == 1.0, "the analysis progress ends full");
    check(run.processed == 0 && run.failed == 1, "it is announced as failed, never as processed");
    check(run.error == QStringLiteral("no IMU and no pose data in window"),
          "the analysis fails for having nothing to read: \"" + run.error + "\"");
    check(!run.analysisOk && run.exportOk, "the outcome (shotOutcome's not-faulted flags): the analysis faulted, the export not (skipped: no camera)");
    check(run.swingDir == run.sessionDir + QStringLiteral("/swing_0001"),
          "the swing is allocated in the session begun, as its first: " + run.swingDir);
    // #379 step 15: the sensor lane's samples are written by their own writer, camera or not. Before it, this shot saved
    // nothing at all and its sensor data was thrown away (the video code wrote the sensor streams, and with no camera it
    // never ran).
    check(run.documents.size() == 1 && run.announced == 1,
          "one document is written, with the sensor streams, and announced once (EVT-01): " + run.documents.join(QStringLiteral(", ")));
    check(run.imuStreams == 1, QStringLiteral("…holding the synthetic lane's sensor stream (%1)").arg(run.imuStreams));
    check(run.cards == 1, "the card lands");
}

// R2: two runs of the same swing come to the same thing. (With the stand-in camera, step 81, it compares the documents.)
void caseTwoRunsEqual(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("R2 two runs equal\n");
    const SwingRun a = oneSwing(iso, QStringLiteral("r2a"));
    const SwingRun b = oneSwing(iso, QStringLiteral("r2b"));
    check(a == b, "the two runs come to the same: " + a.describe() + (a == b ? QString() : " | " + b.describe()));
}

// R3 (step 81): the saved swing, with the stand-in camera. Its window holds the camera's frames, the export encodes
// them, and the join writes the document through the swing door, which reads it back. ⚠ THE DEGRADED PATH: the stand-in's
// frames hold no golfer, so the analysis still has nothing to read and fails; the document is the media's, with no
// analysis, and the shot is announced as failed. Not being reviewable on disk, it gets the in-window replay.
void caseSavedSwing(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("R3 one synthetic swing saved, with the stand-in camera\n");
    const SwingRun run = oneSwing(iso, QStringLiteral("r3"), { .withCamera = true });
    std::printf("    %s\n", qPrintable(run.describe()));
    check(run.idleAgain && run.capturingAgain, "the shot runs to its end, and the buffer captures again");
    check(run.outcomes == 1, "one terminal statement for the shot");
    check(run.processed == 0 && run.failed == 1 && run.error == QStringLiteral("no IMU and no pose data in window"),
          "the analysis fails (no golfer in the frames), so the shot is announced as failed: \"" + run.error + "\"");
    check(run.states == QStringList({ "postroll", "processing", "replaying", "idle" }),
          "not reviewable on disk, it gets the in-window replay: " + run.states.join(QLatin1Char(' ')));
    check(run.exportOk, "the camera's frames are exported");
    check(run.documents.size() == 1 && run.documents.value(0).startsWith(run.swingDir + QLatin1Char('/')),
          "one document is written, in the swing's folder: " + run.documents.join(QStringLiteral(", ")));
    check(run.docOk && run.docHasVideo, "the swing door reads it back, with its video");
    check(run.announced == 1, "its first document is announced once (EVT-01)");
    check(run.cards == 1, "one card");
}

// R4 (step 81): two saved swings, in two runs, record the same things (their time, paths and frames aside).
void caseTwoSavedRunsEqual(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("R4 two saved runs equal\n");
    const SwingRun a = oneSwing(iso, QStringLiteral("r4a"), { .withCamera = true, .autoReplay = false });
    const SwingRun b = oneSwing(iso, QStringLiteral("r4b"), { .withCamera = true, .autoReplay = false });
    check(a.docOk && a == b, "the two saved runs come to the same: " + a.describe() + (a == b ? QString() : " | " + b.describe()));
}

// R5 (step 81): a processed shot. A corpus capture that skips the analysis (saveRawFrames and skipAnalysisForRawCapture)
// exports the stand-in camera's frames, raw too, and writes the document: no stage faulted and something was kept, so
// the shot is announced as processed, after its write (DUTIES rows 19, 34).
void caseProcessedSwing(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("R5 a processed shot: a skip-analysis capture with the stand-in camera\n");
    const SwingRun run = oneSwing(iso, QStringLiteral("r5"), { .withCamera = true, .autoReplay = false, .skipAnalysis = true });
    std::printf("    %s\n", qPrintable(run.describe()));
    check(run.idleAgain && run.capturingAgain, "the shot runs to its end, and the buffer captures again");
    check(run.processed == 1 && run.failed == 0 && run.outcomes == 1, "announced once, as processed");
    check(run.exportOk && run.analysisOk, "neither stage is called faulted: the analysis was skipped on request (shotOutcome)");
    check(run.states == QStringList({ "postroll", "processing", "idle" }), "no replay: " + run.states.join(QLatin1Char(' ')));
    check(run.documents.size() == 1 && run.docOk && run.docHasVideo && run.announced == 1,
          "one document, read back with its video, announced once");
}

// D1 (step 81): a deferred source is reachable. A stand-in that holds the gather open for 1.5 s is reserved at the
// trigger and collected after the pause; the processor passes through its gather.
void caseDeferredReachable(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("D1 a stand-in deferred source is reserved, polled and collected\n");
    Rig r(iso, QStringLiteral("d1"));
    StandInDeferredSource late(1500);
    r.standInSources << &late;
    r.start();
    const bool idle = r.swing();
    check(idle, "the shot runs to its end");
    check(r.states.contains(QStringLiteral("gathering")), "the processor gathers: " + r.states.join(QLatin1Char(' ')));
    check(late.reserves == 1 && late.takes == 1 && late.polls >= 2, QStringLiteral("reserved once, polled %1 times, collected once")
                                                                      .arg(late.polls));
    r.processor->endSessionFolder();
}

// ── Timing pins (#394, step 83; DUTIES-shot_processor.md rows 1-4, 8-12) ──────────────────────────────────────

// T1: the post-roll per source. The freeze (the pause, as the processor leaves its post-roll) lands the source's
// post-roll after the trigger, within the timer's 5 % (checked at 10 %, for a loaded machine): Manual and Ppcp 500 ms,
// the four detectors 1250 ms.
// Camera-less, one session.
void caseTimingPostRoll(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("T1 the post-roll per source\n");
    using S = ShotController::Source;
    Rig r(iso, QStringLiteral("t1"));
    r.start();
    const struct { S source; const char *name; int ms; } rows[] = {
        { S::Manual, "Manual", 500 }, { S::Imu, "Imu", 1250 }, { S::Pose, "Pose", 1250 },
        { S::Ball, "Ball", 1250 },    { S::Acoustic, "Acoustic", 1250 }, { S::Ppcp, "Ppcp", 500 },
    };
    for (const auto &row : rows) {
        r.clearStates();
        const bool idle = r.swing(row.source, /*backMs=*/0);
        const qint64 frozeUs = r.enteredUs(QStringLiteral("processing"));
        const qint64 tookMs  = frozeUs < 0 ? -1 : (frozeUs - r.lastTriggerUs) / 1000;
        // ⚠ ABOUT the post-roll, not at least it: the post-roll is a default (coarse) QTimer, which Qt fires within 5 %
        // of its interval, early or late. Measured on the Mac: 1229-1233 ms for 1250, 476-514 ms for 500.
        check(idle && tookMs >= row.ms * 90 / 100 && tookMs < row.ms + 300,
              QStringLiteral("%1: the window is frozen %2 ms after the trigger (post-roll %3 ms)")
                  .arg(QLatin1String(row.name)).arg(tookMs).arg(row.ms));
    }
    r.processor->endSessionFolder();
}

// T2 and T3: a late sensor holding the gather open for about 1.75 s (3 s from its reservation), on a skip-analysis capture with the stand-in camera (a
// document to read the window back from). The window's bounds are frozen at the PLANNED PAUSE (the trigger + the
// post-roll, from timestamps; #396 step 90), not after the gather: the document's clock (its window's start on the
// wall clock) is the trigger + 1250 ms less the 4 s window; with no stall that is also the pause itself. A resume asked for during
// the gather is refused (the guard is up from the pause). The source is reserved at the trigger with the swing's impact
// and impact + 7 s, and collected once the gather ends, before the window is processed.
void caseTimingGather(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("T2 the window's bounds frozen at the planned pause; T3 reserve at detection, collect at the gather\n");
    Rig r(iso, QStringLiteral("t2"));
    StandInDeferredSource late(3000);
    r.standInSources << &late;
    r.appSettings.setAutoReplayAfterCapture(false);
    r.appSettings.setSaveRawFrames(true);
    r.appSettings.setSkipAnalysisForRawCapture(true);
    r.start();
    check(r.connectStandInCamera(), "the stand-in camera is connected");
    bool resumeRefused = false, resumeTried = false;
    QObject::connect(r.processor.get(), &ShotProcessor::stateChanged, r.processor.get(), [&] {
        if (r.processor->stateName() != QStringLiteral("gathering") || resumeTried) return;
        resumeTried = true;
        r.cameraManager->resumeBuffer();   // as any resume path does: QML, a capture intent
        resumeRefused = r.eventBuffer.state() == pinpoint::BufferState::Paused;
    });
    const bool idle = r.swing(ShotController::Source::Imu, /*backMs=*/0);
    const qint64 gatherUs = r.enteredUs(QStringLiteral("gathering")), processUs = r.enteredUs(QStringLiteral("processing"));
    const qint64 pauseWallMs = r.enteredWallMs(QStringLiteral("gathering"));
    check(idle && r.states == QStringList({ "postroll", "gathering", "processing", "idle" }),
          "post-roll, gathering, processing, idle: " + r.states.join(QLatin1Char(' ')));
    check(processUs - gatherUs >= 1'400'000, QStringLiteral("the gather is held open: %1 ms").arg((processUs - gatherUs) / 1000));
    check(resumeTried && resumeRefused, "a resume asked for during the gather is refused: the buffer stays paused");

    const QString dir = r.processor->lastSwingDir();
    const pinpoint::PersistedShot shot = pinpoint::SwingDocReader::readSwingJson(dir);
    const qint64 windowEndWallMs = shot.wallclockMs + 4000;   // clock.wallclock is the window's start; it spans 4 s
    const qint64 plannedWallMs   = r.lastTriggerWallMs + 1250;   // the trigger + the Imu post-roll
    // ⚠ 150 ms: the post-roll is a coarse QTimer (within 5 % of 1250 ms, early or late) and the two wall clocks are read
    // a few ms apart; an early pause ends the window at the pause itself (nothing after it was recorded).
    check(shot.ok && std::llabs(windowEndWallMs - plannedWallMs) < 150 && std::llabs(windowEndWallMs - pauseWallMs) < 150,
          QStringLiteral("the window ends at the planned pause (the trigger + 1250 ms), not after the gather: %1 ms from "
                         "it, %2 ms from the pause, %3 ms before the gather ended")
              .arg(windowEndWallMs - plannedWallMs).arg(windowEndWallMs - pauseWallMs).arg((processUs - gatherUs) / 1000));

    check(late.reserves == 1 && late.reservedImpactUs == r.lastImpactUs
              && late.reservedDeadlineUs == r.lastImpactUs + 7'000'000,
          "T3 reserved once, with the swing's impact and impact + 7 s");
    check(late.reservedAtUs >= r.lastTriggerUs && late.reservedAtUs - r.lastTriggerUs < 50'000 && late.reservedAtUs < gatherUs,
          QStringLiteral("T3 reserved at the trigger (%1 ms after it), before the pause").arg((late.reservedAtUs - r.lastTriggerUs) / 1000));
    check(late.takes == 1 && late.takenAtUs >= gatherUs + 1'400'000 && late.takenAtUs <= processUs,
          "T3 collected once, as the gather ends, before the window is processed");
    r.processor->endSessionFolder();
}

// T5 (#396 step 90): a GUI-thread stall in the post-roll longer than the post-roll (anything holding that thread; the
// shot's own allocation, a write that can wait up to the session lock's 5 s, is made after the pause since #425: T7).
// The pause runs late, but the window still runs from the trigger + post-roll less 4 s to the trigger + post-roll: it
// is anchored to the planned pause, from timestamps, so the swing keeps its start. A skip-analysis capture with the stand-in camera, Imu's 1250 ms post-roll, a 2 s stall.
void caseTimingStalledPostRoll(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("T5 a GUI stall in the post-roll longer than the post-roll\n");
    Rig r(iso, QStringLiteral("t5"));
    r.appSettings.setAutoReplayAfterCapture(false);
    r.appSettings.setSaveRawFrames(true);
    r.appSettings.setSkipAnalysisForRawCapture(true);
    r.start();
    check(r.connectStandInCamera(/*warmUpMs=*/4500), "the stand-in camera is connected");
    QTimer::singleShot(100, r.processor.get(), [] { QThread::msleep(2000); });   // the GUI thread held, 100 ms in
    const bool idle = r.swing(ShotController::Source::Imu, /*backMs=*/0);
    const qint64 pauseWallMs = r.enteredWallMs(QStringLiteral("processing"));
    const pinpoint::PersistedShot shot = pinpoint::SwingDocReader::readSwingJson(r.processor->lastSwingDir());
    const qint64 startWallMs   = shot.wallclockMs;            // clock.wallclock: the window's start
    const qint64 plannedEndMs  = r.lastTriggerWallMs + 1250;  // the trigger + the Imu post-roll
    std::printf("    the pause ran %lld ms after the trigger; the window: %lld .. %lld ms from it; capture warning: %s\n",
                static_cast<long long>(pauseWallMs - r.lastTriggerWallMs),
                static_cast<long long>(startWallMs - r.lastTriggerWallMs),
                static_cast<long long>(startWallMs + 4000 - r.lastTriggerWallMs),
                qPrintable(QJsonDocument(QJsonObject::fromVariantMap(shot.dataWarningDetail)).toJson(QJsonDocument::Compact)));
    check(idle && shot.ok && pauseWallMs - r.lastTriggerWallMs >= 2000,
          "T5 the shot ran to its end and was saved; the pause ran late (the stall)");
    check(std::llabs(startWallMs + 4000 - plannedEndMs) < 150,
          QStringLiteral("T5 the window still runs from the trigger - 2750 ms to the trigger + 1250 ms (it spans 4 s): it "
                         "ends %1 ms from the planned pause").arg(startWallMs + 4000 - plannedEndMs));
    // The camera's frames reach back to that start: the capture check finds no hole and no lane without a frame before
    // impact (its "capture" verdict false), and no late start or early end, so the window's head was not lost.
    check(!shot.dataWarningDetail.value(QStringLiteral("capture")).toBool()
              && !shot.dataWarningDetail.contains(QStringLiteral("lateStart"))
              && !shot.dataWarningDetail.contains(QStringLiteral("earlyEnd")),
          "T5 the camera's frames fill the window from its start: no capture warning, no late start");
    r.processor->endSessionFolder();
}

// T4: the gather's own deadline. A late sensor that never reports: the gather gives up just past the library's own
// deadline (the reservation's: impact + 7 s) and the shot goes on to its end (not an error, not a cancel). The two are
// ordered on purpose, for every source (#423): the gather's deadline is taken from the reservation's, not from the
// pause, so a manual press (500 ms post-roll, its impact the press itself, ShotController::commitShot: -1 is now) is
// ordered as a detector source (1250 ms) is. Both pinned here, each against its impact.
void caseTimingDeadline(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("T4 the gather's deadline, just past the library's (impact + 7 s)\n");
    for (const auto source : { ShotController::Source::Imu, ShotController::Source::Manual }) {
        const bool detector = source == ShotController::Source::Imu;
        const QString name = detector ? QStringLiteral("Imu") : QStringLiteral("Manual");
        Rig r(iso, detector ? QStringLiteral("t4imu") : QStringLiteral("t4manual"));
        StandInDeferredSource never(-1);
        r.standInSources << &never;
        r.start();
        const bool idle = r.swing(source, /*backMs=*/0);
        const qint64 gatherUs = r.enteredUs(QStringLiteral("gathering")), processUs = r.enteredUs(QStringLiteral("processing"));
        const qint64 waitedMs = (processUs - gatherUs) / 1000;
        const qint64 oursPastImpactMs   = (processUs - never.reservedImpactUs) / 1000;
        const qint64 libraryPastImpactMs = (never.reservedDeadlineUs - never.reservedImpactUs) / 1000;
        check(idle && r.outcomes == 1, name + QStringLiteral(": the shot goes on to its end, with one terminal statement"));
        // ⚠ 300 ms of slack above the 250 ms grace: one 50 ms gather poll, and the GUI thread's own scheduling.
        check(oursPastImpactMs >= 7250 && oursPastImpactMs < 7550,
              QStringLiteral("%1: the gather gives up %2 ms past impact (%3 ms after the pause)")
                  .arg(name).arg(oursPastImpactMs).arg(waitedMs));
        check(oursPastImpactMs > libraryPastImpactMs,
              QStringLiteral("%1: our deadline (%2 ms past impact) lies past the library's (%3 ms)")
                  .arg(name).arg(oursPastImpactMs).arg(libraryPastImpactMs));
        r.processor->endSessionFolder();
    }
}

// ── Write pins and the scratch cases (#394, step 84; DUTIES-shot_processor.md rows 18, 25, 31, 34-37) ─────────

// The bytes of a file, hashed: a document that is rewritten changes them.
QByteArray hashOf(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256);
}

// The swing documents under one session's folder.
QStringList documentsIn(const QString &folder)
{
    QStringList out;
    QDirIterator it(folder, { QStringLiteral("swing.json"), QStringLiteral("swing.ppsw") }, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) out << it.next();
    out.sort();
    return out;
}

// A rig with the stand-in camera, the in-window replay off, and a full window of frames before its first swing.
std::unique_ptr<Rig> cameraRig(const pinpoint::test::IsolatedStores &iso, const QString &run, bool skipAnalysis = false)
{
    auto r = std::make_unique<Rig>(iso, run);
    r->appSettings.setAutoReplayAfterCapture(false);
    r->appSettings.setSaveRawFrames(skipAnalysis);
    r->appSettings.setSkipAnalysisForRawCapture(skipAnalysis);
    r->start();
    if (!r->connectStandInCamera(/*warmUpMs=*/4500)) {
        check(false, run + ": the stand-in camera is connected");
        return {};
    }
    return r;
}

// W1 the first write (R-REC-1) and W2 the staged writes, on the ordinary path (the analysis runs, and fails on the
// stand-in's frames). The swing is allocated after its pause (#425): no folder in its post-roll; its folder is there,
// empty, at the freeze and through its analysis; the export comes after the analysis; its media are written before its document;
// the document is written once, at the join, and announced (EVT-01) before the terminal statement; and End does not
// rewrite it.
void caseWrites(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("W1 the first write; W2 the staged writes\n");
    auto r = cameraRig(iso, QStringLiteral("w1"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    const pinpoint::SessionId running = r->processor->openSession() ? r->processor->openSession()->id() : pinpoint::SessionId();
    bool folderInPostRoll = true, inPostRoll = false, emptyAtFreeze = false, exportedAtFreeze = true, documentAtMedia = true,
         mediaAtMedia = false;
    const QString swingDir = session + QStringLiteral("/swing_0001");
    // 100 ms into the manual swing's 500 ms post-roll.
    QTimer::singleShot(100, r->processor.get(), [&] {
        inPostRoll       = r->processor->stateName() == QStringLiteral("postroll");
        folderInPostRoll = QFileInfo(swingDir).isDir();
    });
    QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        if (r->processor->stateName() == QStringLiteral("processing")) {
            exportedAtFreeze = !r->processor->lastSwingDir().isEmpty();
            emptyAtFreeze    = QFileInfo(swingDir).isDir()
                            && QDir(swingDir).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
        }
    });
    QObject::connect(r->processor.get(), &ShotProcessor::swingSaved, r->processor.get(), [&](const QString &dir) {
        const QStringList files = QDir(dir).entryList(QDir::Files);
        mediaAtMedia    = files.contains(QStringLiteral("Stand-in-camera.mp4")) && files.contains(QStringLiteral("thumb.jpg"));
        documentAtMedia = !documentsIn(dir).isEmpty();
    });
    const bool idle = r->swing();
    check(idle, "the shot runs to its end");
    check(inPostRoll && !folderInPostRoll, "W2 the shot is allocated after its pause (#425): no swing folder in its post-roll");
    check(emptyAtFreeze && !exportedAtFreeze, "W2 at the freeze its folder is still empty, and the export not started");
    check(r->events.indexOf(QStringLiteral("analysisFailed")) >= 0
              && r->events.indexOf(QStringLiteral("analysisFailed")) < r->events.indexOf(QStringLiteral("mediaSaved")),
          "W2 the export comes after the analysis: " + r->events.join(QLatin1Char(' ')));
    check(mediaAtMedia && !documentAtMedia, "W2 the media are written first, with no document yet");
    const QStringList docs = documentsIn(session);
    check(docs.size() == 1 && r->announcedShots.size() == 1 && r->announcedShots.front().session() == running
              && r->announcedShots.front().swingNumber() == 1,
          "W1 one document, the first shot of the session begun (by its id)");
    check(r->events.indexOf(QStringLiteral("announced")) > r->events.indexOf(QStringLiteral("mediaSaved"))
              && r->events.indexOf(QStringLiteral("announced")) < r->events.indexOf(QStringLiteral("outcome"))
              && r->events.count(QStringLiteral("announced")) == 1,
          "W1 the document is announced once (EVT-01), after the media and before the terminal statement");
    const QByteArray before = docs.isEmpty() ? QByteArray() : hashOf(docs.front());
    r->processor->endSessionFolder();
    check(!before.isEmpty() && hashOf(docs.value(0)) == before, "W1 End does not rewrite it: written once, by capture");
}

// W3 the Recording is read once, at the freeze (rows 18, 28): the session's club changed while the shot is processed
// does not reach its document, which records the club at the freeze.
void caseFrozenRecording(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("W3 the Recording, read once at the freeze\n");
    auto r = cameraRig(iso, QStringLiteral("w3"));
    if (!r) return;
    r->sessionController->setActiveClub(QStringLiteral("7i"));
    bool changed = false;
    QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        if (r->processor->stateName() == QStringLiteral("processing") && !changed) {
            changed = true;
            QTimer::singleShot(0, r->processor.get(), [&] { r->sessionController->setActiveClub(QStringLiteral("PW")); });
        }
    });
    const bool idle = r->swing();
    const pinpoint::PersistedShot shot = pinpoint::SwingDocReader::readSwingJson(r->processor->lastSwingDir());
    check(idle && changed && shot.ok && shot.club == QStringLiteral("7i"),
          "the document records the club at the freeze (7i), not the one chosen while it was processed (PW): \"" + shot.club + "\"");
    r->processor->endSessionFolder();
}

// W4 a library that cannot be written (rows 26, 36, 43): the swing's folder cannot be made, so the shot says it is
// blocked (swingSaveBlocked), writes nothing, still lands a card (a card with no document, #235 (1)'s case), and makes
// one terminal statement.
void caseUnwritable(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("W4 a session folder that cannot be written\n");
    auto r = cameraRig(iso, QStringLiteral("w4"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    int blocked = 0;
    QObject::connect(r->processor.get(), &ShotProcessor::swingSaveBlocked, r->processor.get(), [&] { ++blocked; });
    const QFileDevice::Permissions was = QFile::permissions(session);
    QFile::setPermissions(session, QFileDevice::ReadOwner | QFileDevice::ExeOwner);   // read-only: no swing folder
    const bool idle = r->swing();
    QFile::setPermissions(session, was);
    check(idle && blocked == 1, QStringLiteral("the shot says it is blocked, once (%1)").arg(blocked));
    check(swingDocuments(r->library).isEmpty() && r->announced == 0, "nothing is written, nothing announced");
    check(r->shotModel.rowCount() == 1 && r->outcomes == 1, "a card lands all the same, with one terminal statement");
    r->processor->endSessionFolder();
}

// ── The ready rule (#394, step 85; the owner, 28 Nov 2026: one shot at a time) ────────────────────────────────

// The device sources (every one but the shot marker's) that have written this session, and whether each has written
// since the buffer's last resume: "active". The buffer's per-source count is zeroed at each resume (the rings are
// cleared); its session-lifetime count is not.
struct DeviceActivity {
    int devices = 0, active = 0;
    QStringList waiting;   // the names of those not yet active
    bool allActive() const { return devices > 0 && active == devices; }
};
// `only`: the sources to count (the devices still connected and delivering); empty, every one.
DeviceActivity deviceActivity(pinpoint::EventBuffer &buffer, const QVector<pinpoint::SourceId> &only = {})
{
    DeviceActivity a;
    for (const auto &src : buffer.diagnostics().sources) {
        if (src.identifier == "shot_controller" || src.lifetime_events_written == 0) continue;
        if (!only.isEmpty() && !only.contains(src.id)) continue;
        ++a.devices;
        if (src.events_written > 0) ++a.active;
        else a.waiting << QString::fromStdString(src.name);
    }
    return a;
}

// READY1: after a shot, the trigger arms again only once every device's buffer is active again: each connected
// camera's and sensor's source has written since the resume. Taken through the shot trigger, as a golfer's shot is.
void caseReady(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("READY1 the trigger arms only once every device's buffer is active again\n");
    auto r = cameraRig(iso, QStringLiteral("ready1"));
    if (!r) return;
    check(waitFor([&] { return r->shotController->armed(); }, 5000), "armed after the Start, the camera connected");
    int rearms = 0;
    DeviceActivity atArm;
    bool sawShot = false;
    QObject::connect(r->shotController.get(), &ShotController::armedChanged, r->shotController.get(), [&] {
        if (!r->shotController->armed()) { sawShot = true; return; }
        if (!sawShot) return;
        ++rearms;
        // The devices the rule waits for: the stand-in camera (the synthetic lane is no managed device).
        atArm = deviceActivity(r->eventBuffer, r->cameraManager->deliveringSources() + r->imuManager->deliveringSources());
    });
    r->clearStates();
    r->shotController->triggerShot(ShotController::Source::Manual);
    check(r->processor->busy(), "the trigger's shot is taken");
    check(waitFor([&] { return !r->processor->busy(); }, 30000), "it runs to its end");
    check(waitFor([&] { return r->shotController->armed(); }, 5000), "and the trigger arms again");
    std::printf("    at the re-arm: %d of %d devices active (waiting: %s)\n", atArm.active, atArm.devices,
                qPrintable(atArm.waiting.join(QStringLiteral(", "))));
    check(rearms == 1 && atArm.devices >= 1 && atArm.allActive(),
          QStringLiteral("at the moment it armed, every device's buffer was active again (%1 of %2)")
              .arg(atArm.active).arg(atArm.devices));
    r->processor->endSessionFolder();
}

// ONE1 one shot at a time (the owner, 28 Nov 2026; #281, closed as by design). Through the shot trigger: from the
// shot's trigger until the trigger arms again (its analysis, its save, its in-window replay, the wait for every device)
// the trigger is disarmed and the header's "not ready" holds; a swing in that time is refused and nothing of it is
// taken; once armed, "not ready" falls. The shot here is not reviewable on disk (its frames hold no golfer), so it gets
// the in-window replay, which refuses the next swing too.
void caseOneAtATime(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("ONE1 one shot at a time\n");
    auto r = std::make_unique<Rig>(iso, QStringLiteral("one1"));
    r->appSettings.setAutoReplayAfterCapture(true);
    r->start();
    check(r->connectStandInCamera(4500), "the stand-in camera is connected");
    check(waitFor([&] { return r->shotController->armed() && !r->shotController->notReadyAfterShot(); }, 5000),
          "armed and ready before the shot");
    bool disarmedThroughout = true, notReadyThroughout = true, refusedDuringProcessing = false, refusedDuringReplay = false;
    int detected = 0;   // shots the trigger let through
    QObject::connect(r->shotController.get(), &ShotController::shotDetected, r->shotController.get(), [&] { ++detected; });
    QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        const QString st = r->processor->stateName();
        if (st == QStringLiteral("idle")) return;
        // Asked a turn later: the processor announces its state before its busy flag, which the trigger hears next.
        QTimer::singleShot(0, r->processor.get(), [&] {
            if (!r->processor->busy()) return;
            disarmedThroughout = disarmedThroughout && !r->shotController->armed();
            notReadyThroughout = notReadyThroughout && r->shotController->notReadyAfterShot();
        });
        if (st == QStringLiteral("processing") || st == QStringLiteral("replaying")) {
            const bool replay = st == QStringLiteral("replaying");
            QTimer::singleShot(0, r->processor.get(), [&, replay] {
                const int before = detected;
                r->shotController->triggerShot(ShotController::Source::Manual);   // a swing now
                (replay ? refusedDuringReplay : refusedDuringProcessing) = detected == before && !r->shotController->armed();
            });
        }
    });
    r->clearStates();
    r->shotController->triggerShot(ShotController::Source::Manual);
    check(waitFor([&] { return !r->processor->busy(); }, 30000), "the shot runs to its end");
    check(r->states == QStringList({ "postroll", "processing", "replaying", "idle" }),
          "one shot, with its in-window replay: " + r->states.join(QLatin1Char(' ')));
    check(disarmedThroughout && notReadyThroughout, "the trigger is disarmed, and \"not ready\" holds, at every step of it");
    check(refusedDuringProcessing, "a swing while it is analysed and saved is refused");
    check(refusedDuringReplay, "a swing during its in-window replay is refused");
    check(waitFor([&] { return r->shotController->armed() && !r->shotController->notReadyAfterShot(); }, 5000),
          "then the trigger arms, and \"not ready\" falls");
    check(swingDocuments(r->library).size() == 1 && r->processor->lastSwingDir().endsWith(QStringLiteral("swing_0001")),
          "one document: nothing of the refused swings was taken");
    r->processor->endSessionFolder();
    check(!r->shotController->notReadyAfterShot(), "after End, nothing is waited for");
}

// DROP1: a device lost mid-session does not hold "not ready" for the rest of it. The stand-in camera is unplugged while
// a shot is processed (it reports an error and the Error state, as a real back-end does); once the shot is done the
// trigger arms again without it, and the camera's own error is still shown.
void caseDeviceLost(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("DROP1 a camera unplugged during a shot does not block ready\n");
    auto r = cameraRig(iso, QStringLiteral("drop1"), /*skipAnalysis=*/true);
    if (!r) return;
    check(waitFor([&] { return r->shotController->armed(); }, 5000), "armed before the shot");
    bool pulled = false;
    QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        if (r->processor->stateName() == QStringLiteral("processing") && !pulled) {
            pulled = true;
            VideoInputStandIn::setUnplugged(true);
        }
    });
    r->shotController->triggerShot(ShotController::Source::Manual);
    check(waitFor([&] { return !r->processor->busy(); }, 30000) && pulled, "the shot runs to its end, the camera pulled in it");
    const bool armed = waitFor([&] { return r->shotController->armed(); }, 3000);
    const DeviceActivity act = deviceActivity(r->eventBuffer);
    std::printf("    devices: %d of %d active (waiting: %s)\n", act.active, act.devices, qPrintable(act.waiting.join(QStringLiteral(", "))));
    const std::vector<CameraInstance *> live = r->cameraManager->liveCameraInstances();
    check(armed && !r->shotController->notReadyAfterShot(), "the trigger arms again without the lost camera");
    check(live.size() == 1 && !live.front()->lastPreviewError().isEmpty(),
          "the camera's own error is still shown: \"" + (live.empty() ? QString() : live.front()->lastPreviewError()) + "\"");
    VideoInputStandIn::setUnplugged(false);
    r->processor->endSessionFolder();
}

// Whether the run's library trash holds anything: a session discarded as empty goes there.
bool libraryTrashEmpty(const Rig &r)
{
    const QString trash = r.library + QStringLiteral("/.pinpoint-trash");
    return !QDir(trash).exists() || QDirIterator(trash, QDir::AllEntries | QDir::NoDotAndDotDot,
                                                 QDirIterator::Subdirectories).hasNext() == false;
}

// ── The shot's session is bound at its trigger (#396 step 90; #188), its allocation made after its pause (#425) ──

// The swing folders of the session at `folder` (not the trash's), sorted.
QStringList swingFoldersIn(const QString &folder)
{
    return QDir(folder).entryList({ QStringLiteral("swing_*") }, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
}

// E1 (#188, was expected to fail): a shot still being processed when End is pressed lands in the session that was
// running when it was hit (by its id), and that session is not discarded as empty. Ended while its analysis runs, at
// the processor: the app's End waits for a shot in flight unless the golfer says End anyway (AppState's, not here).
void caseEndInFlight(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("E1 End with a shot in flight (#188)\n");
    auto r = cameraRig(iso, QStringLiteral("x188"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    const pinpoint::SessionId running = r->processor->openSession() ? r->processor->openSession()->id() : pinpoint::SessionId();
    bool ended = false;
    QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        if (r->processor->stateName() == QStringLiteral("processing") && !ended) {
            ended = true;
            QTimer::singleShot(0, r->processor.get(), [&] { r->processor->endSessionFolder(); });   // the golfer's End
        }
    });
    const bool idle = r->swing();
    const QStringList all = swingDocuments(r->library);
    const pinpoint::SessionId landed = r->announcedShots.isEmpty() ? pinpoint::SessionId() : r->announcedShots.front().session();
    std::printf("    session running: %s (%s)\n    the shot's session: %s\n    documents: %s\n    the library's trash: %s\n",
                qPrintable(running.toString()), qPrintable(QDir(r->library).relativeFilePath(session)),
                qPrintable(landed.toString()), qPrintable(all.join(QStringLiteral(", "))),
                libraryTrashEmpty(*r) ? "empty" : "holds a discarded session");
    check(idle && ended && !running.isNull() && all.size() == 1 && r->announcedShots.size() == 1,
          "E1 the shot ran to its end, was ended in flight, and one document was written and announced");
    // ⚠ BY THE SESSION'S ID, NOT ITS FOLDER: before step 90 the running session was discarded as empty and a new one,
    // started on demand for the shot, took the same folder name.
    check(landed == running, "E1 it lands in the session that was running when it was hit (by its id)");
    check(libraryTrashEmpty(*r) && documentsIn(session).size() == 1, "E1 that session is kept, holding it: nothing discarded");
}

// E2 (#188; #425): End pressed in the swing's post-roll, in the app's order (AppState::endSession): a shot still saving
// is settled first (dropSavingShot: before its analysis is done, dropped), then the session's End. The shot is not yet
// allocated in its post-roll (#425: allocated after the pause), so the drop leaves no swing folder and lets go of the
// session's use, and the session, empty, is discarded as before (DEC-93), as E4's is.
void caseEndInPostRoll(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("E2 End in the swing's post-roll, in the app's order: the shot dropped, then End (#188; #425)\n");
    auto r = cameraRig(iso, QStringLiteral("x188b"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    const QPointer<pinpoint::Session> running = r->processor->openSession();
    const int usesBefore = running ? running->uses() : -1;
    int usesInPostRoll = -1, usesAfterDrop = -1, dropped = 0;
    bool folderInPostRoll = true, inPostRoll = false;
    QObject::connect(r->processor.get(), &ShotProcessor::shotDropped, r->processor.get(), [&] { ++dropped; });
    QTimer::singleShot(100, r->processor.get(), [&] {   // 100 ms after the trigger
        inPostRoll       = r->processor->stateName() == QStringLiteral("postroll");
        folderInPostRoll = !swingFoldersIn(session).isEmpty();
        usesInPostRoll   = running ? running->uses() : -1;
        r->processor->settleSavingShot();   // AppState::endSession's dropSavingShot, first
        usesAfterDrop    = running ? running->uses() : -1;
        r->processor->endSessionFolder();   // then the session's End
    });
    const bool idle = r->swing();
    r->cameraManager->applyCaptureIntent();   // the caller owns the buffer after a drop (as End's stops do)
    bool anySwingFolder = false;
    for (QDirIterator it(r->library, { QStringLiteral("swing_*") }, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                         QDirIterator::Subdirectories); it.hasNext(); it.next())
        anySwingFolder = true;
    check(idle && inPostRoll && usesBefore >= 0, "E2 the shot was taken, and End came in its post-roll");
    check(!folderInPostRoll, "E2 no swing folder is made in the post-roll: the shot is allocated after its pause");
    check(usesInPostRoll == usesBefore + 1 && usesAfterDrop == usesBefore,
          QStringLiteral("E2 the shot held a use on its session in the post-roll (%1 → %2), and the drop let it go (%3)")
              .arg(usesBefore).arg(usesInPostRoll).arg(usesAfterDrop));
    check(dropped == 1 && swingDocuments(r->library).isEmpty() && r->announced == 0 && !anySwingFolder,
          "E2 the shot is dropped (told once), and nothing of it is left: no document, no swing folder");
    check(!QFileInfo::exists(session) && !libraryTrashEmpty(*r),
          "E2 the session, empty, is discarded to the library's trash, as before (DEC-93)");
}

// E3: a shot dropped before its document (a quit, or End anyway before its analysis is done: finishNowBlocking) leaves
// nothing. In its post-roll it is not yet allocated (#425: allocated after the pause): no folder is made, it takes no
// number, and it lets go of its session's use. In its analysis it gives its allocation back: its folder is gone, and its
// number is never issued again (DEC-91). The shots either side are saved as swing 1 and swing 3.
void caseDroppedShotWithdrawn(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("E3 a shot dropped before its document leaves nothing\n");
    auto r = cameraRig(iso, QStringLiteral("e3"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    const auto armed = [&] { return waitFor([&] { return r->shotController->armed(); }, 10000); };
    check(r->swing() && documentsIn(session).size() == 1, "E3 the first shot is saved");

    check(armed(), "E3 armed before the second shot");
    const QPointer<pinpoint::Session> running = r->processor->openSession();
    const int usesBefore = running ? running->uses() : -1;
    int usesInPostRoll = -1;
    bool sawFolder2 = true, inPostRoll = false;
    QTimer::singleShot(50, r->processor.get(), [&] {
        inPostRoll     = r->processor->stateName() == QStringLiteral("postroll");
        sawFolder2     = QFileInfo(session + QStringLiteral("/swing_0002")).isDir();
        usesInPostRoll = running ? running->uses() : -1;
    });
    QTimer::singleShot(100, r->processor.get(), [&] { r->processor->finishNowBlocking(); });   // in its post-roll
    r->swing();
    r->cameraManager->applyCaptureIntent();   // the caller owns the buffer after a drop (as setSelected does)
    check(inPostRoll && !sawFolder2 && swingFoldersIn(session) == QStringList({ "swing_0001" }),
          "E3 dropped in its post-roll: no folder was made for it (allocated after the pause), and none is left");
    check(usesBefore >= 0 && usesInPostRoll == usesBefore + 1 && running && running->uses() == usesBefore,
          QStringLiteral("E3 …and it held a use on its session in the post-roll (%1 → %2), let go by the drop (%3)")
              .arg(usesBefore).arg(usesInPostRoll).arg(running ? running->uses() : -1));

    check(armed(), "E3 armed before the third shot");
    bool dropped = false;
    const QMetaObject::Connection c = QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        if (r->processor->stateName() == QStringLiteral("processing") && !dropped) {
            dropped = true;
            QTimer::singleShot(0, r->processor.get(), [&] { r->processor->finishNowBlocking(); });   // in its analysis
        }
    });
    r->swing();
    QObject::disconnect(c);
    r->cameraManager->applyCaptureIntent();
    check(dropped && !QFileInfo::exists(session + QStringLiteral("/swing_0002")),
          "E3 dropped in its analysis: its folder (swing 2) is gone");

    check(armed(), "E3 armed before the fourth shot");
    check(r->swing(), "E3 the fourth shot runs to its end");
    const QStringList folders = swingFoldersIn(session);
    check(folders == QStringList({ "swing_0001", "swing_0003" }) && documentsIn(session).size() == 2,
          "E3 two shots saved, as swing 1 and swing 3: the post-roll drop took no number, the analysis drop's is not "
          "issued again: "
              + folders.join(QStringLiteral(", ")));
    check(r->announcedShots.size() == 2, "E3 only the saved shots are announced (EVT-01)");
    r->processor->endSessionFolder();
}

// E4: "End anyway" on a session's only shot, in AppState's order (the shot dropped first, then the session's End):
// the shot leaves nothing, and the session, empty, is discarded as before (DEC-93: a dropped shot counts as nothing
// recorded), into no stray session.
void caseEndAnywayOnlyShot(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("E4 End anyway on the session's only shot\n");
    auto r = cameraRig(iso, QStringLiteral("e4"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    bool ended = false;
    QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        if (r->processor->stateName() == QStringLiteral("processing") && !ended) {
            ended = true;
            QTimer::singleShot(0, r->processor.get(), [&] {
                r->processor->settleSavingShot();    // AppState::endSession's dropSavingShot, first: still analysing, dropped
                r->processor->endSessionFolder();    // then the session's End
            });
        }
    });
    r->swing();
    check(ended && swingDocuments(r->library).isEmpty() && r->announced == 0, "E4 the dropped shot left no document");
    check(!QFileInfo::exists(session) && !libraryTrashEmpty(*r),
          "E4 the session, empty, is discarded to the library's trash, as before");
}

// E5: the library re-pointed while a shot is processed (D7): the old session ends and a new one starts in the new
// library, and the shot lands in the session it was hit in, in the old library.
void caseLibraryChangedInFlight(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("E5 the library re-pointed with a shot in flight (D7)\n");
    auto r = cameraRig(iso, QStringLiteral("e5"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    const pinpoint::SessionId running = r->processor->openSession() ? r->processor->openSession()->id() : pinpoint::SessionId();
    const QString otherLibrary = iso.libraryRoot() + QStringLiteral("/e5-other");
    check(iso.contains(otherLibrary) && QDir().mkpath(otherLibrary), "E5 the other library is in the scratch stores");
    bool moved = false;
    QObject::connect(r->processor.get(), &ShotProcessor::stateChanged, r->processor.get(), [&] {
        if (r->processor->stateName() == QStringLiteral("processing") && !moved) {
            moved = true;
            QTimer::singleShot(0, r->processor.get(), [&] { r->appSettings.setAthleteLibraryPath(otherLibrary); });
        }
    });
    const bool idle = r->swing();
    const pinpoint::SessionId landed = r->announcedShots.isEmpty() ? pinpoint::SessionId() : r->announcedShots.front().session();
    const QString newSession = r->processor->activeSessionDir();
    std::printf("    the old session: %s\n    the new one: %s\n", qPrintable(session), qPrintable(newSession));
    check(idle && moved && !newSession.isEmpty() && newSession.startsWith(otherLibrary),
          "E5 the shot ran to its end, and a new session started in the other library");
    check(landed == running && documentsIn(session).size() == 1 && swingDocuments(otherLibrary).isEmpty(),
          "E5 the shot lands in the session it was hit in, in the old library");
    r->processor->endSessionFolder();
    r->appSettings.setAthleteLibraryPath(r->library);
}

// ── A shot stopped part-way (#396 step 91) ───────────────────────────────────────────────────────────────────
// The owner, 28 Nov 2026: a shot's data comes from the buffer, so a device change never drops it; the golfer's End
// anyway is honoured (dropped before the analysis is done, saved once it is); a shot whose document is not written is
// told as not saved, and its card takes no edit.

// The swing folder's file names and the document's devices, for comparing a disturbed shot with an undisturbed one.
struct Saved {
    bool ok = false, hasVideo = false;
    QStringList files, devices;
    bool operator==(const Saved &o) const { return ok == o.ok && hasVideo == o.hasVideo && files == o.files && devices == o.devices; }
    QString describe() const
    {
        return QStringLiteral("document %1, video %2, files [%3], devices [%4]").arg(ok).arg(hasVideo)
            .arg(files.join(QStringLiteral(", ")), devices.join(QStringLiteral(", ")));
    }
};
Saved savedAt(const QString &dir)
{
    Saved out;
    if (dir.isEmpty() || !QFileInfo(dir).isDir()) return out;
    const pinpoint::PersistedShot shot = pinpoint::SwingDocReader::readSwingJson(dir);
    out.ok = shot.ok; out.hasVideo = shot.hasVideo; out.devices = shot.devices;
    out.files = QDir(dir).entryList(QDir::Files, QDir::Name);
    return out;
}

// Runs `change` once, queued, as the processor first enters `state`.
void onceIn(Rig &r, const QString &state, std::function<void()> change)
{
    auto done = std::make_shared<bool>(false);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = QObject::connect(r.processor.get(), &ShotProcessor::stateChanged, r.processor.get(), [&r, state, change, done, conn] {
        if (*done || r.processor->stateName() != state) return;
        *done = true;
        QObject::disconnect(*conn);
        QTimer::singleShot(0, r.processor.get(), change);
    });
}

// DEV1–DEV3: a camera deselected, reconnected (deselect then select, as an exposure or role change does) or every
// device disconnected while the shot is analysed: the shot runs to its end and is saved as an undisturbed shot is, and
// the change applies. DEV4: a camera deselected in the post-roll is held until the window is built: the shot is whole.
void caseDeviceChangeMidShot(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("DEV a device change during a shot never drops it\n");
    auto r = cameraRig(iso, QStringLiteral("dev"));
    if (!r) return;
    const auto armed = [&] { return waitFor([&] { return r->shotController->armed(); }, 10000); };
    check(r->swing(), "DEV the undisturbed shot runs to its end");
    const Saved base = savedAt(r->processor->lastSwingDir());
    std::printf("    undisturbed: %s\n", qPrintable(base.describe()));
    check(base.ok && base.hasVideo, "DEV the undisturbed shot is saved, with its video");

    struct Change { const char *name; const char *state; std::function<void()> apply; std::function<bool()> applied; };
    const std::vector<Change> changes = {
        { "DEV1 the camera deselected while the shot is analysed", "processing",
          [&] { r->cameraManager->setSelected(0, false); },
          [&] { return r->cameraManager->liveCameraInstances().empty(); } },
        { "DEV2 the camera reconnected while the shot is analysed", "processing",
          [&] { r->cameraManager->setSelected(0, false); r->cameraManager->setSelected(0, true); },
          [&] { return r->cameraManager->liveCameraInstances().size() == 1; } },
        { "DEV3 every device disconnected while the shot is analysed", "processing",
          [&] { r->cameraManager->disconnectAll(); r->imuManager->disconnectAll(); },
          [&] { return r->cameraManager->liveCameraInstances().empty(); } },
        { "DEV4 the camera deselected in the post-roll: held until the window is built", "postroll",
          [&] { r->cameraManager->setSelected(0, false); },
          [&] { return r->cameraManager->liveCameraInstances().empty(); } },
    };
    for (const Change &c : changes) {
        if (r->cameraManager->liveCameraInstances().empty()) {   // the camera back, frames flowing, for the next one
            check(r->connectStandInCamera(/*warmUpMs=*/4500), QStringLiteral("%1: the camera is connected again").arg(c.name));
        }
        check(armed(), QStringLiteral("%1: armed before the shot").arg(c.name));
        const int announcedBefore = r->announced;
        onceIn(*r, QString::fromLatin1(c.state), c.apply);
        const bool idle = r->swing();
        const Saved got = savedAt(r->processor->lastSwingDir());
        std::printf("    %s: %s\n", c.name, qPrintable(got.describe()));
        check(idle && r->announced == announcedBefore + 1 && got == base,
              QStringLiteral("%1: the shot is saved and announced as the undisturbed one was").arg(c.name));
        check(waitFor(c.applied, 5000), QStringLiteral("%1: and the change applied").arg(c.name));
    }

    // DEV5: a change held in the post-roll, then End anyway (the shot dropped) and End's release of every device: the
    // held change is discarded with the shot, so nothing is connected again after the release.
    check(r->connectStandInCamera(/*warmUpMs=*/4500), "DEV5 the camera is connected again");
    check(armed(), "DEV5 armed before the shot");
    onceIn(*r, QStringLiteral("postroll"), [&] {
        r->cameraManager->setSelected(0, false);   // a reconnect (a role or exposure change), held
        r->cameraManager->setSelected(0, true);
        r->processor->settleSavingShot();          // End anyway, in the post-roll: dropped
        r->cameraManager->disconnectAll();         // End's release, last
    });
    r->swing();
    waitFor([] { return false; }, 500);            // any queued change has run
    check(r->cameraManager->liveCameraInstances().empty(),
          "DEV5 nothing is connected again after End released the devices");
    r->processor->endSessionFolder();
}

// W5 (#396 step 91): the document write fails (its folder made read-only once the media are written): the terminal
// statement says the shot was not saved, its card is a card with no document, and an edit on it is refused and told.
void caseDocumentNotWritten(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("W5 a document that cannot be written\n");
    auto r = cameraRig(iso, QStringLiteral("w5"));
    if (!r) return;
    QString folder;
    QFileDevice::Permissions was;
    QObject::connect(r->processor.get(), &ShotProcessor::swingSaved, r->processor.get(), [&](const QString &dir) {
        folder = dir;
        was = QFile::permissions(dir);
        QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner);   // the document cannot be written
    });
    bool statedSaved = true;
#ifdef PP_RIG_RED_STEP91
    QObject::connect(r->processor.get(), &ShotProcessor::shotOutcome, [&](int, bool exportOk, bool) {
        statedSaved = exportOk;   // the notice before step 91: "not saved" only when the export faulted (main.cpp)
    });
#else
    QObject::connect(r->processor.get(), &ShotProcessor::shotOutcome, [&](int, bool, bool, bool saved) { statedSaved = saved; });
#endif
    const bool idle = r->swing();
    if (!folder.isEmpty()) QFile::setPermissions(folder, was);
    check(idle && !folder.isEmpty() && documentsIn(folder).isEmpty() && r->announced == 0,
          "W5 the media are written, the document is not, nothing is announced");
    check(!statedSaved, "W5 the shot is stated as NOT saved (the golfer is told: shot.not-saved)");
    int refused = 0;
    QString why;
    QObject::connect(&r->shotModel, &ShotListModel::saveFailed, [&](const QString &, const QString &w) { ++refused; why = w; });
    const int id = r->shotModel.rowCount() == 1 ? r->shotModel.data(r->shotModel.index(0), ShotListModel::ShotIdRole).toInt() : -1;
    r->shotModel.setRating(id, 4);
    check(id >= 0 && refused == 1 && r->shotModel.data(r->shotModel.index(0), ShotListModel::RatingRole).toInt() == 0,
          "W5 an edit on its card is refused, and said why: \"" + why + "\"");
    r->processor->endSessionFolder();
}

// E6 (#396 step 91, Q4): End anyway once the shot's analysis is done (its media being saved): the save is finished
// there and then, and the shot is saved and announced in the session it was hit in, which End keeps.
void caseEndAnywayAfterAnalysis(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("E6 End anyway with the shot's analysis done\n");
    auto r = cameraRig(iso, QStringLiteral("e6"));
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    bool settled = false;
    // The stand-in's analysis fails (nothing to track), and says so as it finishes: the export starts right after.
    QObject::connect(r->processor.get(), &ShotProcessor::analysisFailed, r->processor.get(), [&] {
        if (settled) return;
        settled = true;
        QTimer::singleShot(0, r->processor.get(), [&] {
#ifdef PP_RIG_RED_STEP91
            r->processor->finishNowBlocking();   // today's End anyway
#else
            r->processor->settleSavingShot();    // AppState::endSession's dropSavingShot, first
#endif
            r->processor->endSessionFolder();    // then the session's End
        });
    });
    r->swing();
    check(settled && documentsIn(session).size() == 1 && r->announced == 1,
          "E6 the shot is saved and announced: its document written, in its own session");
    check(QFileInfo::exists(session) && libraryTrashEmpty(*r), "E6 the session is kept, holding it");
}

// ── The known bugs: each written to the right behaviour, and expected to fail on today's code ──────────────────
// Run one with --xfail <issue>; ctest runs each as its own test (cmake/PinPointCaptureRig.cmake), which passes only
// while the right behaviour is NOT seen (an expected failure), fails as soon as it is (the bug is gone: make the case
// an ordinary pin), and fails on a crash.

// ── The launch monitor (#396 step 92) ──────────────────────────────────────────────────────────────────────────────

void Rig::wireLaunchMonitor()
{
    lm->setShotCommands(&app);
    lm->setShotMaker([this] {
        pinpoint::SwingAllocation a;
        processor->addDeviceOnlyShot(&a);
        return LaunchMonitorController::NewShot{ a.ok() ? a.shot : pinpoint::ShotRef(), a.swingFolder, a.swingName,
                                                 a.sessionFolderName, a.result.error };
    });
    QObject::connect(processor.get(), &ShotProcessor::shotProcessed, lm.get(), [this] {
        lm->onShotProcessed(processor->lastShot());
    });
    QObject::connect(processor.get(), &ShotProcessor::shotFailed, lm.get(), [this] {
        lm->onShotFailed(processor->lastShot());
    });
    QObject::connect(processor.get(), &ShotProcessor::shotDropped, lm.get(), &LaunchMonitorController::onShotDropped);
}

// A reading as the GC Quad's connector makes one.
pinpoint::lm::LaunchMonitorReading rigReading(const QString &id, std::optional<qint64> contactAtMs = std::nullopt)
{
    pinpoint::lm::LaunchMonitorReading r;
    r.deviceShotId  = id;
    r.deviceKind    = QStringLiteral("gcquad");
    r.readAtMs      = QDateTime::currentMSecsSinceEpoch();
    r.contactAtMs   = contactAtMs;
    r.clubheadSpeed = 87.2;
    r.ballSpeed     = 121.5;
    r.launchAngle   = 16.4;
    return r;
}

// The carousel's one row, as a golfer sees it: whether it is its Shot's (a document behind it), and the device it names.
struct RowSeen {
    int     rows = 0;
    bool    shotRow = false;
    QString lmDevice;
};
RowSeen rowSeen(const Rig &r)
{
    RowSeen out;
    out.rows = r.shotModel.rowCount();
    if (out.rows < 1) return out;
    const QModelIndex i = r.shotModel.index(0);
    out.shotRow  = !r.shotModel.data(i, ShotListModel::SwingDirRole).toString().isEmpty();
    out.lmDevice = r.shotModel.data(i, ShotListModel::LmDeviceRole).toString();
    return out;
}

// The device a gcquad reading is shown as (lm_device.h): what a row and a document must name.
QString gcquadDevice() { return pinpoint::lm::canonicalDeviceKey(QStringLiteral("gcquad")); }

// LM1 and LM2 (#192): a live row's launch-monitor device. The reading lands before the shot's document (parked in its
// post-roll, written as the join announces the shot) or after it (claimed outright). Either way the live row names the
// device as soon as the reading is in, before End, and its document says the same.
void caseReadingIntoTheLiveRow(const pinpoint::test::IsolatedStores &iso, bool beforeJoin)
{
    const char *tag = beforeJoin ? "LM1" : "LM2";
    std::printf("%s a launch-monitor reading %s the join: the live row names its device (#192)\n", tag,
                beforeJoin ? "before" : "after");
    auto r = cameraRig(iso, QString::fromLatin1(tag).toLower(), /*skipAnalysis=*/true);
    if (!r) return;
    check(r->trigger(), QStringLiteral("%1 the shot is taken").arg(tag));
    if (beforeJoin)
        Rig::deliver(rigReading(QStringLiteral("q1")));
    check(r->idle(), QStringLiteral("%1 the shot runs to its end").arg(tag));
    check(r->processed == 1, QStringLiteral("%1 it is processed (a skip-analysis capture)").arg(tag));
    if (!beforeJoin) {
        check(r->readingsApplied == 0, QStringLiteral("%1 nothing applied before the reading").arg(tag));
        Rig::deliver(rigReading(QStringLiteral("q1")));
    }
    const RowSeen row = rowSeen(*r);
    check(r->readingsApplied == 1, QStringLiteral("%1 the reading is applied to the shot once").arg(tag));
    check(row.rows == 1 && row.shotRow, QStringLiteral("%1 one row, its Shot's").arg(tag));
    check(!gcquadDevice().isEmpty() && row.lmDevice == gcquadDevice(),
          QStringLiteral("%1 the live row names the device at once, before End: \"%2\"").arg(tag, row.lmDevice));
    const pinpoint::PersistedShot doc = pinpoint::SwingDocReader::readSwingJson(r->lastSwingDir);
    check(doc.ok && doc.lmDevice == row.lmDevice, QStringLiteral("%1 the document names the same device").arg(tag));
    r->processor->endSessionFolder();
}

// The left-handed golfer a device-only document must name (#396 step 92: handedness is the shot's).
QString leftHandedGolfer(Rig &r)
{
    const QString uuid = r.athleteController.createAthlete(QStringLiteral("Lefty Rig"), QStringLiteral("Left"));
    r.athleteController.selectAthlete(uuid);
    check(!uuid.isEmpty() && r.athleteController.currentHandedness() == QStringLiteral("Left"),
          "a left-handed golfer is current");
    return uuid;
}

// What a device-only document records, read back.
struct DeviceOnlyDoc {
    bool    ok = false;
    QString shotSource, shotKind, athleteName, athleteUuid, handedness, readHandedness, lmDevice, swingId, sessionDir;
    int     swingIndex = 0;
};
DeviceOnlyDoc deviceOnlyDocAt(const QString &dir)
{
    DeviceOnlyDoc d;
    const QJsonObject root = pinpoint::SwingStore::load(dir);
    if (root.isEmpty()) return d;
    d.ok          = true;
    d.shotSource  = root[QStringLiteral("capture")].toObject()[QStringLiteral("shotSource")].toString();
    d.shotKind    = root[QStringLiteral("shotKind")].toString();
    const QJsonObject a = root[QStringLiteral("athlete")].toObject();
    d.athleteName = a[QStringLiteral("name")].toString();
    d.athleteUuid = a[QStringLiteral("uuid")].toString();
    d.handedness  = a[QStringLiteral("handedness")].toString();
    d.swingId     = root[QStringLiteral("swing")].toObject()[QStringLiteral("id")].toString();
    d.swingIndex  = root[QStringLiteral("swing")].toObject()[QStringLiteral("index")].toInt();
    d.sessionDir  = root[QStringLiteral("session")].toObject()[QStringLiteral("dir")].toString();
    const pinpoint::PersistedShot shot = pinpoint::SwingDocReader::readSwingJson(dir);
    d.readHandedness = shot.handedness;
    d.lmDevice       = shot.lmDevice;
    return d;
}

// LM3 and LM4 (#396 step 92; hand-off (1) of step 91): a camera-less shot that saves nothing, rescued by its reading.
// Its Shot, allocated after its pause, gets its first document from the reading: the device-only Recording, in the folder
// it was allocated, naming the golfer and the golfer's handedness; announced once (EVT-01), the card becoming its
// Shot's row. LM3: the reading before the join (the shot is saved after all: shotOutcome says so). LM4: after it (the
// shot was said not saved; the reading saves it), and once more after End.
void caseRescuedByItsReading(const pinpoint::test::IsolatedStores &iso, bool beforeJoin)
{
    const char *tag = beforeJoin ? "LM3" : "LM4";
    std::printf("%s a camera-less shot rescued by its reading %s the join\n", tag, beforeJoin ? "before" : "after");
    Rig r(iso, QString::fromLatin1(tag).toLower());
    r.appSettings.setAutoReplayAfterCapture(false);
    const QString golfer = leftHandedGolfer(r);
    r.start();
    r.nothingCaptured();   // a shot with no camera and no sensor: nothing of it is saved before its reading
    const QString session = r.processor->activeSessionDir();
    check(r.trigger(), QStringLiteral("%1 the shot is taken").arg(tag));
    if (beforeJoin)
        Rig::deliver(rigReading(QStringLiteral("d1")));
    check(r.idle(), QStringLiteral("%1 the shot runs to its end").arg(tag));
    check(r.failed == 1, QStringLiteral("%1 the analysis has nothing to read: the shot fails").arg(tag));
    const QString dir = session + QStringLiteral("/swing_0001");
    if (!beforeJoin) {
        check(!r.lastSaved && documentsIn(session).isEmpty(),
              QStringLiteral("%1 before its reading: said not saved, nothing written").arg(tag));
        Rig::deliver(rigReading(QStringLiteral("d1")));
    } else {
        check(r.lastSaved, QStringLiteral("%1 the terminal statement says saved").arg(tag));
    }
    const DeviceOnlyDoc d = deviceOnlyDocAt(dir);
    check(d.ok && documentsIn(session).size() == 1, QStringLiteral("%1 one document, in the shot's own folder").arg(tag));
    check(d.shotSource == QStringLiteral("launchMonitor") && d.shotKind.isEmpty(),
          QStringLiteral("%1 the launch monitor saw it; no kind recorded (a rescue may gain a phone clip): \"%2\"")
              .arg(tag, d.shotKind));
    check(d.swingId == QStringLiteral("swing_0001") && d.swingIndex == 1 && d.sessionDir == QFileInfo(session).fileName(),
          QStringLiteral("%1 its identity is the allocation's: %2 #%3 in %4").arg(tag, d.swingId).arg(d.swingIndex).arg(d.sessionDir));
    check(d.athleteName == QStringLiteral("Lefty Rig") && d.athleteUuid == golfer,
          QStringLiteral("%1 it names the golfer").arg(tag));
    check(d.handedness == QStringLiteral("Left") && d.readHandedness == QStringLiteral("Left"),
          QStringLiteral("%1 it records the golfer's handedness, read back: \"%2\"").arg(tag, d.readHandedness));
    check(r.deviceOnlySaved == 1 && r.announcedShots.size() == 1,
          QStringLiteral("%1 saved device-only once, and announced once (EVT-01): %2").arg(tag).arg(r.announcedShots.size()));
    {
        const pinpoint::rig::RigReference block = pinpoint::readRigReference(pinpoint::SwingStore::load(dir)).reference;
        check(block.state() == pinpoint::rig::RigReference::State::Known && block.rigState().cameras.isEmpty()
                  && block.rigState().sensors.isEmpty(),
              QStringLiteral("%1 its rig block: Known, no rig camera or sensor (#379 step 15)").arg(tag));
    }
    const RowSeen row = rowSeen(r);
    check(row.rows == 1 && row.shotRow && row.lmDevice == gcquadDevice(),
          QStringLiteral("%1 its card is its Shot's row, naming the device: \"%2\"").arg(tag, row.lmDevice));

    if (!beforeJoin) {
        // After End: a second camera-less shot, its reading only after the session's End.
        r.processor->endSessionFolder();
        r.start();
        const QString session2 = r.processor->activeSessionDir();
        check(r.trigger() && r.idle(), QStringLiteral("%1 a second session's shot runs to its end").arg(tag));
        const QString dir2 = session2 + QStringLiteral("/swing_0001");
        r.processor->endSessionFolder();
        Rig::deliver(rigReading(QStringLiteral("d2")));
        const DeviceOnlyDoc d2 = deviceOnlyDocAt(dir2);
        check(d2.ok && r.deviceOnlySaved == 2,
              QStringLiteral("%1 a reading after End still saves its shot, in its own session").arg(tag));
        check(d2.handedness == QStringLiteral("Left"), QStringLiteral("%1 …with the golfer's handedness").arg(tag));
        check(r.announcedShots.size() == 2, QStringLiteral("%1 …and it is announced (EVT-01): %2").arg(tag).arg(r.announcedShots.size()));
        return;
    }
    r.processor->endSessionFolder();
}

// LM6 (#396 step 92): the golfer is the shot's, bound at its trigger. A camera-less shot hit by a left-handed golfer
// saves nothing; the golfer switches to another, right-handed one; then the shot's reading lands. Its device-only
// document names the golfer who hit it, with that golfer's handedness, never the one current when the reading lands.
void caseGolferIsTheShots(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("LM6 a late reading after a switch of golfer: the document names the golfer who hit the shot\n");
    Rig r(iso, QStringLiteral("lm6"));
    r.appSettings.setAutoReplayAfterCapture(false);
    const QString lefty = leftHandedGolfer(r);
    r.start();
    r.nothingCaptured();   // a shot with no camera and no sensor: nothing of it is saved before its reading
    const QString session = r.processor->activeSessionDir();
    check(r.trigger() && r.idle() && r.failed == 1, "LM6 the left-handed golfer's camera-less shot saves nothing");
    const QString righty = r.athleteController.createAthlete(QStringLiteral("Righty Rig"), QStringLiteral("Right"));
    r.athleteController.selectAthlete(righty);
    check(!righty.isEmpty() && r.athleteController.currentHandedness() == QStringLiteral("Right"),
          "LM6 the golfer switches to a right-handed one");
    Rig::deliver(rigReading(QStringLiteral("g1")));
    const DeviceOnlyDoc d = deviceOnlyDocAt(session + QStringLiteral("/swing_0001"));
    check(d.ok, "LM6 the late reading saves the shot");
    check(d.handedness == QStringLiteral("Left") && d.athleteName == QStringLiteral("Lefty Rig") && d.athleteUuid == lefty,
          QStringLiteral("LM6 …naming the golfer who hit it, left-handed: \"%1\", \"%2\"").arg(d.athleteName, d.handedness));
    r.processor->endSessionFolder();
}

// LM7 (#396 step 92): the club and the session type are the shot's, bound at its trigger. A camera-less shot hit with the
// 7 iron in a GRF session saves nothing; the club changes to the driver and the session ends; then its reading lands.
// Its device-only document carries the 7 iron and the GRF type it was hit with, never the app's state when the reading
// lands.
void caseClubIsTheShots(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("LM7 a late reading after a change of club and End: the document carries the shot's club and type\n");
    Rig r(iso, QStringLiteral("lm7"));
    r.appSettings.setAutoReplayAfterCapture(false);
    r.start();
    r.nothingCaptured();   // a shot with no camera and no sensor: nothing of it is saved before its reading
    const QString session = r.processor->activeSessionDir();
    r.sessionController->setActiveClub(QStringLiteral("7 IRON"));
    const int grf = static_cast<int>(SessionController::Type::Grf);
    check(r.sessionController->activeClub() == QStringLiteral("7 IRON"), "LM7 the 7 iron is the club at the trigger");
    check(r.trigger(300, grf) && r.idle() && r.failed == 1, "LM7 the camera-less shot, hit in a GRF session, saves nothing");
    r.sessionController->setActiveClub(QStringLiteral("DRIVER"));
    r.processor->endSessionFolder();
    check(r.sessionController->activeClub() == QStringLiteral("DRIVER"), "LM7 the club is the driver now, and the session ended");
    Rig::deliver(rigReading(QStringLiteral("c1")));
    const QJsonObject root = pinpoint::SwingStore::load(session + QStringLiteral("/swing_0001"));
    const QString club = root[QStringLiteral("review")].toObject()[QStringLiteral("club")].toString();
    const int type = root[QStringLiteral("capture")].toObject()[QStringLiteral("sessionType")].toInt(-99);
    check(!root.isEmpty(), "LM7 the late reading saves the shot");
    check(club == QStringLiteral("7 IRON"), QStringLiteral("LM7 …with the club it was hit with: \"%1\"").arg(club));
    check(type == grf, QStringLiteral("LM7 …and the session type it was hit in: %1 (GRF is %2)").arg(type).arg(grf));
}

// T7 (#425): a slow allocation does not make the pause late. The session's lock is held by another writer (another
// thread's FolderLock: a second writer, as the other machine or a tool is) for 2 s from just before the trigger, so the
// shot's allocation waits for it. The allocation is made after the pause, so the pause runs at the trigger + the manual
// post-roll (500 ms) however long the allocation takes; the shot is still allocated in the session it was hit in, when
// the lock is let go. And it carries its trigger's facts, not the app's at the allocation: the club, changed in the
// post-roll (before the allocation), does not reach it. A camera-less shot that saves nothing, rescued by its reading,
// so its device-only document records the club and the session type the Shot carries from its trigger (as LM7).
void caseSlowAllocation(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("T7 a slow allocation (the session's lock held by another writer) does not make the pause late\n");
    Rig r(iso, QStringLiteral("t7"));
    r.appSettings.setAutoReplayAfterCapture(false);
    r.start();
    r.nothingCaptured();
    const QString session = r.processor->activeSessionDir();
    const pinpoint::SessionId running = r.processor->openSession() ? r.processor->openSession()->id() : pinpoint::SessionId();
    r.sessionController->setActiveClub(QStringLiteral("7 IRON"));
    const int grf = static_cast<int>(SessionController::Type::Grf);

    // When the buffer is paused (CameraManager::pauseBuffer emits bufferStateChanged at once), on the wall clock.
    qint64 pauseWallMs = -1;
    QObject::connect(r.cameraManager.get(), &CameraManager::bufferStateChanged, r.processor.get(), [&] {
        if (pauseWallMs < 0 && r.eventBuffer.state() == pinpoint::BufferState::Paused)
            pauseWallMs = QDateTime::currentMSecsSinceEpoch();
    });
    // The club changed 100 ms into the post-roll: after the trigger, before the pause and the allocation.
    bool clubChangedInPostRoll = false;
    QTimer::singleShot(100, r.processor.get(), [&] {
        clubChangedInPostRoll = r.processor->stateName() == QStringLiteral("postroll");
        r.sessionController->setActiveClub(QStringLiteral("DRIVER"));
    });

    // The other writer: takes the session's lock, says so, holds it 2 s, lets go.
    QSemaphore taken;
    bool heldByOther = false;
    qint64 releasedWallMs = -1;
    std::thread other([&] {
        pinpoint::FolderLock lock(session);
        heldByOther = lock.lock(1000) == pinpoint::FolderLock::Result::Acquired;
        taken.release();
        if (!heldByOther) return;
        QThread::msleep(2000);
        releasedWallMs = QDateTime::currentMSecsSinceEpoch();
        lock.unlock();
    });
    taken.acquire();
    const bool took = r.trigger(300, grf);   // Manual: 500 ms post-roll
    const bool idle = r.idle();
    other.join();

    const qint64 pauseAfterMs  = pauseWallMs - r.lastTriggerWallMs;
    const qint64 lateMs        = pauseAfterMs - 500;
    const pinpoint::ShotRef shot = r.processor->lastShot();
    std::printf("    the lock let go %lld ms after the trigger; the pause ran %lld ms after it (%lld ms past the planned "
                "pause); the shot: %s\n",
                static_cast<long long>(releasedWallMs - r.lastTriggerWallMs), static_cast<long long>(pauseAfterMs),
                static_cast<long long>(lateMs), qPrintable(shot.toString()));
    check(heldByOther && took && idle && pauseWallMs > 0, "T7 the other writer held the session's lock; the shot ran to its end");
    check(lateMs < 150, QStringLiteral("T7 the pause ran on time, %1 ms past the planned pause (the trigger + 500 ms), "
                                       "with the allocation waiting on the lock").arg(lateMs));
    check(!shot.isNull() && shot.session() == running && shot.swingNumber() == 1
              && QFileInfo(session + QStringLiteral("/swing_0001")).isDir(),
          "T7 the shot is still allocated, once the lock is let go: swing 1 of the session it was hit in");
    check(clubChangedInPostRoll, "T7 the club was changed to the driver in the post-roll");
    Rig::deliver(rigReading(QStringLiteral("t7")));
    const QJsonObject root = pinpoint::SwingStore::load(session + QStringLiteral("/swing_0001"));
    const QString club = root[QStringLiteral("review")].toObject()[QStringLiteral("club")].toString();
    const int type = root[QStringLiteral("capture")].toObject()[QStringLiteral("sessionType")].toInt(-99);
    check(!root.isEmpty() && club == QStringLiteral("7 IRON") && type == grf,
          QStringLiteral("T7 the shot carries its trigger's facts: the club \"%1\" (the 7 iron), the session type %2 (GRF is %3)")
              .arg(club).arg(type).arg(grf));
    r.processor->endSessionFolder();
}

// LM5 (#396 step 92; hand-off (2) of step 91): a dropped shot's reading. "End anyway" in the post-roll drops the shot,
// as the golfer chose, so nothing of it is saved: a reading parked for it is let go, one that comes after the drop is
// absorbed, neither is written, and no missed-swing notice is raised for it. The next shot pairs with its own reading.
void caseDroppedShotsReading(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("LM5 a dropped shot's reading\n");
    Rig r(iso, QStringLiteral("lm5"));
    r.appSettings.setAutoReplayAfterCapture(false);
    r.start();
    r.nothingCaptured();   // a shot with no camera and no sensor: nothing of it is saved before its reading
    const QString session = r.processor->activeSessionDir();
    const auto armed = [&] { return waitFor([&] { return r.shotController->armed(); }, 10000); };

    // A reading parked in the post-roll, then the drop.
    check(r.trigger(), "LM5 the first shot is taken");
    Rig::deliver(rigReading(QStringLiteral("x1")));
    r.processor->finishNowBlocking();   // End anyway in its post-roll (settleSavingShot before the analysis)
    r.cameraManager->applyCaptureIntent();
    check(!QFileInfo::exists(session + QStringLiteral("/swing_0001")) && r.readingsApplied == 0 && r.deviceOnlySaved == 0,
          "LM5 dropped with its reading parked: no folder for it, nothing written");

    // The drop first, the reading after it: its contact time inside the dropped shot's busy span.
    check(armed() && r.trigger(), "LM5 the second shot is taken");
    const qint64 contact = r.lastTriggerWallMs + 20;
    r.processor->finishNowBlocking();
    r.cameraManager->applyCaptureIntent();
    Rig::deliver(rigReading(QStringLiteral("x2"), contact));
    check(r.readingsApplied == 0 && r.deviceOnlySaved == 0 && documentsIn(session).isEmpty(),
          "LM5 a reading after the drop: nothing written");
    check(r.notices.countOf(QString::fromLatin1(MissedSwingNotice::kId)) == 0,
          "LM5 …and no missed-swing notice for the shot the golfer dropped");

    // The next shot pairs with its own reading: rescued into its own folder. Swing 1: the two shots dropped in their
    // post-roll were never allocated, so they took no number (#425: allocated after the pause).
    check(armed() && r.trigger(), "LM5 the third shot is taken");
    Rig::deliver(rigReading(QStringLiteral("x3")));
    check(r.idle(), "LM5 the third shot runs to its end");
    const QString dir3 = session + QStringLiteral("/swing_0001");
    const QJsonObject root = pinpoint::SwingStore::load(dir3);
    check(root[QStringLiteral("launchMonitor")].toObject()[QStringLiteral("deviceShotId")].toString() == QStringLiteral("x3"),
          "LM5 the next shot gets its own reading, not the dropped ones'");
    check(documentsIn(session).size() == 1 && r.deviceOnlySaved == 1, "LM5 one document in the session: the third shot's");
    r.processor->endSessionFolder();
}


// #53, what is left of its capture half under the ruling (the owner, 28 Nov 2026: one shot at a time; ready once every
// device captures again). A shot whose impact lies BEFORE ready is taken: a detector's, or a phone's, back-dated impact
// can name an instant when the trigger was still disarmed and the rings were still being cleared, as on 20 Oct (that
// swing's impact sits 264 ms before its first frame). RIGHT: a shot whose impact precedes the moment the trigger armed
// is refused, as the swing was hit while not ready. Today it is taken, and saved with no frame before its impact.
bool xfailImpactBeforeReady(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("X53 a shot whose impact lies before ready\n");
    auto r = cameraRig(iso, QStringLiteral("x53"), /*skipAnalysis=*/true);
    if (!r) return false;
    r->shotController->triggerShot(ShotController::Source::Manual);
    const bool firstTaken = r->processor->busy();
    const bool firstDone  = waitFor([&] { return !r->processor->busy(); }, 30000);
    const bool ready      = waitFor([&] { return r->shotController->armed(); }, 5000);
    const qint64 readyUs  = pinpoint::EventBuffer::nowMicros();
    const QString firstDir = r->processor->lastSwingDir();
    // An acoustic detection committed now, its impact back-dated 400 ms, to before the trigger armed.
    r->shotController->triggerShot(ShotController::Source::Acoustic, readyUs - 400'000);
    const bool secondTaken = r->processor->busy();
    waitFor([&] { return !r->processor->busy(); }, 30000);
    if (secondTaken) {
        const pinpoint::PersistedShot two = pinpoint::SwingDocReader::readSwingJson(r->processor->lastSwingDir());
        std::printf("    taken; its capture warning: %s\n",
                    qPrintable(QJsonDocument(QJsonObject::fromVariantMap(two.dataWarningDetail)).toJson(QJsonDocument::Compact)));
    }
    r->processor->endSessionFolder();
    check(firstTaken && firstDone && ready && pinpoint::SwingDocReader::readSwingJson(firstDir).ok,
          "X53 the first shot was taken and saved, and the trigger armed again");
    return !secondTaken;
}

struct KnownBug { const char *issue; bool (*run)(const pinpoint::test::IsolatedStores &); const char *right; };
const KnownBug kKnownBugs[] = {
    { "53",   xfailImpactBeforeReady, "a shot whose impact lies before ready is refused" },
};

} // namespace


// ── #379 step 15: the shot's first write is its Shot's ─────────────────────────────────────────────────────────────

namespace {
QJsonObject docAt(const QString &dir) { return pinpoint::SwingStore::load(dir); }
pinpoint::rig::RigReference rigOf(const QJsonObject &root) { return pinpoint::readRigReference(root).reference; }

// A phone clip of `bytes`, answering the shot `shotId`, as the phone's receiver hands it to the filer.
PpcpClip phoneClip(const QString &shotId, const QByteArray &bytes)
{
    PpcpClip c;
    c.captureId    = QStringLiteral("cap:%1").arg(shotId);
    c.streamId     = QStringLiteral("st:rig:video");
    c.peerId       = QStringLiteral("peer:rig-phone");
    c.sourceId     = QStringLiteral("src:rig-wide");
    c.sessionId    = QStringLiteral("ses:rig");
    c.shotId       = shotId;
    c.completeness = PPCP_COMPLETE;
    c.container    = QStringLiteral("video/quicktime");
    c.payload      = bytes;
    c.canonicalNs  = { 0, 16'666'667, 33'333'333 };
    return c;
}
const QString kPhoneAlias = QStringLiteral("rig-phone-wide");

void askForClip(Rig &r, const QString &shotId)
{
    r.filer.onCaptureAsked(shotId, QStringLiteral("peer:rig-phone"), QStringLiteral("src:rig-wide"),
                           QStringLiteral("st:rig:video"), kPhoneAlias);
}

QJsonObject phoneStream(const QJsonObject &root)
{
    for (const QJsonValue &v : root.value(QStringLiteral("streams")).toArray())
        if (v.toObject().value(QStringLiteral("alias")).toString() == kPhoneAlias) return v.toObject();
    return {};
}
} // namespace

// RB1: a camera shot's first document carries the rig it was captured with: the stand-in camera's entry, its set-up the
// same as its stream's, and the whole state's id and stateId; Known.
void caseCameraShotsRig(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("RB1 a camera shot's rig block\n");
    auto r = cameraRig(iso, QStringLiteral("rb1"));
    if (!r) return;
    const std::vector<CameraInstance *> live = r->cameraManager->liveCameraInstances();
    const pinpoint::rig::DeviceKey camKey = live.empty() ? pinpoint::rig::DeviceKey() : live.front()->deviceKey();
    // The camera made face-on, as the golfer's Setup page does it (the camera manager's command, through the Rig).
    r->cameraManager->assignPerspective(camKey.persistedCameraKey(), int(pinpoint::recording::Perspective::FaceOn));
    check(r->connectStandInCamera(/*warmUpMs=*/4500), "RB1 the stand-in camera, face-on now, records again");
    const pinpoint::RigRef before = r->rig.ref();
    const bool idle = r->swing();
    const QJsonObject root = docAt(r->processor->lastSwingDir());
    const pinpoint::rig::RigReference block = rigOf(root);
    check(idle && block.state() == pinpoint::rig::RigReference::State::Known, "RB1 the document's rig block is Known");
    check(block.ref().rig() == before.rig() && block.ref().state() == before.state(),
          "RB1 …with the Rig's id and its state's digest at the freeze");
    QJsonObject setup;
    for (const QJsonValue &v : root.value(QStringLiteral("streams")).toArray())
        if (v.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("video"))
            setup = v.toObject().value(QStringLiteral("setup")).toObject();
    const bool one = block.rigState().cameras.size() == 1;
    const pinpoint::rig::CameraSetup cam = one ? block.rigState().cameras.front() : pinpoint::rig::CameraSetup();
    check(one && cam.key().persistedCameraKey() == camKey.persistedCameraKey(),
          QStringLiteral("RB1 …listing the stand-in camera, which recorded the shot (%1 camera entries)")
              .arg(block.rigState().cameras.size()));
    check(one && cam.perspectiveCode() == setup.value(QStringLiteral("perspective")).toInt(-1)
              && cam.mirrored == setup.value(QStringLiteral("mirrored")).toBool()
              && cam.fixedInPlace == setup.value(QStringLiteral("fixedInPlace")).toBool(),
          QStringLiteral("RB1 …its set-up the same as its stream's: block %1/%2/%3, stream %4/%5/%6")
              .arg(cam.perspectiveCode()).arg(cam.mirrored).arg(cam.fixedInPlace)
              .arg(setup.value(QStringLiteral("perspective")).toInt(-1)).arg(setup.value(QStringLiteral("mirrored")).toBool())
              .arg(setup.value(QStringLiteral("fixedInPlace")).toBool()));
    check(r->announced == 1, "RB1 announced once (EVT-01)");
    r->processor->endSessionFolder();
}

// PH1 / PH2: a phone-only shot (no camera, no sensor; the phone saw it). Its first document is its Shot's, with the
// clip on it and its own facts — the golfer and handedness, the club and session type, the rig (Known, no rig device);
// announced once. PH1: the clip, then a late launch-monitor reading, which keeps those facts. PH2: the reading first
// (the device-only rescue), then the clip: one document, the same facts, the clip recorded on it.
void casePhoneOnlyShot(const pinpoint::test::IsolatedStores &iso, bool clipFirst)
{
    const char *tag = clipFirst ? "PH1" : "PH2";
    std::printf("%s a phone-only shot, the %s first\n", tag, clipFirst ? "clip" : "reading");
    Rig r(iso, QString::fromLatin1(tag).toLower());
    r.appSettings.setAutoReplayAfterCapture(false);
    const QString golfer = leftHandedGolfer(r);
    r.start();
    r.sessionController->setActiveClub(QStringLiteral("7 IRON"));
    r.nothingCaptured();
    const QString session = r.processor->activeSessionDir();
    const QString dir = session + QStringLiteral("/swing_0001");
    const QString shotId = QStringLiteral("shot:%1").arg(QLatin1String(tag));
    check(r.trigger(300, 2), QStringLiteral("%1 the shot is taken, in a session of type 2").arg(tag));
    askForClip(r, shotId);
    check(r.idle() && r.failed == 1 && documentsIn(session).isEmpty(),
          QStringLiteral("%1 nothing captured: the shot saves nothing yet").arg(tag));
    r.sessionController->setActiveClub(QStringLiteral("DRIVER"));   // the app's club now: never the shot's
    const QByteArray bytes(4096, 'P');
    if (clipFirst) {
        r.filer.onClipReady(phoneClip(shotId, bytes));
        Rig::deliver(rigReading(QStringLiteral("ph1")));
    } else {
        Rig::deliver(rigReading(QStringLiteral("ph2")));
        r.filer.onClipReady(phoneClip(shotId, bytes));
    }
    QCoreApplication::processEvents();
    const QJsonObject root = docAt(dir);
    const QJsonObject who  = root.value(QStringLiteral("athlete")).toObject();
    const QString club = root.value(QStringLiteral("review")).toObject().value(QStringLiteral("club")).toString();
    const int type = root.value(QStringLiteral("capture")).toObject().value(QStringLiteral("sessionType")).toInt(-99);
    check(documentsIn(session).size() == 1, QStringLiteral("%1 one document, in the shot's folder").arg(tag));
    check(who.value(QStringLiteral("uuid")).toString() == golfer && who.value(QStringLiteral("handedness")).toString() == QStringLiteral("Left"),
          QStringLiteral("%1 it names the golfer who hit it, left-handed: \"%2\"").arg(tag, who.value(QStringLiteral("handedness")).toString()));
    check(club == QStringLiteral("7 IRON") && type == 2,
          QStringLiteral("%1 the club and the session type it was hit with: \"%2\", %3").arg(tag, club).arg(type));
    check(root.contains(QStringLiteral("launchMonitor")), QStringLiteral("%1 the reading is in it").arg(tag));
    const QJsonObject phone = phoneStream(root);
    check(phone.value(QStringLiteral("file")).toString() == kPhoneAlias + QStringLiteral(".mov")
              && QFile(dir + QLatin1Char('/') + kPhoneAlias + QStringLiteral(".mov")).size() == bytes.size(),
          QStringLiteral("%1 the clip is recorded on it, and its bytes are in the shot's folder").arg(tag));
    const pinpoint::rig::RigReference block = rigOf(root);
    check(block.state() == pinpoint::rig::RigReference::State::Known && block.rigState().cameras.isEmpty()
              && block.rigState().sensors.isEmpty(),
          QStringLiteral("%1 its rig block: Known, no rig camera or sensor (the phone is not a rig device)").arg(tag));
    check(r.announcedShots.size() == 1, QStringLiteral("%1 announced once (EVT-01): %2").arg(tag).arg(r.announcedShots.size()));
    check(r.filer.stats().filed == 1, QStringLiteral("%1 the filer filed the clip, writing nothing itself").arg(tag));
    r.processor->endSessionFolder();
}

// Q1: a quit between the media and the document. The video writer has written the media, and its delivery is still
// queued when the quit's teardown (finishNowBlocking: a quit that skips the prompt) runs. The teardown finishes the save:
// the document is written and counts as saved — its folder is never withdrawn, the shot is never told as dropped — and
// it is announced when the event loop runs. Never media on disk with no document.
namespace { ShotProcessor *g_quitTarget = nullptr; }
void caseQuitBetweenMediaAndDocument(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("Q1 a quit between the media and the document\n");
    const pinpoint::CaptureWriters live = pinpoint::liveCaptureWriters();
    Rig::writersForTest = live;
    Rig::writersForTest.video = [live](const pinpoint::SwingWindow &w, const pinpoint::SwingExportJob &job) {
        pinpoint::SwingExportResult r = live.video(w, job);
        // Posted BEFORE the Shot's own delivery (it posts once this returns): the teardown runs with the media landed and
        // undelivered.
        QMetaObject::invokeMethod(QCoreApplication::instance(), [] {
            if (g_quitTarget) g_quitTarget->finishNowBlocking();
        }, Qt::QueuedConnection);
        return r;
    };
    auto r = cameraRig(iso, QStringLiteral("q1"));
    Rig::writersForTest = {};
    if (!r) return;
    g_quitTarget = r->processor.get();
    int dropped = 0;
    QObject::connect(r->processor.get(), &ShotProcessor::shotDropped, r->processor.get(), [&] { ++dropped; });
    const QString session = r->processor->activeSessionDir();
    const QString dir = session + QStringLiteral("/swing_0001");
    r->swing();
    g_quitTarget = nullptr;
    QCoreApplication::processEvents();
    const QStringList files = QDir(dir).entryList(QDir::Files);
    check(files.contains(QStringLiteral("Stand-in-camera.mp4")) && pinpoint::SwingStore::hasDocument(dir),
          "Q1 the media and the document are both in the shot's folder: " + files.join(QStringLiteral(", ")));
    check(dropped == 0, "Q1 the shot is never told as dropped");
    check(r->announcedShots.size() == 1, QStringLiteral("Q1 it is announced once, when the event loop runs (%1)")
                                             .arg(r->announcedShots.size()));
    r->processor->endSessionFolder();
}

// E7: "don't save" only before a write starts. End anyway (settleSavingShot) while the shot's media are being written —
// posted from inside the video writer, so a write is certainly running — finishes the save: the shot is saved and
// announced. (Before the analysis is done no write has started: E3 shows a shot dropped in its post-roll or its analysis
// leaves its folder empty, and so withdrawn.)
void caseEndAnywayDuringTheWrite(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("E7 End anyway while the shot's media are being written\n");
    const pinpoint::CaptureWriters live = pinpoint::liveCaptureWriters();
    Rig::writersForTest = live;
    Rig::writersForTest.video = [live](const pinpoint::SwingWindow &w, const pinpoint::SwingExportJob &job) {
        QMetaObject::invokeMethod(QCoreApplication::instance(), [] {
            if (g_quitTarget) g_quitTarget->settleSavingShot();
        }, Qt::QueuedConnection);
        return live.video(w, job);
    };
    auto r = cameraRig(iso, QStringLiteral("e7"));
    Rig::writersForTest = {};
    if (!r) return;
    g_quitTarget = r->processor.get();
    const QString session = r->processor->activeSessionDir();
    r->swing();
    g_quitTarget = nullptr;
    QCoreApplication::processEvents();
    check(documentsIn(session).size() == 1 && r->announced == 1,
          "E7 End anyway during the write saves the shot: its document written and announced once");
    r->processor->endSessionFolder();
}


// X1: a video writer that throws (an allocation failure or an OpenCV error in the encode; the review's finding 1). The
// Shot's barrier makes it a failed media write: the app goes on, and the shot is still saved — its document written at
// the join, with its sensor stream and no video, and announced once. Without the barrier the throw leaves the pool thread
// and ends the process (this case then never prints its checks), and the shot, analysed in memory, is lost.
void caseVideoWriterThrows(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("X1 a video writer that throws\n");
    const pinpoint::CaptureWriters live = pinpoint::liveCaptureWriters();
    Rig::writersForTest = live;
    Rig::writersForTest.video = [](const pinpoint::SwingWindow &, const pinpoint::SwingExportJob &) -> pinpoint::SwingExportResult {
        throw std::runtime_error("cv::Exception in the demosaic (a stand-in throw)");
    };
    auto r = cameraRig(iso, QStringLiteral("x1"));
    Rig::writersForTest = {};
    if (!r) return;
    const QString session = r->processor->activeSessionDir();
    const QString dir = session + QStringLiteral("/swing_0001");
    const bool idle = r->swing();
    int imu = 0, video = 0;
    for (const QJsonValue &v : pinpoint::SwingStore::load(dir).value(QStringLiteral("streams")).toArray()) {
        const QString kind = v.toObject().value(QStringLiteral("kind")).toString();
        imu   += kind == QStringLiteral("imu");
        video += kind == QStringLiteral("video");
    }
    check(idle && !r->lastExportOk, "X1 the app goes on: the shot runs to its end, its media export failed");
    check(documentsIn(session).size() == 1 && imu >= 1 && video == 0,
          QStringLiteral("X1 its document is still written at the join, with its sensor stream (%1) and no video (%2)")
              .arg(imu).arg(video));
    check(r->announcedShots.size() == 1, QStringLiteral("X1 announced once (%1)").arg(r->announcedShots.size()));
    r->processor->endSessionFolder();
}

// T6: the teardown with the shot's Session gone, while its media are being written (the review's question 1). The
// session is ended and trashed under the shot (a library re-pointed mid-shot ends it; the golfer then trashes it), so the
// Shot is gone with it; then a quit's teardown runs while the worker is still in the write. The teardown waits for the
// worker on the write's own record, whether or not the Shot is still there, so the window it borrows outlives it.
namespace {
struct GoneSessionCase {
    Rig                              *rig = nullptr;
    std::shared_ptr<QSemaphore>       gate;
    std::shared_ptr<std::atomic<bool>> writerDone;
    bool                              sessionGone = false, waited = false;
};
GoneSessionCase *g_gone = nullptr;
void goneSessionThenTeardown()
{
    GoneSessionCase &c = *g_gone;
    ShotProcessor *proc = c.rig->processor.get();
    pinpoint::Session *s = proc->openSession();
    // The session's own Athlete (its parent): the rig's shots go to the unassigned golfer, not a current one.
    pinpoint::Athlete *athlete = s ? qobject_cast<pinpoint::Athlete *>(s->parent()) : nullptr;
    if (s && athlete) {
        const pinpoint::SessionId id = s->id();
        QPointer<pinpoint::Session> watch(s);
        const pinpoint::WriteResult ended = s->end();
        const pinpoint::WriteResult trashed = athlete->trashSession(id);
        std::printf("    ended: %s; trashed: %s\n", ended.ok() ? "ok" : qPrintable(ended.error),
                    trashed.ok() ? "ok" : qPrintable(trashed.error));
        if (watch) delete watch.data();   // taken out of its Athlete by the trash: gone now, not at the next event loop
        c.sessionGone = watch.isNull();
    }
    // The worker is let go only a while after the teardown has begun to wait (or has returned without waiting).
    std::thread releaser([gate = c.gate] {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        gate->release();
    });
    proc->finishNowBlocking();
    c.waited = c.writerDone->load();
    releaser.join();
}
} // namespace
void caseTeardownWithTheSessionGone(const pinpoint::test::IsolatedStores &iso)
{
    std::printf("T6 a teardown with the shot's session gone, while its media are being written\n");
    GoneSessionCase c;
    c.gate       = std::make_shared<QSemaphore>(0);
    c.writerDone = std::make_shared<std::atomic<bool>>(false);
    Rig::writersForTest = pinpoint::liveCaptureWriters();
    Rig::writersForTest.video = [gate = c.gate, done = c.writerDone](const pinpoint::SwingWindow &,
                                                                     const pinpoint::SwingExportJob &) {
        QMetaObject::invokeMethod(QCoreApplication::instance(), [] { if (g_gone) goneSessionThenTeardown(); },
                                  Qt::QueuedConnection);
        gate->acquire();   // mid-write: held until the teardown has begun
        done->store(true);
        pinpoint::SwingExportResult r;   // reads nothing of the window: a teardown that does not wait cannot crash here
        return r;
    };
    auto r = cameraRig(iso, QStringLiteral("t6"));
    Rig::writersForTest = {};
    if (!r) return;
    c.rig = r.get();
    g_gone = &c;
    r->swing();
    g_gone = nullptr;
    QCoreApplication::processEvents();
    check(c.sessionGone, "T6 the shot's session is gone (ended, trashed), and its Shot with it, while the media are written");
    check(c.waited, "T6 the teardown waits for the write's worker though its Shot is gone: the window outlives it");
}

int main(int argc, char **argv)
{
    pinpoint::test::IsolatedStores iso;   // first, before any store (isolated_stores.h)
    qputenv("PINPOINT_HEADLESS_PROBE", "1");   // no camera enumerated, no Bluetooth scan (headless_probe.h)
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    // The app's log, on stderr when asked, as the app does it (PinPointDebug::install): ctest -V shows it.
    if (!qEnvironmentVariableIsEmpty("PINPOINT_LOG_STDERR"))
        PpMessageLog::instance()->setEchoToStderr(true);
    QCoreApplication::setOrganizationName(QStringLiteral("PinPointStudio"));
    QCoreApplication::setApplicationName(QStringLiteral("PinPointStudio"));
    pinpoint::installProcessRuleData(
        std::make_shared<const pinpoint::analysis::MetricCatalogue>(pinpoint::analysis::makeMetricCatalogue()));
    const auto registerStandInCamera = [] {
        DeviceEnumerator::instance()->registerDevice(DeviceType::VideoInput, VideoInputFactory::Backend::StandIn,
                                                     QStringLiteral("standin-camera-0"), QStringLiteral("Stand-in camera"),
                                                     VideoInputStandIn::capabilities());
    };

    // --xfail <issue>: one known bug, expected to fail (above).
    const QStringList args = QCoreApplication::arguments();
    if (const int at = args.indexOf(QStringLiteral("--xfail")); at >= 0) {
        const QString issue = args.value(at + 1);
        for (const KnownBug &bug : kKnownBugs) {
            if (issue != QLatin1String(bug.issue)) continue;
            registerStandInCamera();
            const bool right = bug.run(iso);
            if (g_fail) {
                std::printf("FAILED: a check this case relies on failed (%d)\n", g_fail);
                return 1;
            }
            std::printf(right ? "XPASS (#%s): %s, now. The bug is gone: make this an ordinary pin\n"
                              : "XFAIL (#%s, expected): today's code does not do it: %s\n",
                        bug.issue, bug.right);
            return right ? 1 : 0;
        }
        std::printf("no known bug %s\n", qPrintable(issue));
        return 2;
    }

    if (args.contains(QStringLiteral("--step92"))) {   // a quick run of #396 step 92's cases alone
        registerStandInCamera();
        caseReadingIntoTheLiveRow(iso, /*beforeJoin=*/true);
        caseReadingIntoTheLiveRow(iso, /*beforeJoin=*/false);
        caseRescuedByItsReading(iso, /*beforeJoin=*/true);
        caseRescuedByItsReading(iso, /*beforeJoin=*/false);
        caseDroppedShotsReading(iso);
        caseGolferIsTheShots(iso);
        caseClubIsTheShots(iso);
        std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "PASSED", g_fail);
        return g_fail ? 1 : 0;
    }

    if (args.contains(QStringLiteral("--step15"))) {   // a quick run of #379 step 15's cases alone
        registerStandInCamera();
        caseOneSwing(iso);
        caseRescuedByItsReading(iso, /*beforeJoin=*/true);
        caseCameraShotsRig(iso);
        casePhoneOnlyShot(iso, /*clipFirst=*/true);
        casePhoneOnlyShot(iso, /*clipFirst=*/false);
        caseQuitBetweenMediaAndDocument(iso);
        caseEndAnywayDuringTheWrite(iso);
        caseTeardownWithTheSessionGone(iso);
        caseVideoWriterThrows(iso);
        std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "PASSED", g_fail);
        return g_fail ? 1 : 0;
    }

    if (args.contains(QStringLiteral("--review15"))) {   // the step 15 review's two cases alone
        registerStandInCamera();
        caseTeardownWithTheSessionGone(iso);
        caseVideoWriterThrows(iso);
        std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "PASSED", g_fail);
        return g_fail ? 1 : 0;
    }

    if (args.contains(QStringLiteral("--issue425"))) {   // #425's cases alone: the allocation after the pause
        registerStandInCamera();
        caseSlowAllocation(iso);
        caseWrites(iso);
        caseEndInPostRoll(iso);
        caseDroppedShotWithdrawn(iso);
        std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "PASSED", g_fail);
        return g_fail ? 1 : 0;
    }

    if (args.contains(QStringLiteral("--step91"))) {   // a quick run of #396 step 91's cases alone
        registerStandInCamera();
        caseDeviceChangeMidShot(iso);
        caseDocumentNotWritten(iso);
        caseEndAnywayAfterAnalysis(iso);
        std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "PASSED", g_fail);
        return g_fail ? 1 : 0;
    }

    caseOneSwing(iso);
    caseTwoRunsEqual(iso);
    // The stand-in camera, listed from here on (a rig that does not connect it is camera-less, as above).
    registerStandInCamera();
    caseSavedSwing(iso);
    caseTwoSavedRunsEqual(iso);
    caseProcessedSwing(iso);
    caseDeferredReachable(iso);
    caseTimingPostRoll(iso);
    caseTimingGather(iso);
    caseTimingStalledPostRoll(iso);
    caseSlowAllocation(iso);
    caseTimingDeadline(iso);
    caseWrites(iso);
    caseFrozenRecording(iso);
    caseUnwritable(iso);
    caseReady(iso);
    caseOneAtATime(iso);
    caseDeviceLost(iso);
    caseEndInFlight(iso);
    caseEndInPostRoll(iso);
    caseDroppedShotWithdrawn(iso);
    caseEndAnywayOnlyShot(iso);
    caseLibraryChangedInFlight(iso);
    caseDeviceChangeMidShot(iso);
    caseDocumentNotWritten(iso);
    caseEndAnywayAfterAnalysis(iso);
    caseReadingIntoTheLiveRow(iso, /*beforeJoin=*/true);
    caseReadingIntoTheLiveRow(iso, /*beforeJoin=*/false);
    caseRescuedByItsReading(iso, /*beforeJoin=*/true);
    caseRescuedByItsReading(iso, /*beforeJoin=*/false);
    caseDroppedShotsReading(iso);
    caseGolferIsTheShots(iso);
    caseClubIsTheShots(iso);
    caseCameraShotsRig(iso);
    casePhoneOnlyShot(iso, /*clipFirst=*/true);
    casePhoneOnlyShot(iso, /*clipFirst=*/false);
    caseQuitBetweenMediaAndDocument(iso);
    caseEndAnywayDuringTheWrite(iso);
    caseTeardownWithTheSessionGone(iso);
    caseVideoWriterThrows(iso);

    std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
