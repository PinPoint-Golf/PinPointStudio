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
#include <QMap>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QThread>
#include <QVariantList>
#include <QVector>

#include "app_settings.h"
#include "device_enumerator.h"
#include "imu_device.h"
#include "../../DomainModel/rig_calibration_sink.h"   // the Rig's calibration sink, a contract (never rig.h: lint A10)
#include "../../DomainModel/rig_commands.h"   // the Rig's commands, as a contract (never rig.h: lint A10)
#include "../../IMU/imu_role_map.h"
#include "../../Vocabulary/Rig/rig_state.h"   // the Rig's two parts, handed in as a value
#include "types.h"

namespace pinpoint { class DeferredSource; }   // ../shot/deferred_source.h (the shot processor's gather)

namespace pinpoint { class EventBuffer; }

class PacedConnectQueue;
class ShotProcessor;

// Manages N ImuDeviceBase instances (Witmotion ImuInstance or HackMotion
// HmInstance), one per user-selected IMU device.
// Mirrors the CameraManager pattern: imuList / instances / setSelected().
//
// Device discovery is the authority of DeviceEnumerator — imuList() and
// imuDeviceList() always read from it so they stay current even before
// deviceAdded signals fire. m_selected is a map of device-id → ImuEntry
// tracking only selection state and live instances.
//
// THE SENSORS' SET-UP IS THE RIG'S (platform refactor C-6b.1; information_model.md SET-09, OBJ-RIG; rig_design.md §4.1;
// rig_design_addendum.md decisions 1 and 8). Each sensor's role, alias and enabled-on-this-machine flag were the
// settings keys imu/roles, imu/alias and imu/excluded, read and written here through AppSettings; the Rig is now their
// one writer. The composition root hands this manager the Rig's commands (attachRig: RigSensorCommands for a role, and
// the interface that declares setAlias and setEnabledOnThisMachine) and its two parts as a value, and tells it of every
// change (rigStateChanged, rigLabelChanged). It reads the roles, aliases and the disabled list from the parts it holds,
// asks the Rig for every change, and applies to its live sensors only what changed. Its rules live in imu_rig_link.h,
// tested without a sensor. It never includes rig.h (lint A10). Since C-6b.2 it also hands each live sensor object the
// Rig's calibration sink (attachCalibrationSink), through which the object reports its own alignment; a RigChanged that
// follows touches no sensor's A and M, role, alias or enabled flag.
class ImuManager : public QObject
{
    Q_OBJECT

    // ── Per-device chip list (includes runtime connected/connecting state) ──
    Q_PROPERTY(QVariantList imuList     READ imuList     NOTIFY imuListChanged)
    // ── Active instances exposed as QObject* for QML Repeater ─────────────
    Q_PROPERTY(QVariantList instances   READ instances   NOTIFY instancesChanged)
    Q_PROPERTY(bool         anySelected READ anySelected NOTIFY instancesChanged)
    // ── Enumeration / capability list for the Settings ImusPanel ──────────
    Q_PROPERTY(int          imuEnumeratedCount READ imuEnumeratedCount NOTIFY imuEnumeratedCountChanged)
    Q_PROPERTY(QVariantList imuDeviceList      READ imuDeviceList      NOTIFY imuDeviceListChanged)
    // ── Aggregate state (any connected / count) ───────────────────────────
    Q_PROPERTY(bool imuConnected READ imuConnected NOTIFY instancesChanged)
    Q_PROPERTY(int  imuCount     READ imuCount     NOTIFY instancesChanged)
    // True while ANY live IMU instance has a connect attempt in flight (busy:
    // from start() through retry/backoff/watchdog until success or final
    // failure). Drives the aggregate Connect button's "connecting" animation.
    Q_PROPERTY(bool anyConnecting READ anyConnecting NOTIFY anyConnectingChanged)
    // Lowest battery % across all *connected* IMUs (−1 when none report a
    // level). Drives the toolbar IMU-pill low-battery warning. Notifies on live
    // battery updates as well as connect/disconnect (both change the minimum).
    Q_PROPERTY(int  lowBatteryPercent READ lowBatteryPercent NOTIFY batteryChanged)
    // The band of that lowest level ("ok", "low", "veryLow"; "" when none reports a level): the one rule,
    // src/Vocabulary/Rig/battery_band.h. The toolbar's IMU pill reads it; it compares no level itself.
    Q_PROPERTY(QString lowBatteryBand READ lowBatteryBand NOTIFY batteryChanged)
    // ── Per-session IMU enablement (device ids excluded this session) ──────
    // Mirrors CameraManager::sessionCameraExcluded: manager-owned so the start
    // wizard, every toolbar IMU panel and the device rows share ONE list.
    // Seeded from the Rig's enabled-on-this-machine flags at attachRig (and
    // re-seeded by the wizard on open); NEVER written back — global enablement
    // is the Rig's, set from the Settings screen through app.rig.
    Q_PROPERTY(QStringList sessionImuExcluded READ sessionImuExcluded NOTIFY sessionImuExcludedChanged)
    // Last BLE discovery error (e.g. "Bluetooth is powered off"), or "" when
    // discovery is healthy. The IMU UI shows this when no devices are enumerated
    // so an empty list is distinguishable from "discovery couldn't run". Cleared
    // when a device is found or a fresh scan starts.
    Q_PROPERTY(QString imuScanError READ imuScanError NOTIFY imuScanErrorChanged)
    // True while a BLE discovery window is open. The scan buttons bind their
    // "Scanning…" state to THIS, not to a local 30 s timer — the window is 90 s
    // with HackMotion discovery enabled, and a button whose local clock runs out
    // early re-offers a Scan tap that scanImu()'s re-entry guard silently
    // swallows. One authoritative flag, cleared when the scan actually finishes.
    Q_PROPERTY(bool imuScanActive READ imuScanActive NOTIFY imuScanActiveChanged)
    // Placement roles with a PRESENT, SESSION-ENABLED holder (connection not required),
    // always in the order pelvis, thorax, leadUpperArm, leadForearm, leadHand. The setup
    // flow's "which instrument groups are in this session" (design §4.12) reads this.
    Q_PROPERTY(QStringList rolesInSession READ rolesInSession NOTIFY rolesInSessionChanged)
    // True while connectPaced() still has devices waiting for their turn.
    Q_PROPERTY(bool pacedConnectActive READ pacedConnectActive NOTIFY pacedConnectActiveChanged)

public:
    explicit ImuManager(pinpoint::EventBuffer *buffer = nullptr,
                        AppSettings *appSettings = nullptr,
                        QObject *parent = nullptr);
    ~ImuManager() override;

    // ── The Rig (C-6b.1; imu_rig_link.h) ──────────────────────────────────────
    // Once, by the composition root, right after construction and before the first event loop turn: the commands this
    // manager may call (a role through `roles`; an alias and the enabled flag through `labels`, which declares them) and
    // the Rig's two parts. Seeds the session's exclusion list from the disabled flags, migrates any HackMotion already
    // listed, and records the roles in session. Both pointers must outlive the manager. Without it (a test that builds
    // the manager alone) the roles are empty and every write is refused with a ppWarn.
    void attachRig(pinpoint::RigSensorCommands *roles, pinpoint::RigCameraCommands *labels,
                   const pinpoint::rig::RigParts &parts);
    // Once, by the composition root, beside attachRig: the Rig's calibration sink (rig_calibration_sink.h; C-6b.2,
    // rig_design_addendum.md decision 4), handed to each sensor's live object as it is made, with the role each of its
    // placements holds in the rig state. The device objects are its only callers; this manager never calls it. At the
    // manager's own teardown every object is detached first (the end of the run ends each record, with no clear). The
    // sink must outlive the manager.
    void attachCalibrationSink(pinpoint::RigCalibrationSink *sink) { m_calibrationSink = sink; }
    // The Rig's state changed (RigChanged): the roles are read again and the role views recomputed (decision 8's row:
    // a sensor's role; A and M on the live sensors are not touched). Connected BEFORE app.rig's own connection, so a
    // view that re-reads this manager on app.rig's notifier reads the new roles.
    void rigStateChanged(const pinpoint::rig::RigParts &parts);
    // A device's alias or enabled flag changed (RigDeviceLabelChanged). A sensor's alias: the two lists change. A
    // sensor's enabled flag: each newly disabled sensor is switched off for the session (which disconnects it), each
    // re-enabled one switched on, one event-loop turn later (as the settings signal's queued handler did: the event is
    // raised inside the Enable switch's own handler). Another device's: the parts are held, nothing else.
    void rigLabelChanged(const pinpoint::rig::RigParts &parts, const pinpoint::rig::DeviceKey &device,
                         pinpoint::RigDeviceLabel which);
    // A sensor's alias as the Rig holds it, by the alias map's spelling (description and device id); "" for none. The
    // C++ readers (the swing's lane aliases, the resource monitor) read it here.
    QString aliasOf(const QString &description, const QString &deviceId) const;

    // Both list accessors read from DeviceEnumerator directly (the old pattern)
    // so they are always current regardless of deviceAdded signal timing.
    QVariantList imuList()            const;
    QVariantList imuDeviceList()      const;
    QVariantList instances()          const;
    // The selected sensors whose best data arrives after the swing (a HackMotion), for the shot processor's gather
    // (ShotProcessor::setDeferredSources; #394 step 81). In the order instances() lists them.
    QVector<pinpoint::DeferredSource *> deferredSources() const;
    // The buffer sources of the selected sensors that are connected (imuConnected): a Witmotion's one, a HackMotion's
    // two. The shot trigger waits for these after a resume (ShotController::setDeviceSources); a sensor whose link has
    // dropped, or whose battery has died, is not among them.
    QVector<pinpoint::SourceId> deliveringSources() const;
    bool         anySelected()        const;
    int          imuEnumeratedCount() const;
    bool         imuConnected()       const;
    int          imuCount()           const;
    bool         anyConnecting()      const;
    int          lowBatteryPercent()  const;
    QString      lowBatteryBand()     const;

    // The shot processor (same contract as CameraManager): a change in a shot's post-roll or gather is held until its
    // window is built (afterFreeze); after it the window keeps its own rings, so a deselect stops only a replay
    // (releaseForDeviceChange). The destructor still calls finishNowBlocking() first. Set from main.cpp.
    void setShotProcessor(ShotProcessor *p) { m_shotProcessor = p; }

    // Toggle selection (= connect/disconnect + EventBuffer register/deregister).
    // index is the position in DeviceEnumerator::devices(DeviceType::Imu).
    Q_INVOKABLE void setSelected(int index, bool selected);

    // End-of-session device release: disconnects every connected IMU through
    // the normal setSelected teardown. Cancels a paced connect first, or the queue
    // would reconnect the next sensor two seconds after everything was released.
    Q_INVOKABLE void disconnectAll();

    // ── Paced connect (design §4.11, F10) ────────────────────────────────────
    // Connects the given devices one at a time: the first immediately, each next one
    // gapMs after the previous connect actually issued. Ids that are not enumerated,
    // are disabled this session, or are already selected (connected or connecting) are
    // skipped without costing a gap. A second call while active REPLACES the remaining
    // queue. Owned here, not by a page, so leaving the page cannot strand a half-run
    // queue — the QML copies in the start wizard and PpImuPanel move onto this.
    Q_INVOKABLE void connectPaced(const QStringList &deviceIds, int gapMs = 2000);
    Q_INVOKABLE void cancelPacedConnect();
    bool pacedConnectActive() const;

    QStringList sessionImuExcluded() const;
    QString     imuScanError() const { return m_imuScanError; }

    // Per-session enablement toggle. Disabling a selected/connected device also
    // disconnects it; enabling never auto-connects (Connect does that).
    Q_INVOKABLE void setSessionImuEnabled(const QString &deviceId, bool on);

    // Trigger a new BLE scan to find devices.
    Q_INVOKABLE void rescanImu();
    bool imuScanActive() const { return m_imuScanActive; }

    // Persist a user-visible alias for a device. key = description|id.
    // Pass empty alias to revert to default (device description).
    Q_INVOKABLE void setImuAlias(const QString &key, const QString &alias);

    // Select the local orientation-fusion algorithm ("Madgwick" / "ESKF") for all
    // IMUs: persists to AppSettings and pushes the change to every live instance.
    Q_INVOKABLE void setOrientationFilter(const QString &name);

    // Returns the live instance's QObject* for deviceId (Witmotion or
    // HackMotion — see ImuEntry), or nullptr if not selected.
    Q_INVOKABLE QObject *instanceFor(const QString &deviceId) const;

    // ── Placement resolution — WHY IT LIVES HERE AND NOWHERE ELSE ────────────────
    //
    // Unit-keyed placement. The roles (imu/roles; the Rig's since C-6b.1) map a PLACEMENT KEY to a role name:
    // the bare device id for a Witmotion, HmUnit::unitId() ("<deviceId>#lowerArm" /
    // "<deviceId>#palm") for a HackMotion. Before Phase C the rule was "the key IS the
    // device id", so every consumer (ArmVizView.qml, ImuCalibrationFlow, the old setup
    // wizard, live_wrist_angles.cpp, shot_processor) walked imuDeviceList() itself and
    // compared the map to a slot letter — the same six-line loop copied six times. A
    // device that fills TWO roles breaks every one of those copies in a way that reads as
    // "no sensor" rather than as an error, so the rule is written once, here (the role API
    // below), and the consumers call it. (The slot-letter shims over it — instanceForSlot,
    // deviceForSlot, placementKeyForSlot, deviceIdForSlot, unitLabelForSlot,
    // setPlacementForDevice — were deleted at Stage 5c, when the last consumer moved.)

    // ⚠ PUBLIC AND Q_INVOKABLE, AND BOTH HALVES ARE LOAD-BEARING. ArmVizView calls this to decide
    // whether a role gets the HackMotion reference pose — a wG3's anatQuat is zeroed at the
    // DEVICE'S OWN calibration pose (forearm across the chest), a Witmotion's is not, and applying
    // the wrong one crosses the two vendors' frames.
    //
    // ⚠ It lived in the private section when it was first made Q_INVOKABLE, which does NOT work:
    // moc registers a private invokable and QML then refuses to call it, so the binding threw
    // "Property 'isHackMotionDevice' ... is not a function" once per evaluation and the avatar
    // silently kept its old, wrong pose. A Q_INVOKABLE that QML must reach has to be public.
    //
    // Answered from DeviceEnumerator, which never forgets a device it has registered, so this
    // stays true for a connected wG3 that has stopped advertising. An id unknown to the
    // enumerator answers false (i.e. "key it like a Witmotion"), which is the historical meaning
    // of every persisted entry that predates the wG3.
    Q_INVOKABLE bool isHackMotionDevice(const QString &deviceId) const;

    // The sensor's name as the golfer may read it — never a raw device id, and found even for a
    // sensor that is switched off and so not in imuDeviceList (its alias and description are
    // remembered under the alias key). Rules: imu_roles::sensorDisplayName. Stage 5d: setup's
    // absent-mount row and issue, "held by …", and Settings ▸ IMUs' holder text all read this.
    Q_INVOKABLE QString displayNameForDevice(const QString &deviceId) const;

    // ── Role-keyed placement — the one canonical resolver (design §4.13) ──────────
    //
    // `role` is a placement role name: "pelvis", "thorax", "leadUpperArm", "leadForearm",
    // "leadHand" (segment_role.h). Resolution runs the owner ladder unchanged from the
    // slot days — present+enabled > present+disabled > any claimant — and warns once
    // about two enabled, present claimants.
    //
    // ⚠ instanceForRole() returns the object the VIZ views bind to, which for a HackMotion
    // is the per-unit HmUnit — that is the whole reason HmUnit exists (hm_instance.h:46-53).
    // deviceForRole() returns the PERIPHERAL, which is what device-level operations
    // (calibration, connect, battery) need. Two functions because they are two different
    // objects for one role, and returning the wrong one is a mistake nothing catches: HmUnit
    // and HmInstance both answer to QML by name, so an ImuVizView bound to the peripheral
    // shows a cube that never moves, and a calibration flow handed a unit finds none of the
    // methods it wanted at runtime rather than at build time. deviceIdForRole() resolves
    // without a live instance — setup reads placement before anything has connected.
    //
    // ⚠ ALL PUBLIC: a Q_INVOKABLE in a non-public section is registered by moc and then
    // refused by QML at run time (see isHackMotionDevice); session_setup_lint_test W5.
    Q_INVOKABLE QObject *instanceForRole(const QString &role) const;
    Q_INVOKABLE QObject *deviceForRole(const QString &role) const;
    Q_INVOKABLE QString  deviceIdForRole(const QString &role) const;
    Q_INVOKABLE QString  unitLabelForRole(const QString &role) const;
    // The role the device was assigned; a wG3 answers "leadForearm" (its palm unit holds
    // leadHand by the cable). "" when unassigned. No ladder — this is what a swing
    // binding records for the device.
    Q_INVOKABLE QString  roleForDevice(const QString &deviceId) const;
    // Device id of the present, session-enabled holder of `role`, else "".
    Q_INVOKABLE QString  roleHolder(const QString &role) const;
    // The sensor OTHER than `exceptDeviceId` whose claim on `role` would make a new claim refused: the first claimant,
    // in key order, that the device list shows present and switched on this session; "" when none. The set-up's mount
    // pickers ask it (SetupContext.mountHolder); the rule is claimRole's own (imu_roles::refusingHolder), handed the
    // device list's facts as the pickers showed them before (present = seen in the last scan, or selected).
    Q_INVOKABLE QString  mountHolder(const QString &role, const QString &exceptDeviceId) const;
    // One claim per role. "" unassigns. A HackMotion accepts only "" or "leadForearm" and
    // then holds leadForearm AND leadHand. A role held by another PRESENT, session-ENABLED
    // device is REFUSED: returns false, emits roleRefused naming the holder, one ppWarn.
    // Claims by absent devices are displaced; a present but disabled holder's claim stays
    // (a parked setup). Returns true when the map now says what was asked.
    Q_INVOKABLE bool     setRoleForDevice(const QString &deviceId, const QString &role);
    QStringList rolesInSession() const { return m_rolesInSession; }

    // Snapshot of live per-device stats for monitoring purposes.
    // Avoids exposing ImuDeviceBase to callers that only need metrics.
    struct ImuDeviceStats {
        // ⚠ PLURAL — see ImuDeviceBase::sourceIds(). A Witmotion contributes at
        // most one id; a HackMotion contributes two once Phase B registers them
        // (zero in Phase A, since HmInstance::sourceIds() is empty on purpose —
        // see imu_device.h). Nothing left here reads a single scalar id, so
        // there is no separate `sourceId` field to keep in sync.
        std::vector<pinpoint::SourceId> sourceIds;
        // Parallel to sourceIds — see ImuDeviceBase::sourceLabels(). Empty for
        // a Witmotion (and for a Phase A HackMotion, which registers zero
        // sources); the resource monitor falls back to "#N" suffixes when
        // this is empty but sourceIds isn't, so callers must not read a short
        // sourceLabels as "no labels for the later ids" — it means exactly
        // that, and the fallback is the intended handling, not a bug.
        QStringList        sourceLabels;
        double             dataRateHz     = 0.0;
        int                batteryPercent = -1;
        int                gimbalDropCount = 0;
        bool               connected      = false;
        bool               busy           = false;
        // ⚠ Explicit, not inferred from sourceIds being non-empty. A Phase A
        // HackMotion registers zero sources even while connected, so "no
        // sources" no longer means "never selected" the way it did when every
        // selected device registered exactly one. A caller distinguishing
        // "idle" (never selected) from "disconnected" (selected, link down)
        // needs this bit directly.
        bool               selected       = false;
    };
    ImuDeviceStats liveDeviceStats(const QString &deviceId) const;

    // Aggregate save — writes one log file per active instance.
    Q_INVOKABLE QString saveLog();

signals:
    void imuListChanged();
    void instancesChanged();
    void anyConnectingChanged();
    void imuEnumeratedCountChanged();
    void imuDeviceListChanged();
    void sessionImuExcludedChanged();
    void imuScanErrorChanged();
    void imuScanActiveChanged();
    // Aggregate battery state changed — a connected IMU reported a new level, or
    // the connected set changed. Backs the lowBatteryPercent and lowBatteryBand properties.
    void batteryChanged();
    // EventBuffer state may have changed (source register/deregister can pause
    // or auto-resume the shared buffer). Forwarded to
    // CameraManager::applyCaptureIntent in main() — the QML-facing buffer state
    // lives on CameraManager.
    void bufferStateChanged();
    // Aggregated log entries forwarded from all active instances.
    void logEntryAdded(const QString &entry);

    // IMU impact auto-trigger (shot detection P1) — re-emitted from every
    // live ImuInstance; main.cpp routes it to ShotController::triggerShot
    // behind the autoDetectSwing setting.
    void impactDetected(qint64 estImpactUs, float confidence);

    void rolesInSessionChanged();
    void pacedConnectActiveChanged();
    // setRoleForDevice refused `role` for `deviceId` because `holderId` — present and
    // enabled this session — holds it. For a wG3 the role named may be "leadHand": the
    // palm half of its claim is the one that collided.
    void roleRefused(const QString &deviceId, const QString &role, const QString &holderId);

private:
    struct ImuEntry {
        bool           selected = false;
        // ⚠ The device-kind-agnostic base (imu_device.h), not ImuInstance —
        // this map holds either a Witmotion ImuInstance or a HackMotion
        // HmInstance, and every site that touches it only needs what both
        // answer. Callers that need the concrete Witmotion API (shot_processor,
        // live_wrist_angles) qobject_cast<ImuInstance*> over instances().
        ImuDeviceBase *instance = nullptr;
    };

    ImuDeviceBase *createInstance(const Device &device);
    // swingDetectionSensitivity ("Low"/"Medium"/"High") → detector threshold scale.
    static float impactScaleFor(const QString &sensitivity);

    // Rewrites Phase A's interim bare-"<deviceId>" placement entry for a wG3 into
    // the two unit keys it actually occupies. Idempotent, and a no-op for any
    // device that is not a HackMotion.
    //
    // ⚠ RUNS ON THE DEVICE-LIST PATH, NOT ON CONNECT. The start wizard reads
    // placement before anything connects, so a migration hung off createInstance()
    // would leave an enumerated-but-unconnected wG3 reading as "slot A filled,
    // slot B unfilled" — which is precisely the wrong picture Phase C exists to
    // correct. See the call sites in the constructor.
    void migrateHackMotionPlacement(const Device &device);

    // A present, session-enabled wG3 with no mount takes the lead forearm + hand when no
    // live sensor holds them (imu_roles::claimArmForUnassignedHackMotion). Run when the wG3
    // becomes known, when it is switched back on for the session, and when it connects —
    // each is a moment a coach means to use it. Idempotent; logs what it did.
    void claimArmForHackMotion(const QString &deviceId);

    // The resolver's view of a device id: enumerated, enabled this session, HackMotion.
    // Handed to every imu_roles function so the pure logic never touches the enumerator.
    pinpoint::imu_roles::DeviceFacts deviceFacts(const QString &deviceId) const;
    pinpoint::imu_roles::DeviceFactsFn factsFn() const;
    // The same facts, for every listed sensor, as the table the Rig's claimRole is handed.
    pinpoint::rig::SensorFactsTable factsTable() const;
    // The current roles map (the Rig's state as today's imu/roles map, held since the last
    // RigChanged), and the winning key for a role, with the once-only double-claim warning.
    QVariantMap currentRoles() const { return m_roles; }
    QString     placementKeyForRole(const QString &role) const;
    // RR8 and RR9's write: the map today's rule decided, through one claimRole (imu_rig_link.h,
    // requestHackMotionMap). False, and nothing asked, when no claim can make exactly that map.
    bool        writeHackMotionMap(const QString &deviceId, const QVariantMap &wanted);
    // Recomputes rolesInSession and notifies only on a real change.
    void        refreshRolesInSession();

    // True if the device appeared in the most recently completed BLE scan, OR is
    // currently selected (a connected device stops advertising, so it would
    // otherwise wrongly vanish). Drives the "present" flag in the chip lists —
    // absent devices are hidden in the chip rows and dimmed in the Settings list.
    bool isImuPresent(const Device &dev) const;

    // The shared IMU I/O thread (imu_io_thread_impl.md): hosts every device's
    // BLE driver + ImuIoWorker, so packet parse / fusion / impact detection /
    // ring writes never touch the GUI thread. One thread for all devices —
    // Qt BLE is fully async and 3 × 200 Hz is nothing for one event loop.
    // Joined in the destructor AFTER the instances are gone.
    QThread m_ioThread;

    pinpoint::EventBuffer      *m_eventBuffer  = nullptr;
    AppSettings                *m_appSettings  = nullptr;
    ShotProcessor              *m_shotProcessor = nullptr;
    QMap<QString, ImuEntry>     m_selected;    // keyed by device id

    // Device ids whose previous instance is still pending deletion (deselect
    // schedules deleteLater via singleShot(0)). A re-select for such an id is
    // ignored until teardown settles, so a fast select→deselect→select can't
    // create two instances / overlap connects on the same HCI adapter.
    QSet<QString>               m_pendingDelete;

    // Per-session exclusion (device ids). Seeded from the Rig's disabled flags;
    // m_lastGlobalExcluded snapshots the machine-wide list so mid-session Settings
    // changes can be diffed into the session list (CameraManager does the same
    // sync for cameras).
    QStringList m_sessionExcluded;
    QStringList m_lastGlobalExcluded;

    // The Rig (C-6b.1): its commands, and its two parts as last handed in, with the roles map read from them.
    pinpoint::RigSensorCommands *m_rigRoles  = nullptr;
    pinpoint::RigCameraCommands *m_rigLabels = nullptr;
    pinpoint::RigCalibrationSink *m_calibrationSink = nullptr;   // handed to each device object (attachCalibrationSink)
    pinpoint::rig::RigParts      m_parts;
    QVariantMap                  m_roles;
    // The machine-wide disabled list changed: today's diff, applied one turn later (rigLabelChanged).
    void applyEnabledFlags();

    // Placement keys already reported as "bare device id on a HackMotion" by
    // instanceForRole(). Mutable because that resolver is const and is called from
    // a ~30 Hz readout timer: without the memo the warning would be a log flood
    // rather than a message. One line per offending key is enough to act on.
    // UI-facing scan state. Set only when scanImu() reports it actually armed,
    // cleared on imuScanFinished — see the property comment for why the guard's
    // swallowed calls must never set it (a true with no scan behind it would
    // leave every Scan button saying "Scanning…" forever).
    bool m_imuScanActive = false;

    mutable QSet<QString> m_warnedBarePlacementKeys;
    // Same once-only discipline for two enabled, present sensors claiming one
    // role — a real conflict placementKeyForRole() arbitrates deterministically
    // but must not arbitrate silently.
    mutable QSet<QString> m_warnedSlotConflicts;

    QStringList        m_rolesInSession;
    PacedConnectQueue *m_pacedConnect = nullptr;   // child QObject

    // Last BLE discovery error surfaced to QML (empty = healthy). Helper keeps the
    // set-and-notify in one place.
    QString m_imuScanError;
    void setImuScanError(const QString &msg);
};
