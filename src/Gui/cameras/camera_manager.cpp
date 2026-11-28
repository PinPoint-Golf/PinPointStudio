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

#include "camera_manager.h"

#include "camera_instance.h"
#include "shot_processor.h"
#include "video_input_factory.h"
#include "event_buffer.h"
#include "../Core/pp_debug.h"
#include "../Core/pp_settings.h"
#include "../Core/headless_probe.h"   // PINPOINT_HEADLESS_PROBE (refactor 4-c)
#include "../Video/camera_capabilities.h"
#include "../Video/frame_crop.h"
#include "camera_roi.h"
#include <algorithm>

namespace rec = pinpoint::recording;   // the one perspective type (perspective.h, through camera_instance.h)

namespace {
// The impact camera needs ≥ 4–5 head positions before the ball at ~1 mm/px,
// which is 420 fps (impact_camera_design.md §2). A crop that cannot reach it
// is not offered as a mode; a camera with no such crop cannot be the impact
// camera.
constexpr double kImpactMinFps = 420.0;
} // namespace

CameraManager::CameraManager(pinpoint::EventBuffer *buffer, AppSettings *appSettings, QObject *parent)
    : QObject(parent)
    , m_eventBuffer(buffer)
    , m_appSettings(appSettings)
{
    // A HEADLESS PROBE (PINPOINT_HEADLESS_PROBE=1, refactor 4-c) lists no camera, so none is ever opened, started or
    // asked permission for; the manager stays, with an empty list, for the QML that reads it.
    if (pinpoint::headlessProbe())
        ppInfo() << "[HeadlessProbe] not started: cameras (the camera manager's device list)";
    else
        VideoInputFactory::enumerateDevices();

    const QList<Device> allDevices = DeviceEnumerator::instance()->devices();
    for (const Device &dev : allDevices) {
        if (dev.type != DeviceType::VideoInput) continue;
        CameraEntry entry;
        entry.device = dev;
        m_cameras.append(entry);
    }

    // Apply persisted per-device settings keyed by serial number.
    // Use m_appSettings when available so the live QML-bound object stays in sync.
    AppSettings  fallback;
    AppSettings *s = m_appSettings ? m_appSettings : &fallback;

    const QVariantMap targetFps   = s->cameraTargetFps();
    const QVariantMap triggerMode = s->cameraTriggerMode();

    // The enabled flags, the session's list and the aliases are the Rig's: attachRig.
    for (auto &cam : m_cameras) {
        const QString key = cameraKey(cam);
        if (!key.isEmpty()) {
            if (targetFps.contains(key))   cam.targetFps   = targetFps.value(key).toDouble();
            if (triggerMode.contains(key)) cam.triggerMode = triggerMode.value(key).toString();
        }
    }

    // ⛔ A CROP EDIT NO LONGER REFRESHES THE CAMERA LIST, AND THAT CONNECTION
    // WAS EXPENSIVE OUT OF ALL PROPORTION TO WHAT IT BOUGHT.
    //
    // It existed for one thing: `cameraList()` derives initialWidth/initialHeight
    // from the persisted crop, and a DISCONNECTED tile's placeholder aspect read
    // them, so a crop edit had to re-emit `cameraListChanged` for that tile to
    // resize before the next reconnect.  The cost was every delegate in every
    // camera Repeater in the application being rebuilt on every crop write — the
    // crop editor's own MouseArea among them, which is why dragging a corner lost
    // the mouse grab, and the Settings preview instances with it, which is why
    // their Streams closed (31 Aug 2026).
    //
    // `PpCameraTiles.qml` now binds that aspect to `appSettings.cameraRoi`
    // directly, so the tile follows a crop reactively and nothing has to be
    // rebuilt.  The row values stay in the list as the fallback for a camera with
    // no crop stored; they are refreshed by every other thing that rebuilds it.
}

CameraManager::~CameraManager()
{
    // Shot workers read ring memory through the live SwingWindow; abandoning
    // them would be a use-after-free. Normally ~ShotProcessor already ran
    // (declared after us in main.cpp) and nulled the pointer — this is the
    // defensive path.
    if (m_shotProcessor)
        m_shotProcessor->finishNowBlocking();

    // Stop all capture threads first so no frame events can be posted to the
    // main thread after we free ring memory or delete the controllers.
    for (auto &cam : m_cameras) {
        if (cam.controller)
            cam.controller->stopCapture();
    }

    if (m_eventBuffer) {
        if (m_eventBuffer->state() == pinpoint::BufferState::Capturing)
            m_eventBuffer->pause();
        if (m_eventBuffer->state() == pinpoint::BufferState::Paused) {
            for (auto &cam : m_cameras) {
                if (cam.controller)
                    cam.controller->deregisterFromBuffer();
            }
        }
        // If Idle (stop() already called via aboutToQuit), EventBuffer cleans
        // up its own sources — skip deregistration.
    }
    for (auto &cam : m_cameras) {
        delete cam.controller;
        cam.controller = nullptr;
    }
}

// ---------------------------------------------------------------------------
// The Rig (platform refactor C-5b; camera_rig_link.h)
// ---------------------------------------------------------------------------

void CameraManager::attachRig(pinpoint::RigCameraCommands *commands, const pinpoint::rig::RigParts &parts)
{
    m_rig      = commands;
    m_rigParts = parts;

    // Per-session enablement starts as a copy of the machine-wide flags (every
    // camera key the Rig holds disabled, listed or not); session edits never
    // flow back.
    m_sessionExcluded.clear();
    for (const auto &e : m_rigParts.other.enabledOnThisMachine)
        if (e.first.isCamera() && !e.second) m_sessionExcluded.append(e.first.persistedCameraKey());
    for (auto &cam : m_cameras)
        cam.excluded = !pp_camrig::factsOf(m_rigParts, deviceKey(cam)).enabledOnThisMachine;

    // Seed the alias of any listed camera that has none, so it always has a
    // value: a Rig command each (C-5b What 3), at construction as before.
    if (m_rig) {
        QList<pinpoint::rig::DeviceKey> keys;
        for (const auto &cam : m_cameras) keys << deviceKey(cam);
        const pinpoint::rig::RigParts asHanded = m_rigParts;   // the commands' events update m_rigParts as they come
        pp_camrig::requestAliasSeeds(*m_rig, asHanded, keys);
    }
    emit sessionCameraExcludedChanged();
    emit cameraListChanged();
}

void CameraManager::rigStateChanged(const pinpoint::rig::RigParts &parts)
{
    const pinpoint::rig::RigState before = m_rigParts.state;
    m_rigParts = parts;
    const pp_camrig::StateReaction r = pp_camrig::reactionTo(before, m_rigParts.state, managedCameras());

    // A camera that loses Impact to another is set to None with the new one's
    // role, before anything is rebuilt; the Rig saved the state first.
    for (const auto &p : r.perspectives)
        if (CameraInstance *c = controllerOf(p.camera)) c->setPerspective(p.code);
    for (const auto &m : r.mirrored)
        if (CameraInstance *c = controllerOf(m.camera)) c->setIsMirrored(m.on);
    for (const auto &f : r.fixedInPlace)   // held for the freeze only: never applies or withholds the box
        if (CameraInstance *c = controllerOf(f.camera)) c->setFixedInPlace(f.on);
    for (const auto &b : r.boxes) {
        if (CameraInstance *c = controllerOf(b.camera)) {
            if (b.box && !b.box->isEmpty()) c->setRoi(*b.box);
            else                            c->clearRoi();
        }
    }

    // A move into or out of Impact changes what the camera must be set to —
    // crop, rate, locked exposure and gain, black level, strobe — and the
    // ring's slot size, all of which a CameraInstance freezes when it is
    // built. So a CONNECTED camera whose Impact-ness changed is reconnected
    // here: the new instance reads the new role's settings and the backend
    // writes them from the factory set up (flir_camera_settings.md §3.2, §5).
    // Without this the camera kept the old role's settings until the next
    // Disconnect/Connect — the dark ex-impact DTL of October 2026. Moves
    // between the other roles change nothing on the camera and reconnect
    // nothing. The Rig has saved the state, and the caller the role's device
    // settings, before the rebuild reads them.
    for (const auto &k : r.reconnect) {
        const int i = indexOf(k);
        if (i < 0) continue;
        ppInfo() << "[CameraManager]" << m_cameras[i].device.description
                 << (pp_camrig::factsOf(m_rigParts, k).perspectiveCode == int(rec::Perspective::Impact) ? "becomes" : "leaves")
                 << "the impact role: reconnecting so its settings follow";
        setSelected(i, false);
        setSelected(i, true);
    }
    if (r.listChanged)
        emit cameraListChanged();
}

void CameraManager::rigLabelChanged(const pinpoint::rig::RigParts &parts, const pinpoint::rig::DeviceKey &device,
                                    pinpoint::RigDeviceLabel which)
{
    m_rigParts = parts;
    if (!device.isCamera()) return;
    const pp_camrig::CameraFacts f = pp_camrig::factsOf(m_rigParts, device);
    if (which == pinpoint::RigDeviceLabel::Alias) {
        // Push the new alias to the live controller so PpCameraFrame.qml updates immediately.
        if (CameraInstance *c = controllerOf(device)) c->setDeviceAlias(f.alias);
        emit cameraListChanged();
        return;
    }
    // The enabled flag (decision 8's row, camera_rig_link.h: enabledReaction): the camera's own flag, the session's
    // list (a global change made mid-session reaches this session too, either way) and the selection.
    const int     index      = indexOf(device);
    const QString sessionKey = device.persistedCameraKey();
    pp_camrig::EnabledCamera cam;
    if (index >= 0) cam = { true, m_cameras[index].excluded, m_cameras[index].selected };
    const pp_camrig::EnabledReaction r =
        pp_camrig::enabledReaction(cam, m_sessionExcluded.contains(sessionKey), f.enabledOnThisMachine);
    if (r.nothing) return;
    if (index >= 0) m_cameras[index].excluded = r.excluded;
    if (r.sessionAdd) {
        m_sessionExcluded.append(sessionKey);
        emit sessionCameraExcludedChanged();
    } else if (r.sessionRemove) {
        m_sessionExcluded.removeAll(sessionKey);
        emit sessionCameraExcludedChanged();
    }
    if (r.deselect) setSelected(index, false);
    else if (r.select) setSelected(index, true);
    emit cameraListChanged();
}

int CameraManager::perspectiveOf(const QString &cameraKey) const
{
    return pp_camrig::factsOf(m_rigParts, pinpoint::rig::DeviceKey::fromPersistedCameraKey(cameraKey)).perspectiveCode;
}

QString CameraManager::aliasOf(const QString &cameraKey) const
{
    return pp_camrig::factsOf(m_rigParts, pinpoint::rig::DeviceKey::fromPersistedCameraKey(cameraKey)).alias;
}

QList<pp_camrig::ManagedCamera> CameraManager::managedCameras() const
{
    QList<pp_camrig::ManagedCamera> out;
    for (const auto &cam : m_cameras) out.append({ deviceKey(cam), cam.selected, cam.controller != nullptr });
    return out;
}

int CameraManager::indexOf(const pinpoint::rig::DeviceKey &camera) const
{
    for (int i = 0; i < m_cameras.size(); ++i)
        if (deviceKey(m_cameras[i]) == camera) return i;
    return -1;
}

CameraInstance *CameraManager::controllerOf(const pinpoint::rig::DeviceKey &camera) const
{
    const int i = indexOf(camera);
    return i >= 0 ? m_cameras[i].controller : nullptr;
}

// ---------------------------------------------------------------------------
// Properties
// ---------------------------------------------------------------------------

QVariantList CameraManager::cameraList() const
{
    AppSettings  fallback;
    AppSettings *s = m_appSettings ? m_appSettings : &fallback;
    const QVariantMap roiMap    = s->cameraRoi();

    QVariantList list;
    for (int i = 0; i < m_cameras.size(); ++i) {
        const CameraEntry &cam = m_cameras[i];
        const CameraCapabilities &cap = cam.device.capabilities;
        const pinpoint::rig::DeviceKey camKey = deviceKey(cam);
        const QString key = camKey.persistedCameraKey();
        const pp_camrig::CameraFacts rigFacts = pp_camrig::factsOf(m_rigParts, camKey);
        QVariantMap entry;
        entry[QStringLiteral("index")]       = i;
        entry[QStringLiteral("description")] = cam.device.description;
        entry[QStringLiteral("alias")]       = rigFacts.alias;
        entry[QStringLiteral("selected")]    = cam.selected;
        entry[QStringLiteral("vendorName")]  = cap.vendorName;
        entry[QStringLiteral("modelName")]   = cap.modelName;
        entry[QStringLiteral("serialNumber")] = cap.serialNumber;
        entry[QStringLiteral("cameraKey")]   = key;
        entry[QStringLiteral("interface")]   = interfaceString(cap.connectionInterface);
        // ⚠ The backend, for the ONE thing that must branch on it: a phone's
        // camera shows a live tile on its row from the moment it connects
        // (5.11.2 — "setup and framing" is preview's main use), and an
        // industrial camera does not.  Starting every Aravis/Spinnaker device
        // continuously just to fill a thumbnail would cost bandwidth and heat
        // for a picture nobody asked for; a phone is already producing preview
        // because we requested it at `declare`.
        entry[QStringLiteral("isPpcp")]      =
            cam.device.id.startsWith(QStringLiteral("ppcp:"));
        // Full-sensor dims: GenICam cameras report a Range whose
        // defaultResolution is the CURRENT region (possibly a stale crop) —
        // the crop editor's pixel fields must reference the range maximum.
        int sensorW = cap.resolution.defaultResolution.width;
        int sensorH = cap.resolution.defaultResolution.height;
        if (cap.resolution.kind == CapabilityKind::Range
            && cap.resolution.widthRange.max > 0) {
            sensorW = cap.resolution.widthRange.max;
            sensorH = cap.resolution.heightRange.max;
        }
        entry[QStringLiteral("maxWidth")]    = sensorW;
        entry[QStringLiteral("maxHeight")]   = sensorH;
        // Initial (pre-connect) frame dims: the persisted crop applied to the
        // full sensor — mirrors CameraInstance's constructor seeding so a
        // disconnected placeholder tile already opens at the aspect the
        // stream will actually have once connected.
        int initW = sensorW, initH = sensorH;
        if (sensorW > 0 && sensorH > 0) {
            // The ROLE's crop (camera_roi.h), as the instance will apply it.
            const QRectF roi = pp_camroi::cropFor(roiMap, camKey, rigFacts.perspectiveCode, &cap);
            if (pp_crop::cropIsActive(roi)) {
                const QRect c = pp_crop::snapCropRect(
                    roi.intersected(QRectF(0.0, 0.0, 1.0, 1.0)), sensorW, sensorH);
                if (!c.isEmpty()) { initW = c.width(); initH = c.height(); }
            }
        }
        entry[QStringLiteral("initialWidth")]  = initW;
        entry[QStringLiteral("initialHeight")] = initH;
        entry[QStringLiteral("pixelFormat")] = cap.pixelFormat.defaultFormat.nativeKey;
        entry[QStringLiteral("bitsPerPixel")] = cap.pixelFormat.defaultFormat.bitsPerPixel;
        entry[QStringLiteral("maxFps")]      = cap.frameRate.range.max;
        entry[QStringLiteral("roiSupported")] = cap.roi.supported;
        entry[QStringLiteral("hwTrigger")]   = cap.trigger.hasHardwareInput;
        entry[QStringLiteral("enabled")]     = !cam.excluded;
        entry[QStringLiteral("sessionEnabled")] = !m_sessionExcluded.contains(key);
        entry[QStringLiteral("perspective")] = rigFacts.perspectiveCode;

        // Impact-camera modes: the crops the backend probed at enumeration
        // (video_input_factory.cpp) that reach the 420 fps the impact camera
        // needs (impact_camera_design.md §2), in recommended order; a camera
        // that fast at full frame qualifies on its own. Empty ⇒ Settings does
        // not offer the placement. A phone over PPCP declares ≤ 240 fps and a
        // rolling shutter, so it never qualifies.
        QVariantList impactModes;
        const QVariantList probed =
            cap.extensions.value(QStringLiteral("impact.modes")).toList();
        for (const QVariant &v : probed) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("fps")).toDouble() >= kImpactMinFps)
                impactModes.append(m);
        }
        if (cap.frameRate.range.max >= kImpactMinFps && sensorW > 0) {
            QVariantMap full;
            full[QStringLiteral("w")]   = sensorW;
            full[QStringLiteral("h")]   = sensorH;
            full[QStringLiteral("fps")] = cap.frameRate.range.max;
            impactModes.append(full);
        }
        entry[QStringLiteral("impactModes")]   = impactModes;
        entry[QStringLiteral("impactCapable")] = !impactModes.isEmpty();
        // The sensor's gain range in dB, for the impact row's GAIN chips
        // (impact_camera_design.md §10.3); 0 max = the camera has no gain node.
        entry[QStringLiteral("gainMaxDb")] = cap.gain.readable ? cap.gain.range.max : 0.0;
        // Exposure and gain can be locked on any role (flir_image_clarity.md §6.4).
        entry[QStringLiteral("tuningLockable")] =
            cap.extensions.value(QStringLiteral("tuning.lockable")).toBool();

        // --- Ring buffer sizing fields (mirror CameraInstance's allocation logic) ---
        // Slot width/height: largest supported resolution, not just the default.
        int slotW = 0, slotH = 0;
        for (const Resolution &r : cap.resolution.presets) {
            if (r.width * r.height > slotW * slotH) { slotW = r.width; slotH = r.height; }
        }
        if (slotW == 0) { slotW = sensorW; slotH = sensorH; } // Range max / default
        if (slotW == 0) { slotW = 1920; slotH = 1080; }

        // Slot BPP: worst-case across all supported formats, minimum 2 bytes/pixel.
        int maxBpp = 2;
        for (const PixelFormat &pf : cap.pixelFormat.supported) {
            int bpp = pf.bitsPerPixel > 0 ? (pf.bitsPerPixel + 7) / 8 : 0;
            if (bpp == 0) {
                switch (pf.encoding) {
                case PixelEncoding::RGBA8:
                case PixelEncoding::BGR8:          bpp = 4; break;
                case PixelEncoding::BayerRG16:
                case PixelEncoding::BayerGB16:
                case PixelEncoding::YUV422_YUYV:
                case PixelEncoding::YUV422_UYVY:   bpp = 2; break;
                default:                           bpp = 2; break;
                }
            }
            maxBpp = std::max(maxBpp, bpp);
        }

        // Slot FPS: GenICam cameras use 200 fps as the conservative upper bound.
        double slotFps = cap.frameRate.range.max > 0.0 ? cap.frameRate.range.max : 60.0;
        if (cam.device.backend == VideoInputFactory::Backend::Aravis ||
            cam.device.backend == VideoInputFactory::Backend::Spinnaker)
            slotFps = 200.0;
        // ...except the impact camera, whose ring is sized for its own rate
        // (CameraInstance's descriptor does the same).
        if (entry[QStringLiteral("perspective")].toInt() == int(rec::Perspective::Impact)
            && cam.targetFps > slotFps)
            slotFps = cam.targetFps;

        entry[QStringLiteral("slotWidth")]        = slotW;
        entry[QStringLiteral("slotHeight")]       = slotH;
        entry[QStringLiteral("slotBytesPerPixel")] = maxBpp;
        entry[QStringLiteral("slotFps")]          = slotFps;

        list.append(entry);
    }
    return list;
}

QVariantList CameraManager::instances() const
{
    QVariantList list;
    for (const auto &cam : m_cameras) {
        if (cam.selected && cam.controller)
            list.append(QVariant::fromValue(static_cast<QObject *>(cam.controller)));
    }
    return list;
}

CameraInstance *CameraManager::instanceFor(const QString &deviceId) const
{
    for (const auto &cam : m_cameras)
        if (cam.device.id == deviceId && cam.controller)
            return cam.controller;
    return nullptr;
}

CameraManager::CameraDeviceStats CameraManager::liveDeviceStats(const QString &deviceId) const
{
    CameraDeviceStats stats;
    for (const CameraEntry &e : m_cameras) {
        if (e.device.id != deviceId)
            continue;
        if (!e.controller)
            break;
        stats.sourceId  = e.controller->sourceId();
        stats.fps       = e.controller->cameraFps();
        stats.width     = e.controller->frameWidth();
        stats.height    = e.controller->frameHeight();
        stats.recording = e.controller->isRecording();
        stats.cropRoi   = e.controller->cropRoi();
        break;
    }
    return stats;
}

bool CameraManager::isRecording() const
{
    return m_recording;
}

bool CameraManager::anySelected() const
{
    for (const auto &cam : m_cameras)
        if (cam.selected) return true;
    return false;
}

bool CameraManager::anyConnecting() const
{
    for (const auto &cam : m_cameras)
        if (cam.controller && cam.controller->isConnecting()) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Invokables
// ---------------------------------------------------------------------------

void CameraManager::setSelected(int index, bool selected)
{
    if (index < 0 || index >= m_cameras.size()) return;
    // ⚠ A SHOT IN ITS POST-ROLL OR GATHER HOLDS THE CHANGE (#396 step 91): its window is not built yet, and the pause and
    // resume below would clear the rings the swing is in. Held BEFORE the "already so" check, so a reconnect's
    // deselect-then-select pair is held as a pair; re-found by the camera's key when it runs.
    if (m_shotProcessor && m_shotProcessor->holdsDeviceChanges()) {
        const QString key = cameraKey(m_cameras[index]);
        m_shotProcessor->afterFreeze([this, key, selected] {
            for (int i = 0; i < m_cameras.size(); ++i)
                if (cameraKey(m_cameras[i]) == key) { setSelected(i, selected); return; }
        });
        return;
    }
    if (m_cameras[index].selected == selected) return;

    m_cameras[index].selected = selected;

    // A shot being analysed or saved is not touched (#396 step 91): its window pinned the rings at the pause and its
    // save's job holds the cameras' facts, so the camera may go or come back under it. Only a replay (a saved shot,
    // drawn through the camera objects) is stopped.
    if (m_shotProcessor)
        m_shotProcessor->releaseForDeviceChange();

    // Snapshot buffer state before touching anything.
    bool wasCapturing = m_eventBuffer &&
                        m_eventBuffer->state() == pinpoint::BufferState::Capturing;

    // Any change to device selection requires the buffer to be Paused so that
    // registerSource() / deregisterSource() are called in a safe state.
    // Note: pause() → resume() clears all ring buffers. Any data captured
    // before this device change is discarded. This is intentional.
    if (wasCapturing) m_eventBuffer->pause();

    if (selected) {
        m_cameras[index].controller = createController(m_cameras[index].device);
        if (m_recording && m_cameras[index].controller)
            m_cameras[index].controller->startRecording();
    } else {
        CameraInstance *ctrl = m_cameras[index].controller;
        m_cameras[index].controller = nullptr;
        if (ctrl) {
            // Stop the capture thread synchronously before freeing ring memory.
            // The capture thread posts drainDisplayFrame events via QueuedConnection;
            // if we call deleteLater() while it is still running, a stale event can
            // fire on the freed object and corrupt the heap.  Stopping first ensures
            // no new frame events are queued after this point.
            ctrl->stopCapture();
            ctrl->deregisterFromBuffer();
            // Notify QML so the Repeater removes the delegate while the
            // controller is still alive; deleteLater() defers the actual
            // destruction until bindings have already been torn down.
            emit cameraListChanged();
            emit instancesChanged();
            ctrl->deleteLater();
        }
    }

    // Restore the buffer to the user's capture intent. This also corrects the
    // EventBuffer's silent first-source auto-resume inside registerSource():
    // intent off → re-paused immediately; intent on → capture continues.
    applyCaptureIntent();

    emit cameraListChanged();
    emit instancesChanged();
    emit anyConnectingChanged();   // a connecting instance may have just been created/destroyed
}

void CameraManager::startAll()
{
    if (m_recording) return;
    m_recording = true;
    emit isRecordingChanged();

    // Starts the camera recording pipelines only. Buffer state is owned by the
    // user capture intent (startCapture()/stopCapture()) — starting recording
    // neither pauses nor resumes the ring.
    for (auto &cam : m_cameras) {
        if (cam.selected && cam.controller)
            cam.controller->startRecording();
    }
}

void CameraManager::stopAll()
{
    if (!m_recording) return;
    // Note: an in-progress shot replay is NOT cancelled here — it reads the
    // frozen SwingWindow, not the live pipelines, so stopping recording is
    // harmless to it. Buffer intent stays owned by Capture/Stop.
    for (auto &cam : m_cameras) {
        if (cam.selected && cam.controller)
            cam.controller->stopRecording();
    }
    m_recording = false;
    emit isRecordingChanged();
}

void CameraManager::disconnectAll()
{
    stopAll();
    // setSelected owns the full per-camera teardown (shot-processor stop
    // barrier, capture-thread stop, deregister, intent restore) — reuse it
    // rather than batching, so the producer contract stays in one place.
    for (int i = 0; i < m_cameras.size(); ++i)
        if (m_cameras[i].selected)
            setSelected(i, false);
}

void CameraManager::pauseBuffer()
{
    if (m_eventBuffer && m_eventBuffer->state() == pinpoint::BufferState::Capturing) {
        m_eventBuffer->pause();
        emit bufferStateChanged();
    }
}

void CameraManager::resumeBuffer()
{
    // Hard backstop: the SwingWindow (and the shot workers reading through it)
    // is only valid while the buffer stays Paused. All resume paths funnel
    // through here — including QML — so a live window always blocks
    // resumption; ShotProcessor::finishShot() re-applies the capture intent
    // once the window dies.
    if (m_eventBuffer && m_eventBuffer->swingWindowLive())
        return;
    if (m_eventBuffer && m_eventBuffer->state() == pinpoint::BufferState::Paused) {
        m_eventBuffer->resume();
        emit bufferStateChanged();
    }
}

void CameraManager::startCapture()
{
    const bool changed = !m_captureUserEnabled;
    m_captureUserEnabled = true;
    applyCaptureIntent();
    if (changed) emit captureIntentChanged();
}

void CameraManager::stopCapture()
{
    const bool changed = m_captureUserEnabled;
    m_captureUserEnabled = false;
    applyCaptureIntent();
    if (changed) emit captureIntentChanged();
}

void CameraManager::applyCaptureIntent()
{
    // Funnels through the wrappers: pauseBuffer() no-ops unless Capturing,
    // resumeBuffer() no-ops unless Paused, is blocked while a SwingWindow is
    // live, and stays paused when no sources are registered (the buffer's
    // no_source_paused_ contract).
    if (m_captureUserEnabled)
        resumeBuffer();
    else
        pauseBuffer();
    // Unconditional: callers invoke this after register/deregister, where the
    // buffer may have auto-resumed/auto-paused without a wrapper transition —
    // guarantee QML re-reads bufferState regardless.
    emit bufferStateChanged();
}

QString CameraManager::bufferState() const
{
    if (!m_eventBuffer) return QStringLiteral("unavailable");
    switch (m_eventBuffer->state()) {
    case pinpoint::BufferState::Idle:      return QStringLiteral("idle");
    case pinpoint::BufferState::Capturing: return QStringLiteral("capturing");
    case pinpoint::BufferState::Paused:    return QStringLiteral("paused");
    case pinpoint::BufferState::Stopping:  return QStringLiteral("stopping");
    }
    return QStringLiteral("unknown");
}

void CameraManager::enumerate()
{
    if (pinpoint::headlessProbe())
        return;   // a headless probe lists no camera (refactor 4-c)
    VideoInputFactory::enumerateDevices();

    // Merge any newly discovered video devices into m_cameras.
    // Existing entries are matched by device id and left untouched so their
    // controllers, settings and selected state are preserved.
    const QList<Device> allDevices = DeviceEnumerator::instance()->devices();
    bool added = false;
    for (const Device &dev : allDevices) {
        if (dev.type != DeviceType::VideoInput) continue;
        bool found = false;
        for (const auto &cam : m_cameras) {
            if (cam.device.id == dev.id) { found = true; break; }
        }
        if (!found) {
            CameraEntry entry;
            entry.device = dev;
            // Apply any persisted settings for this device.
            AppSettings  efallback;
            AppSettings *es = m_appSettings ? m_appSettings : &efallback;
            const QString key = cameraKey(entry);
            if (!pp_camrig::factsOf(m_rigParts, deviceKey(entry)).enabledOnThisMachine) entry.excluded = true;
            if (es->cameraTargetFps().contains(key))   entry.targetFps   = es->cameraTargetFps().value(key).toDouble();
            if (es->cameraTriggerMode().contains(key)) entry.triggerMode = es->cameraTriggerMode().value(key).toString();
            m_cameras.append(entry);
            added = true;
        }
    }

    if (added) {
        emit cameraListChanged();
        emit instancesChanged();
    }
}

void CameraManager::setExcluded(int index, bool excluded)
{
    if (index < 0 || index >= m_cameras.size()) return;
    if (m_cameras[index].excluded == excluded) return;
    // The machine-wide flag is the Rig's. When it says so (rigLabelChanged) the
    // camera's flag, the session's list and the selection follow.
    if (m_rig) pp_camrig::requestExcluded(*m_rig, deviceKey(m_cameras[index]), excluded);
}

QStringList CameraManager::sessionCameraExcluded() const
{
    return m_sessionExcluded;
}

void CameraManager::setSessionCameraEnabled(const QString &cameraKey, bool on)
{
    if (cameraKey.isEmpty())
        return;
    const bool excluded = m_sessionExcluded.contains(cameraKey);
    if (on != excluded)
        return;   // already in the requested state

    if (on)
        m_sessionExcluded.removeAll(cameraKey);
    else
        m_sessionExcluded.append(cameraKey);

    // Disabling a connected camera disconnects it; enabling never auto-connects
    // (Connect in the toolbar panel does that explicitly).
    if (!on) {
        for (int i = 0; i < m_cameras.size(); ++i) {
            if (CameraManager::cameraKey(m_cameras[i]) == cameraKey) {
                if (m_cameras[i].selected)
                    setSelected(i, false);
                break;
            }
        }
    }

    emit sessionCameraExcludedChanged();
    emit cameraListChanged();
}

bool CameraManager::livePoseEnabled() const
{
    return m_livePoseEnabled;
}

void CameraManager::setLivePoseEnabled(bool on)
{
    if (m_livePoseEnabled == on)
        return;
    m_livePoseEnabled = on;
    for (auto &cam : m_cameras) {
        // The impact camera never runs pose (see createController).
        if (cam.controller && cam.controller->perspective() != int(rec::Perspective::Impact))
            cam.controller->setPoseEnabled(on);
    }
    emit livePoseEnabledChanged();
}

void CameraManager::setBallCueEnabled(bool on)
{
    if (m_ballCueEnabled == on)
        return;
    m_ballCueEnabled = on;
    for (auto &cam : m_cameras) {
        if (cam.controller)
            cam.controller->setBallCueEnabled(on);
    }
    emit ballCueEnabledChanged();
}

void CameraManager::setTargetFps(int index, double fps)
{
    if (index < 0 || index >= m_cameras.size()) return;
    m_cameras[index].targetFps = fps;

    // ── "Config from PPS": for a PPCP camera this now DOES something ────────
    //
    // ⚠ AND FOR EVERY OTHER BACKEND IT STILL DOES NOT.  `VideoInputBase` has no
    // frame-rate setter for any local camera, so the chips in Settings ->
    // Cameras have always written a number nothing read.  That is unchanged and
    // is a separate piece of work; what is closed here is the PHONE case, which
    // is the one the protocol always carried and the one "config from PPS"
    // turned out to mean.
    //
    // A phone's rate is not a knob — it is a choice among the CaptureProfiles
    // that peer DECLARED (5.11), so the request is resolved to a declared
    // profile and refused to nothing if none matches.  Persisted per camera so
    // the choice survives the phone reconnecting, which it will do constantly.
// ⚠ _TRANSPORT, NOT BARE HAVE_PPCP.  The two are not the same gate: HAVE_PPCP
// says only that libppcp is linked, while the CameraInstance accessors below
// exist only under HAVE_PPCP_TRANSPORT, because a declared CaptureProfile comes
// off the live VideoInputPpcp and there is no such thing without the transport.
// On a box with libppcp but no OpenSSL the bare macro is defined and these
// members are not — which does not fail until someone builds exactly that.
#ifdef HAVE_PPCP_TRANSPORT
    CameraEntry &cam = m_cameras[index];
    if (cam.device.backend != VideoInputFactory::Backend::Ppcp) return;

    // Only a LIVE instance can resolve a rate to a profile, because the
    // profiles are the counterpart's declaration and nothing else holds them.
    // With no instance running there is nothing to resolve against and the
    // request is refused rather than guessed at.
    const QString profileId =
        cam.controller ? cam.controller->ppcpProfileForRate(fps) : QString();
    if (profileId.isEmpty()) {
        ppWarn() << "[ppcp] no declared capture profile near" << fps
                 << "fps for" << cam.device.description
                 << (cam.controller ? "" : "(no live instance to ask)");
        return;
    }
    // Keyed on the PPCP device id, which is what CameraInstance reads back.
    QSettings s = ppSettings();
    s.setValue(QStringLiteral("ppcp/captureProfile/") + cam.device.id, profileId);
    cam.controller->setPpcpCaptureProfile(profileId);
    ppWarn() << "[ppcp] capture profile for" << cam.device.description << "->" << profileId
             << "(" << fps << "fps requested)";
#endif
}

void CameraManager::setTriggerMode(int index, const QString &mode)
{
    if (index < 0 || index >= m_cameras.size()) return;
    m_cameras[index].triggerMode = mode;
}

void CameraManager::assignPerspective(const QString &key, int perspective)
{
    if (key.isEmpty()) return;
    const pinpoint::rig::DeviceKey camera = pinpoint::rig::DeviceKey::fromPersistedCameraKey(key);
    if (!camera.isCamera()) {
        ppWarn() << "[CameraManager] assignPerspective: not a camera key, nothing changed:" << key;
        return;
    }
    // The Rig keeps Impact exclusive and saves; its RigChanged comes back as
    // rigStateChanged, which sets the live cameras and reconnects any whose
    // Impact-ness changed.
    if (m_rig) pp_camrig::requestPerspective(*m_rig, camera, perspective);
}

void CameraManager::reconnectCamera(const QString &key)
{
    for (int i = 0; i < m_cameras.size(); ++i) {
        if (m_cameras[i].selected && m_cameras[i].controller && cameraKey(m_cameras[i]) == key) {
            ppInfo() << "[CameraManager]" << m_cameras[i].device.description
                     << "reconnecting so its exposure and gain follow the settings";
            setSelected(i, false);
            setSelected(i, true);
        }
    }
}

void CameraManager::setIsMirrored(QObject *rawController, bool mirrored)
{
    auto *target = qobject_cast<CameraInstance *>(rawController);
    if (!target)
        return;

    target->setIsMirrored(mirrored);
    for (const auto &cam : m_cameras) {
        if (cam.controller == target) {
            if (m_rig) pp_camrig::requestMirrored(*m_rig, deviceKey(cam), mirrored);
            break;
        }
    }
}

void CameraManager::relearnBallBaseline(QObject *rawController)
{
    if (auto *target = qobject_cast<CameraInstance *>(rawController))
        target->relearnBallBaseline();
}

void CameraManager::setBallRoi(QObject *rawController, QRectF roi)
{
    auto *target = qobject_cast<CameraInstance *>(rawController);
    if (!target)
        return;

    roi = roi.normalized().intersected(QRectF(0.0, 0.0, 1.0, 1.0));
    if (roi.isEmpty()) {
        clearBallRoi(rawController);
        return;
    }

    // Profile invalidation on ROI change lives in CameraInstance::setRoi —
    // the live drag-resize path updates the instance directly, so the
    // manager cannot be the only gate. Set live first, ALWAYS: the Ball step
    // hands back the box the Rig already holds, which changes nothing there
    // and so comes back as no event.
    target->setRoi(roi);
    for (const auto &cam : m_cameras) {
        if (cam.controller == target) {
            if (m_rig) pp_camrig::requestBox(*m_rig, deviceKey(cam), roi);
            break;
        }
    }
}

void CameraManager::clearBallRoi(QObject *rawController)
{
    auto *target = qobject_cast<CameraInstance *>(rawController);
    if (!target)
        return;

    target->clearRoi();
    for (const auto &cam : m_cameras) {
        if (cam.controller == target) {
            if (m_rig) pp_camrig::requestClearBox(*m_rig, deviceKey(cam));
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Private
// ---------------------------------------------------------------------------

QObject *CameraManager::createPreviewInstance(int index)
{
    if (index < 0 || index >= m_cameras.size()) return nullptr;

    // nullptr buffer → no ring-buffer registration, no pose/throttle pipeline
    const pinpoint::rig::DeviceKey camKey = deviceKey(m_cameras[index]);
    const pp_camrig::CameraFacts   facts  = pp_camrig::factsOf(m_rigParts, camKey);
    auto *ctrl = new CameraInstance(m_cameras[index].device, nullptr, m_appSettings,
                                    CameraRigFacts{ facts.perspectiveCode, facts.alias }, this);
#ifdef HAVE_PPCP_TRANSPORT
    ctrl->setPpcpHostService(m_ppcpHostService);
#endif

    AppSettings  rfallback;
    AppSettings *rs = m_appSettings ? m_appSettings : &rfallback;

    // The crop of the camera's role (camera_roi.h) — the crop editor edits
    // the role the camera is in.
    {
        const QRectF roi = pp_camroi::cropFor(rs->cameraRoi(), camKey, facts.perspectiveCode,
                                              &m_cameras[index].device.capabilities);
        if (roi.width() > 0 && roi.height() > 0)
            ctrl->setCropRoi(roi);
    }

    return ctrl;
}

void CameraManager::destroyPreviewInstance(QObject *ctrl)
{
    auto *inst = qobject_cast<CameraInstance *>(ctrl);
    if (!inst) return;
    // Stop the capture thread synchronously BEFORE deleteLater — same
    // rationale as the controller teardown in setSelected (stale queued
    // frame events firing on a freed object), plus one more: it serializes
    // the preview's camera release ahead of any reconnect that follows this
    // call. Otherwise a stale Spinnaker handle can DeInit the device after a
    // new instance has begun streaming it (-1004), or worse, deinitialize it
    // mid-start under the new owner.
    inst->stopCapture();
    inst->deleteLater();
}

CameraInstance *CameraManager::createController(const Device &device)
{
    // What the Rig holds for this camera (camera_rig_link.h: restoreAtConnect).
    const pinpoint::rig::DeviceKey camKey  = pp_camroi::cameraDeviceKey(device);
    const pp_camrig::CameraFacts   facts   = pp_camrig::factsOf(m_rigParts, camKey);
    const pp_camrig::ConnectRestore restore = pp_camrig::restoreAtConnect(m_rigParts, camKey);
    auto *ctrl = new CameraInstance(device, m_eventBuffer, m_appSettings,
                                    CameraRigFacts{ facts.perspectiveCode, facts.alias }, this);
#ifdef HAVE_PPCP_TRANSPORT
    // ⛔ **THE SESSION'S TILES BIND TO THESE, NOT TO A PREVIEW INSTANCE.**  Until
    // 28 Aug 2026 only `createPreviewInstance()` was given the host service, so
    // a phone's real controller had no route to its peer at all
    // (`ppcpAttachIfNeeded()` returns immediately on a null service) and every
    // session screen showed a correctly-bound tile with nothing in it.  Preview
    // worked in Settings and nowhere an operator would actually stand.
    //
    // ⚠ This does NOT make clip capture work for a phone; see the note in
    // `CameraInstance::startRecording()` for exactly what it does make work.
    ctrl->setPpcpHostService(m_ppcpHostService);
#endif
    // Ball presence is signal-only: CameraInstance::ballPresentChanged feeds the
    // QML overlays (and future shot detection) but never touches buffer state.

    // Re-emit the aggregate connecting state whenever this instance's connect
    // window opens or closes, so the aggregate Connect button animates.
    connect(ctrl, &CameraInstance::isConnectingChanged,
            this, &CameraManager::anyConnectingChanged);

    // Forward struck-ball launches to the shot-detection funnel (main.cpp wires
    // CameraManager::ballLaunched → shotController.reportCandidate(Source::Ball)).
    connect(ctrl, &CameraInstance::ballLaunched, this, &CameraManager::ballLaunched);

    // Apply the session-wide pipeline configuration to the new instance.
    ctrl->setPoseEnabled(m_livePoseEnabled);
    ctrl->setBallCueEnabled(m_ballCueEnabled);

    // Restore the crop, the perspective, the mirror flag and the box for this device.
    AppSettings  cfallback;
    AppSettings *cs = m_appSettings ? m_appSettings : &cfallback;

    // The crop of the camera's role (camera_roi.h).
    {
        const QRectF roi = pp_camroi::cropFor(cs->cameraRoi(), camKey, facts.perspectiveCode, &device.capabilities);
        if (roi.width() > 0 && roi.height() > 0)
            ctrl->setCropRoi(roi);
    }

    if (restore.perspectiveCode)
        ctrl->setPerspective(*restore.perspectiveCode);
    // The impact camera sees a 240-row strip of club and ball at ~600 fps:
    // there is no body in it to estimate a pose on, and the pose pipeline
    // would only burn a core. Off for good (setLivePoseEnabled skips it).
    if (restore.poseOff)
        ctrl->setPoseEnabled(false);
    ctrl->setIsMirrored(restore.mirrored);
    ctrl->setFixedInPlace(restore.fixedInPlace);   // for the freeze's snapshot; applies nothing

    // Hitting-area ROI — only restored for a fixed-in-place camera (a moved
    // camera makes the stored area meaningless; the Rig keeps the box so
    // re-fixing the camera brings it back). The v2 temporal detector
    // self-calibrates its baseline from the empty mat at runtime (no saved
    // profile to apply).
    if (restore.box)
        ctrl->setRoi(*restore.box);

    return ctrl;
}

QVector<pinpoint::SourceId> CameraManager::deliveringSources() const
{
    QVector<pinpoint::SourceId> out;
    for (const auto &cam : m_cameras)
        if (cam.selected && cam.controller && cam.controller->inputActive()
            && cam.controller->sourceId() != pinpoint::kInvalidSourceId)
            out.push_back(cam.controller->sourceId());
    return out;
}

std::vector<CameraInstance *> CameraManager::liveCameraInstances() const
{
    std::vector<CameraInstance *> out;
    for (const auto &cam : m_cameras) {
        if (cam.selected && cam.controller)
            out.push_back(cam.controller);
    }
    return out;
}

void CameraManager::setCameraAlias(const QString &key, const QString &alias)
{
    // Trimmed; an empty alias removes it, so the next launch seeds the default
    // again. A change comes back as rigLabelChanged, which pushes it to the live
    // controller and rebuilds the list; no change, nothing.
    const pinpoint::rig::DeviceKey camera = pinpoint::rig::DeviceKey::fromPersistedCameraKey(key);
    if (!camera.isCamera()) {
        ppWarn() << "[CameraManager] setCameraAlias: not a camera key, nothing changed:" << key;
        return;
    }
    if (m_rig) pp_camrig::requestAlias(*m_rig, camera, alias);
}
