/*
 * Copyright (c) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#pragma once

#include "launch_monitor_base.h"
#include "missed_swing_notice.h"
#include "../../LaunchMonitor/inferred/shot_pairing.h"
#include "../../Vocabulary/Identity/identity.h"   // ShotRef: the standalone shot the capture service adds

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QString>

#include <functional>

class AppSettings;
class AthleteController;
class NotificationCenter;
class CameraManager;
class SessionController;
class ShotListModel;
namespace pinpoint { class ShotCommandDoor; struct DeviceOnlyMeta; struct WriteResult; }

// The launch monitor's place in the app (QML context property `launchMonitor`).
//
// Owns the connector, applies the attribution rule, and hands a claimed reading to the shot it belongs to. The
// ImuManager analogue, and much smaller than one, because a file-polling source has nothing to enumerate, select or
// register with the buffer.
//
// ⚠ IT WRITES NO SHOT FILE (#396 step 92; P11, R-REC-1). Every reading reaches its Shot through the Shot's own command,
// Shot::completeCapture, by the door (setShotCommands): a late part of a shot that has its document (EVT-22), or the
// first document of a shot capture wrote none for — the device-only Recording (the rescue of a failed camera shot, or a
// standalone shot), which the Shot writes and its Session announces (EVT-01).
//
// Six things wire into it from main.cpp:
//   ShotController::shotDetected   → arm for this swing (with its impact on the wall clock)
//   ShotProcessor::shotProcessed   → its document exists; flush anything parked
//   ShotProcessor::shotFailed      → no document: a reading rescues the shot (its Shot's first document), or, with no
//                                    Shot allocated, is dropped
//   ShotProcessor::shotDropped     → the golfer dropped the shot: its reading is let go (ShotPairing::noteShotDropped)
//   ShotProcessor::busyChanged     → write held club updates once the pipeline is idle, and tell a swing
//                                    struck while it was busy (MissedSwingNotice)
//   ReanalysisController::reanalysed → write a club update that waited on a re-analysis
//
// State (the enum → string mapping) is translated here and nowhere else, so the QML
// contract cannot drift — the same arrangement UpdateController has.
class LaunchMonitorController : public QObject
{
    Q_OBJECT

    // Whether a connector is configured at all. The toolbar dot and the chime are both
    // gated on this: on a machine with no monitor, neither should ever appear.
    Q_PROPERTY(bool    configured   READ configured   NOTIFY stateChanged)
    Q_PROPERTY(QString state        READ stateName    NOTIFY stateChanged)
    Q_PROPERTY(QString stateLabel   READ stateLabel   NOTIFY stateChanged)
    Q_PROPERTY(QString errorText    READ errorText    NOTIFY stateChanged)
    // Where readings are being read from, for the settings panel to show back.
    Q_PROPERTY(QString sourceText   READ sourceText   NOTIFY stateChanged)
    // The short device name ("GC Quad") for panels that name the device in passing.
    // Empty when nothing is configured, so a caller can join it into a list unguarded.
    Q_PROPERTY(QString deviceName   READ deviceName   NOTIFY stateChanged)
    // Foresight Premier's own data folder for this account — what the settings panel shows
    // while the Premier folder setting is left empty.
    Q_PROPERTY(QString premierDefaultFolder READ premierDefaultFolder CONSTANT)
    // A one-line summary of the last reading applied ("283 · Irn · 87.2 mph"), so the
    // settings panel can prove the connection works without opening a shot.
    Q_PROPERTY(QString lastReading  READ lastReading  NOTIFY lastReadingChanged)
    // ── The devices actually on the link ────────────────────────────────────
    // ⚠ A CONFIGURED CONNECTOR AND A CONNECTED DEVICE ARE DIFFERENT FACTS, and
    // only the GSPro link can tell them apart: a folder is configured and that is
    // the end of it, but a launch monitor CONNECTS, says who it is, and can go
    // away again. So this is a list rather than a name, it is empty for the GCQuad
    // path, and the panel shows it beside the cameras and the IMUs.
    //
    // Each entry: { deviceId, peer, shots, messages, identified, connectedAtMs,
    // lastMessageAtMs, label }. `label` is what to show — the DeviceID once the
    // device has spoken, "connecting…" before that. NOT ON THE QML BOUNDARY (refactor 6.1b, lint A6): no screen reads
    // the list; its one reader is the resource monitor, in C++ (devices() below), which appends the rows to its own
    // in its key vocabulary. QML reads the count.
    Q_PROPERTY(int          deviceCount READ deviceCount NOTIFY devicesChanged)
    // True when this connector enumerates at all, so a panel can show the list for
    // the GSPro link and the configured-folder line for the GCQuad without asking
    // which kind it is holding.
    Q_PROPERTY(bool         enumerates  READ enumerates  NOTIFY stateChanged)

public:
    // athleteController and sessionController are needed only by the standalone path —
    // a device-only shot still has to belong to somebody and land in a session folder.
    // Both may be null, in which case standalone shots are simply never created.
    LaunchMonitorController(AppSettings *settings, ShotListModel *shotModel,
                            AthleteController *athleteController,
                            SessionController *sessionController,
                            CameraManager *cameraManager,
                            QObject *parent = nullptr);
    ~LaunchMonitorController() override;

    bool    configured() const;
    QString stateName()  const;
    QString stateLabel() const;
    QString errorText()  const;
    QString sourceText() const;
    QString deviceName() const;
    QString premierDefaultFolder() const;
    QString lastReading() const { return m_lastReading; }
    QVariantList devices() const;
    // Split out only because stateLabel() would otherwise nest two questions.
    QString      waitingLabel() const;
    int          deviceCount() const { return devices().size(); }
    bool         enumerates() const;

    // ── PinPoint → the device ───────────────────────────────────────────────
    // Club selection and session state travel OUT on a link that carries them:
    // GSPro tells a launch monitor which club is in play so it can switch to
    // putting mode, and an OSP-style client does not arm until it has seen a
    // session start. Both are no-ops on a connector that cannot send (the GCQuad
    // reads a file; there is nothing to tell it), so callers need not ask which
    // connector is configured.
    //
    // `club` is a GSPro club code — "PT", "DR", "I7". Anything else clears it.
    Q_INVOKABLE void setPlayerClub(const QString &club, bool leftHanded);
    Q_INVOKABLE void setSessionActive(bool active);

    // Whether the re-analysis queue still owes a write to a folder. A club update for such a
    // folder waits for onSwingRewritten() rather than racing that write. Optional.
    // The shot is named by its ShotRef (#396 step 92): the composition root asks the Shot for whatever it keeps by folder.
    void setFolderBusyCheck(std::function<bool(const pinpoint::ShotRef &)> holds) { m_folderHeld = std::move(holds); }
    // Queue a swing for re-analysis (ReanalysisController::reanalyse). Used when following
    // Premier's club changed the club of a swing that was already analysed. Optional.
    void setReanalyseRequest(std::function<void(const pinpoint::ShotRef &)> request) { m_reanalyse = std::move(request); }
    // THE SHOT'S COMMAND FOR ITS READING (refactor step 3.4b-i; #396 step 92; src/App/shot_command_door.h): every
    // reading FORWARDS to its Shot (Shot::completeCapture), which saves it — a late part (EVT-22), or a shot's first
    // document from the reading alone (the device-only Recording, EVT-01). A shot no Session holds, or no door, is
    // refused with its reason (the log, and saveFailed for a late part): nothing is written behind the Shot. main.cpp
    // sets `app`.
    void setShotCommands(pinpoint::ShotCommandDoor *door) { m_commands = door; }
    // ONE ALLOCATOR (D10: DEC-157): a standalone device-only shot goes into the RUNNING session, with the
    // next swing number, never a folder of its own — added by the capture service, which holds the Session
    // it captures into (Session::addShot: DEC-142; refactor step 3.4a-ii): ShotProcessor::addDeviceOnlyShot,
    // main.cpp's. Without it no standalone shot is created.
    struct NewShot {
        pinpoint::ShotRef shot;                // null: none could be added (`error` says why)
        QString           folder;              // the swing folder the document goes into
        QString           swingName;           // "swing_0007"
        QString           sessionFolderName;   // provenance only
        QString           error;
    };
    void setShotMaker(std::function<NewShot()> addShot) { m_addShot = std::move(addShot); }
    // A reading discarded because a ball was struck while the last shot was still analysing is told to the golfer
    // through `sink` (#281's stopgap; MissedSwingNotice), never while `quiet` says a session is being reviewed.
    // Without a sink nothing is told.
    void setMissedSwingNotices(NotificationCenter *sink, std::function<bool()> quiet)
    {
        m_missedSwing.setSink(sink);
        m_missedSwing.setQuietWhen(std::move(quiet));
    }

public slots:
    // ShotController::shotDetected. Which swing a reading belongs to is decided by ORDER
    // (ShotPairing). `impactUtcMs` is our impact on the wall clock (epoch ms, 0 = unknown):
    // it is checked against a reading's own contact time when the connector states one
    // (Foresight Premier), which is what catches a shot the device dropped.
    void onShotDetected(qint64 impactUtcMs = 0);
    // The shot's document is written: `shot` is its Shot (ShotProcessor::lastShot). The pairing names a shot by its
    // ShotRef, never by its folder (#396 step 92).
    void onShotProcessed(const pinpoint::ShotRef &shot);
    // The shot produced no document. `shot` is the Shot the processor allocated at the trigger — null only when even
    // that failed. A reading for this shot is still worth keeping: a ball WAS struck and the monitor measured it, so the
    // Shot gets its first document from it, device-only, rather than none.
    void onShotFailed(const pinpoint::ShotRef &shot);
    // The golfer dropped the shot in flight (ShotProcessor::shotDropped): nothing of it is saved, so its reading is
    // never written — let go if parked, absorbed if it comes later, never a standalone shot or a missed-swing notice.
    void onShotDropped();

    // ShotProcessor::busyChanged. A club update arriving while a shot is in flight is held
    // until the pipeline is idle: it lands ~0.7 s after the NEXT shot's contact, exactly when
    // the next capture starts, and a whole-document rewrite on the GUI thread there is the
    // known freeze.
    void setPipelineBusy(bool busy);
    // ReanalysisController::reanalysed. A held club update for that folder can go in now.
    void onSwingRewritten();

    // Rebuild the connector from settings. Called on construction and whenever the
    // configured kind or path changes.
    void reconfigure();

signals:
    void stateChanged();
    void lastReadingChanged();
    void devicesChanged();
    // A reading has been WRITTEN to a shot. The toolbar dot and the chime hang off
    // this rather than off the file changing: the light means "brought in", not
    // "noticed", and a reading we could not attribute must not flash anything.
    void readingApplied();
    // A shot the capture pipeline could not record was saved from the monitor's reading
    // alone. Distinct from readingApplied so the UI can say which happened — "analysis
    // failed" is the wrong thing to tell somebody whose shot was saved.
    void deviceOnlyShotSaved();
    // A shot's reading was REPLACED by a fuller one after the fact (Foresight Premier's club
    // data, which lands a shot late). Everything showing that swing re-reads it; no chime.
    void readingUpdatedForSwing();
    // A reading — the shot's own, or its late club data — could not be written into its swing (DEC-126; refactor step
    // 3.7-a): logged, and the composition root tells the golfer. `what` names it; `why` is the error.
    void saveFailed(const QString &what, const QString &why);

private:
    void onReadingAvailable(const pinpoint::lm::LaunchMonitorReading &reading);
    // Create a whole shot from the reading, because nothing else saw it. Returns false
    // — quietly, it is not an error — whenever the preconditions are not met.
    bool createStandaloneShot(const pinpoint::lm::LaunchMonitorReading &reading);
    // The reading as a shot's FIRST document (the device-only Recording), written by its Shot (completeCapture with
    // the golfer's facts): an allocated shot that has none. Shared by the rescue path (a failed camera shot) and the
    // standalone path (a Shot added for the reading). The carousel follows its EVT-01, turning the rescued shot's card
    // into its Shot's row. Which kind it records is the Shot's: standalone only when it was added device-only.
    bool writeDeviceOnly(const pinpoint::ShotRef &shot, const pinpoint::lm::LaunchMonitorReading &r);
    // A reading folded into the shot's document, through its Shot (EVT-22). Returns false (and logs, and saveFailed)
    // when it is not saved.
    bool applyToSwing(const pinpoint::ShotRef &shot, const pinpoint::lm::LaunchMonitorReading &r);

    // ── Late club data (Foresight Premier) ──────────────────────────────────
    void onReadingUpdated(const pinpoint::lm::LaunchMonitorReading &reading);
    // Write every held update the pipeline and the re-analysis queue allow.
    void flushUpdates();
    void rememberShot(const QString &deviceShotId, const pinpoint::ShotRef &shot);

    // ── Following the device's club (launchmonitor/premierFollowClub) ───────
    // The PinPoint club this reading names, or empty: the setting is off, the reading is not
    // Premier's, or Premier's code names a club PinPoint has no name for (premier_club.h).
    QString followedClub(const pinpoint::lm::LaunchMonitorReading &r);
    // A reading arrived: make its club the session's active club, BEFORE the reading is
    // attributed, so the shot it belongs to is analysed (or written device-only) with it.
    void followDeviceClub(const pinpoint::lm::LaunchMonitorReading &r);
    // capture.club for `club` from the athlete's bag, as the capture path writes it.
    QJsonObject captureClubFor(const QString &club) const;
    QString summaryOf(const pinpoint::lm::LaunchMonitorReading &r) const;

    AppSettings                   *m_settings  = nullptr;
    ShotListModel                 *m_shotModel = nullptr;
    AthleteController             *m_athletes  = nullptr;
    SessionController             *m_session   = nullptr;
    // Read for ONE thing: captureIntent(), the toolbar Capture/Stop state. See
    // createStandaloneShot — a shot is only ours to record while the user says they are
    // hitting, and no buffer state can answer that when there are no devices to register.
    CameraManager                 *m_cameras   = nullptr;
    // The capture service's: a standalone shot added to the running session (see setShotMaker).
    std::function<NewShot()>                        m_addShot;
    pinpoint::lm::LaunchMonitorBase *m_monitor = nullptr;   // never null — see makeLaunchMonitor
    pinpoint::lm::ShotPairing      m_pairing;
    // Whether the destination the pairing knows about actually holds a document. False
    // when the processor allocated a folder and then wrote nothing into it, which is the
    // case a launch monitor can rescue.
    bool                           m_destinationHasDoc = true;
    QString                        m_lastReading;
    // Which Shot each recent reading went into, by the device's shot id, so a later, fuller reading for the same shot
    // finds its swing. Bounded: an update comes one shot late, so a handful is plenty; 32 survives a burst of standalone
    // shots.
    QHash<QString, pinpoint::ShotRef> m_shots;
    QStringList                    m_shotOrder;
    // Updates waiting for the pipeline to go idle, by Shot. The latest per shot wins.
    QHash<pinpoint::ShotRef, pinpoint::lm::LaunchMonitorReading> m_heldUpdates;
    bool                           m_pipelineBusy = false;
    // Which discarded readings are swings the app missed while analysing, and the notice for them (#281).
    MissedSwingNotice              m_missedSwing;
    std::function<bool(const pinpoint::ShotRef &)> m_folderHeld;
    std::function<void(const pinpoint::ShotRef &)> m_reanalyse;
    pinpoint::ShotCommandDoor           *m_commands = nullptr;
    // A reading into the Shot `shot`: its Shot's command, or refused. `ifNoDocument`: the device-only document's facts,
    // for a shot that has no document (writeDeviceOnly).
    pinpoint::WriteResult completeCapture(const pinpoint::ShotRef &shot,
                                          const pinpoint::lm::LaunchMonitorReading &r,
                                          const QJsonObject &captureClub = {}, bool *clubReplaced = nullptr,
                                          const pinpoint::DeviceOnlyMeta *ifNoDocument = nullptr);
    QString                        m_unknownClubCode;   // logged once per code, not per shot
    // Remembered so a connector rebuilt from a settings change is told again
    // without waiting for the next club selection.
    QString                        m_club;
    bool                           m_leftHanded    = false;
    bool                           m_sessionActive = false;
};
