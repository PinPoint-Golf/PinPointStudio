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

#include <QList>
#include <QObject>
#include <QRectF>
#include <QVariantList>
#include <vector>

#include "device_enumerator.h"
#include "app_settings.h"
#include "camera_roi.h"                         // pp_camroi::cameraDeviceKey
#include "camera_rig_link.h"                    // the Rig's commands and its two parts, as values (C-5b)
#include "../../Vocabulary/Rig/device_key.h"   // pinpoint::rig::DeviceKey
#include "../Buffer/types.h"
#include "../Video/camera_capabilities.h"

namespace pinpoint { class EventBuffer; }
class CameraInstance;
class ShotProcessor;
#ifdef HAVE_PPCP_TRANSPORT
class PpcpHostService;
#endif

class CameraManager : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QVariantList cameraList  READ cameraList  NOTIFY cameraListChanged)
    Q_PROPERTY(QVariantList instances   READ instances   NOTIFY instancesChanged)
    Q_PROPERTY(bool isRecording         READ isRecording NOTIFY isRecordingChanged)
    Q_PROPERTY(bool anySelected         READ anySelected NOTIFY instancesChanged)
    // True while ANY live camera instance has a connect attempt in flight —
    // drives the aggregate Connect button's "connecting" animation.
    Q_PROPERTY(bool anyConnecting       READ anyConnecting NOTIFY anyConnectingChanged)
    Q_PROPERTY(QString bufferState      READ bufferState NOTIFY bufferStateChanged)
    // Per-session camera enablement (cameraKey list). Seeded from the Rig's
    // "enabled on this machine" flags at startup but NEVER written back — global
    // enablement is the Rig's, set from Settings. Shared by every toolbar camera panel
    // and the per-screen video tile rows (all screens stay alive in the
    // StackLayout, so this state cannot live in a panel instance).
    Q_PROPERTY(QStringList sessionCameraExcluded READ sessionCameraExcluded NOTIFY sessionCameraExcludedChanged)
    // All-cameras live pose-estimation toggle (session-wide, not persisted).
    Q_PROPERTY(bool livePoseEnabled READ livePoseEnabled WRITE setLivePoseEnabled NOTIFY livePoseEnabledChanged)
    // Whether placing a ball plays the ball-ready ting (session-wide, not persisted). Main.qml
    // turns it off while a shot is analysed and while the session stage is off Capture; the
    // detector itself keeps running (see CameraInstance::setBallCueEnabled).
    Q_PROPERTY(bool ballCueEnabled READ ballCueEnabled WRITE setBallCueEnabled NOTIFY ballCueEnabledChanged)

public:
    explicit CameraManager(pinpoint::EventBuffer *buffer = nullptr,
                           AppSettings *appSettings = nullptr,
                           QObject *parent = nullptr);
    ~CameraManager() override;

    // ── THE RIG (platform refactor C-5b; camera_rig_link.h; rig_design_addendum.md decisions 1 and 8) ──
    // The Rig is the one writer of each camera's perspective, mirrored and fixed-in-place flags, hitting-area box,
    // alias and enabled flag. The composition root hands the manager the Rig's camera commands and its two parts once,
    // right after construction (the machine-wide enabled flags seed the session's list, and each listed camera with no
    // alias is given its default one), then tells it of every change: rigStateChanged after RigChanged, rigLabelChanged
    // after a camera's RigDeviceLabelChanged. The manager applies only what changed (camera_rig_link.h's table). Its
    // writers below ask the Rig and let the change come back. Without attachRig (a tool) it holds an empty rig and
    // asks nothing.
    void attachRig(pinpoint::RigCameraCommands *commands, const pinpoint::rig::RigParts &parts);
    void rigStateChanged(const pinpoint::rig::RigParts &parts);
    void rigLabelChanged(const pinpoint::rig::RigParts &parts, const pinpoint::rig::DeviceKey &device,
                         pinpoint::RigDeviceLabel which);
    // One camera's perspective code (0 = none) and alias, as the Rig holds them, by its camera key.
    int     perspectiveOf(const QString &cameraKey) const;
    QString aliasOf(const QString &cameraKey) const;

    QVariantList cameraList() const;
    QVariantList instances()  const;
    bool isRecording()        const;
    bool anySelected()        const;
    bool anyConnecting()      const;
    QString bufferState()     const;
    // The user's capture intent (set by startCapture/stopCapture). Unlike
    // bufferState this stays stable across a session — it doesn't toggle when
    // the buffer pauses mid-shot for SwingWindow processing — so it's the right
    // signal for gating session-lifetime work like acoustic shot detection.
    bool captureIntent()      const { return m_captureUserEnabled; }
    QStringList sessionCameraExcluded() const;
    bool livePoseEnabled()    const;
    void setLivePoseEnabled(bool on);
    bool ballCueEnabled()     const { return m_ballCueEnabled; }
    void setBallCueEnabled(bool on);

    // Returns the live CameraInstance for a given device ID, or nullptr when
    // the device is enumerated but not selected.  Mirrors ImuManager::instanceFor().
    CameraInstance *instanceFor(const QString &deviceId) const;

    // Snapshot of live per-device stats for monitoring purposes.
    // Avoids exposing CameraInstance to callers that only need metrics.
    struct CameraDeviceStats {
        pinpoint::SourceId sourceId  = pinpoint::kInvalidSourceId;
        double             fps       = 0.0;
        int                width     = 0;
        int                height    = 0;
        bool               recording = false;
        QRectF             cropRoi;
    };
    CameraDeviceStats liveDeviceStats(const QString &deviceId) const;

    // The shot processor owns the SwingWindow lifecycle. A selection change in a shot's post-roll or gather is held
    // until its window is built (afterFreeze); after it the window keeps its own rings and the save its own facts, so
    // a deselect stops only a replay (releaseForDeviceChange). Destruction still calls finishNowBlocking() first.
    void setShotProcessor(ShotProcessor *p) { m_shotProcessor = p; }

#ifdef HAVE_PPCP_TRANSPORT
    // A PPCP camera (Backend::Ppcp) is built with a peer never attached — see
    // createPreviewInstance()/createController() — so every CameraInstance
    // this manager builds needs a way to ask its owning phone's peer.  Set
    // once from main.cpp, forwarded to each CameraInstance at construction.
    void setPpcpHostService(PpcpHostService *svc) { m_ppcpHostService = svc; }
#endif

    // Selected cameras with a live controller — the shot processor builds its
    // replay tracks and export job from these.
    std::vector<CameraInstance *> liveCameraInstances() const;
    // The buffer sources of the live cameras whose back-end is active (CameraInstance::inputActive): the cameras the
    // shot trigger waits for after a resume (ShotController::setDeviceSources). A camera that has reported an error or
    // stopped, as one unplugged does, is not among them.
    QVector<pinpoint::SourceId> deliveringSources() const;

    Q_INVOKABLE void setSelected(int index, bool selected);
    Q_INVOKABLE void startAll();
    Q_INVOKABLE void stopAll();
    // End-of-session device release: stops recording, then deselects every
    // connected camera through the normal setSelected teardown.
    Q_INVOKABLE void disconnectAll();
    Q_INVOKABLE void setCameraAlias(const QString &key, const QString &alias);
    Q_INVOKABLE void pauseBuffer();
    Q_INVOKABLE void resumeBuffer();
    Q_INVOKABLE void enumerate();

    // Session-global capture intent (toolbar Capture/Stop). The EventBuffer
    // captures iff the user enabled capture (and sources exist) — device
    // connect/disconnect, start/stop and ball detection never change the net
    // buffer state.
    Q_INVOKABLE void startCapture();   // intent = on,  resume the buffer
    Q_INVOKABLE void stopCapture();    // intent = off, pause the buffer

public slots:
    // Re-applies the user capture intent to the buffer. Connected to
    // ImuManager::bufferStateChanged in main() so IMU register/deregister
    // (and the buffer's first-source auto-resume) can't leave the buffer in a
    // state the user didn't ask for.
    void applyCaptureIntent();

    // Assigns a perspective by camera key, through the Rig, which keeps Impact
    // exclusive: the camera that held it becomes None. One impact camera is all
    // the analysis can use and two would fight over the same crop-and-rate
    // mode; face-on/DTL/Other stay shareable (two face-on cameras in a session).
    // When the Rig says so, each live camera takes its new role, and a
    // connected camera that moves into or out of Impact (either way, the
    // stripped one too) is reconnected so its camera settings follow the role.
    // PRECONDITION: a caller that moves a camera to or from Impact writes that
    // role's device settings (exposure, rate, the #impact crop) first.
    Q_INVOKABLE void assignPerspective(const QString &cameraKey, int perspective);
    // Reconnects a connected camera so its instance re-reads the settings it
    // freezes at construction. Settings calls it when a locked exposure or
    // gain goes back to auto: a live write can lock either, but only the
    // connect writer returns them to auto (flir_camera_settings.md §2.2).
    Q_INVOKABLE void reconnectCamera(const QString &cameraKey);
    Q_INVOKABLE void setIsMirrored(QObject *controller, bool mirrored);

    // Sets the hitting-area ROI on one camera's live instance and asks the Rig
    // to keep it. Restored on connect when the camera is fixed in place (a moved
    // camera invalidates the stored area). An empty rect clears both. Changing the
    // ROI drops any live calibration profile (hard invalidation, design §6).
    Q_INVOKABLE void setBallRoi(QObject *controller, QRectF roi);
    Q_INVOKABLE void clearBallRoi(QObject *controller);
    // v2: re-learn the empty-mat baseline for this camera's temporal ball
    // detector (Option A). Call with the mat empty.
    Q_INVOKABLE void relearnBallBaseline(QObject *controller);

    Q_INVOKABLE void setExcluded(int index, bool excluded);
    Q_INVOKABLE void setSessionCameraEnabled(const QString &cameraKey, bool on);
    Q_INVOKABLE void setTargetFps(int index, double fps);
    Q_INVOKABLE void setTriggerMode(int index, const QString &mode);

    // Creates a lightweight preview-only CameraInstance (no event buffer, no pose
    // pipeline) for use in the settings panel crop UI.  The returned object is owned
    // by this CameraManager and must be released via destroyPreviewInstance() when done.
    Q_INVOKABLE QObject *createPreviewInstance(int index);
    Q_INVOKABLE void     destroyPreviewInstance(QObject *ctrl);

signals:
    void cameraListChanged();
    void instancesChanged();
    void isRecordingChanged();
    void anyConnectingChanged();
    // Struck-ball launch from any camera's temporal detector, forwarded to the
    // shot-arbiter funnel in main.cpp (absolute impact time + confidence).
    void ballLaunched(qint64 estImpactUs, float confidence);
    void bufferStateChanged();
    void captureIntentChanged();
    void sessionCameraExcludedChanged();
    void livePoseEnabledChanged();
    void ballCueEnabledChanged();

private:
    struct CameraEntry {
        Device device;
        bool selected = false;
        CameraInstance *controller = nullptr;
        bool excluded = false;
        double targetFps = 0.0;
        QString triggerMode = QStringLiteral("freerun");
    };

    // The camera's DeviceKey (src/Vocabulary/Rig/device_key.h): its description
    // and its serial, or its device id when it reports none.
    static pinpoint::rig::DeviceKey deviceKey(const CameraEntry &cam)
    {
        return pp_camroi::cameraDeviceKey(cam.device);
    }

    // Stable per-device key for settings storage, the camera spelling every
    // camera/* map uses: "ModelName|SerialNumber", human-readable in QSettings and
    // immune to cross-manufacturer serial-number collisions; "ModelName|DeviceId"
    // when no serial is available (DeviceKey::persistedCameraKey()).
    static QString cameraKey(const CameraEntry &cam)
    {
        return deviceKey(cam).persistedCameraKey();
    }

    static QString interfaceString(CameraCapabilities::Interface iface)
    {
        switch (iface) {
        case CameraCapabilities::Interface::USB2:  return QStringLiteral("USB2");
        case CameraCapabilities::Interface::USB3:  return QStringLiteral("USB3");
        case CameraCapabilities::Interface::GigE:
        case CameraCapabilities::Interface::GigE5:
        case CameraCapabilities::Interface::GigE10: return QStringLiteral("GigE");
        default:                                    return QStringLiteral("Unknown");
        }
    }

    QList<CameraEntry>                   m_cameras;
    QStringList                          m_sessionExcluded;
    bool                                 m_livePoseEnabled  = true;
    bool                                 m_ballCueEnabled   = true;
    bool                                 m_recording        = false;
    bool                                 m_captureUserEnabled = false;  // toolbar Capture/Stop
    pinpoint::EventBuffer               *m_eventBuffer      = nullptr;
    AppSettings                         *m_appSettings      = nullptr;
    ShotProcessor                       *m_shotProcessor    = nullptr;
#ifdef HAVE_PPCP_TRANSPORT
    PpcpHostService                     *m_ppcpHostService  = nullptr;
#endif

    CameraInstance *createController(const Device &device);

    // The Rig, as handed in (attachRig): its commands, and its two parts as last told.
    QList<pp_camrig::ManagedCamera> managedCameras() const;
    int                             indexOf(const pinpoint::rig::DeviceKey &camera) const;
    CameraInstance                 *controllerOf(const pinpoint::rig::DeviceKey &camera) const;
    pinpoint::RigCameraCommands    *m_rig = nullptr;
    pinpoint::rig::RigParts         m_rigParts;
};
