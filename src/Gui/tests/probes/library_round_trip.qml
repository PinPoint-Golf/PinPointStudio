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

// END-TO-END: THE LIBRARY'S ROUND TRIPS, ON REAL SESSIONS (BT-43: the visit's library steps, moved to the desk).
//
// Drives the real app headless over a scratch copy of real sessions. tools/probe/library_checks.sh builds the copy,
// runs this twice (phase "one", then phase "two") and checks the folders on disk between and after (QML cannot stat a
// file). Every check prints "PROBE: PASS ..." or "PROBE: FAIL ..."; the exit code is 0 only when all passed.
//
//   phase one
//     OLD      a session recorded by an older build opens: its shots listed, each with its video as on disk
//     EDIT     a rating, a note and a club set on a shot survive leaving Replay and coming back
//     ARCHIVE  the session archived, then restored: listed as archived, then back, its shots and the edits whole
//     TRASH    a shot trashed from the session: its row goes (the runner finds it in the library's trash, puts it back)
//     MOVE     a golfer's session is refused a move (only an Unassigned one moves: pinned by the unit tests)
//   phase two (a fresh launch, after the runner put the trashed shot back)
//     REOPEN   the session lists every shot again, and the edits are read from disk
//
//   --probe-phase one|two  --probe-edit <session dir>  --probe-old <session dir>  --probe-shots <shot count of the edit session>
//   --probe-rating <n> --probe-club <club>  (phase two: what phase one set, from its "EDITSET" line)

import QtQuick
import PinPointStudio

Item {
    id: probe
    anchors.fill: parent

    function arg(name, dflt) {
        const a = Qt.application.arguments; const i = a.indexOf(name)
        return (i >= 0 && i + 1 < a.length) ? a[i + 1] : dflt
    }
    readonly property string phase:     arg("--probe-phase", "one")
    readonly property string editDir:   arg("--probe-edit", "")
    readonly property string oldDir:    arg("--probe-old", "")
    // The scratch library's one golfer, from the app's own list (the runner reads no athlete file).
    function golferUuid() {
        const list = app.athleteController.athletes
        for (let i = 0; i < list.length; ++i) if (list[i].uuid !== app.athleteController.unassignedUuid) return list[i].uuid
        return ""
    }
    readonly property int    shotCount: parseInt(arg("--probe-shots", "0"))
    readonly property string noteText:  "desk check"

    property int failures: 0
    function log(s) { console.warn("PROBE: " + s) }
    function check(ok, what) { if (!ok) failures += 1; log((ok ? "PASS " : "FAIL ") + what) }

    // The rows of the shots on screen (the loaded session's while reviewing).
    Instantiator {
        id: rows
        model: app.sessionReviewController.activeShots
        delegate: QtObject {
            required property int shotId; required property int ordinal; required property string swingDir
            required property int rating; required property string note; required property string club
            required property bool hasVideo
        }
    }
    function rowAt(ordinal) {
        for (let i = 0; i < rows.count; ++i) { const r = rows.objectAt(i); if (r && r.ordinal === ordinal) return r }
        return null
    }
    function shotsModel() { return app.sessionReviewController.activeShots }

    // ── waiting, without a fixed sleep where a condition says when ──────────────────────────────────────────────
    property var waitCond: null
    property var waitThen: null
    property double waitUntilMs: 0
    property string waitWhat: ""
    Timer {
        id: poll; interval: 100; repeat: true
        onTriggered: {
            if (probe.waitCond()) { stop(); const t = probe.waitThen; t(true); return }
            if (Date.now() > probe.waitUntilMs) { stop(); probe.check(false, "timed out waiting: " + probe.waitWhat); const t = probe.waitThen; t(false) }
        }
    }
    function waitFor(what, cond, ms, then) { waitWhat = what; waitCond = cond; waitThen = then; waitUntilMs = Date.now() + ms; poll.start() }
    Timer { id: pause; repeat: false; property var then: null; onTriggered: then() }
    function after(ms, then) { pause.interval = ms; pause.then = then; pause.start() }

    function loadSession(dir, then) {
        app.navController.navigate(AppScreen.Session)
        app.sessionReviewController.loadSession(dir)
        waitFor("session loaded: " + dir, () => app.sessionReviewController.reviewActive
                && app.sessionReviewController.activeSessionId === dir && rows.count > 0, 20000, then)
    }
    function archiveRow(dir) {
        const list = app.archiveController.sessions
        for (let i = 0; i < list.length; ++i) if (list[i].dir === dir) return list[i]
        return null
    }

    property var steps: []
    property int stepIndex: 0
    function next() {
        if (stepIndex >= steps.length) { finish(); return }
        const s = steps[stepIndex]; stepIndex += 1
        s()
    }
    function finish() {
        log("RESULT " + (failures === 0 ? "PASS" : "FAIL (" + failures + ")"))
        Qt.exit(failures === 0 ? 0 : 1)
    }

    // ── phase one ───────────────────────────────────────────────────────────────────────────────────────────────
    property var before: ({})       // ordinal 1's values before the edits
    property string newClub: ""
    property bool restored: false

    function stepOld() {
        loadSession(oldDir, ok => {
            if (!ok) { next(); return }
            log("OLD " + rows.count + " shots")
            for (let i = 0; i < rows.count; ++i) {
                const r = rows.objectAt(i)
                log("OLDSHOT " + r.swingDir + " " + (r.hasVideo ? "video" : "novideo"))
            }
            next()
        })
    }
    function stepEdit() {
        loadSession(editDir, ok => {
            const r = ok ? rowAt(1) : null
            check(!!r, "EDIT the edit session lists shot 1")
            if (!r) { next(); return }
            check(rows.count === shotCount, "EDIT the edit session lists its " + shotCount + " shots (" + rows.count + ")")
            const opts = shotsModel().clubOptions
            newClub = opts.find(c => c !== r.club) || ""
            before = { rating: r.rating, note: r.note, club: r.club }
            log("EDIT shot 1 before: rating " + r.rating + ", note \"" + r.note + "\", club " + r.club + "; setting rating "
                + (r.rating === 4 ? 2 : 4) + ", the note, club " + newClub)
            before.newRating = (r.rating === 4 ? 2 : 4)
            log("EDITSET " + before.newRating + " " + newClub)
            shotsModel().setRating(r.shotId, before.newRating)
            shotsModel().setNote(r.shotId, noteText)
            shotsModel().setClub(r.shotId, newClub)
            app.state.enterReplay(shotsModel().shotRefOf(r.shotId), r.swingDir)
            after(1500, () => {
                app.state.enterAnalyse()
                after(1000, () => {
                    const r2 = rowAt(1)
                    app.state.enterReplay(shotsModel().shotRefOf(r2.shotId), r2.swingDir)
                    after(1000, () => {
                        const r3 = rowAt(1)
                        check(r3.rating === before.newRating, "EDIT the rating survives leaving Replay (" + r3.rating + ")")
                        check(r3.note === noteText, "EDIT the note survives leaving Replay (\"" + r3.note + "\")")
                        check(r3.club === newClub, "EDIT the club survives leaving Replay (" + r3.club + ")")
                        app.state.enterAnalyse()
                        after(500, next)
                    })
                })
            })
        })
    }
    function editsHeld(tag) {
        const r = rowAt(1)
        check(!!r && r.rating === before.newRating && r.note === noteText && r.club === newClub,
              tag + " shot 1 keeps the edits (" + (r ? r.rating + ", \"" + r.note + "\", " + r.club : "no shot 1") + ")")
    }
    property var videosBefore: []
    function stepArchive() {
        videosBefore = []
        for (let i = 0; i < rows.count; ++i) videosBefore.push(rows.objectAt(i).hasVideo)
        // The session is not the one on screen while it is archived (the review would hold its files).
        loadSession(oldDir, () => {
            app.archiveController.refresh()
            waitFor("the archive list holds the edit session", () => !app.archiveController.busy && !!archiveRow(editDir), 20000, ok => {
                if (!ok) { next(); return }
                const started = app.archiveController.archiveSession(editDir)
                check(started, "ARCHIVE the archive started")
                waitFor("the session archived", () => !app.archiveController.busy && !!archiveRow(editDir) && archiveRow(editDir).archived,
                        120000, ok2 => {
                    check(ok2, "ARCHIVE the session is listed as archived (" + app.archiveController.status + ")")
                    if (!ok2) { next(); return }
                    app.archiveController.restoreSession(editDir)
                    waitFor("the session restored", () => probe.restored || (!app.archiveController.busy && !!archiveRow(editDir) && !archiveRow(editDir).archived),
                            120000, ok3 => {
                        check(ok3, "RESTORE the session is listed as not archived (" + app.archiveController.status + ")")
                        loadSession(editDir, ok4 => {
                            if (ok4) {
                                check(rows.count === shotCount, "RESTORE all " + shotCount + " shots are listed (" + rows.count + ")")
                                const videos = []
                                for (let i = 0; i < rows.count; ++i) videos.push(rows.objectAt(i).hasVideo)
                                check(JSON.stringify(videos) === JSON.stringify(videosBefore),
                                      "RESTORE each shot's video is back as before (" + JSON.stringify(videos) + ")")
                                editsHeld("RESTORE")
                            }
                            next()
                        })
                    })
                })
            })
        })
    }
    Connections {
        target: app.archiveController
        function onSessionRestored(dir) { if (dir === probe.editDir) probe.restored = true }
    }
    function stepTrash() {
        const r = rowAt(2)
        check(!!r, "TRASH the edit session lists shot 2")
        if (!r) { next(); return }
        const n = rows.count
        log("TRASHED " + r.swingDir)
        check(shotsModel().moveToTrash(r.shotId), "TRASH shot 2 moved to the trash")
        waitFor("shot 2's row gone", () => rows.count === n - 1 && !rowAt(2), 10000, ok => {
            check(ok, "TRASH shot 2's row is gone, the rest kept (" + rows.count + " of " + n + ")")
            next()
        })
    }
    function stepMove() {
        // A golfer's session cannot be moved: only an Unassigned one can (R-UNASSIGNED-4). The Unassigned move itself is
        // pinned by athlete_repository_test and session_list_test, on a session that names no golfer: a copy of a real
        // session names its golfer, and a tool does not rewrite a session's file to pretend otherwise.
        const golfer = golferUuid()
        check(golfer !== "", "MOVE the library lists its golfer")
        const refusal = app.athleteController.moveSessionToAthlete(editDir, golfer)
        check(refusal !== "", "MOVE a golfer's session is refused (\"" + refusal + "\")")
        check(!app.athleteController.isUnassignedSession(editDir), "MOVE a golfer's session is not Unassigned's")
        next()
    }

    // ── phase two ───────────────────────────────────────────────────────────────────────────────────────────────
    function stepReopen() {
        loadSession(editDir, ok => {
            if (ok) {
                check(rows.count === shotCount, "REOPEN all " + shotCount + " shots are listed again, the trashed one put back (" + rows.count + ")")
                const r = rowAt(1)
                // What phase one set, handed over by the runner (a fresh launch remembers nothing of it).
                const wantRating = parseInt(arg("--probe-rating", "-1")), wantClub = arg("--probe-club", "")
                check(!!r && r.note === noteText, "REOPEN shot 1's note is read from disk (\"" + (r ? r.note : "") + "\")")
                check(!!r && r.rating === wantRating, "REOPEN shot 1's rating is read from disk (" + (r ? r.rating : "-") + ", set " + wantRating + ")")
                check(!!r && wantClub !== "" && r.club === wantClub, "REOPEN shot 1's club is read from disk (" + (r ? r.club : "-") + ", set " + wantClub + ")")
            }
            next()
        })
    }
    Component.onCompleted: {
        steps = phase === "two" ? [stepReopen] : [stepOld, stepEdit, stepArchive, stepTrash, stepMove]
        after(4000, next)
    }
}
