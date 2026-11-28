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

import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic
import QtQuick.Layouts
import PinPointStudio

ApplicationWindow {
    id: root
    width:   appSettings.windowWidth
    height:  appSettings.windowHeight
    // Created hidden on purpose — Component.onCompleted positions the window on
    // the chosen display BEFORE it is shown. See the note there.
    visible: false
    title: qsTr("PinPoint Studio")
    color: Theme.colorBg
    font.family: Theme.fontBody


    // Debounce geometry writes — 500 ms after the last move or resize.
    // Saves all four values together so they stay consistent in QSettings.
    Timer {
        id: geometryTimer
        interval: 500
        repeat: false
        onTriggered: {
            if (root.visibility !== Window.Windowed) return
            if (!appSettings.rememberWindowGeometry) return
            appSettings.windowX      = root.x
            appSettings.windowY      = root.y
            appSettings.windowWidth  = root.width
            appSettings.windowHeight = root.height
        }
    }

    onXChanged:      { if (visibility === Window.Windowed) geometryTimer.restart() }
    onYChanged:      { if (visibility === Window.Windowed) geometryTimer.restart() }
    onWidthChanged:  { if (visibility === Window.Windowed) geometryTimer.restart() }
    onHeightChanged: { if (visibility === Window.Windowed) geometryTimer.restart() }


    Component.onCompleted: {
        // Font scale
        if (appSettings.fontScale > 0) {
            Theme.fontScale = appSettings.fontScale
        } else {
            var w = Screen.desktopAvailableWidth
            Theme.fontScale = w >= 3840 ? 1.5 : w >= 2560 ? 1.25 : 1.0
        }

        // Geometry. Priority order:
        //   1. "cursor" mode — open on the screen under the cursor. This is an
        //      explicit per-launch intent, so it beats a remembered position
        //      (which would otherwise pin the window to a stale monitor). The
        //      remembered SIZE is still applied via the width/height bindings.
        //   2. Remembered exact position (when enabled and previously saved) —
        //      honoured for the "primary"/"screen:N" modes.
        //   3. The chosen display, centred.
        var screens = Qt.application.screens
        var mode    = appSettings.mainDisplayMode

        if (mode === "cursor" && Qt.platform.pluginName.startsWith("wayland")) {
            // Wayland: QCursor::pos() is unknowable before the app has a
            // focused window, so cursorScreenIndex() resolves to the wrong
            // screen, x/y are ignored, and root.screen is ignored too (mutter
            // disregards the xdg set_fullscreen output hint for a window whose
            // FIRST map is fullscreen — verified empirically). The compositor
            // places normally-mapped windows on the monitor with the pointer,
            // which is exactly cursor mode: set nothing here, and let the
            // show sequence below map the window normal-first.
        } else if (mode === "cursor") {
            var ci   = appSettings.cursorScreenIndex()
            var cscr = screens[(ci >= 0 && ci < screens.length) ? ci : 0]
            root.screen = cscr
            // Centre on the cursor's screen (guarantees full visibility
            // regardless of how the remembered size compares to this monitor).
            root.x = cscr.virtualX + Math.round((cscr.width  - root.width)  / 2)
            root.y = cscr.virtualY + Math.round((cscr.height - root.height) / 2)
        } else if (appSettings.rememberWindowGeometry
                   && appSettings.windowX >= 0 && appSettings.windowY >= 0) {
            // Exact saved position — preserves which screen the user last used.
            root.x = appSettings.windowX
            root.y = appSettings.windowY
        } else {
            // No saved position: place on the screen chosen in Display settings.
            var target = screens[0]   // index 0 is always the primary screen in Qt
            if (mode.indexOf("screen:") === 0) {
                var idx = parseInt(mode.substring(7))
                if (!isNaN(idx) && idx >= 0 && idx < screens.length)
                    target = screens[idx]
            }
            // "primary" falls through — target is already screens[0]

            root.screen = target
            // Centre the window on the chosen screen.
            root.x = target.virtualX + Math.round((target.width  - root.width)  / 2)
            root.y = target.virtualY + Math.round((target.height - root.height) / 2)
        }

        // Show the window only AFTER its geometry is set. The window is declared
        // visible:false above for this reason: on Windows a visible:true window
        // is created on the PRIMARY monitor first, and relocating it afterwards
        // (setScreen + x/y) is unreliable under per-monitor DPI — it snaps back
        // to primary, so "cursor"/"screen:N" placement was never honoured.
        // Creating it hidden and showing it once positioned makes Windows open
        // the native window on the correct monitor from the start.
        if (appSettings.windowMaximized) {
            if (mode === "cursor" && Qt.platform.pluginName.startsWith("wayland")) {
                // Map the window NORMAL first, then fullscreen it. mutter
                // places a first-map-fullscreen window on a monitor of its own
                // choosing, ignoring both the pointer and the requested output
                // (verified: it always picked the laptop panel). A normally
                // mapped window is placed on the monitor with the pointer, and
                // fullscreening an already-placed window keeps it there.
                root.visible = true
                root.showFullScreen()
            } else {
                root.showFullScreen()
            }
        } else {
            root.visible = true
        }
    }

    // NOTE: on Wayland the compositor owns window placement — Qt6 applications
    // cannot set their own position after showNormal().  No workaround exists.
    function toggleFullscreen() {
        if (visibility === Window.Maximized || visibility === Window.FullScreen)
            root.showNormal()
        else
            root.showFullScreen()
    }

    // F11 everywhere; Ctrl+Cmd+F is the macOS convention (Ctrl = Meta in Qt key names on macOS)
    Shortcut { sequence: "F11";         onActivated: root.toggleFullscreen() }
    Shortcut { sequence: "Meta+Ctrl+F"; onActivated: root.toggleFullscreen() }

    // ESC skips the post-shot capture replay, or exits Review back to Capture —
    // inert otherwise (enabled gating keeps Esc free for popups/text fields).
    Shortcut {
        sequence: "Esc"
        enabled: app.shotProcessor.isReplaying || app.state.mode === app.state.replayMode
        onActivated: {
            if (app.shotProcessor.isReplaying) app.shotProcessor.cancelReplay()
            else app.state.enterCapture()
        }
    }

    // ── Close interception while a session is active, or a shot is being saved (AD-50; app.state.closeNeedsPrompt) ──
    // Covers the WM close button and the header ✕ (routed through root.close()
    // via PpHeader.closeRequested — Qt.quit() would bypass onClosing). Known
    // gap: macOS Cmd+Q / app-menu Quit doesn't pass through onClosing.
    property bool _quitConfirmed: false
    function _endAndClose() {
        // Session-level teardown, the End's one command (app_state.h: it discards a session that captured nothing, to
        // the OS trash), with no carousel reload; the deeper shutdown (swing-save wait, capture-thread barriers, merger
        // stop) runs in the controller destructors and the aboutToQuit hook.
        app.state.endSession(false)
        root._quitConfirmed = true
        root.close()
    }
    onClosing: (close) => {
        if (app.state.closeNeedsPrompt() && !root._quitConfirmed) {
            close.accepted = false
            if (closeConfirm.opened)
                return
            closeConfirm.saving = app.state.shotSaving
            closeConfirm.open()
        }
    }

    // The close prompt is the house confirmation (components/PpConfirm.qml) in its attention tone: it
    // interrupts a live session but destroys nothing. Esc or Cancel leaves the session running — the
    // close was already rejected above.
    // A SHOT STILL BEING SAVED (#280; Product Owner, Design Lead and Solution Architect, 25 Nov 2026): the prompt says
    // "Saving the last shot…" in the warning tone, watches app.state.shotSaving, and ends the session and closes the app
    // itself when it falls; "Close anyway" does it now and drops the shot. Cancel just closes the prompt.
    PpConfirm {
        id: closeConfirm
        objectName: "closeConfirm"
        property bool saving: false   // view state: waiting for the shot being saved, then End and close
        dialogWidth: Theme.sp(420)
        buttonHoverScale: 1.02
        tone: saving ? "warn" : "attention"
        title: qsTr("Session in progress")
        body: saving ? qsTr("Saving the last shot… PinPoint Studio closes as soon as it's saved.")
                     : qsTr("You're still mid-session — closing now will end your session and stop capture. Close PinPoint Studio?")
        confirmText: saving ? qsTr("Close anyway") : qsTr("End session & close")
        Connections {
            target: app.state
            // Announced queued by app.state, so End may run from here.
            function onShotSavingChanged() {
                if (!closeConfirm.saving || app.state.shotSaving || !closeConfirm.opened)
                    return
                closeConfirm.saving = false
                closeConfirm.close()
                Qt.callLater(root._endAndClose)
            }
        }
        onConfirmed: {
            if (!saving && app.state.shotSaving) {   // a shot came in behind the prompt: wait for it as well
                saving = true
                open()
                return
            }
            root._endAndClose()   // End session & close, or Close anyway (dropping the shot being saved)
        }
        onCancelled: saving = false
    }

    // About PinPoint Studio — icon, version/build stats, bundled library versions,
    // and (where supported) an update check/trigger. Opened from the header version
    // pill on every platform, and additionally from the macOS application menu below.
    PpAboutDialog {
        id: aboutDialog
    }

    // Native macOS application-menu "About PinPoint Studio" item. Isolated to a
    // separate QML file loaded ONLY on macOS, so its Qt.labs.platform import and the
    // native menu bar never touch Linux/Windows (where the header pill is the trigger).
    Loader {
        active: Qt.platform.os === "osx"
        source: Qt.platform.os === "osx" ? "MacAboutMenu.qml" : ""
        onLoaded: {
            if (!item) return
            item.aboutRequested.connect(function() { aboutDialog.open() })
            // Route Quit through window.close() so the session-active confirm fires,
            // same as the header ✕ (never Qt.quit(), which bypasses onClosing).
            item.quitRequested.connect(function() { root.close() })
        }
    }

    // Commit any in-progress text-field edit before the screen changes.
    // StackLayout keeps all screens alive (not destroyed on switch), so items in
    // hidden screens retain activeFocus and onActiveFocusChanged never fires.
    // Forcing focus to the root window content item steals it from any TextField,
    // triggering the onActiveFocusChanged handler in PpTextField.qml.
    Connections {
        target: app.navController
        function onCurrentIndexChanged() {
            root.contentItem.forceActiveFocus()
            // Mode + loaded swing PERSIST across navigation: leaving the session
            // screen (e.g. to Settings) and returning lands you back in the same
            // mode on the same swing. Live-capture record state is untouched by
            // navigation, so it is preserved for free.
        }
    }

    // Data-source transition. Loading a past session lands you in Replay on that
    // session (Capture is live-only); returning to live drops to Capture. Both
    // entries reset the focused swing and stop any lingering disk replay.
    Connections {
        target: app.sessionReviewController
        function onReviewActiveChanged() {
            if (app.sessionReviewController.reviewActive) app.state.enterLoadedSession()
            else                                      app.state.enterCapture()
        }
    }

    // Instant playback: when a shot finishes processing it is promoted straight onto
    // the Replay stage (disk replay of the swing just written). Only auto-promote
    // from Capture — if the user is already in Replay/Analyse studying an earlier
    // shot, the new one just lands in the carousel rather than yanking them away.
    // The `true` marks this as the post-shot auto-replay so it returns to Capture
    // when it finishes (AppState::replayEnded).
    // Gated on the View-menu "Auto-replay after capture" setting: off means the
    // shot just lands in the carousel and the user stays live at the mat (corpus
    // capture, or when instant playback isn't wanted).
    Connections {
        target: app.shotProcessor
        function onShotProcessed(shotId, swingDir) {
            if (swingDir !== "" && app.state.mode === app.state.captureMode
                    && appSettings.autoReplayAfterCapture)
                app.state.enterReplay(app.shotModel.shotRefOf(shotId), swingDir, true)
        }
    }
    // (When that auto-replay plays to its end, app.state drops back to live Capture: AppState::replayEnded, connected
    // in main.cpp — a user-initiated Replay reaching its end stays put.)

    // True while the user is on the session screen (AppScreen.Session). The session
    // screen owns everything that faces the athlete at the mat — the header DETECT
    // cluster and the secondary-display cast below — so both gate on this rather
    // than on the settings alone.
    readonly property bool sessionScreenActive: SessionMode.sessionScreenActive

    // ── Post-shot secondary-display cast ─────────────────────────────────────
    // Surfaces the SESSION DIAGNOSTICS panel on the secondary display, in one of three ways
    // chosen by postShotDisplayMode — ALL of them on the target screen, and ALL of them ONLY
    // while a session screen is on show (see sessionScreenActive):
    //   • PANEL — a PERSISTENT windowed (framed, movable) cast, up for as long as the
    //     session screen is (panel + a secondary screen). Persistent ⇒ dwell inert.
    //   • KIOSK — a PERSISTENT full-screen cast, same lifetime.
    //   • WINDOW — a TEMPORARY windowed overlay that pops after a freshly captured shot
    //     (postShotDelay) and auto-closes after the dwell.
    //
    // The diagnostics panel is per SESSION and cumulative, and follows app.state.castSelection
    // on its own. app.state.replay is still started below on a fresh shot, without selecting
    // it, because the in-app stage reads it — the cast does not depend on it (today's
    // behaviour, kept: a judgement call for Mark, R-APP-6).
    //
    // postShotContent IS NOT READ HERE. It chose between "replay" and "metrics" for a
    // predecessor surface that had both; the cast is always the diagnostics panel, so the
    // only thing the key could still do is suppress the window-mode pop entirely — which
    // is what the display-mode chips are for. The AppSettings key stays (settings persist,
    // and nothing gains from breaking a stored profile); no code path switches on it.
    QtObject {
        id: postShotCast
        function screenFor(mode) {
            if (!mode || mode.indexOf("screen:") !== 0) return null
            var idx = parseInt(mode.substring(7))
            var screens = Qt.application.screens
            return (idx >= 0 && idx < screens.length) ? screens[idx] : null
        }
        readonly property var target: screenFor(appSettings.secondaryDisplayMode)
    }

    property var  _castWin: null
    property bool _castWinTemporary: false     // window-mode (auto-closes) vs persistent
    Component { id: castWinComp; PpSessionDiagnosticsWindow {} }

    // Create the window HIDDEN with its target screen + geometry already set, then
    // show() — relocating a window across monitors after its first map is unreliable
    // (compositor/DPI, see the main-window geometry note). So we recreate fresh on
    // each (re)open rather than moving a live window. Mirror-only changes go live.
    function _openCast(kioskMode, temporary) {
        if (_castWin) { _castWin.destroy(); _castWin = null }
        _castWin = castWinComp.createObject(root, {
            "targetScreen": postShotCast.target,
            "kiosk":  kioskMode,
            "mirror": appSettings.postShotMirror,
            // Drives the window's interactive layer: only the auto-closing pop is
            // inert (see PpSessionDiagnosticsWindow.interactive).
            "autoClose": temporary
        })
        _castWinTemporary = temporary
        if (!_castWin) return
        if (kioskMode) {
            // Map NORMAL first, then fullscreen AFTER the compositor has mapped it — a
            // first-map-fullscreen window has its output hint ignored by mutter, but
            // fullscreening an already-mapped window honours window.screen.
            _castWin.visible = true
            kioskFsTimer.restart()
        } else {
            _castWin.show()          // panel + window: a normal framed window
        }
        _castWin.raise()
    }
    Timer {
        id: kioskFsTimer
        interval: 200; repeat: false
        onTriggered: if (root._castWin && root._castWin.kiosk) root._castWin.showFullScreen()
    }
    function _closeCast() { if (_castWin) { _castWin.destroy(); _castWin = null; _castWinTemporary = false } }

    // Persistent modes (PANEL + KIOSK) — open whenever configured AND the user is on
    // a session screen, stay up, recreate if the target screen or windowed/fullscreen
    // mode changes. Redundant calls (already up, right screen + mode) are no-ops so
    // the content just refreshes.
    function _syncPersistent() {
        var m = appSettings.postShotDisplayMode
        var wantPersistent = (m === "panel" || m === "kiosk")
                             && postShotCast.target !== null && root.sessionScreenActive
        if (wantPersistent) {
            var kioskMode = (m === "kiosk")
            if (_castWin && _castWin.visible && !_castWinTemporary
                    && _castWin.targetScreen === postShotCast.target
                    && _castWin.kiosk === kioskMode)
                return
            _openCast(kioskMode, false)
        } else if (_castWin && !_castWinTemporary) {
            _closeCast()             // left a persistent mode (→ window, or no screen)
        }
    }
    Connections {
        target: appSettings
        function onPostShotDisplayModeChanged()  { root._syncPersistent() }
        function onSecondaryDisplayModeChanged() { root._syncPersistent() }
        // Mirror is a content transform — apply it live, no re-map needed.
        function onPostShotMirrorChanged()       { if (root._castWin) root._castWin.mirror = appSettings.postShotMirror }
    }
    // The cast follows the user in and out of the session screens. Leaving one (Home,
    // Settings, Athletes, the wizard) takes the surface down whatever its mode — a
    // temporary pop included, with its timers cancelled so it can't reappear over an
    // unrelated screen; returning brings a persistent mode straight back. This is
    // also what keeps a configured panel/kiosk from opening at startup on Home.
    onSessionScreenActiveChanged: {
        if (sessionScreenActive) {
            _syncPersistent()
        } else {
            castShowTimer.stop()
            castDwellTimer.stop()
            _closeCast()
        }
    }
    // Re-check at startup in case the app opens straight onto a session screen (a
    // bound readonly can't emit an initial change); a short delay lets the screen
    // list settle.
    Timer { interval: 250; running: true; repeat: false; onTriggered: root._syncPersistent() }

    Timer {
        id: castDwellTimer
        repeat: false
        interval: Math.max(1, appSettings.postShotDwell) * 1000
        onTriggered: {
            // Dwell reconciliation: a presenter reading the window (pointer over it)
            // or one who pinned it holds the auto-close off. Re-arm rather than
            // cancel, so releasing the hover resumes a full dwell instead of closing
            // instantly on the next mouse-out.
            if (root._castWin && root._castWin.dwellHeld) { restart(); return }
            if (root._castWin && root._castWinTemporary) root._closeCast()
        }
    }
    Timer {
        id: castShowTimer
        repeat: false
        onTriggered: { root._openCast(false, true); castDwellTimer.restart() }   // window = windowed + temporary
    }

    Connections {
        target: app.shotProcessor
        function onShotProcessed(shotId, swingDir) {
            // No cast surface off the session screens — not even a post-shot pop.
            if (swingDir === "" || !postShotCast.target || !root.sessionScreenActive)
                return
            var mode = appSettings.postShotDisplayMode
            if (mode === "panel" || mode === "kiosk") {
                // Persistent already up (or opened at config) — focus the new shot for the
                // in-app stage and ensure the cast surface exists. The cast's own panel
                // ingests the shot off the same shotProcessor signal.
                if (app.state.replay.swingDir !== swingDir)
                    app.state.replay.start(shotId, swingDir)
                root._syncPersistent()
            } else if (mode === "window") {
                if (app.state.replay.swingDir !== swingDir)
                    app.state.replay.start(shotId, swingDir)
                castDwellTimer.stop()
                castShowTimer.interval = Math.max(0, appSettings.postShotDelay) * 1000
                castShowTimer.restart()
            }
        }
    }

    // Live pose inference follows the Capture view's Pose overlay toggle: off means
    // the estimator stops (CPU saved), not just a hidden overlay. livePoseEnabled
    // drives the live rig, which is only used in Capture, so it tracks the CAPTURE
    // mode's setting regardless of the current mode. Sole writer (the old
    // Cameras-panel toggle was removed) — one-way, no two-writer conflict.
    Binding {
        target:   cameraManager
        property: "livePoseEnabled"
        value:    ViewLayout.overlaysOn(app.state.captureMode)
    }

    // The ball-ready ting is for a golfer at the mat about to hit, so it sounds only there:
    // never while a shot is being analysed, and never while a session screen's stage is on
    // Replay or Analyse. Off the session screens (session setup, Settings) it stays on — the
    // ball step relies on it. Only the sound is gated; the detector keeps tracking, so a ball
    // put down during a replay is already "present" on returning to Capture and does not ting.
    Binding {
        target:   cameraManager
        property: "ballCueEnabled"
        value:    !app.shotProcessor.busy
                  && !(root.sessionScreenActive && app.state.mode !== app.state.captureMode)
    }

    // Header screen names, keyed by AppScreen (src/Gui/shell/app_screen.h), which is
    // also the order of the screens in contentStack below. The Athlete slot is named
    // by its own rule at PpHeader.screenName (new vs edit).
    readonly property var screenNames: {
        var n = {}
        n[AppScreen.Home]       = qsTr("Home")
        n[AppScreen.Session]    = qsTr("Live")
        n[AppScreen.Athlete]    = qsTr("New athlete")
        n[AppScreen.Athletes]   = qsTr("Athletes")
        n[AppScreen.System]     = qsTr("System")
        n[AppScreen.Settings]   = qsTr("Settings")
        n[AppScreen.Developer]  = qsTr("Developer")
        n[AppScreen.Wizard]     = qsTr("New session")
        return n
    }

    // Open the session wizard for a start request { focusConditionId, focusLabel } (Home's
    // Start, a work-on's Practise). Carry Home's club pick into the session; start() (fired
    // at wizard completion) preserves an already-set activeClub.
    function _openSessionSetup(request) {
        // A session is already running: Start is the way back to it, in Capture, never a second one (#283).
        if (app.state.backToSession()) { app.navController.navigateRail(AppScreen.Session); return }
        app.sessionController.activeClub = screenHome.selectedClub
        sessionSetup.open(request)
        app.navController.navigate(AppScreen.Wizard)
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        PpRail {
            id: rail
            Layout.fillHeight: true
            // implicitWidth declared in PpRail.qml drives the column width
            currentPageIndex: app.navController.currentIndex
            // Lock every destination while the wizard is open so the user stays in
            // the setup flow. System and Settings remain accessible and use
            // navigate() (not navigateRail()) to preserve wizard in history.
            locked: app.navController.currentIndex === AppScreen.Wizard

            onPageRequested: function(index) {
                if (app.navController.currentIndex === AppScreen.Wizard)
                    app.navController.navigate(index)   // preserves wizard in back-history
                else
                    app.navController.navigateRail(index)
            }
            onAvatarClicked: {
                if (app.navController.currentIndex !== AppScreen.Wizard)
                    app.navController.navigateRail(AppScreen.Athletes)
            }
        }

        ColumnLayout {
            Layout.fillWidth:  true
            Layout.fillHeight: true
            spacing: 0

            PpHeader {
                id: appHeader
                Layout.fillWidth: true
                // Athlete names itself by whether it is creating or editing.
                screenName: app.navController.currentIndex === AppScreen.Athlete
                            ? (athleteFormScreen.editUuid === "" ? qsTr("New athlete")
                                                                 : qsTr("Edit athlete"))
                            : (root.screenNames[app.navController.currentIndex] || "")
                // Shown app-wide so its click target (the About dialog) is always reachable.
                showVersionPill: true
                // The session screen gates the centred DETECT cluster the header
                // hosts during live Capture.
                sessionScreenActive: root.sessionScreenActive
                isFullscreen: root.visibility === Window.FullScreen
                onFullscreenToggleRequested: root.toggleFullscreen()
                // Route through window.close() so the session-active confirm
                // (onClosing) intercepts the in-app ✕ too.
                onCloseRequested: root.close()
                // Version pill → About PinPoint Studio.
                onAboutRequested: aboutDialog.open()

                // When on session setup, ‹/› are the flow's (design §4.5): ‹ is Back, and on
                // the first step the exit (the flow releases the devices and asks Main to go
                // back — onExitRequested below); › is Continue only, never Connect, and is
                // disabled exactly when Continue would not advance (F5, D2). Otherwise
                // delegate to navController.
                backEnabled: app.navController.currentIndex === AppScreen.Wizard
                                 ? sessionSetup.canHeaderBack
                                 : app.navController.canGoBack
                forwardEnabled: app.navController.currentIndex === AppScreen.Wizard
                                    ? sessionSetup.canHeaderForward
                                    : app.navController.canGoForward

                onBackRequested: {
                    if (app.navController.currentIndex === AppScreen.Wizard)
                        sessionSetup.headerBack()
                    else
                        app.navController.back()
                }
                onForwardRequested: {
                    if (app.navController.currentIndex === AppScreen.Wizard)
                        sessionSetup.headerForward()
                    else
                        app.navController.forward()
                }
            }

            StackLayout {
                id: contentStack
                Layout.fillWidth:  true
                Layout.fillHeight: true
                currentIndex: app.navController.currentIndex

                // ⚠ CHILDREN IN AppScreen ORDER (src/Gui/shell/app_screen.h): the child's position IS
                // its screen value, and the session-screen gates compare against AppScreen.Session.
                // Insert or move a screen here only together with the enum.
                ScreenHome {                                               // AppScreen.Home — home / default
                    id: screenHome
                    onAddAthleteRequested: {
                        athleteFormScreen.editUuid = ""
                        app.navController.navigate(AppScreen.Athlete)
                    }
                    // The header's Switch →: the picker, as the rail's avatar opens it.
                    onAthletePickerRequested: app.navController.navigateRail(AppScreen.Athletes)
                    // A setup card: Settings at its Cameras or Motion sensors panel.
                    onDeviceSettingsRequested: (panel) => {
                        settingsScreen.openDevicePanel(panel)
                        app.navController.navigate(AppScreen.Settings)
                    }
                    // Tapping the home avatar edits the current athlete's profile.
                    onEditCurrentAthleteRequested: {
                        athleteFormScreen.editUuid = app.athleteController.currentUuid
                        athleteFormScreen.loadForEdit()   // force a fresh load even if uuid is unchanged
                        app.navController.navigate(AppScreen.Athlete)
                    }
                    onStartSessionRequested: function(request) { root._openSessionSetup(request) }
                    // An open fault's "Review the … session →": the review picker's own load, then
                    // the screen that draws a loaded session.
                    onReviewSessionRequested: function(sessionDir) {
                        app.sessionReviewController.loadSession(sessionDir)
                        app.navController.navigate(AppScreen.Session)
                    }
                    // The rig pane's "Rig ▸", and the Sessions tab's link to the studio's details,
                    // open Settings → Studio.
                    onStudioSettingsRequested: {
                        settingsScreen.openStudio()
                        app.navController.navigate(AppScreen.Settings)
                    }
                    // The Sessions tab's link to a missing address or photo approval: the golfer's own page.
                    onGolferDetailsRequested: {
                        athleteFormScreen.editUuid = app.athleteController.currentUuid
                        athleteFormScreen.loadForEdit()
                        app.navController.navigate(AppScreen.Athlete)
                    }
                }
                ScreenWrist {}                                             // AppScreen.Session — the one session screen
                ScreenAthleteForm {                                        // AppScreen.Athlete — new / edit athlete form
                    id: athleteFormScreen
                    // Dismiss (Cancel / close ✕) returns to the origin screen, the
                    // same target the header ‹ arrow reaches.
                    onCancelled: {
                        athleteFormScreen.editUuid = ""
                        app.navController.back()
                    }
                    onSaved: {
                        const wasEdit = athleteFormScreen.editUuid !== ""
                        athleteFormScreen.editUuid = ""
                        // Edit: return to the origin (home or picker). Create: land on
                        // the picker so the new athlete is visible and selected.
                        if (wasEdit) app.navController.back()
                        else         app.navController.navigate(AppScreen.Athletes)
                    }
                    onSavedAndStarted: { athleteFormScreen.editUuid = ""; app.navController.navigate(AppScreen.Athletes) }
                }
                ScreenAthletePicker {                                      // AppScreen.Athletes — athlete picker
                    onAthleteSelected:     app.navController.navigate(AppScreen.Home)
                    onNewAthleteRequested: { athleteFormScreen.editUuid = ""; app.navController.navigate(AppScreen.Athlete) }
                    onEditAthleteRequested: function(uuid) {
                        athleteFormScreen.editUuid = uuid
                        app.navController.navigate(AppScreen.Athlete)
                    }
                }
                ScreenResourceMonitor {                                    // AppScreen.System — system resource monitor
                    onNavigateToSettings: function(panelIndex) {
                        settingsScreen.activeNavIndex = panelIndex
                        app.navController.navigate(AppScreen.Settings)
                    }
                }
                ScreenSettings {                                           // AppScreen.Settings — settings
                    id: settingsScreen
                    onResourceMonitorRequested: app.navController.navigate(AppScreen.System)
                }
                // Metric tile → its catalogue detail page in Settings → Swing model. Navigation
                // is owned here, so a tile (several layers inside a stage delegate, or inside the
                // cast Window) just announces the key.
                Connections {
                    target: MetricRoute
                    function onOpenRequested(key) {
                        app.navController.navigate(AppScreen.Settings)
                        settingsScreen.showMetricDetail(key)
                    }
                }
                PlayPage {}                                                // AppScreen.Developer — dev-hatch only
                ScreenSessionSetup {                                       // AppScreen.Wizard — session setup
                    id: sessionSetup
                    onCancelled: {
                        // The flow has already released every device setup connected
                        // (cameras, sensors, the microphone via capture intent) before
                        // it emitted cancelled() — the same teardown as End Session.
                        app.sessionController.activeClub = ""   // drop the un-started club pick
                        app.navController.navigate(AppScreen.Home)
                    }
                    // ‹ on the first step: the flow released the devices; go back to
                    // where setup was opened from.
                    onExitRequested: app.navController.back()
                    // The request comes back with the wizard's final focus. The pick is set only
                    // here, at Start (Cancel and ‹-exit leave it untouched); app.state hands it to the first
                    // Session the start (or, failing that, the first swing) opens, from its first shot (refactor 4-d).
                    onSessionStartRequested: function(request) {
                        app.sessionController.focusConditionId = request.focusConditionId || ""
                        app.navController.navigateRail(AppScreen.Session)
                        // The wizard always starts a NEW session folder (a deliberate
                        // fresh session); the carousel begins empty. The toolbar
                        // Capture button is the path that offers extend-vs-new.
                        app.state.startSession(false)   // folder, empty carousel, clock, capture → SHOT arms
                    }
                    onNavigateToSettings: function(panelIndex) {
                        settingsScreen.activeNavIndex = panelIndex
                        app.navController.navigate(AppScreen.Settings)
                    }
                    onCameraRecalibrateRequested: {
                        // TODO: navigate to the stereo calibration screen when the
                        // pipeline lands. When calibration completes, call
                        // sessionSetup.flow.goTo("triangulate") and
                        // navController.navigate(AppScreen.Wizard).
                    }
                }
            }
        }
    }

    // ── The one notification surface ─────────────────────────────────────────
    // Was four PpToast instances wired to four signals and positioned by hand
    // against each other — three of them computing the SAME y, so any two
    // visible at once overlapped, and each restarting its own hide timer so ten
    // failures showed as one. Identity, counting, cause-suppression and
    // latching are all NotificationCenter's now (C++, main.cpp wires the
    // posters); this is only the surface they draw on.
    PpNotificationHost {
        id: notificationHost
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - Theme.gap(96), Theme.sp(620))
        y: parent.height - height - Theme.gap(24)
        z: 100
    }
    Connections {
        target: app.notifications
        // The centre owns no navigation, so the one action it can ask for is
        // resolved here — in-app, never a menu or a native dialog.
        function onActionRequested(actionId) {
            if (actionId === "settings.storage") {
                settingsScreen.activeNavIndex = 8      // Storage
                app.navController.navigate(AppScreen.Settings)
            }
        }
    }

    // ── Linux in-app update banner (design §5 surface A) ─────────────────────
    // Non-modal, bottom-centred, stacked above the error toasts. Suppressed during
    // a session, for skipped versions, and on the wizard. Inert off-Linux.
    PpUpdateBanner {
        id: updateBanner
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - Theme.gap(96), Theme.sp(620))
        allowed: app.navController.currentIndex !== AppScreen.Wizard
        y: (notificationHost.count > 0 ? notificationHost.y : parent.height)
           - height - Theme.gap(12)
        z: 100
    }

    // Shot-detected confirmation chime — the same C8 ting as IMU calibration,
    // played once per committed shot (any modality) during a session.
    TingPlayer { id: shotTing; frequency: 4186.0 }
    Connections {
        target: app.shotController
        function onShotDetected(source, timestampUs, sessionType) {
            shotTing.play()
        }
    }

    // ── A phone's shot this host declined to record ──────────────────────────
    // The golfer hit a ball and nothing came of it, so something has to say so:
    // the shot chime's opposite number, two octaves and a half below it, and a
    // toast carrying the sentence the controller already phrased. The detail of
    // WHY — every detector and its delta — is on the app log and only in a
    // testing build; this is the act-now half.
    TingPlayer { id: refusedTing; frequency: 220.0; volume: 0.7 }
    Connections {
        target: app.shotController
        // The sentence itself now goes through the notification centre (main.cpp
        // posts it under the id the controller names); this keeps the audible
        // half, which is the part that reaches a golfer who is not looking.
        function onShotRefused(reason, id) { refusedTing.play() }
    }

    // Never destroy the window's LAST View3D: Qt 6.11.0's debug Quick 3D frees the window's 3-D
    // renderer state under the render thread when it goes (View3DKeepAlive.qml has the evidence).
    View3DKeepAlive { }

    // The session report's printer (docs/design/session_report_design.md §8.1): it answers
    // sessionReport.printRequested by laying the register out on an A4 sheet nobody sees and printing
    // it through PpPdfPrinter. Draws nothing until a report is being made.
    PpReportPrintHost { anchors.fill: parent }

    // ── The probe hook — the standing verify-by-probing tool, dark by default ────────────────
    //
    // `--probe-qml /abs/path/probe.qml` loads that file over the whole window with the FULL app
    // context (imuManager, appSettings, athleteController, liveWrist, ...), so a behavioural
    // question about the UI can be answered by a scratchpad QML file that drives the real
    // objects and console.warn()s what it finds — no rebuild per iteration. Established during
    // the Aug 2026 E2 reinstatement, where it verified ArmVizView's frame math, the calibration
    // reset, and a 6.5-minute render-persistence soak; kept because that class of question
    // recurs.
    //
    // ⚠ DARK TWICE OVER. Without the argument the Loader never activates and costs nothing. In
    // a shipping build (appInfo.devBuild false, -DPP_SHIPPING_BUILD=ON) it is inert even WITH
    // the argument — an app handed to a coach must not load arbitrary QML into a context that
    // holds their settings and devices.
    //
    // ⚠ Probes run over the live UI, not instead of it: offscreen, View3D renders nothing (no
    // RHI), and an OCCLUDED window stops the render loop AND every animation-driver-backed QML
    // Timer — a probe that "hangs" on another virtual desktop is starved, not broken.
    Loader {
        id: _probeLoader
        anchors.fill: parent
        z: 10000
        source: {
            var f = Qt.application.arguments.indexOf("--probe-qml")
            if (f >= 0 && f + 1 < Qt.application.arguments.length) {
                // "/abs/path" on macOS/Linux → file:///abs/path; "C:/path" on Windows needs
                // the third slash too (file://C:/… names a host "C:" and loads nothing).
                var p = Qt.application.arguments[f + 1].replace(/\\/g, "/")
                return (p.charAt(0) === "/" ? "file://" : "file:///") + p
            }
            return ""
        }
        active: app.appInfo.devBuild && source !== ""
    }
}
