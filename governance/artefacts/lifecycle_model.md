# PinPoint Studio lifecycle model

| Document control | Value |
|---|---|
| **Owner** | Solution Architect[^sa25-life] |
| **Governs** | The lifecycle of every object in scope: its states; the transitions between them, each with its trigger, its owner, its thread and what is on disk afterwards; and what each guarantees |
| **Scope rule** | An object gets a lifecycle here if it is persisted or long-lived, **and** its state changes what is allowed or what is on disk. Today: the application, an athlete, a session, a shot and the Rig. Out of scope: value types; the norm and rule packs, which change by version, a change that version-gated re-analysis governs; and views[^scope] |
| **Applied by** | Control **AD-51** (`governance/controls/plan.md`): a plan for an object in scope states its lifecycle here before it is built. The information model's §1.2: a C1 or C3 change names its section here |
| **Status** | v1.0, 25 Nov 2026. The ruled lifecycles LC-ATHLETE, LC-SESSION, LC-SHOT and LC-RIG moved here from the information model's §5.4, word for word; the information model keeps a pointer for each. Everything else here is either a description of today or a proposal, and says which |
| **Starting audit** | [`lifecycle_audit_25nov`](../../docs/implementation/lifecycle_audit_25nov.md): the gaps (GAP-1 to GAP-30), where the code differs from the ruled rows, and what was not traced |

**How to read it.**
- **Each object's section opens with its ruled row** (§2.0, §3.0, §4.0, §5.0), which is normative. The application has none yet (LC-APP, proposed).
- **The tables after it describe today**, as-is: what the code on `main` at `15d41578` does, with file:line. Where a fix is built but not yet committed, a row says "pending commit". A row updated for a later commit cites that commit, with file:line at `8f33e190`. Where the code has no such state, it says "no state today". The Rig's tables (§5.1, §5.2) were brought up to date at `4021cd49`, with file:line at that commit: they have one column for today, and a part of the design the code does not have yet is marked "not built", with the item that builds it.
- **The guarantees** (§6) are proposals, each naming the role it is proposed to, except the rows that say they are ruled.
- **Evidence labels.** *Observed* (visit 1, §n) · *seam, in a worktree* (a test, not yet on `main`) · *reading* (read in the code, not run). A `GAP-n` is the starting audit's.
- **Ids.** States `APP-S`, `ATH-S`, `SES-S`, `SHOT-S`, `RIG-S`; transitions `APP-T`, `ATH-T`, `SES-T`, `SHOT-T`, `RIG-T`; devices `DEV-`; guarantees `GU-`.

**The diagrams.** Each object has a state diagram drawn from its tables. The application, a session and a shot also have an activity diagram: the steps in order, with their branches (§1.4, §2.4, §3.4). One legend serves them all:
- **A solid box** is what the code on `main` does today.
- **A dashed box** falls short today. Its text names the gap (`⚠ GAP-n`), so the words carry the meaning, not the line.
- **"pending"** means built but not yet committed. A pending fix's box stays dashed, with its gap id, until it is committed, because `main` still falls short.
- **"not built"**, for the Rig, marks a part of its design that the code does not have yet.

**For the Product Owner, first.**
1. §3's "The spine": until its analysis ends, a shot exists nowhere on disk.
2. The audit's observed gaps.
3. §6's rows proposed to you.

---

## 1. The application

**LC-APP (proposed, for the Solution Architect).** The application has no ruled lifecycle. This section describes today's, as a proposal for one, beside OBJ-APPSTATE (the information model's §6).

The application has no lifecycle object. Its states below are what `main()` (`src/Gui/main.cpp`) and the QML window (`src/Gui/shell/Main.qml`) do in order. The warm-up, the catch-up and a staged update run *alongside* Ready, not after it. Each is shown as a region that overlaps Ready, because that is how the code runs them.

### 1.1 States

| Id | State | What is true |
|---|---|---|
| APP-S0 | Not running | No process. |
| APP-S1 | Starting | `main()` builds the composition root, from `QGuiApplication` (`src/Gui/main.cpp:259`) to the QML load (`src/Gui/main.cpp:2078`). No window yet. |
| APP-S2 | Ready | The event loop runs (`src/Gui/main.cpp:2131`). The window is up. A golfer can browse or start a session. |
| APP-S2a | Ready, warm-up building (region) | The pose model loads on its own thread, from 1.5 s after the window loads (`src/Gui/main.cpp:2116-2129`). A shot analysed now waits for it. No state is shown to the golfer. |
| APP-S2b | Ready, catching up (region) | The catch-up re-judges each stale ended session: first the newest ten (the ones the next session's club baseline reads), oldest first among them, then the rest, oldest first (`src/App/athlete_catch_up.cpp:83-101`). It fires again the findings whose stamp is stale and rewrites the session's `diagnostics.json` and `work_ons.json` (FILE-SESS-03, 05). Then it lets the session go (`src/App/athlete_catch_up.cpp:424`). Each session first held also has its older report record split (FILE-SESS-13; `src/DomainModel/athlete.cpp:280`). After an upgrade that changes a rule this is "the first-run re-analysis". It fires findings again; pose is never run again here. |
| APP-S3 | Ready, update staged (region) | An update is downloaded while a session runs and waits for the session to end. Each platform does this its own way (APP-T12). |
| APP-S4 | Close held | A close with a session running is refused, and the "Session in progress" prompt is open (`src/Gui/shell/Main.qml:171-176`). With a shot being saved, the prompt says "Saving the last shot…" and waits for it (APP-T8; a878282f). |
| APP-S5 | Quitting | From `aboutToQuit` to process exit: the handlers, `exec()` returning, then each owner's destructor in reverse order. NOTES-SE-6a §5 lists the order (O1–O11). |

### 1.2 Transitions

| Id | From → to | Trigger | Owner | Thread | On disk afterwards | What it guarantees today |
|---|---|---|---|---|---|---|
| APP-T1 | S0 → S1 | Launch: by the golfer, or by an updater's relaunch | `main()` | GUI | Nothing yet | n/a |
| APP-T2 | S1 → S2 | `exec()` starts | `main()` | GUI | Nothing yet | The window shows the current athlete's latest session (R-APP-3; the launch path was not traced). The UI is not yet smooth: a 3.96 s stall at the first launch after the install (*observed*, visit 1 §2; GAP-24). |
| APP-T3 | S2 → S2a → S2 | A 1.5 s timer starts the warm-up; it ends when the model is built | `main()`; `PoseRunner` | Its own detached thread (`src/Gui/main.cpp:2121-2128`) | Nothing (the model cache is not library data) | A quit during the warm-up is not waited for: `_Exit` while it builds (`src/Gui/main.cpp:185-201`). A quit while a *shot* waits for it is waited for (GAP-20). Pinned (SE-1b's quit pins, `quit_pin.warm-up` and `quit_pin.after-warm-up`): a quit 1 s into the build is abandoned and the process gone in about 0.1 s; a quit once the session is ready stops the idle inference thread and is gone in about 0.1 s; each twice (*observed*, the Mac, headless, 25 Nov 2026). |
| APP-T4 | S2 → S2b → S2 | The work-ons scan finds stale sessions and hands them to the catch-up (`src/Gui/main.cpp:705-748`) | `AthleteCatchUp` | GUI, with the diagnostics pool's lanes | Each stale session's FILE-SESS-03 and FILE-SESS-05 rewritten (their folders take today's time: *observed*, visit 1 §2); FILE-SESS-13 written on first hold | Derived caches only: no source fact is rewritten (*reading*). A live session pauses it (`src/App/athlete_catch_up.h`, "PAUSED AND CANCELLED"). |
| APP-T5 | S2 → S2 | Housekeeping, 60 s after launch (`src/Gui/main.cpp:1012`) | `Housekeeping` | The Archiving tab's worker | Old library-trash entries purged (SET-10, through the library's own door, `LibraryFiles`: only entries older than the cutoff); sessions archived by age or free space (SET-11…14), each switched off until set | Ends things only through the owners' commands (IM §5.4, "Housekeeping"). The library census runs first, so a session no golfer holds is archived through the Unassigned owner's `Session`; every listed athlete's index is walked, and a folder no `Athlete` holds is refused, nothing moved (the shot-ownership plan's phase 5). |
| APP-T6 | S2 → S4 | Window close (the window's ✕, the header's ✕) while `sessionController.running` | `Main.qml` | GUI | Nothing | The quit is held for a choice. The code's comment says Cmd+Q and the app menu's Quit do not pass through here (`src/Gui/shell/Main.qml:167-169`); see APP-T9 and GAP-17. |
| APP-T7 | S4 → S2 | Cancel or Esc | `Main.qml` | GUI | Nothing | The session runs on. |
| APP-T8 | S4 → S5 | "End session & close" (`src/Gui/shell/Main.qml:171-178`, `:194-225`, at 8f33e190): with no shot being saved, `AppState::endSession(false)`, then close. With one being saved (`app.state.shotSaving`), the prompt says "Saving the last shot… PinPoint Studio closes as soon as it's saved" in the warning tone, and ends the session and closes itself when the fact falls; "Close anyway" does it now | `Main.qml` (the wait); `AppState`, then the destructors | GUI | The session's End (SES-T7 or SES-T8), then whatever the teardown leaves | **A shot still being saved is waited for** (product control AD-50; a878282f; `app_state_test` S10). "Close anyway" drops it, the golfer's choice, and its session too if that was its only shot (SES-T8). Cancel leaves the session running. Before a878282f the shot was lost, and the session with it if that was its only shot (GAP-13, closed; *observed*, visit 1 §6). With "Close anyway", a third outcome, *by reading*: the event loop runs until `exec()` returns. If the analysis lands in that time, `captureSession()` finds no session begun and starts an on-demand session for the swing (`src/Gui/shot/shot_processor.cpp:1371-1393`). |
| APP-T9 | S2 → S5 | Close with no session running; on the Mac, Cmd+Q and the app menu's Quit with or without one, as the comment at `src/Gui/shell/Main.qml:167-169` says. The About menu's own Quit is routed through `close()` (`src/Gui/shell/Main.qml:216-218`), so which route the native Quit takes is unverified on Qt 6.11 | Qt | GUI | As APP-T8's teardown; a running session is not ended (GAP-17) | No prompt. An export in flight is waited for after the window has gone (GAP-20); it was not pinned. **A re-analysis in flight is stopped, and nothing is written** (the fix for #294, 7411b396[^gu10]): on `aboutToQuit` its owner drops the queue, asks the swing in flight to stop and waits at most 4 s for it (`ReanalysisController::stopForQuit`, `src/Gui/shot/reanalysis_controller.cpp:45-79`; `src/Gui/main.cpp:1185-1189`). No further stage starts; the stage running at the quit finishes (a stage is not stopped part-way). The swing keeps its previous analysis, as it was before the run: a re-analysis that its version stamps call for runs again next time; one asked for on current stamps (a clip, a club correction, the golfer) is not re-run by itself. Pinned (`quit_pin.re-analysis` and `quit_pin.re-analysis-in-warm-up`, twice each): the re-analysis returned 0.3–1.7 s after the quit and the process was gone in 0.4–1.7 s, with the swing's files byte-identical to the fixture's (*observed*, the Mac, headless, 26 Nov 2026). Before the fix the process stayed with no window for about 3.3 s, and about 5–6 s beside the warm-up, while the re-analysis ran to its end. Not pinned: a re-analysis that runs pose again, whose ball and face-on shaft stages cannot be stopped part-way, and one that is itself loading the pose model when the quit comes. |
| APP-T10 | S5 | `aboutToQuit`: each loaded session's diagnostics written (`src/Gui/main.cpp:538-548`); a re-analysis in flight stopped, its result not written (`src/Gui/main.cpp:1185-1189`; APP-T9); the phone link, the updater and the event buffer stopped (`src/Gui/main.cpp:2076-2088`); after `exec()`, the archive's jobs stopped (`src/Gui/main.cpp:2156`) | `main()` | GUI | Each loaded session's FILE-SESS-03 and FILE-SESS-05 | What the diagnostics owners kept is written before teardown. After `exec()` returns, no queued event runs, so a shot whose document write had not started gets none (GAP-19). |
| APP-T11 | S5 → S0 | The destructors run (`~ShotProcessor` joins its workers: `src/Gui/shot/shot_processor.cpp:234`, which calls `finishNowBlocking`), then `~QGuiApplication` waits for Qt's global pool | each owner | GUI, then the pool's threads | As left by the joins | Every timed close at visit 1 exited within 0.7–1.7 s of the click (*observed*, visit 1 §5). The one close that joined an analysis (§6, attempt 3) had no click time recorded: that process was gone 12.7 s after the close was sent. The waits with no time limit are GAP-20; the touches of destroyed objects are GAP-21. SE-1b's quit pins (7590c7a4; `src/Gui/tests/quit_pins/`; the Mac, headless, 25 Nov 2026) quit at each point of start-up (queued before `exec()`, the event loop's first turn, the window's close, after the 3 s, 3.5 s and 60 s timers), during the warm-up and after it, and with the golfer's session on screen: each exited with code 0 in 0.1–0.3 s with no teardown-fault line, twice (*observed*). A quit during a re-analysis touched the destroyed application before #294's fix (GAP-21, *observed*): in every run of both re-analysis pins the re-analysis ran on into the pool wait after the application object had gone, Qt warned "Please instantiate the QApplication object first" three times (six log lines: each is echoed), and the address-marks stage ran without its model (`[Segmenter] Model not found: "/../Resources/models/u2netp.onnx"`: its path is read from the application). Since the fix (7411b396) the re-analysis is stopped on `aboutToQuit` and has returned before the application object goes (APP-T9), and neither line appears in any run of either pin. The pins fail on such a line after the quit (the `after-shutdown` check, since c88a6491). Headless, no device part runs, so the camera, microphone, speech, sensor and phone threads are never busy in a pin. Quit pins on stand-in devices, built into the Debug app only, replace the hand-run quits at the studio for the camera and the sensors[^e1-standins]; none is built yet (proposed, for the Solution Architect: this sentence's wording). The microphone, speech and phone threads have no stand-in and no hand-run quit, and stay named as not pinned (proposed, for the Solution Architect). A pin that needs a stand-in is Not Run, never passed, when the app was built without the stand-ins or the stand-in did not start before the quit (`docs/developer/testing_developer_guide.md`, "The quit pins"). |
| APP-T12 | S2 → S3 → S5 | An update is ready while a session runs. **Windows** refuses the installer's shutdown while a session runs (`src/Update/win_sparkle_update.cpp:75-78`) and quits when allowed (`:83-87`). **Mac** holds the install and fires it when the session's clock stops (`src/Update/mac_sparkle_update.mm:85-93`, `:181-185`). **Linux**: the controller refuses while a session runs (`src/Update/update_controller.cpp:156-157`), then the backend relaunches and quits (`src/Update/linux_appimage_backend.cpp:311-321`). WinSparkle's and the Linux quit are `QCoreApplication::quit()`, which does not pass through the close prompt | the update controller | GUI | As APP-T9 | Never during a running session. Not guarded against a re-analysis, an export or the catch-up (GAP-23). On the Mac it can fire inside End itself (GAP-22). |
| APP-T13 | any → S0 | A crash, a kill or a power cut | n/a | n/a | Whatever had reached disk; a running session stays InProgress (SES-S5) | Nothing the app does. A session file is written atomically, by the session store's write. |

### 1.3 Diagram

```mermaid
stateDiagram-v2
    state "Starting (APP-S1)" as Starting
    state "Close held (APP-S4)" as CloseHeld
    state "Quitting (APP-S5)" as Quitting
    [*] --> Starting: launch (APP-T1)
    Starting --> Ready: exec() (APP-T2)
    state "Ready (APP-S2)" as Ready {
        state "Warm-up building (APP-S2a)" as WarmUp
        [*] --> Idle
        Idle --> WarmUp: +1.5 s (APP-T3)
        WarmUp --> Idle: model built
        --
        state "Catching up (APP-S2b)" as CatchingUp
        [*] --> Quiet
        Quiet --> CatchingUp: stale sessions found (APP-T4)
        CatchingUp --> Quiet: done
        --
        state "Update staged (APP-S3)" as UpdateStaged
        [*] --> NoUpdate
        NoUpdate --> UpdateStaged: update ready, session running (APP-T12)
    }
    Ready --> Ready: housekeeping at +60 s (APP-T5)
    Ready --> CloseHeld: close, session running (APP-T6)
    CloseHeld --> Ready: Cancel (APP-T7)
    CloseHeld --> Quitting: End session & close (APP-T8)
    Ready --> Quitting: close, no session / Cmd+Q / updater (APP-T9, APP-T12)
    Quitting --> [*]: aboutToQuit, destructors, pool wait (APP-T10, APP-T11)
    Ready --> [*]: crash (APP-T13)
```

`[*]` is Not running (APP-S0). Idle, Quiet and NoUpdate are Ready itself, drawn once in each of its three regions. A crash (APP-T13) can end any state; it is drawn from Ready only.

### 1.4 Activity: the application, from launch to exit

```mermaid
flowchart TD
    classDef gap stroke-dasharray:5 5
    launch(["Launch, by the golfer or an updater's relaunch (APP-T1)"])
    starting["Starting: the composition root, then the QML load (APP-S1)"]
    ready["Ready: the window is up (APP-S2, APP-T2) ⚠ GAP-24: a 3.96 s stall at the first launch after the install"]:::gap
    warm["Alongside Ready, from +1.5 s: the warm-up builds the pose model (APP-T3)"]
    catchup["Alongside Ready: the catch-up re-judges stale sessions, paused while a session is live (APP-T4)"]
    staged["Alongside Ready: an update staged while a session runs (APP-S3, APP-T12) ⚠ GAP-22: on the Mac it can fire inside End. GAP-23: it guards only a running session"]:::gap
    closeq{"Window closed. A session running? (APP-T6)"}
    prompt["The close prompt: Session in progress (APP-S4)"]
    wait["End session and close: waits while a shot saves, then ends and closes, or Close anyway drops it (APP-T8, AD-50, a878282f)"]
    cmdq["Cmd+Q or the app menu's Quit, which may skip the prompt (APP-T9) ⚠ GAP-17: a running session is not ended"]:::gap
    quitting["Quitting: aboutToQuit, then each owner's destructor (APP-S5, APP-T10); a re-analysis that reuses its pose is stopped, nothing written ⚠ GAP-20: an export, or a re-analysis past the stop's budget, waits with no window and no time limit. GAP-21: can touch destroyed objects"]:::gap
    exit(["Exit (APP-T11)"])
    launch --> starting
    starting -->|"exec()"| ready
    ready --> warm
    warm -->|"model built"| ready
    ready --> catchup
    catchup -->|"done"| ready
    ready --> staged
    staged -->|"the session ends"| quitting
    ready --> closeq
    closeq -->|"no (APP-T9)"| quitting
    closeq -->|"yes"| prompt
    prompt -->|"Cancel or Esc (APP-T7)"| ready
    prompt -->|"End session and close"| wait
    wait --> quitting
    ready --> cmdq
    cmdq --> quitting
    quitting --> exit
```

It shows the application from launch to exit: the warm-up, the catch-up and a staged update run alongside Ready rather than before it, and every way out passes through Quitting, with the close prompt only on the window's close.

---

## 2. A session

The `Session` (`src/DomainModel/session.*`) is made and held by its `Athlete` (`src/DomainModel/athlete.*`), over the record the session store keeps (`src/Stores/session_store.cpp`). Capture asks for it through `ShotProcessor` (`src/Gui/shot/shot_processor.cpp:1283-1572`). The session's on-disk status (FILE-SESS-01) is InProgress or Ended. Every other state here is either a marker on disk (archived), a place (the trash), or what the app is doing with the session.

A tool opens a session through the tools' one entry (`tools/entry/tool_entry.cpp`; the shot-ownership plan's phase 3) and moves it to no state: a session in progress (SES-S2, SES-S5) is refused, for reading and writing alike, unless the tool is given `--allow-in-progress` (one a crash left marked); in read mode it writes nothing at all. An older report record is split into FILE-SESS-13 only when the app first opens the session; a tool never splits it, in read mode or when it writes.

### 2.0 Ruled: LC-SESSION

The ruled lifecycle, moved verbatim from the information model's §5.4[^sa25-life]. It is normative; the tables after it describe today.

| Id | Object | States | Commands between them (event) |
|---|---|---|---|
| LC-SESSION | `Session` | InProgress ⇄ Ended → Archived ⇄ restored; trashed → purged | `Athlete::startSession`, which mints the `SessionId`, writes FILE-SESS-01 and first ends any session of the athlete still InProgress (EVT-17)[^dec-78][^dec-73]; `end` (EVT-09); `Athlete::resumeSession`: an Ended session goes back to InProgress with the same `SessionId`, and `end` ends it again (EVT-23)[^dec-77]; only a session started today may be resumed, and only under the same coaching modality (`docs/design/coaching_layer.md`'s modalities; planned: modalities are not built, and until they exist a session's kind restricts no resume, because the stored session type decides nothing, DEC-202)[^sa26-modality]; any other InProgress session of the athlete is ended first (the remaining risk: a session that crashed late at night cannot be resumed the next morning, so a new one starts)[^dec-134]; `archive` (EVT-18) and `restore` (EVT-19)[^dec-22][^dec-70]; `Athlete::trashSession` (EVT-20)[^dec-71]; the purge, by housekeeping[^dec-80]. A session left InProgress by a crash stays InProgress until `end` or the athlete's next `startSession`[^dec-73]. Today the commands exist on the `Athlete` and the `Session` (`src/DomainModel/athlete.*`, `session.*`; step 3.4a-i), each `Session` made and held by its `Athlete` over the record `SessionRepository` loads, one per `SessionId`[^dec-190]; from step 3.4a-ii capture starts, resumes and ends through them (`ShotProcessor::beginSessionFolder`, `endSessionFolder`, the capture service holding the `Session` it captures into), and `SessionRepository::end` makes no discard; until step 5, a session no `Athlete` held (no golfer selected, or a library re-pointed mid-session that does not list the golfer) ran through `SessionRepository` directly (N1)[^n1]. From step 5 a session captured with no golfer is a full `Session` of the Unassigned owner, and runs through these commands like any other (§5.11; replacing N1 for that case)[^dec-198]. A library re-pointed mid-session to one that does not list the golfer (D7) starts the new session under that library's Unassigned owner: deleting N1 forced the choice, and it closes the gh issue filed for it (step 5.1; `ShotProcessor::captureAthlete`)[^j-67-2]. A session no golfer holds (its golfer's `athlete.json` unreadable, a session dropped in the library root, one naming another athlete in a golfer's folder) is the Unassigned owner's too, found by the library census, held for archive, restore, trash and move only, and taken back by its golfer, under the same id, when it is listed again (information model R-UNASSIGNED-4, DEC-205). A move to another golfer goes only through the `Session` (`moveTo`, SES-T15), refused while any of its shots has a write out. The empty-session discard is a rule of this lifecycle[^dec-93]: a session is discarded as empty only when nothing was recorded in it (no shot saved, no calibration, no golfer input), and the golfer is told it was discarded. A shot dropped by "End anyway" or "Close anyway" counts as nothing recorded, and a session started on demand is never discarded[^gu6]. `Session::end` on an empty session asks `Athlete::trashSession`, and EVT-20 fires[^dec-143]. Today a session counts as empty when it holds no swing folder, and the golfer is not told (SES-T8, gap 12). |

### 2.1 States

| Id | State | What is true | On disk |
|---|---|---|---|
| SES-S0 | None | No session is begun. Capture intent is off at launch (`src/Gui/cameras/camera_manager.h:242`). | n/a |
| SES-S1 | Setting up | The set-up screen or the toolbar's Capture before Start. A trunk ceremony may be recorded and held in memory by its recorder until a session runs (`TrunkCeremonyRecorder::onSessionStarted`); held at a quit with no session running, its loss is logged (`onQuitting`). | Nothing of the session |
| SES-S2 | Live | InProgress, running here: the clock runs (`src/Gui/session/session_controller.cpp:65-121`) and capture is on. | The folder, FILE-SESS-01 (InProgress), FILE-SESS-10 when a swing is allocated, the trunk ceremony (FILE-SESS-11) if one was held: handed to the session at Start (or when it ends mid-session) and written by it (`Session::saveTrunkCeremony`, on the GUI thread); kept until a write succeeds, tried again when the folder appears, just before End and at a quit, never written into a later session; a failure said as a swing that cannot be saved is |
| SES-S2a | Live, capture stopped | InProgress, but Stop was pressed or another session is open for review: capture pauses and the trigger is disarmed (`src/Gui/main.cpp:984-992`; `src/Gui/shot/shot_controller.cpp:99-102`). | As SES-S2 |
| SES-S3 | Ending | **A wait in the views, not a state of the `Session`.** End itself is still one immediate command (`src/App/app_state.cpp:256-279`, at 8f33e190). With a shot being saved, End's card and the close prompt wait while `app.state.shotSaving` is true, saying "Saving the last shot…", then call End themselves (`src/Gui/session/PpSessionToolbar.qml:396-469`; `src/Gui/shell/Main.qml:195-226`; product control AD-50; a878282f). "End anyway" or "Close anyway" calls it now. Cancel leaves the session Live. | As SES-S2 |
| SES-S4 | Ended (closed) | Status Ended, with its end time. Held by its `Athlete` while something uses it, else released (`src/DomainModel/athlete.cpp:288-309`). | FILE-SESS-01 (Ended); the derived files the session's diagnostics write |
| SES-S4a | Reopened for review (a view) | An ended session loaded on screen (`src/Gui/review/session_review_controller.cpp:308-378`). Not a state of the `Session`: a view over SES-S4. Capture is paused while it is open. | Unchanged; edits to its shots write their documents |
| SES-S5 | Left in progress | Status InProgress on disk, but nothing runs it: a crash, a kill, possibly Cmd+Q (GAP-17, unverified), or a library re-pointed away from the session (`src/Gui/shot/shot_processor.cpp:1419-1440`). | FILE-SESS-01 (InProgress) |
| SES-S6 | Archive out | An archive or a restore is running on the worker; the session's diagnostics read and write nothing (`src/DomainModel/session.cpp:430-453`, `:472-490`). | Part files under the archive root (FILE-LIB-02) |
| SES-S7 | Archived | The marker is written, the streams are copied out and checked, and each shot is reduced to a stub, its video and raw data removed (FILE-SESS-06, FILE-SHOT-10). | FILE-SESS-06; stubs; FILE-LIB-02 |
| SES-S8 | Trashed | The whole folder is in the OS trash, or in the library's own trash where the volume has none (FILE-LIB-01). | Outside the library's list |
| SES-S9 | Purged | Deleted for good by housekeeping, or by the OS emptying its own trash. | Nothing |

### 2.2 Transitions

| Id | From → to | Trigger | Owner | Thread | On disk afterwards | What it guarantees today |
|---|---|---|---|---|---|---|
| SES-T1 | S0 → S1 | Set-up opened | QML set-up screen | GUI | Nothing | n/a |
| SES-T2 | S0/S1 → S2 | Start, new: `AppState::startSession(false)` → `ShotProcessor::beginSessionFolder` → `Athlete::startSession` (`src/DomainModel/athlete.cpp:329-350`) → Capture mode → `SessionController::start` → cameras on (`src/App/app_state.cpp:189-209`) | `Athlete` (the session); `AppState` (the order) | GUI | The folder and FILE-SESS-01 at once (*observed*, visit 1 §6: every session but one had its folder at Start); a held trunk ceremony handed to the session and written by it on the GUI thread (FILE-SESS-11) | One InProgress session per athlete: any other running here is ended first, never discarded (`src/DomainModel/athlete.cpp:321-327`). Any left in progress by a crash is ended with an inferred end (`src/Stores/session_store.cpp:579`; FILE-SESS-01's `endInferred`). EVT-17. The app enters Capture, leaving a review and stopping the replay, on every start path: the toolbar's Capture after a Stop (`AppState::rearmCapture`) and Home's Start or Practise while a session runs (`AppState::backToSession`) as well (`src/App/app_state.cpp:189-229`; GAP-15, closed by 8f33e190, #283)[^283]. |
| SES-T3 | S0/S1/S4 → S2 | Start, "continue today's": `Athlete::resumeSession` (`src/DomainModel/athlete.cpp:357-401`) | `Athlete` | GUI | FILE-SESS-01 back to InProgress | Only a session started today, of the same type (DEC-134); the type check is today's code, which LC-SESSION no longer requires (§2.0). EVT-23. A refused resume starts a new session and says why (`src/Gui/shot/shot_processor.cpp:1527-1540`). |
| SES-T4 | S0 → S2 | A swing captured with no session begun: an on-demand session (`src/Gui/shot/shot_processor.cpp:1371-1393`) | `ShotProcessor` | GUI | As SES-T2 | Never discarded as empty (`src/DomainModel/session.cpp:215-218`). When capture runs outside a session was not traced (GAP-16). |
| SES-T5 | S2 ⇄ S2a | Stop on the toolbar (`CameraManager::stopCapture`); Capture on the toolbar after a Stop, `AppState::rearmCapture`, which enters Capture first and then starts the cameras (`src/Gui/session/PpSessionToolbar.qml:291-297`; `src/App/app_state.cpp:211-217`, at 8f33e190); a review opened or closed (`src/Gui/main.cpp:984-992`) | `CameraManager` (Stop, a review); `AppState` (the re-arm) | GUI | Nothing | The session stays InProgress. The re-arm lands in Capture, leaving a review or a replay (GU-12; 8f33e190). |
| SES-T6 | S2 → S2 (new) | The library re-pointed mid-session: this session ends, and a new one of the same type starts there (DEC-154; `src/Gui/shot/shot_processor.cpp:1419-1440`); carrying the type is today's code, and DEC-154's "same type" now reads as the same coaching modality, planned[^sa26-afternoon] | `ShotProcessor` | GUI | The old session's FILE-SESS-01 Ended if its library is reachable, else left InProgress (SES-S5) | n/a |
| SES-T7 | S2 → S4 | End on the toolbar (`src/Gui/session/PpSessionToolbar.qml:384-470`, at 8f33e190). With no shot being saved, End calls `AppState::endSession(true)` at once. With one being saved (`app.state.shotSaving`), the card says "Saving the last shot… The session ends as soon as it's saved" in the warning tone, and calls End itself when the fact falls; "End anyway" calls it now (SES-S3). `endSession(true)` first drops a shot still being saved, if any ("End anyway": `dropSavingShot`, #396 step 90), then stops the cameras, then the clock (End's carry sweep runs here: `src/Gui/launchmonitor/launch_monitor_controller.cpp:78-88`), then `Session::end` (`src/DomainModel/session.cpp:204-241`), then releases the devices, last (`src/App/app_state.cpp:256-279`; `releaseDevices`, `src/Gui/main.cpp:1128-1131`) | `PpSessionToolbar` (the wait); `AppState` (the order); `Session` (the end) | GUI | FILE-SESS-01 Ended; the last shot's late launch-monitor data | EVT-09. **A shot still being saved is waited for** (product control AD-50; a878282f; `app_state_test` S10). "End anyway" drops it, the golfer's choice: dropped before `Session::end`, its allocation withdrawn if it was made (SHOT-T15, SHOT-T19), so if it was the session's only shot the session is empty and discarded (SES-T8; DEC-93). Cancel or Esc registers nothing. Before a878282f End dropped the shot (GAP-6, closed; *observed*, visit 1 §4). |
| SES-T8 | S2 → S8 | End of a session this run started that holds no swing folder: ended, then `Athlete::trashSession` (`src/DomainModel/session.cpp:215-233`) | `Session`, then `Athlete` | GUI | The folder in the OS trash | DEC-93's discard as first ruled (GU-6 changed it on 26 Nov 2026, not built), EVT-20. It counts only swing folders and tells the golfer nothing (GAP-12). End and the close prompt now wait for a shot being saved (a878282f), so a session whose only shot is in flight is discarded only after "End anyway" or "Close anyway": that shot has no folder yet, so the session counts as empty, as AD-50 means (GAP-13, closed). |
| SES-T9 | S2 → S5 | A crash or a kill; possibly Cmd+Q on the Mac (GAP-17, unverified) | n/a | n/a | FILE-SESS-01 still InProgress | n/a |
| SES-T10 | S5 → S4 | The athlete's next Start (`src/Stores/session_store.cpp:579`) | the session store | GUI | FILE-SESS-01 Ended, `endInferred: true` | Until then the session cannot be trashed, archived or moved (GAP-14). |
| SES-T11 | S4 ⇄ S4a | Open a session from the list (`src/Gui/review/session_review_controller.cpp:308-378`); back to live (`:403-416`) | `SessionReviewController` | GUI, with a pool for the summary reads | A shot's summary sidecar may be written (FILE-SHOT-09) | Capture is paused while it is open, and resumed if it was on before. |
| SES-T12 | S4 → S6 → S7 | Archive, by the golfer or by housekeeping: `Session::archiveJob`, the job on the worker, `archiveLanded` (`src/DomainModel/session.cpp:535-588`) | `Session`; `Housekeeping` | Job on the Archiving worker; landing on the GUI thread | FILE-LIB-02, FILE-SESS-06, stubs | Refused while in progress. Each copy is checked byte for byte before a shot is reduced to a stub (IM §5.4; not re-read here). Every write into a swing (a JSON-era document converted first, the stub) is its `Shot`'s archive command, collected by `archiveJob` and run inside the archiver's own hold of the session's lock; a swing with no command is left whole and named (the shot-ownership plan's phase 5). EVT-18 only after it lands. |
| SES-T13 | S7 → S6 → S4 | Restore (`Session::restoreJob`, `restoreLanded`: `src/DomainModel/session.cpp:590-643`) | `Session` | As SES-T12 | The swings back in the library; FILE-SESS-06 removed last, only over a whole library | Each shot's review is merged three ways through its `Shot`'s archive commands, the stub's review kept aside meanwhile (FILE-SHOT-14), so an edit made while archived is kept, even by a restore stopped part-way (R-PERS-8). The document goes back last; a whole document is never overwritten; an unreadable library document is kept as it is and the session stays archived; a swing trashed since is not put back; a stub that has gone is put back from the archive. A club changed on the stub is announced when it lands (EVT-21, EVT-04, EVT-05). EVT-19 (the shot-ownership plan's phase 5). |
| SES-T14 | S4 → S8 | Trash from the list: `Athlete::trashSession` (`src/DomainModel/athlete.cpp:403-418`; `src/Gui/review/session_review_controller.cpp:428-462`) | `Athlete` | GUI | The folder in the OS trash, or FILE-LIB-01 | Refused while in progress or locked (`src/Stores/session_store.cpp:866-905`). The live session is refused. EVT-20. |
| SES-T15 | S4 → S4 (another athlete) | Move to another golfer: `Athlete::moveSessionTo` → `Session::moveTo`, the one caller of `SessionRepository::moveToAthlete` (`src/DomainModel/athlete.cpp:428-466`, `src/DomainModel/session.cpp:56-70`) | `Athlete`; `Session` | GUI | The folder renamed into the golfer's folder, under its own name, or the next free `_NN` for its base where the golfer's folder already holds that name (#205); only `session.json`'s athlete id rewritten, no swing document (R-UNASSIGNED-4) | Keeps its `SessionId`. Refused while in progress, archived, locked or read-only, and while any of its `Shot`s has a write out (its first write, a review edit saved on a worker, a cache being kept), nothing moved; else its views and `Shot`s are let go first. A session not loaded is moved by a `Session` of the moment, which loads and fires nothing (the shot-ownership plan's phase 5). A second same-day no-golfer session moved to the same golfer is renumbered (#205, `athlete_repository_test`). |
| SES-T16 | S8 → S9 | Housekeeping's purge after SET-10 days, or "Empty now"; or the OS emptying its own trash | `Housekeeping`; the OS | The Archiving worker | Nothing | Inside the app, only housekeeping deletes for good (IM §5.4). The OS trash is outside it (GAP-10). |
| SES-T17 | S8 → S4 | Put back from the trash | the OS (no app command) | n/a | The folder back | **No app command**: a restore from the OS trash is the golfer's own move, and the app finds the folder again on its next listing (*reading*; not traced). |

### 2.3 Diagram

```mermaid
stateDiagram-v2
    state "None (SES-S0)" as None
    state "Setting up (SES-S1)" as SettingUp
    state "Live (SES-S2)" as Live
    state "Live, capture stopped (SES-S2a)" as CaptureStopped
    state "Ended (SES-S4)" as Ended
    state "Reopened for review, a view (SES-S4a)" as Reopened
    state "Left in progress (SES-S5)" as LeftInProgress
    state "Archive out (SES-S6)" as ArchiveOut
    state "Archived (SES-S7)" as Archived
    state "Trashed (SES-S8)" as Trashed
    state "Purged (SES-S9)" as Purged
    [*] --> None
    None --> SettingUp: set-up (SES-T1)
    None --> Live: Start / continue today's / on demand (SES-T2, SES-T3, SES-T4)
    SettingUp --> Live: Start / continue today's (SES-T2, SES-T3)
    Ended --> Live: continue today's (SES-T3)
    Live --> CaptureStopped: Stop / review (SES-T5)
    Live --> Live: library re-pointed, a new session (SES-T6)
    CaptureStopped --> Live: Capture / back (SES-T5)
    Live --> Ended: End (SES-T7)
    Live --> Trashed: End, no swing folder (SES-T8)
    Live --> LeftInProgress: crash / possibly Cmd+Q (SES-T9)
    LeftInProgress --> Ended: athlete's next Start (SES-T10)
    Ended --> Reopened: open for review (SES-T11)
    Reopened --> Ended: back to live (SES-T11)
    Ended --> ArchiveOut: archive (SES-T12)
    ArchiveOut --> Archived: landed
    Archived --> ArchiveOut: restore (SES-T13)
    ArchiveOut --> Ended: restored
    Ended --> Ended: move to another golfer (SES-T15)
    Ended --> Trashed: trash (SES-T14)
    Trashed --> Purged: housekeeping / OS (SES-T16)
    Trashed --> Ended: put back from the OS trash (SES-T17)
    Purged --> [*]
```

Ending (SES-S3) is not drawn: it is a wait in the views before End, not a state of the `Session` (a878282f).

### 2.4 Activity: a session, from set-up to ended

```mermaid
flowchart TD
    classDef gap stroke-dasharray:5 5
    setup["Set-up: the set-up screen, or the toolbar's Capture before Start (SES-T1)"]
    start["Start (SES-T2): enters Capture, on every start path"]
    live["Live: InProgress, the clock runs, capture on (SES-S2)"]
    stopped["Live, capture stopped: Stop, or a review open (SES-S2a)"]
    sessionend["End (SES-T7): waits while a shot saves, then ends, or End anyway drops it (AD-50, a878282f)"]
    empty{"Any swing folder?"}
    closed(["Ended (SES-S4)"])
    discarded["Discarded as empty, to the trash (SES-T8) ⚠ GAP-12: only swing folders count, and the golfer is not told"]:::gap
    crash["Left in progress after a crash or a kill (SES-T9, SES-S5) ⚠ GAP-14: it cannot be ended, trashed, archived or moved until its athlete's next Start"]:::gap
    setup --> start
    start --> live
    live -->|"Stop, or a review opened (SES-T5)"| stopped
    stopped -->|"Capture, or back to live (SES-T5)"| live
    live --> sessionend
    sessionend --> empty
    empty -->|"yes"| closed
    empty -->|"no"| discarded
    live -->|"crash"| crash
    crash -->|"the athlete's next Start (SES-T10)"| closed
```

It shows a session from set-up to its end: Start, live and capture stopped in turn, then End, which keeps the session or discards it as empty, and the crash that leaves it in progress.

---

## 3. A shot

**The spine.** A shot's session is bound at its trigger (#396 step 90; GAP-1's allocation half), and the shot is allocated just after the buffer's pause (#425). At the commit, `ShotProcessor::onShotDetected` binds the session it was hit in, holds a use on it and reads what the shot carries from its trigger (its club, session type and rig) (`ShotProcessor::bindShotSession`). Just after the pause, the window's bounds frozen, `beginGather` allocates it there through `Session::addShot` with those facts (`ShotProcessor::allocateShot`): the number and the folder are made then, so a slow write (a share, a held session lock) cannot make the pause late, and the `Shot` is in its session's collection (LC-SHOT's "capturing"), its folder empty until the media save starts after the analysis. Whatever happens to the open session afterwards (End, a re-pointed library, an on-demand session moving on), the shot lands in the session it was hit in, which, once the shot is allocated, holds it, so its End never discards it as empty (#188). One loss is accepted (the owner, #425): a session that holds no swing yet, ended by a re-pointed library in its first shot's post-roll, is discarded as empty, and that shot with it; the app's End drops a shot in its post-roll first (SES-T7). End and the close prompt wait for a shot being saved, with or without a session (AD-50), so they reach a loss only through the golfer's "End anyway" or "Close anyway" (a878282f), and that choice is honoured: before the analysis is done the shot is dropped, its allocation given back (SHOT-T19); once it is done its save is finished there and then (`ShotProcessor::settleSavingShot`; #396 step 91). A device change never drops a shot (#396 step 91): in the post-roll and the gather it is held until the window is built (`ShotProcessor::afterFreeze`), and after that the window keeps its own rings (the buffer's `RingPayloadSource` pins every ring registered at the pause) and the save's job its own devices' facts (built at the freeze), so a camera or sensor may go or come back under the shot. A shot whose document is not written is told to the golfer ("Shot N not saved") and its card takes no edit. Only a quit that skips the prompt, or a crash, still stops a shot through `finishNowBlocking`; a crash promises nothing, and an empty swing folder it leaves is withdrawn when its session is next ended or continued. From the document write on, it is saved (EVT-01).

### 3.0 Ruled: LC-SHOT

The ruled lifecycle, moved verbatim from the information model's §5.4[^sa25-life]. It is normative; the tables after it describe today.

| Id | Object | States | Commands between them (event) |
|---|---|---|---|
| LC-SHOT | `Shot` | capturing (late parts pending) → complete → archived stub → restored; trashed → purged[^dec-93] | added to its session's collection by `Session::addShot` (EVT-01, emitted when the shot's first document lands)[^dec-168]; `Session::addShot` allocates the next swing number and its folder (FILE-SESS-10, through `SessionRepository::allocateSwing`) and returns the `Shot`, which then writes its first document from what capture hands it, by its first-document command through `RecordingRepository::create` (`Shot::recordMedia`, then `Shot::recordFirstDocument`, on capture's worker; #379 step 15), which refuses a shot that already has a document: allocate → the `Shot` → its first document → late parts[^dec-142]; its late parts by `Shot::completeCapture` (R-REC-2; EVT-22) and its re-analysis by `Shot::applyAnalysis` (EVT-02), both the `Shot`'s[^dec-103]; **a shot capture wrote no document for** (a failed or camera-less shot, or one added for a launch-monitor reading alone) gets its first document from its reading, written by the same `Shot::completeCapture` as the device-only Recording (R-REC-8), with the golfer, club and session type it carried at its trigger, and its Session announces it (EVT-01); the launch monitor writes no shot file. **A dropped shot's reading** is never written: the golfer chose to drop the shot, so a reading held for it is let go and one that comes later is discarded, never made a shot of its own or told as a missed swing[^own28-lm]; removed from the collection by `Session::trashShot` (EVT-03), to the OS trash or FILE-LIB-01; the purge, by housekeeping[^dec-80]. **Bound at its trigger, allocated at its pause; an allocation withdrawn:** the session the shot was hit in, and the facts it carries, are bound at the trigger; `Session::addShot` runs just after the buffer's pause, in that session (#425); a shot dropped in its post-roll was never allocated and leaves nothing; a shot dropped before anything of it was written is taken out of the collection by `Session::withdrawShot`, its still-empty folder removed and no event (it was never announced), and a saved shot is never withdrawn[^sa28-withdrawn]. **Stopped part-way:** a shot still being saved is dropped only by the golfer's choice. End and the close prompt wait for it, with or without a session (AD-50). "End anyway" or "Close anyway" withdraws it while nothing of it is written (SHOT-T19), and finishes its save once its analysis is done. Once its window is frozen, a device change never touches it: the shot keeps the buffer's data and the devices' facts as they stood at the freeze. A change during its post-roll, or during the gather for a wrist sensor still sending its history, waits until the freeze or the gather's end. A shot whose document cannot be written is told to the golfer ("Shot N not saved") and holds no edits. A crash promises nothing; an empty swing folder it leaves is withdrawn when its session is next ended or resumed[^own28-stopped]. **Restored:** the archiver puts back the review edits made while the session was archived through `RecordingRepository::editReview`, not through the `Shot`, so it raises no EVT-21: a club changed while archived is not announced. A delete can be undone until housekeeping purges it, even if the operating system would empty its own trash first (not built)[^gu4][^sa26-afternoon]. A trashed or withdrawn shot's swing number is never reissued[^dec-91]. |

### 3.1 States

| Id | State | Owner | What is true | On disk |
|---|---|---|---|---|
| SHOT-S0 | Candidate | `ShotController` | A detector reported it, and the arbiter holds it for 200 ms to corroborate (DUTIES-SD-1c K2–K7). | Nothing |
| SHOT-S1 | Post-roll | `Shot` (in the collection) and `ShotProcessor` (state PostRoll) | Committed: the chime played, and the ring records 0.5–1.25 s more. Its session bound at the commit (SHOT-T3), which the processor holds (a use) until the shot settles; not yet allocated (#425). | Nothing yet (an on-demand session's start, if one was started for it) |
| SHOT-S2 | Gathering | `Shot` and `ShotProcessor` (Gathering) | The window is frozen and the event buffer paused, the shot allocated just after the pause (SHOT-T4), and the deferred sources (HackMotion) are being read (`ShotProcessor::beginGather`). | The swing folder, empty; FILE-SESS-10 |
| SHOT-S3 | Analysing | `Shot` and `ShotProcessor` (Processing) | Segmentation and the analysis run on workers over the frozen window (`ShotProcessor::finishGatherAndLaunch`). The trigger is disarmed, and the buffer records nothing (GAP-2). | As SHOT-S2 |
| SHOT-S4 | Saving | `Shot` (in the collection) and `ShotProcessor` | The Shot writes its media into the folder allocated at its pause (`Shot::recordMedia`, through the video writer), then its first document (`Shot::recordFirstDocument`: each kind of data by its own writer, the document last), each on a worker; capture hands it what it captured (`ShotProcessor::startSwingSave`, `maybeJoin`; #379 step 15). A teardown between the two finishes the document. | The swing folder; then FILE-SHOT-03, 05; then FILE-SHOT-01 |
| SHOT-S5 | Saved | `Shot` | The document has landed and EVT-01 has fired (`src/Gui/shot/shot_processor.cpp:1739-1800`; `src/DomainModel/session.cpp:172-181`). It may still be replayed in the window before the processor goes Idle (`src/Gui/shot/shot_processor.cpp:2091-2103`). | FILE-SHOT-01, 03, 05, 07 |
| SHOT-S5a | Saved, late parts pending | `Shot`; `LaunchMonitorController` holds the data | A launch-monitor update (club data, carry) or a phone clip is still due. The launch monitor's update is held in memory until the pipeline is idle, and the last shot's carry until End's sweep (`LaunchMonitorController::flushUpdates`, `onReadingUpdated`). It reaches the shot only through its `Shot` (#396 step 92). | As SHOT-S5 until `Shot::completeCapture` writes it (EVT-22) |
| SHOT-S6 | Re-analysing | `ReanalysisController` | Queued, or running on a worker, one swing at a time. It is held while a live shot processes (`src/Gui/shot/reanalysis_controller.cpp:165-223`). A quit stops it (APP-T9). | Unchanged until the write-back; a quit's stop writes nothing, so it stays as it was |
| SHOT-S7 | Reviewed or edited | `Shot` | **No state today.** These are commands on a saved shot: rate, note, the declared club, a club correction, an intent, a label correction (`src/DomainModel/shot.cpp:146-152`, `:191-302`). | FILE-SHOT-02 (the review block) |
| SHOT-S8 | A reading excluded | `Shot` | **A flag, not a lifecycle state**: `excludeReading` (EVT-05) keeps the shot and takes its reading out of its club's usuals. An automatic exclusion (a data warning, a part swing) is derived, and it is not a state either. | FILE-SHOT-02 |
| SHOT-S9 | Archived stub | `Shot`, with its session | Reduced to a stub, its video and raw data removed; the streams are in the archive mirror. | FILE-SHOT-10; FILE-LIB-02 |
| SHOT-S10 | Trashed | `Session` | The swing folder is in the trash. Its number is recorded so that it is never reissued (DEC-91). | FILE-LIB-01 or the OS trash |
| SHOT-S11 | Purged | `Housekeeping`; the OS | Gone for good. | Nothing |
| SHOT-S12 | Dropped | n/a | A committed shot dropped by the golfer's "End anyway" or "Close anyway" (AD-50) before its analysis was done, or by a quit that skips the prompt (GAP-18). Its allocation, if made, is withdrawn (SHOT-T19): its folder goes, its number stays issued. Dropped in its post-roll it was never allocated and takes no number (#425). End and the close prompt otherwise wait for it (GAP-6 and GAP-13, closed by a878282f); a device change never drops it (GAP-7, closed by #396 step 91). | Nothing (a gap in the swing numbers) |
| SHOT-S13 | Media with no document | the session store lists it | A shot whose document could not be written (the golfer is told "Shot N not saved", and its card takes no edit), or one stopped while saving by a quit that skips the prompt or a crash. Its folder holds the media but no `swing.ppsw`. "End anyway" once the analysis is done no longer leaves one: the save is finished (#396 step 91), and a document write already running is waited for and announced. At the next load a folder with no document is held as a shot whose findings are "unread" (`src/Stores/firing_reader_store.cpp:94-99`); one left empty by a crash is withdrawn when its session is next ended or continued (SHOT-T19). Visit 1's launch log shows such folders exist in the studio's library (*observed*). | The folder; the media |
| SHOT-S14 | Not recorded | n/a | **Not in LC-SHOT.** A swing hit while the trigger was disarmed: not one frame of it reaches the ring, and no shot exists. **By design**: one shot at a time (the owner, 28 Nov 2026)[^one-at-a-time]; GAP-2 closed as by design. | Nothing |

### 3.2 Transitions

| Id | From → to | Trigger | Owner | Thread | On disk afterwards | What it guarantees today |
|---|---|---|---|---|---|---|
| SHOT-T1 | swing → S0 | A detector's candidate (acoustic, IMU, ball, phone), or the manual button | `ShotController` | GUI (the acoustic candidate is queued from the audio thread) | Nothing | Only while armed: capturing, not busy, no review, and every device's buffer active again since the last resume, the ready rule (`ShotController::armed`)[^one-at-a-time]; only the devices still connected and delivering are waited for (the managers' `deliveringSources`), so one lost mid-session (unplugged, its link dropped) never holds the trigger disarmed, and its own warning says it is lost. Noise also becomes a candidate (GAP-5). |
| SHOT-T2 | swing → S14 | Any candidate while disarmed | `ShotController` | GUI | Nothing | **Dropped**, with a debug-level log line that the default log level leaves out of every build (`src/Gui/shot/shot_controller.cpp:247-250`) (GAP-2; *observed*, visit 1 §4). The golfer is warned before the swing: after a shot the title bar's badge stays up until the trigger arms again, through the analysis, the save, any in-window replay and the wait for every device's buffer (`app.shotController.notReadyAfterShot`); it reads "⊘ Analysing: not ready for the next swing", then "⊘ Not ready for the next swing" once the analysis is done (`src/Gui/shell/PpAnalysingBadge.qml`)[^281s]. Ready is the DETECT cluster's listening dots. After the swing, only a launch monitor's reading tells: SHOT-T18's notice. The swing is not recorded, **by design**: one shot at a time; overlapping capture was built, parked and rejected[^one-at-a-time]. |
| SHOT-T3 | S0 → S1 | The arbiter commits; `shotDetected` → `ShotProcessor::onShotDetected` → `bindShotSession` | `ShotController` → `ShotProcessor` → `Session` | GUI | A 16-byte marker in the ring (the folder and its number come at SHOT-T4) | The session type is read at this instant (DUTIES-SD-1c C1). **The first moment a live shot exists** (#396 step 90): its session is bound now (the open one, or the one `captureSession` starts for it: on demand outside a session, or a session whose folder could not be made at Start), and what it carries from its trigger (club, session type, rig) is read now; the processor holds a use on it until the shot settles, so an ended session is not released under it. Its allocation waits until just after the pause (SHOT-T4; #425), so a slow write cannot make the pause late. A failed allocation is logged, and reported when the save starts ("no swing folder"; SHOT-T6). A device-only shot is allocated at once (SHOT-T18). |
| SHOT-T4 | S1 → S2 | The post-roll timer (`ShotProcessor::onPostRollExpired`) | `ShotProcessor` | GUI | The swing folder, empty, and its number (FILE-SESS-10) | The buffer is paused from here until the shot finishes (GAP-2, GAP-3). Just after the pause and the window's bounds, the shot is allocated (`ShotProcessor::allocateShot` → `Session::addShot`, in the session bound at SHOT-T3, with its trigger's facts); a slow allocation delays only what follows the freeze (#425; the capture rig's T7). The window's bounds are frozen at the planned pause (the trigger + the post-roll, from timestamps), so a late timer (a GUI stall in the post-roll) does not slide the window off the swing; a pause late by more than the buffer's reach past 4 s (about 1 s for a device's own ring, less on a full rig, where the shared timeline index is the shorter) may find the window's head overwritten: the capture check then reports a camera lane's late start, and the log says the pause ran late (#396 step 90). |
| SHOT-T5 | S2 → S3 | The gather ends; workers start | `ShotProcessor` | GUI → global pool | Nothing | The window is read without copying, over a paused buffer. |
| SHOT-T6 | S3 → S4 | The analysis finishes (`ShotProcessor::onAnalysisFinished`) → `startSwingSave`, into the allocation made at the pause; a skip-analysis capture starts it when the gather ends | `ShotProcessor` | GUI; the export on the pool | The media, in the swing folder | The media go into the folder allocated at the pause (SHOT-T4), in the session the shot was hit in, whatever the open session is now (#188). A failed allocation logs "no swing folder", says the save is blocked, and the shot is not saved; a bound session gone since is reported the same way. |
| SHOT-T7 | S4 → S5 | The document write lands → the Shot reports it (`Session::shotDocumentWritten`, private to the Shot) → EVT-01 | `Shot` → `Session` | Write on the pool; the landing on GUI | FILE-SHOT-01 | Nothing is announced before the document is on disk (`src/Gui/shot/shot_processor.h:128-134`). A failed analysis or export still writes what it has (the degraded persist path). A shot whose document is not written (a failed write, or nothing to write) is stated as not saved (`shotOutcome`'s `saved`), and the golfer told "Shot N not saved" (#396 step 91). A launch-monitor reading for it saves it after all: the `Shot` writes its device-only document (`Shot::completeCapture`; its golfer and the golfer's handedness are its Session's athlete's, and its club and session type the ones it carried at its trigger (`ShotTriggerFacts`, kept by the `Shot` from `Session::addShot`), whoever is current and whatever club is chosen when the reading lands, after End too: rig LM6, LM7) and its Session announces EVT-01, which the capture service hears (`ShotProcessor::onShotAnnounced`); a reading that lands after "Shot N not saved" dismisses that notice as it says the shot was saved (#396 step 92; rig LM3, LM4). |
| SHOT-T8 | S5 → S5a → S5 | A late launch-monitor update or phone clip → `Shot::completeCapture` (EVT-22) | `LaunchMonitorController`, `PpcpClipFiler` → `Shot` | GUI | FILE-SHOT-01 rewritten; FILE-SHOT-06 | The launch monitor names the shot by the `ShotRef` the capture service allocated, never by its folder, and writes nothing itself; what the shot carried at its trigger (its golfer, club and session type) is the `Shot`'s, never the app's state when a reading lands (#396 step 92). A reading held for the shot's join (parked) or arriving after it (claimed) reaches its live row at once: the row reads the Shot again on EVT-22 (rig LM1, LM2; #192 does not reproduce). *By reading*: a fuller reading is held while any shot is in the pipeline and written when it goes idle. A carry the per-reading lookup missed is written by End's sweep, which runs on the session type's change (`src/Gui/launchmonitor/launch_monitor_controller.cpp:81-87`). *Observed* separately: no card showed carry live (GAP-8). |
| SHOT-T9 | S5 → S6 → S5 | Re-analyse (asked by the golfer, or by the launch monitor's rescue) → worker → `persistReanalysis` (`src/Gui/shot/reanalysis_controller.cpp:225-266`) | `ReanalysisController`; the `Shot`'s write-back | Worker; the write-back on GUI | FILE-SHOT-01's analysis replaced; capture, streams and review kept | One at a time, never beside a live shot. A trashed folder is not overwritten. EVT-02. The queue is in memory only (GAP-11). A quit stops the swing in flight and drops the queue: the document is untouched, nothing is counted, no signal and no EVT-02 is sent (APP-T9; #294). |
| SHOT-T10 | S5 → S5 | An edit: `rate`, `note` (EVT-25), `setDeclaredClub` (EVT-21), `correctClub` (EVT-04), `setShotIntent` (EVT-07), `correctLabel` (EVT-06) | `Shot` | GUI, or a worker for a label correction, landing on GUI (`src/DomainModel/shot.cpp:154-189`) | FILE-SHOT-02 | The event fires only after the save (`src/DomainModel/shot.cpp:129-144`). A rating and a note send EVT-25 (GU-15, which changed DEC-70; GAP-9 closed by #206). |
| SHOT-T11 | S5 → S8 → S5 | `excludeReading(true/false)` (EVT-05) | `Shot` | GUI | FILE-SHOT-02 | As SHOT-T10. |
| SHOT-T12 | S5 → S10 | Delete: `Session::trashShot` (`src/DomainModel/session.cpp:183-197`; `src/Stores/session_store.cpp:983-1024`) | `Session` | GUI | The swing folder in the trash; FILE-SESS-10 raised | Its number first, then the move; under the session's lock. EVT-03. The number's write is best effort (GAP-10). |
| SHOT-T13 | S5 → S9 → S5 | Its session is archived, then restored (SES-T12, SES-T13) | `Session`; the `Shot`'s archive commands (`Shot::archiveCommands`) | As SES-T12 | FILE-SHOT-10, then the full document again; FILE-SHOT-14 while a restore puts the document back | As SES-T12, SES-T13. Its stub and its review's merge are written only by its own archive commands; when the landing arrives it reads its summary again (the shot-ownership plan's phase 5). |
| SHOT-T14 | S10 → S11 | Purge (SES-T16) | `Housekeeping`; the OS | The Archiving worker | Nothing | As SES-T16. |
| SHOT-T15 | S1–S3 → S12; S3 (analysis done), S4 → S5 | "End anyway" on the toolbar: End itself waits while a shot is being saved (SES-T7; a878282f), so only "End anyway" reaches here. `AppState::endSession` settles the saving shot FIRST, before anything stops (`dropSavingShot` → `ShotProcessor::settleSavingShot`), and only then ends the session (#396 steps 90, 91). Before the analysis is done: `finishNowBlocking`, which waits for the workers, clears the flags their handlers need, and withdraws the allocation if it was made (SHOT-T19; in the post-roll there is none: #425). Once it is done: the export and the document write are finished there and then, with no replay | `AppState` → `ShotProcessor` | GUI (it blocks: for the analysis, which cannot be cancelled, a 2.2 s stall at visit 1; once it is done, for the export and the write) | Before the analysis is done, nothing, and the session is discarded if that was its only shot (DEC-93: a dropped shot counts as nothing recorded). Once it is done, the saved shot (EVT-01), and the session is kept | **The golfer's choice, honoured** (AD-50; GAP-6, closed by a878282f; GAP-19's End half closed by #396 step 91, the owner's ruling[^own28-stopped]). |
| SHOT-T16 | S1–S3 → S12; S4 → S13; "Close anyway": as SHOT-T15 | "Close anyway" (APP-T8; the prompt waits while a session runs or a shot is being saved with none, `AppState::closeNeedsPrompt`, a878282f and #396 step 91; it settles the shot first, as SHOT-T15), or a quit that skips the prompt (APP-T9, an updater's quit): the post-roll is forfeited; the workers are joined, but a document write not yet started never starts | `ShotProcessor` | GUI | "Close anyway": as SHOT-T15. A quit that skips the prompt: from S1, nothing (none allocated yet); from S2–S3, nothing (the allocation withdrawn: SHOT-T19); from S4, the folder and media | **The golfer's choice, honoured**, on "Close anyway" (AD-50). **Dropped** on a quit that skips the prompt (GAP-18, GAP-19); whether Cmd+Q does is GAP-17's open check. |
| SHOT-T17 | S1–S4 → as if undisturbed | Mid-shot: a camera selected or deselected (any change of selection, the impact-role and exposure reconnects, the enabled flag, the session's exclude), a sensor selected or deselected, or Disconnect pressed. In the post-roll and the gather the manager hands the change to `ShotProcessor::afterFreeze`, and it runs, in order, once the window is built; after that `releaseForDeviceChange` stops only a replay, and the deregistered ring stays pinned by the window until the shot settles. (The buffer gone at the pause, `abortToIdle`, is reached only by teardown.) | `CameraManager`, `ImuManager` → `ShotProcessor`; `EventBuffer` | GUI | As an undisturbed shot | **Never dropped** (GAP-7 closed, #396 step 91): the shot's data comes from the buffer, its devices' facts from the freeze[^own28-stopped]. A held change applies silently, within the post-roll (≤ 1.25 s) or the gather's deadline (7.25 s past impact, just past the wrist sensor's own); one held for a shot that "End anyway" or a quit then drops is discarded with it, since End's release of every device follows. |
| SHOT-T19 | S2–S3 → S12 | The allocation withdrawn: a shot dropped after its allocation (SHOT-T4) and before anything of it was written (SHOT-T15, SHOT-T16) → `ShotProcessor::withdrawDroppedShot` → `Session::withdrawShot` → `SessionRepository::withdrawSwing`. At recovery, the same rule for a crash's residue: when a session an earlier run left in progress is ended or continued, its empty swing folders are withdrawn (`SessionStore::withdrawEmptySwings`; never in a session this run has had in progress, and only a folder empty for 10 minutes: another computer recording on the same library may have a shot in flight, its folder empty from its pause to its export) | `ShotProcessor` → `Session` | GUI | The swing folder removed; FILE-SESS-10 kept raised | **Agreed (LC-SHOT, 28 Nov 2026)**[^sa28-withdrawn]. The folder goes only while it is empty, hidden files counted: one that holds anything (media, a document) is kept, and the log says so. Under the session's lock. Its number is never issued again (DEC-91: gaps stay). No event: the shot was never announced, and an announced shot is refused. The `Shot` leaves the collection and is deleted later, as trashShot's. |
| SHOT-T18 | reading → S5 | A launch-monitor reading with no shot waiting becomes a standalone device-only shot (`ShotProcessor::addDeviceOnlyShot` allocates it through `Session::addShot`; its `Shot` writes its document through `Shot::completeCapture`, #396 step 92; DUTIES-SD-1c T9, T10), or is discarded (`LaunchMonitorController::onReadingAvailable`). The reading of a shot the golfer dropped is neither: it is discarded quietly (`ShotPairing::noteShotDropped`; rig LM5) | `LaunchMonitorController` → `Session` → `Shot` | GUI | A swing folder with a device-only document, or nothing | A reading that arrives just before its own shot is committed is discarded (GAP-4). A discarded reading for a ball struck while the shot pipeline was busy posts one warning notice, "A swing was hit while the last one was being analysed, and it wasn't recorded" (`lm.swing.missed`; `src/Gui/launchmonitor/missed_swing_notice.cpp:90-116`)[^281s]. "Struck while busy" is its contact time inside one of the last four busy spans, or, for a reading with no contact time, the pipeline busy as it arrives. Once per device shot; never for a parked, claimed or standalone reading; never during session review. It does show during the automatic Replay after a shot, where capture is live. The reading stays discarded. |

### 3.3 Diagram

```mermaid
stateDiagram-v2
    state "Candidate (SHOT-S0)" as Candidate
    state "Post-roll (SHOT-S1)" as PostRoll
    state "Gathering (SHOT-S2)" as Gathering
    state "Analysing (SHOT-S3)" as Analysing
    state "Saving (SHOT-S4)" as Saving
    state "Saved (SHOT-S5)" as Saved
    state "Saved, late parts pending (SHOT-S5a)" as LatePending
    state "Re-analysing (SHOT-S6)" as Reanalysing
    state "Archived stub (SHOT-S9)" as ArchivedStub
    state "Trashed (SHOT-S10)" as Trashed
    state "Purged (SHOT-S11)" as Purged
    state "Dropped (SHOT-S12)" as Dropped
    state "Media with no document, or not announced (SHOT-S13)" as MediaNoDocument
    state "Not recorded (SHOT-S14)" as NotRecorded
    [*] --> Candidate: swing, armed (SHOT-T1)
    [*] --> NotRecorded: swing, disarmed (SHOT-T2)
    Candidate --> PostRoll: commit, its session bound - first moment it exists (SHOT-T3)
    PostRoll --> Gathering: post-roll ends, addShot (SHOT-T4)
    Gathering --> Analysing: workers start (SHOT-T5)
    Analysing --> Saving: media save starts (SHOT-T6)
    Saving --> Saved: document written, EVT-01 (SHOT-T7)
    Saved --> LatePending: a late part due (SHOT-T8)
    LatePending --> Saved: completeCapture, EVT-22
    Saved --> Saved: edit (SHOT-T10), exclude (SHOT-T11)
    Saved --> Reanalysing: re-analyse (SHOT-T9)
    Reanalysing --> Saved: write-back, EVT-02
    Saved --> ArchivedStub: session archived (SHOT-T13)
    ArchivedStub --> Saved: restored
    Saved --> Trashed: delete, EVT-03 (SHOT-T12)
    Trashed --> Purged: housekeeping / OS (SHOT-T14)
    PostRoll --> Dropped: End anyway / quit, nothing allocated yet (SHOT-T15, SHOT-T16)
    Gathering --> Dropped: End anyway / quit, allocation withdrawn (SHOT-T15, SHOT-T16, SHOT-T19)
    Analysing --> Dropped: End anyway before the analysis is done / quit (SHOT-T15, SHOT-T16)
    Analysing --> Saved: End anyway once the analysis is done, the save finished (SHOT-T15)
    Saving --> Saved: End anyway, the save finished (SHOT-T15)
    Saving --> MediaNoDocument: the document not written / quit (SHOT-T7, SHOT-T16)
    [*] --> Saved: device-only reading (SHOT-T18)
    MediaNoDocument --> [*]
    NotRecorded --> [*]
    Dropped --> [*]
    Purged --> [*]
```

Reviewed or edited (SHOT-S7) and a reading excluded (SHOT-S8) are not states today: they are drawn as Saved returning to Saved.

### 3.4 Activity: a shot, from impact to saved

```mermaid
flowchart TD
    classDef gap stroke-dasharray:5 5
    swing(["A swing"])
    armed{"Trigger armed?"}
    notrec["Not recorded (SHOT-T2), by design: one shot at a time. The badge said 'not ready for the next swing'"]
    missed["A launch monitor read the ball: a notice says the swing wasn't recorded (SHOT-T18)"]
    detect["Detect: an acoustic, IMU, ball or phone candidate, or the button (SHOT-T1) ⚠ GAP-5: noise becomes a candidate too"]:::gap
    corrob{"Corroborated within the 200 ms hold: two detectors agree, or one is sure (DUTIES-SD-1c K3)?"}
    notshot(["Not committed: no chime, nothing kept"])
    postroll["Post-roll: the chime; the session it was hit in bound; then 0.5 to 1.25 s more (SHOT-T3) ⚠ GAP-18: a quit now forfeits the shot (nothing allocated yet)"]:::gap
    gather["Gather: the window frozen, then addShot makes the number and the folder in that session, the deferred sources read (SHOT-T4) ⚠ GAP-2, GAP-3: the buffer is paused until the shot finishes"]:::gap
    analyse["Analyse (SHOT-T5): the Shot exists, its folder still empty. GAP-2: trigger off"]:::gap
    save["Save: the media into the folder allocated at the pause, then the document (SHOT-T6) ⚠ GAP-19: stopped now, it leaves media with no document"]:::gap
    saved(["Saved: the document is on disk, EVT-01 (SHOT-T7)"])
    late{"Late launch-monitor or phone data due?"}
    lm["Late launch-monitor data held in memory until the pipeline is idle, the last carry until End (SHOT-T8) ⚠ GAP-8: carry was not shown live"]:::gap
    phone["A late phone clip filed (SHOT-T8)"]
    complete(["Complete: completeCapture, EVT-22"])
    interrupt{"Cut short before the document is written, by"}
    waitend["End: waits while the shot saves (SES-T7, AD-50, a878282f)"]
    closewait["Close prompt: waits while the shot saves (APP-T8, AD-50, a878282f)"]
    cmdq["Cmd+Q or the app menu's Quit, which may skip the prompt, or an updater's quit (SHOT-T16) ⚠ GAP-17, GAP-18: the shot is dropped"]:::gap
    deselect["Mid-shot, a camera or sensor change, or Disconnect (SHOT-T17): held until the window is built, then the shot carries on from the buffer"]
    chosen(["The golfer's choice: End anyway or Close anyway drops it before its analysis is done, and finishes its save after (AD-50, a878282f, SHOT-T15)"])
    swing --> armed
    armed -->|"no"| notrec
    notrec -->|"a launch-monitor reading arrives"| missed
    armed -->|"yes"| detect
    detect --> corrob
    corrob -->|"no"| notshot
    corrob -->|"yes: committed"| postroll
    postroll --> gather
    gather --> analyse
    analyse --> save
    save --> saved
    saved --> late
    late -->|"no"| complete
    late -->|"launch monitor"| lm
    late -->|"phone"| phone
    lm --> complete
    phone --> complete
    postroll & gather & analyse & save --> interrupt
    interrupt -->|"End (SES-T7)"| waitend
    interrupt -->|"window closed (APP-T8)"| closewait
    interrupt -->|"Cmd+Q or an updater (SHOT-T16)"| cmdq
    interrupt -->|"a device change"| deselect
    deselect --> saved
    waitend -->|"saved"| saved
    waitend -->|"End anyway (SHOT-T15)"| chosen
    closewait -->|"saved"| saved
    closewait -->|"Close anyway (SHOT-T16)"| chosen
```

It shows one shot from the impact to saved, its late launch-monitor and phone data, and each way it can be cut short on the way. A swing that is not recorded is told after it only when a launch monitor read its ball (SHOT-T18).

---

## 4. An athlete

The `Athlete` (`src/DomainModel/athlete.*`) is an aggregate root (OBJ-ATHLETE). It is loaded by `AthleteStore` (`src/Stores/athlete_store.cpp`, the `AthleteRepository` adapter), one instance per `AthleteId`. The golfer reaches it through `AthleteController` (`src/Gui/athlete/athlete_controller.cpp`). LC-ATHLETE rules "active → trashed → purged". The code has more states than that, set out below.

**What it owns on disk** (the athlete's folder, `<library>/<sanitised name>/`):
- `athlete.json`: the record and the bag (FILE-ATH-01). An athlete older than step 2.3 may have no `athlete.json` yet: its record is a settings group until migration M1.
- `tendencies.json` and the `swing_themes*.json` files: derived caches that `AthleteDiagnostics` writes (FILE-ATH-02, FILE-ATH-03).
- `outcome_corrections.jsonl`: the tuning log, append-only, a source fact never deleted with the caches (FILE-ATH-04, OBJ-TUNING-LOG).
- Its session folders (§2).

The session index is not a file: it is built from each session's summary when it is read (OBJ-SESSION-INDEX).

### 4.0 Ruled: LC-ATHLETE

The ruled lifecycle, moved verbatim from the information model's §5.4[^sa25-life]. It is normative; the tables after it describe today.

| Id | Object | States | Commands between them (event) |
|---|---|---|---|
| LC-ATHLETE | `Athlete` | active → trashed → purged | `create` (mints `AthleteId`; no event: OPEN (Q-16)); `editRecord`, `editBag` (EVT-14); `delete`, which moves the whole athlete folder, its sessions included, to the recoverable trash[^dec-79], a trash the app can restore from, and tells the golfer what went where[^gu24]; it is refused while any of the athlete's sessions is being recorded here, and a session left in progress by a crash does not block it once ended[^dec-99][^gu24] (no event: Q-16; the change of 26 Nov 2026 is not built); the purge, by housekeeping[^dec-80]. Today `AthleteController::createAthlete` mints the uuid and `deleteAthlete` removes only the settings group, leaving the folder and its sessions behind (today). |

The row's "today" sentence is out of date: delete now moves the whole folder (the starting audit, §2). Correcting it is offered to the Solution Architect with this page's first commit (DEC-204).

### 4.1 States

| Id | State | What is true | On disk |
|---|---|---|---|
| ATH-S0 | Not created | No record. | Nothing |
| ATH-S1 | Created, set up | A record with a name, handedness, height and the rest of OBJ-ATHLETE-RECORD; a bag of clubs (OBJ-BAG). The club set (men, women, junior) is not stored: it is worked out from sex and date of birth on the day (`src/DomainModel/athlete.cpp:209-212`). | FILE-ATH-01 |
| ATH-S1a | Created, settings only | An athlete from before step 2.3, whose record is still a settings group (`src/Stores/athlete_store.cpp:154`, `:171`). Its folder is derived from its name until M1 writes `athlete.json` (`tools/migrate/migrate_step2.cpp`). | Its sessions; no `athlete.json` |
| ATH-S2 | Active (held) | Loaded and held in memory; its sessions are held through it, one `Session` per id (`src/DomainModel/athlete.cpp:270-286`). | As ATH-S1 |
| ATH-S2a | Current (a view) | The athlete on screen: application state, the settings' "current athlete" key (R-APP-1). Not a state of the `Athlete`. | The settings key |
| ATH-S3 | Recording | One of its sessions is InProgress (`src/DomainModel/athlete.cpp:184-189`). While it is, the athlete cannot be deleted (`src/DomainModel/athlete.cpp:245-251`), and a session left in progress by a crash counts too (GAP-14). Switching away is refused only while a session is running here (`src/Gui/athlete/athlete_controller.cpp:979`), so a crashed session does not block it. | As ATH-S1, with a session InProgress |
| ATH-S4 | Stale, or caught up (region) | Stale: an event at the athlete level (the information model's §7.4) has marked its derived facts out of date. Caught up: the catch-up has re-judged each stale session and written the athlete's caches (APP-T4). | FILE-ATH-02, FILE-ATH-03, as last written |
| ATH-S5 | Read-only | Its record was saved by a newer build: this build reads it and never writes it (`src/Stores/athlete_store.cpp:432-435`). | As saved |
| ATH-S6 | Archived | **No state today.** An athlete is not archived; its sessions are, one by one (SES-T12). | n/a |
| ATH-S7 | Trashed | The whole folder, sessions included, is in the trash (DEC-79). | The OS trash, or FILE-LIB-01 |
| ATH-S8 | Purged | Gone for good: housekeeping's purge of the library's trash, or the OS emptying its own. | Nothing |
| ATH-S9 | The Unassigned owner | The athlete that holds sessions captured with no golfer, and every session folder no golfer holds, found by the library census and held where it is (§5.11; R-UNASSIGNED-1 to 5). Held in memory until its first write, listed only while it holds a session, never edited and never deleted. A session it holds only because no golfer holds it is held for archive, restore, trash and move only, never fired, migrated or caught up; a golfer listed again takes it back (DEC-205). | `(unassigned)/athlete.json` after the first write; nothing while it holds only sessions no golfer holds (its athlete-level files are kept in memory) |

### 4.2 Transitions

| Id | From → to | Trigger | Owner | Thread | On disk afterwards | What it guarantees today |
|---|---|---|---|---|---|---|
| ATH-T1 | S0 → S1 | Create (`AthleteController::createAthlete` → `AthleteStore::create`, `src/Stores/athlete_store.cpp:393-426`) | `AthleteStore` | GUI | The folder, named once from the sanitised name and numbered if taken; `athlete.json` with a new uuid | A name is required. A folder that cannot be made, or a failed write, makes nothing. No domain event (LC-ATHLETE: Q-16, open). |
| ATH-T2 | S1 → S1 | Set up or edit: the record, the bag, a club removed (`src/DomainModel/athlete.cpp:214-236` → `src/Stores/athlete_store.cpp:428-457`) | `Athlete` through `AthleteStore` | GUI | FILE-ATH-01 rewritten | Refused for Unassigned and for a read-only record. `recordChanged`, the interim for EVT-14, fires only after the write (`src/DomainModel/athlete.cpp:161-172`). |
| ATH-T3 | S1 → S1 | Rename: a record edit of the name | `Athlete` | GUI | FILE-ATH-01 | A library athlete's folder never moves: a rename changes the name only (`src/Stores/athlete_store.cpp:449-455`). **A settings-only athlete's folder follows its name** (GAP-27). |
| ATH-T4 | S1/S2 → S2a | Chosen as current (`AthleteController::selectAthlete`, `src/Gui/athlete/athlete_controller.cpp:977-989`); then `AppState::refreshAthlete` (`src/App/app_state.cpp:342-353`) | `AthleteController`; `AppState` | GUI | The settings key | Refused while a session is running (R-APP-1). The selection is dropped, and the new athlete's latest session goes on screen. |
| ATH-T5 | S1 ⇄ S2 | Loaded when first asked for (`src/Stores/athlete_store.cpp:306-314`); its sessions released when unused (`src/DomainModel/athlete.cpp:288-319`) | `AthleteStore`; `Athlete` | GUI | Nothing | One instance per id. A session in use or being recorded is never released. |
| ATH-T6 | S2 ⇄ S3 | One of its sessions starts, resumes or ends (SES-T2, SES-T3, SES-T7) | `Athlete` | GUI | FILE-SESS-01 | One InProgress session per athlete (DEC-78). |
| ATH-T7 | S2 → S2 | A session moved in or out (`Athlete::moveSessionTo` → `Session::moveTo`, `src/DomainModel/athlete.cpp:428-466`; R-UNASSIGNED-4); or a session no golfer held taken back by its golfer, listed again (`AthleteStore::list`, the census's give-back) | `Athlete` (both) | GUI | The session folder renamed into the other athlete's folder; only `session.json`'s athlete id rewritten. A give-back writes nothing | Refused while in progress, archived, locked or read-only, or while a `Shot` of it has a write out (SES-T15). A give-back lets the Unassigned owner's `Session` of it go, as a move does, and announces it the same way. `sessionMovedOut` on one athlete, `sessionMovedIn` on the other, and both mark their index stale. When Unassigned's last session leaves while it is on screen, the app goes to the golfer it went to (R-UNASSIGNED-3). |
| ATH-T8 | S4 stale → caught up | The work-ons scan finds stale sessions; the catch-up takes each in hand, the newest ten first and then the rest, oldest first (`src/App/athlete_catch_up.cpp:83-101`): load, settle, write, release; then the athlete's caches (`src/App/athlete_catch_up.cpp:103-153`, `:409-458`) | `AthleteCatchUp`; `AthleteDiagnostics` | GUI, with the diagnostics lanes | Each session's FILE-SESS-03 and FILE-SESS-05 (and a first club baseline freeze, FILE-SESS-04); then FILE-ATH-02, FILE-ATH-03 | Derived files only, except a club baseline's first freeze or its ruled rewrite (EVT-16). Paused while a session is live, and cancelled when the athlete is switched (`src/App/athlete_catch_up.cpp:220-247`). A failed write is reported, not only logged. |
| ATH-T9 | S2 → S2 | A label corrected on one of its shots (EVT-06), or a shot flagged for tuning (`src/DomainModel/athlete.cpp:541-555`) → the tuning log appended (`src/DomainModel/athlete.cpp:513-570`) | `Athlete` | GUI | FILE-ATH-04, one line, under the folder's lock | A failed append is reported (`writeFailed`). |
| ATH-T10 | S1/S2 → S7 | Delete (`AthleteController::deleteAthlete`, `src/Gui/athlete/athlete_controller.cpp:945-975` → `Athlete::remove`, `src/DomainModel/athlete.cpp:238-253` → `AthleteStore::trash`, `src/Stores/athlete_store.cpp:490-596`) | `Athlete` through `AthleteStore` | GUI | The whole folder in the OS trash (or the library's own); the settings record removed last | Refused while a session is running for it, or while any of its sessions is InProgress (DEC-99 as first ruled; GU-24 changed it on 26 Nov 2026, not built); refused for a read-only record (`src/Stores/athlete_store.cpp:503-509`), and for a folder that holds another athlete's record (J-30 (a), `src/Stores/athlete_store.cpp:528-541`). A folder shared with another athlete is kept, and the golfer is told (J-30). Unassigned is never deleted. No domain event (Q-16). |
| ATH-T11 | S7 → S8 | Purge (SES-T16) | `Housekeeping`; the OS | The Archiving worker | Nothing | As SES-T16. |
| ATH-T12 | S0 → S9 | The Unassigned owner's first write: a capture's Start with no golfer, or a move (`AthleteStore::unassigned`, `src/Stores/athlete_store.cpp:229`); held in memory before it, from the census's holding (`holdUnheld`) | `AthleteStore` | GUI (the census itself on a worker) | `(unassigned)/athlete.json`: its fixed id and the name only | A read never writes it (R-UNASSIGNED-2), the census's holding included. |
| ATH-T13 | S1a → S1 | Migration M1 writes `athlete.json` for a settings-only athlete (`tools/migrate/migrate_step2.cpp`) | the migration tool | its own process | FILE-ATH-01 | A one-off migration (R-PERS-7). |

### 4.3 Diagram

```mermaid
stateDiagram-v2
    state "Created, set up (ATH-S1)" as Created
    state "Created, settings only (ATH-S1a)" as SettingsOnly
    state "Current, a view (ATH-S2a)" as Current
    state "Recording (ATH-S3)" as Recording
    state "Read-only (ATH-S5)" as ReadOnly
    state "Trashed (ATH-S7)" as Trashed
    state "Purged (ATH-S8)" as Purged
    state "The Unassigned owner (ATH-S9)" as Unassigned
    [*] --> Created: create (ATH-T1)
    [*] --> Unassigned: first write, no golfer (ATH-T12)
    SettingsOnly --> Created: migration M1 (ATH-T13)
    Created --> Created: set up, edit, rename (ATH-T2, ATH-T3)
    Created --> Active: loaded (ATH-T5)
    Active --> Created: released (ATH-T5)
    Created --> Current: chosen as current (ATH-T4)
    Active --> Current: chosen as current (ATH-T4)
    Active --> Recording: a session starts (ATH-T6)
    Recording --> Active: the session ends (ATH-T6)
    Active --> Active: session moved in or out (ATH-T7), tuning line (ATH-T9)
    state "Active, held (ATH-S2)" as Active {
        state "Stale (ATH-S4)" as Stale
        state "Caught up (ATH-S4)" as CaughtUp
        [*] --> Stale
        Stale --> CaughtUp: catch-up (ATH-T8)
        CaughtUp --> Stale: an athlete-level event
    }
    Active --> Trashed: delete (ATH-T10)
    Created --> Trashed: delete (ATH-T10)
    Trashed --> Purged: housekeeping / OS (ATH-T11)
    Purged --> [*]
```

`[*]` is Not created (ATH-S0). Read-only (ATH-S5) has no transition: a record is read-only when a newer build saved it. Archived (ATH-S6) is not drawn: it is no state today.

---

## 5. The Rig: devices and calibration records

**What runs today.** The Rig is designed and approved (IM §2.3, OBJ-RIG, LC-RIG, R-RIG-1 to 5; `docs/design/rig_design.md` §4.1–§4.8, approved 24 Nov 2026), and Stage C has built it, item by item (`docs/design/rig_design.md` §10). On `main` at `4021cd49` there are the device and placement keys (`src/Vocabulary/Rig/device_key.h`); the `Rig` class (`src/DomainModel/rig.h`), made at launch; its `RigRepository` and its one store, the only reader and writer of `rig.json` (FILE-APP-07; `src/Stores/rig_store.h`); `app.rig` (`src/Gui/app/rig_presenter.h`); the camera, sensor and learning commands, which the camera manager, the sensor manager, the capture service and `app.rig` call; `RigChanged` (EVT-15) and `RigDeviceLabelChanged` (EVT-24); the calibration sink, through which each worn sensor's live object commits and clears its `CalibrationRecord`; and the `rig` block in each shot's first document (#379). The settings keys the Rig took over are read once, by its store's copy at launch, and written by nothing. Not built: the calibration routines' step machines in C++ (C-11 to C-13, moved out of Stage C to #291), a camera's measured calibration (#74), and the old settings keys' removal (Stage E). So every row below has one column:
- **Today**: what the code does now, with file:line at `4021cd49`. A part of the design the code does not have yet is marked **not built**, with the item that builds it.

The Rig itself has no states (LC-RIG): it is made at launch (`src/Gui/main.cpp:403-406`), lives for the app, and starts empty on a machine with nothing stored. Its lifecycles are a device's and a calibration record's.

### 5.0 Ruled: LC-RIG

The ruled lifecycle, moved verbatim from the information model's §5.4[^sa25-life]. It is normative; the tables after it describe today.

| Id | Object | States | Commands between them (event) |
|---|---|---|---|
| LC-RIG | `Rig` | n/a: no states. Created by the composition root at launch, it lives for the application's lifetime; on a machine with nothing stored it starts empty, with a new `RigId`[^sa24-rig] | Its commands (§2.3) change the rig state, each emitting EVT-15 once, after the save, when the digest changes, or the other facts: an alias or an enabled flag emits EVT-24 (`RigDeviceLabelChanged`) once, after the save, and a learned prior emits nothing[^sa25-add8]. The state loaded at launch, which holds no sensor alignment, is the state in force, and no event is emitted for it. It keeps two invariants: Impact is exclusive, and one claim per role[^sa24-rig]. The class is `Rig` (`src/DomainModel/rig.h`); built by C-4 (creation, load), C-5a.1 (the camera commands, Impact, EVT-15), C-6a.2 (the sensor commands, roles: `claimRole` and `releaseRole`, one EVT-15 when a claim changes the roles and none when it is refused or changes nothing; built, and called by the app from C-6b.1), C-7 (`learnClubLength`), C-7b (the cameras' assumed `extrinsics` records, made again by each command and at the load, where a state the derivation changed is saved once, with no EVT-15; the save ratified by the Solution Architect, 27 Nov 2026, the rulings for Step 10 on #377), C-6b.2 (the calibration sink, `commitCalibration` and `clearCalibration`: each worn sensor's alignment record committed and cleared by its live object, one EVT-15 for each change and none for one that changes nothing, never saved and never loaded[^sa25-add4]) |

### 5.1 States

| Id | State | Today |
|---|---|---|
| RIG-S0 | Device not present | Not found by the camera enumeration (`src/Gui/cameras/camera_manager.cpp:657-693`) or the sensor scan (`src/Gui/imu/imu_manager.cpp:282-290`, `:606`) |
| RIG-S1 | Present, not enabled on this machine | Its "enabled on this machine" flag is off: one of the Rig's other facts, not versioned, kept in `rig.json` (`other.enabledOnThisMachine`; `src/Stores/rig_store.h:37`); a change emits EVT-24 (`RigDeviceLabelChanged`), never EVT-15 (`src/DomainModel/rig.cpp:376-388`; C-5a.1, C-6a). A machine-wide preference that seeds each session's own list (`src/Gui/cameras/camera_manager.cpp:140-148`; `src/Gui/imu/imu_manager.cpp:214-217`). The `camera/excluded` and `imu/excluded` settings lists are read only by the store's copy at launch and written by nothing (`src/Stores/rig_store.h:50-69`); not built: their removal (Stage E) |
| RIG-S2 | Present, enabled, not in use | Listed; not selected for the session |
| RIG-S3 | In use | Selected and streaming (a camera), or connected (a sensor) (`src/Gui/cameras/camera_manager.cpp:482-548`; `src/Gui/imu/imu_manager.cpp:495-573`). Its set-up (a camera's perspective, mirroring, fixed in place and hitting area; a sensor's role) is the rig state, versioned, keyed by `DeviceKey` (a camera) or `PlacementKey` (a sensor), and saved to `rig.json` (`src/Stores/rig_store.h:30-40`; built by C-5b and C-6b.1) |
| RIG-S4 | Link lost | A Witmotion: "Disconnected" or "Error", and no retry after a mid-stream drop (`src/Gui/imu/imu_instance.cpp:1119-1163`); its alignment and its record in the Rig stay (GAP-25). A HackMotion: the library's link-down event (DUTIES-C-6i CL5) invalidates its calibration (`src/Gui/imu/hm_instance.cpp:1068-1124`), which clears its two `deviceHeld` records (`:419`, `:1044-1066`; built by C-6b.2). A camera: its back-end reports an error or stops, and the shot trigger stops waiting for it (`src/Gui/cameras/camera_instance.h:267-269`; e62a670d); what follows is not traced |
| RIG-S5 | Calibration: none | No record of that subject and kind in the rig state. The live object applies nothing, or an alignment from half a run or a stopped or failed one, which is not in force (#417; RIG-S6) |
| RIG-S6 | Calibration: in force | Held on the live sensor object (A, M, the trunk solve) or in the HackMotion device, once a whole calibration run passed for that sensor (#417): a Witmotion arm sensor after arm-down and an accepted T-pose refine with both strap checks within limits, judged per sensor; a trunk sensor after its own stand tall and both turns, judged as a pair (three turn checks read the two sensors together); half a run, or a stopped or failed one, keeps the alignment applied and is not in force; never saved, and never re-applied at launch (`docs/design/rig_design.md` §4.2; LC-RIG: the state loaded at launch holds no sensor alignment). The device object commits a `CalibrationRecord` to the rig state through the sink (subject, kind `sensorAlignment`, method `solved` for a Witmotion and `deviceHeld` on each of a HackMotion's two lanes, parameters, uncertainty "not known", observed time, and a trunk sensor's evidence once its ceremony file is written) (`src/Gui/imu/imu_instance.cpp:1019-1037`; `src/Gui/imu/hm_instance.cpp:1044-1066`; `src/DomainModel/rig.cpp:309-324`; built by C-6b.2). It is in the state and its digest and never saved (`src/DomainModel/rig.cpp:127-136`), and each shot's `rig` block carries it for a sensor whose data the shot holds (RIG-T13). A camera holds only the `assumed` `extrinsics` record its set-up makes (C-7b; `src/DomainModel/rig.cpp:87-118`); not built: a measured one (#74) |
| RIG-S7 | Calibration: superseded | The next record of the same subject and kind replaces the old one in the rig state, a new state (`src/DomainModel/rig.cpp:320`), and the live object's fields are overwritten. The old one lives on in every shot's `rig` block written under it, for a sensor whose data that shot holds (`src/Stores/recording_header.cpp:174-190`; `docs/design/rig_design.md` §7) |
| RIG-S8 | Calibration: cleared | `clearCalibration(subject, kind)` (`src/DomainModel/rig.cpp:326-336`), called by the device object whenever its calibration ends: a new alignment or a clear of A and M (`src/Gui/imu/imu_instance.cpp:894-906`, `:1019-1027`), its teardown (`:438-444`), a HackMotion leaving CALIBRATED (`src/Gui/imu/hm_instance.cpp:1044-1066`) (#417: an alignment applied by half a run holds no record); the older `calibrated` flag clears nothing in the Rig (R-RIG-3; `src/Gui/imu/imu_instance.cpp:745-753`; built by C-6b.2)[^sa25-add4]. So each clear path still clears a different half (DUTIES-C-6i CL1–CL8; GAP-25). The Zero of GAP-29 is removed[^c5zero] |
| RIG-S9 | Calibration: ended with the run | A worn sensor's calibration dies with its object, at a deselect or a quit (CL7). Its record is never saved to `rig.json` and never re-applied at launch (`src/DomainModel/rig.cpp:127-136`, `:234-241`; `docs/design/rig_design.md` §4.2; LC-RIG): a deselect's teardown clears it (`src/Gui/imu/imu_instance.cpp:438-444`; `src/Gui/imu/hm_instance.cpp:766-775`), and at a quit the manager detaches the sink first, so it ends with the run (`src/Gui/imu/imu_manager.cpp:155-159`) |

### 5.2 Transitions

| Id | From → to | Trigger | Owner | Thread | On disk afterwards | Today |
|---|---|---|---|---|---|---|
| RIG-T1 | S0 → S1/S2 | A camera enumerated, or a sensor found by the scan | `CameraManager`; `ImuManager` and the device enumerator | GUI; the scan's own thread (NOTES-SE-6a Q10) | Nothing | The device is named by its `DeviceKey` (C-1), and the Rig's enabled flag marks it (`src/Gui/cameras/camera_manager.cpp:681`; `src/Gui/imu/imu_manager.cpp:214-217`) |
| RIG-T2 | S1 ⇄ S2 | Enabled or disabled on this machine | `Rig::setEnabledOnThisMachine` (through `app.rig`, and the camera and sensor links) | GUI | `rig.json` (FILE-APP-07), written by the Rig's store; the settings lists are written by nothing | Saved, no new state, then EVT-24 (`rigDeviceLabelChanged`), never EVT-15 (`src/DomainModel/rig.cpp:376-388`; C-5a.1, C-6a); each manager applies it to the session's list (`src/Gui/cameras/camera_manager.cpp:207-239`; `src/Gui/imu/imu_manager.cpp:236-271`) |
| RIG-T3 | S2 ⇄ S3 | Selected for the session, connected; or deselected, Disconnect, End's release (`src/Gui/cameras/camera_manager.cpp:482-548`; `src/Gui/imu/imu_manager.cpp:495-573`) | `CameraManager`; `ImuManager` | GUI; each device's own thread | Nothing | A change of selection while a shot is in its post-roll or gather is held, and runs after the freeze; a shot being analysed or saved is not touched, and only a replay is stopped (#396 step 91; `src/Gui/cameras/camera_manager.cpp:485-504`; `src/Gui/imu/imu_manager.cpp:503-531`; GAP-7 closed). A sensor's deselect ends its calibration and clears its record (CL7; RIG-T11) |
| RIG-T4 | S3 → S3 | Configured: a perspective assigned (Impact is exclusive), mirrored, fixed in place, a hitting area; a sensor's role claimed (one claim per role) | A camera: the Rig's camera commands, asked by `CameraManager` (through `RigCameraCommands`) and by QML through `app.rig`, since C-5b. A sensor's role: the Rig's `claimRole` and `releaseRole`, asked by `ImuManager` (through `RigSensorCommands`; QML through `imuManager.setRoleForDevice`), since C-6b.1 | GUI | `rig.json` (FILE-APP-07); the settings keys are written by nothing since C-5b (a camera) and C-6b.1 (a sensor) | The Rig's commands, its two invariants (Impact exclusive, `src/DomainModel/rig.cpp:245-254`; one claim per role, by today's rule, `:282-307`), one atomic save, then EVT-15 with the new `RigRef` (`:225-243`). A failed save is logged, and the command still stands; the Rig remembers the change is unsaved and tries the save again at the next command and at quit (`Rig::saveIfUnsaved`, called by the composition root once the event loop has returned, whatever route the quit took), with no notice the golfer sees[^sa27-p4]; a file the build must not write is never tried again (proposed, for the Solution Architect: the implementer's call in C-5b, since its refusal is not a failure) (`src/DomainModel/rig.cpp:211-223`; `src/Gui/main.cpp:2299`; built for the cameras by C-5b, and for the sensors by C-6b.1) |
| RIG-T5 | S3 → S4 | Link lost | the device object | its I/O thread, landing on GUI | Nothing | Witmotion: calibration kept on the object and its record kept in the Rig, no retry (`src/Gui/imu/imu_instance.cpp:1119-1163`; GAP-25). HackMotion: calibration invalidated (CL5), and the loss clears its two records (`src/Gui/imu/hm_instance.cpp:419`, `:1068-1124`; built by C-6b.2)[^sa25-add4]. Not built: GU-17's clear on a link loss, with the golfer told |
| RIG-T6 | S4 → S3 | Connected again | the device object | as RIG-T5 | Nothing | Witmotion: only by a deselect and a select (only the sensor manager's select starts a connection, `src/Gui/imu/imu_manager.cpp:539`), which clears its calibration and its record (NC1, CL7). HackMotion: "reconnect is not resume": calibrate again |
| RIG-T7 | S5 → S6 | Calibrated: a whole arm run passes for the sensor (its refine after arm-down, both strap checks within limits), or the trunk routine confirms a stand tall after both turns passed (`ImuInstance::confirmTrunkCalibration`); a HackMotion reports CALIBRATED (#417) | the routine (QML) → `ImuInstance`; `HmInstance` | GUI | The trunk ceremony file, written by its session (FILE-SESS-11); after a good write the record it solved points at it (`Rig::attachEvidence`: in place, no new rig state, no event; `src/DomainModel/rig.cpp:338-354`, `src/App/trunk_ceremony_hand_over.cpp:127-143`) | In force on the object, and the device object commits its record through the sink: a record in the rig state, EVT-15, nothing saved (`src/Gui/imu/imu_instance.cpp:1003-1037`; `src/Gui/imu/hm_instance.cpp:1044-1066`; `src/DomainModel/rig.cpp:309-324`; built by C-6b.2). Not built: the routines' step machines in C++, which would return the record for an adapter to commit (R-RIG-4; C-11 to C-13, moved out of Stage C to #291); the routines stay in QML, and the device object is the sink's only caller[^sa25-add4] |
| RIG-T8 | S6 → S7 | Calibrated again | as RIG-T7 | GUI | as RIG-T7 | Overwritten in place on the object; the new record replaces the old one in the rig state (a new state, EVT-15; `src/DomainModel/rig.cpp:320`), and the old one stays in each shot's `rig` block written under it (RIG-T13) |
| RIG-T9 | S6 → S8 | Cleared: a routine's reset, a role released or moved | `ImuInstance`; the routines; `ImuManager` | GUI | Nothing | A routine's reset clears the record through the device object's own clear (`src/Gui/imu/imu_instance.cpp:894-906`; built by C-6b.2). A role released or moved ends nothing: the alignment is still applied, so the record stays and names the role it was solved for (`src/DomainModel/rig.cpp:152-174`); whether a move should clear it is for after Stage C[^sa25-add4]. So each path clears a different half: a role move keeps the alignment (GAP-25). "Zero orientation", which cleared only the older half (GAP-29), is removed[^c5zero]. Not built: GU-17's clear on a move, with the golfer told |
| RIG-T10 | S6 → S5 | A HackMotion leaves CALIBRATED without its "invalidated" signal (`src/Gui/imu/hm_instance.cpp:400-409`) | `HmInstance` | GUI | Nothing | The device object's one before-and-after compare clears both lanes' `deviceHeld` records (`src/Gui/imu/hm_instance.cpp:419`, `:1044-1066`; built by C-6b.2)[^sa25-add4]; GAP-30's missing signal is unchanged. Not built: GU-27's "the golfer is told" |
| RIG-T11 | S6 → S9 | A quit, or a sensor's deselect | the device object | GUI | Nothing | Gone with the object. A deselect's teardown clears the record (`src/Gui/imu/imu_instance.cpp:438-444`; `src/Gui/imu/hm_instance.cpp:766-775`; built by C-6b.2); at a quit the sink is detached first (`src/Gui/imu/imu_manager.cpp:155-159`) and the record ends with the run, never saved (`docs/design/rig_design.md` §4.2)[^sa25-add4] |
| RIG-T12 | (the Rig) | Launch | the composition root | GUI | `rig.json` (FILE-APP-07), saved once when the `RigId` is new, a settings group was copied, or the assumed records changed; otherwise nothing | The Rig is built (`src/Gui/main.cpp:403-406`), and loaded from `rig.json` or started empty with a new `RigId` (`src/DomainModel/rig.cpp:187-209`); each settings group is copied once and marked taken, and copied again only when an older build changed it (`src/Stores/rig_store.h:50-69`; C-4, C-5a, C-6a, C-7); the cameras' assumed `extrinsics` records are made again from the set-up as loaded, and a state that changes by it is saved once, with no event (C-7b; ratified by the Solution Architect, 27 Nov 2026, the rulings for Step 10 on #377) |
| RIG-T13 | (each shot) | A shot is captured | the capture service | GUI, then the document writer | FILE-SHOT-01, with its `rig` block | The rig state is read once, at the freeze (at the trigger, for a phone-only or device-only shot) (`src/Gui/shot/shot_processor.cpp:327`, `:1348-1350`), and the shot's first document carries it as the `rig` block: a projection of the rig state (OBJ-RIG), narrowed to the cameras and sensor placements whose data the shot holds, the calibration records included (`src/Stores/recording_header.cpp:168-169`, `:174-216`; #379, C-8). It is read back as recorded, never from the current Rig, and is not an analysis input (`src/Stores/recording_loader.cpp:380-387`; R-RIG-2, R-RIG-5); nothing else reads it yet. Each stream's set-up is still kept in the Recording too (IM §2.3) |

### 5.3 Diagram

```mermaid
stateDiagram-v2
    state "A device" as Device {
        state "Not present (RIG-S0)" as NotPresent
        state "Present, not enabled here (RIG-S1)" as Disabled
        state "Present, enabled, not in use (RIG-S2)" as Enabled
        state "In use (RIG-S3)" as InUse
        state "Link lost (RIG-S4)" as LinkLost
        [*] --> NotPresent
        NotPresent --> Disabled: found, not enabled here (RIG-T1)
        NotPresent --> Enabled: found (RIG-T1)
        Disabled --> Enabled: enabled (RIG-T2)
        Enabled --> Disabled: disabled (RIG-T2)
        Enabled --> InUse: selected, connected (RIG-T3)
        InUse --> Enabled: deselected, Disconnect, End (RIG-T3)
        InUse --> InUse: configured (RIG-T4)
        InUse --> LinkLost: link lost (RIG-T5)
        LinkLost --> InUse: connected again (RIG-T6)
    }
    state "A calibration (per subject and kind)" as Calib {
        state "None (RIG-S5)" as None
        state "In force (RIG-S6)" as InForce
        state "Superseded (RIG-S7)" as Superseded
        state "Cleared (RIG-S8)" as Cleared
        state "Ended with the run (RIG-S9)" as EndedWithRun
        [*] --> None
        None --> InForce: calibrated (RIG-T7)
        InForce --> Superseded: calibrated again (RIG-T8)
        InForce --> Cleared: cleared (RIG-T9)
        InForce --> None: HackMotion drops out (RIG-T10)
        InForce --> EndedWithRun: quit / deselect (RIG-T11)
    }
```

The Rig's own creation at launch (RIG-T12) and each shot's copy of its set-up (RIG-T13) are not drawn: neither changes a device's or a calibration's state.

### 5.4 Devices today, by kind

| Id | Device | Connect | Configure | Calibrate | Link loss | What persists today | Rig design |
|---|---|---|---|---|---|---|---|
| DEV-1 | Cameras | Selected in set-up or Settings; capture starts with the session (`src/App/app_state.cpp:204`) | Perspective, mirrored, fixed in place and the hitting-area box, in settings (DUTIES-C-5i) | None in the app yet: "fixed cameras are square" and the down-the-line yaw σ are assumptions in code | **Not traced** (no loss handler found in `camera_instance.h` by search). Any change of selection mid-shot drops the shot (GAP-7) | Settings (`camera/` keys, SET-09) | §4.1, §4.6, §4.7, §4.10 |
| DEV-2 | Witmotion sensors | BLE scan and connect; a retry timer with backoff for a failed connect (`src/Gui/imu/imu_instance.cpp:275-279`) | Role (pelvis, thorax, forearm) and the output rate; roles in settings | The trunk and arm routines; the result lives on the live sensor object, held for the run of the app and never saved (`docs/design/rig_design.md` §4.2) | **A mid-stream drop starts no retry**; the calibration stays on the object (`src/Gui/imu/imu_instance.cpp:1111-1117`; DUTIES-C-6i NC1). The way back is to deselect and select again, which clears it (CL7) (GAP-25) | Roles and enablement in settings; the trunk ceremony with its session (FILE-SESS-11) | §4.1, §4.8 (R-RIG-3, R-RIG-4) |
| DEV-3 | HackMotion wG3 | BLE through the wrist library | Role (lead forearm) | The device runs it; the app reads its state | Link down → calibration invalidated (DUTIES-C-6i CL5): "reconnect is not resume" | The device's own state; nothing in the app | §4.8 |
| DEV-4 | Launch monitor | Polls a file (Premier, FSX) or listens (GSPro), set in Settings | Kind, path, port | None | Not traced | Each reading in its shot's document; late data held in memory first (GAP-8) | out of Stage C's scope |
| DEV-5 | Phones | Paired over the phone link (PPCP) | n/a | n/a | The phone declares the link lost after 3 missed heartbeats; a GUI stall can cause this (*observed*, visit 1's log: "host tick stalled 1366 ms") | The pairing bytes; clips in the swing folder (FILE-SHOT-06) | Stage F (#272) |
| DEV-6 | Microphone (acoustic trigger) | Opened with the app; a Mac permission prompt the first time | Sensitivity, in settings | None | Not traced | Settings | n/a |

**What persists across a launch, and what does not.**
- A camera's set-up and a sensor's role persist: in settings today, and in FILE-APP-07 once Stage C builds it.
- A worn sensor's calibration does not, by design (`docs/design/rig_design.md` §4.2; LC-RIG).
- A trunk ceremony's file persists with its session. Before then it is kept until a write into that session succeeds, and each failed write is said to the golfer. If its session ends with it unwritten, it is lost, logged and said; if the app quits with it unwritten, it is lost and logged (GAP-26, fixed by C-14).

---

## 6. The guarantees (proposed, unless a row says it is ruled)

Every row is a proposal, in plain words, unless it says it is ruled. Each names the role it is proposed to: the Product Owner for what the golfer sees and does, the Solution Architect for the domain objects, their lifecycles and their rules, and the Coaching Lead as well for GU-21. A row that would change a standing ruling says **"changes DEC-n"** or **"changes LC-SHOT"**: if adopted, it is an information-model change, and it is never stated as fact. "Today" is **holds** (by reading, with the place) or the starting audit's gaps that break it ("gap n" is the audit's GAP-n). A ruled guarantee moves into its object's section, or becomes a product control.

**The rule above the table.** A guarantee that holds today only because a path cannot be reached is still written down (proposed, for the Product Owner, as a review practice for `guidance/lessons.md`, not a guarantee). It is stated explicitly, with the path it depends on. Then a later change that opens the path breaks a written guarantee, which a review can catch, rather than breaking it silently. GU-12 is the case that showed it[^283].

**"Anyway" is a choice, not a loss.** "End anyway" and "Close anyway" are deliberate drops the Product Owner has ruled[^ad50]. In GU-2, GU-3, GU-5, GU-6, GU-7 and GU-10, the promise is that nothing drops a shot that is still being saved *silently*. A drop the golfer chose is not a breach.

| Id | Proposed to | The guarantee | Today |
|---|---|---|---|
| GU-1 | Product Owner | A swing the golfer hits while the app shows it is capturing is recorded in full, or the golfer is told at once that it was not. | gap 2, gap 3 |
| GU-2 | Product Owner | Once the app has accepted a movement as a swing (the chime has played), the shot is saved, or the golfer is told it was not and why. Only the golfer's "End anyway" or "Close anyway" drops it without a save. | holds for End and the close prompt, with or without a session (a878282f; #396 step 91; gap 6 closed), and for a device change (gap 7 closed, #396 step 91); gap 18 and gap 19 remain for a quit that skips the prompt and a crash |
| GU-3 | Solution Architect: **adopted; changes LC-SHOT**[^gu3] | An accepted shot is never lost without a trace: it is saved, or recorded as lost, with why. Allocating the shot at the trigger is not enough by itself: it is the work for Stage D's SD-8d, beside a teardown that finishes or records the shot (the starting audit, GAP-1). A shot the golfer drops with "End anyway" or "Close anyway" needs no record beyond the prompt they answered. | gap 1: the allocation half done (#396 step 90, #425: the shot's session bound at its trigger, the shot allocated at its pause; a drop before its media gives the allocation back); the teardown half settled by the owner's ruling (#396 step 91: End and Close honour the golfer's choice, a device change never drops a shot, a document not written is told; a crash promises nothing) |
| GU-4 | Solution Architect: **adopted; changes DEC-175**[^gu4] | A saved shot is removed only by the golfer's delete (of the shot, its session or its athlete), and a delete can be undone until housekeeping purges it, even if the OS would empty its own trash first. Today's rules stand beside it: the archive with SET-14 off drops raw frames for good, with a warning (DEC-137), and only housekeeping purges (IM §5.4). | holds for the app's own commands (`src/DomainModel/session.cpp:183-197`); gap 10 (the app uses the OS trash first, as DEC-175 kept it until 26 Nov 2026, so the OS may empty it first) |
| GU-5 | Product Owner | End drops a shot still being saved only when the golfer chooses "End anyway". Otherwise it waits for the shot to be saved, then ends.[^ad50] | holds (a878282f; `src/Gui/session/PpSessionToolbar.qml:396-469`; gap 6 closed) |
| GU-6 | Solution Architect: **adopted; changes DEC-93**[^gu6] | A session is discarded as empty only when nothing was recorded in it (no shot saved, no calibration, no golfer input), and the golfer is told it was discarded. A shot dropped by "End anyway" or "Close anyway" counts as nothing recorded, as AD-50 does (a878282f)[^ad50]. A session started on demand is never discarded (today's rule). | gap 12; gap 13 closed (a878282f) |
| GU-7 | Product Owner | Every way of quitting goes through the same prompt: the window's ✕, the header's ✕, Cmd+Q, the app menu's Quit, and an updater's quit (WinSparkle's, and the Linux relaunch). No quit drops a shot still being saved silently: it waits, or the golfer chooses "Close anyway".[^ad50] A crash, a kill or a forced OS shutdown is outside this. | holds for the window's ✕ and the header's ✕ (a878282f; `src/Gui/shell/Main.qml:171-226`; gap 13 closed): the prompt waits for a shot being saved, its post-roll included, or the golfer chooses "Close anyway"; gap 17 (Cmd+Q and the app menu's Quit, untouched), gap 18 and gap 19 (the quits that skip the prompt: Cmd+Q, an updater's quit) |
| GU-8 | Product Owner | Everything a device reports for a shot (a launch-monitor reading, its later club data and carry, a phone clip) is written to that shot within a few seconds of the report reaching the app (the number is the Product Owner's), whatever the shot's timing, and is never held until End. Premier itself sends club data only with the next shot, which no app can beat. | gap 4, gap 8 |
| GU-9 | Solution Architect | A session left running by a crash can be ended by the golfer, without starting a new one. It is ended only once the app has checked that it is not being recorded on another computer: the app never ends a session that is live elsewhere. Once ended, it can be moved, archived or deleted as any ended session (P3 is unchanged). | gap 14 |
| GU-10 | Product Owner | Once the golfer has made the last choice the quit asks for (GU-7), the app is gone within 5 s and never leaves a process with no window; the quit tests (SE-1b's quit pins) are its check[^gu10]. If work is in flight (a re-analysis, an export), the quit prompt names it, and work that cannot finish safely is stopped and the golfer told. | holds, since #294's fix (7411b396), for a re-analysis that reuses its recorded pose: it is stopped at quit and nothing is written, gone in 0.4–1.7 s (pinned, APP-T9; the golfer is not told, GU-16). By reading, a re-analysis that runs pose again (its ball and face-on shaft stages cannot be stopped part-way) or is itself loading the pose model can outlast the stop's 4 s budget, and then waits as before the fix (gap 20 and gap 21 for that case, named on #294); gap 20 (an export, not pinned), gap 21 (the device paths, which cannot be reached headless; for a re-analysis it was *observed* before the fix and is caught by the quit pins since c88a6491). Every pinned start-up and warm-up point is gone in 0.1–0.3 s (SE-1b, 7590c7a4); no hang was seen at visit 1 |
| GU-11 | Product Owner | An update installs only when none of these is happening: a live session, a shot being saved, a re-analysis, an export, or the catch-up's writes. It never installs part-way through End. | gap 22, gap 23; holds for a running session (`src/Update/win_sparkle_update.cpp:75-78`; `src/Update/update_controller.cpp:156-157`) |
| GU-12 | Product Owner | Every start path lands in Capture, whatever was on screen before: starting a session (the set-up screen, the toolbar's Capture before Start, continuing today's session), the toolbar's Capture after a Stop, and Home's Start or Practise while a session runs.[^283] | holds (8f33e190, #283; `src/App/app_state.cpp:189-229`; gap 15 closed) |
| GU-13 | Solution Architect | Capture, End, the close prompt and the updaters all use one fact for "a session is live" and one fact for "a shot is being saved".[^saving] The session type (`activeSessionType`) is not that fact: under DEC-202 the type steers nothing. | gap 16 |
| GU-14 | Solution Architect | A trashed shot's number is never given to another shot (DEC-91, as ruled[^dec-91]). The only new part is that the record of the number is not best effort. | gap 10 (its record is best effort); holds otherwise (`src/Stores/session_store.cpp:983-1024`) |
| GU-15 | Solution Architect: **adopted; changes DEC-70**[^gu15] | An edit to a saved shot is on disk before the app shows it as made, and every view of that shot then shows it: a rating and a note would gain an event. | holds: every edit sends its event after the save (`src/DomainModel/shot.cpp:129-144`), a rating and a note EVT-25 (gap 9 closed by #206; `shot_commands_test` C35) |
| GU-16 | Product Owner: **not now, after the programme** (#308)[^gu16] | A re-analysis the golfer asked for either finishes, or the golfer is told it did not, a quit included (GU-10). | gap 11 |
| GU-17 | Solution Architect: **adopted; changes the Rig design §4.2 (PR-35); a new R-RIG rule (C11)**; with the Product Owner for "the golfer is told"[^gu17] | A sensor's calibration is cleared whenever its link is lost, it is linked again, or it is moved to another body segment, and the golfer is told. | gap 25 |
| GU-18 | Product Owner: **adopted** (26 Nov 2026; built by C-14, #380, which fixed #265) | A calibration's evidence (the trunk ceremony) is written with its session, or the golfer is told it was not. | holds since C-14 (#380), by test (`ceremony_store_test`), not yet seen at a visit: a failed write is said as a swing that cannot be saved is (the notice `calibration.trunk.not-saved`); a recording its session never took (no session started) is logged only, as ruled |
| GU-19 | Product Owner | No step of the lifecycle (launch, Start, saving a shot, End) freezes the screen for longer than the app's own stall warning allows (the `[UiStall]` log's threshold; the number is the Product Owner's). | gap 24 |
| GU-20 | Solution Architect | As ruled (IM §5.4; R-PERS-8): an archive removes a shot's video and raw data only after every copy is checked, and a restore keeps every edit made while the session was archived. | holds by the information model's account; not re-read in code |
| GU-21 | Product Owner and Coaching Lead | A sound or movement the app judges is not a swing does not chime and is not saved. One it is unsure of is saved and marked, never hidden. A detection-quality guarantee rather than a lifecycle one; it fits with GU-2, because the chime is the line. | gap 5 |
| GU-22 | Solution Architect | As ruled (R-UNASSIGNED-4): moving a session to another golfer keeps its id and every fact in it, and is refused while it is in progress or while any of its shots is still being saved. | holds: the move goes only through `Session::moveTo` (`src/DomainModel/session.cpp:56-70`), and only `session.json`'s athlete id changes, every swing document and media byte-identical (`shot_commands_test` C34; the shot-ownership plan's phase 5); known edge cases #204, #205 |
| GU-23 | Solution Architect | Renaming an athlete changes only the name: every session stays with them. | holds for a library athlete (`src/Stores/athlete_store.cpp:449-455`); gap 27 |
| GU-24 | Product Owner and Solution Architect: **adopted; changes DEC-99 and DEC-175**[^gu24] | Deleting an athlete is refused while any of their sessions is being recorded here; a session left in progress by a crash does not block it once ended (GU-9). Otherwise it takes every session with them to a trash the app can restore from, and tells the golfer what went where. | holds for the refusal while a session runs (`src/DomainModel/athlete.cpp:245-251`) and for a shared folder's notice (`src/Gui/athlete/athlete_controller.cpp:945-975`); gap 28; gap 14 (the code also refuses for a crashed session, as DEC-99 did until 26 Nov 2026) |
| GU-25 | Product Owner | The athlete on screen changes only when no session is being recorded. | holds (`src/Gui/athlete/athlete_controller.cpp:977-983`; R-APP-1) |
| GU-26 | Solution Architect | The catch-up writes only derived files, and a club baseline only as ruled (a first freeze, or the EVT-16 rewrite). It never writes a golfer's input or a shot's recording, and it gives way to a live session. | holds by reading (`src/App/athlete_catch_up.cpp:220-247`; the header's contract) |
| GU-27 | Solution Architect: **adopted; changes the Rig design §4.2 (PR-35); a new R-RIG rule (C11)**; with the Product Owner for "the golfer is told"[^gu27] | The calibration shown as in force is always the one the sensor applies. Anything that makes a calibration invalid (the device dropping out of calibrated, a link loss)[^c5zero] clears it, and the golfer is told. | gap 29, gap 30 |
| GU-28 | Solution Architect | Every shot records the set-up and the calibration records it was captured with. A past shot's rig is read from the shot, never from the current Rig (R-RIG-2). | designed (Stage C, C-8), not built; today each stream's set-up is kept in the Recording (IM §2.3) |
| GU-29 | Solution Architect | As ruled (LC-RIG, EVT-15): every change to the rig state (the versioned set-up) is saved, and announced once when it changes the digest (EVT-15). The Rig's other facts (an alias, the enabled flag, a learned prior) are saved with no EVT-15; an alias or an enabled flag emits EVT-24 (`RigDeviceLabelChanged`) instead[^sa25-add8]. A failed save never refuses the golfer's change (IM §2.3, "Thread and failure"). | holds: built by C-4 and C-5a.1 (`src/DomainModel/rig.cpp`: EVT-15 at `:242`, EVT-24 at `:373` and `:387`); a failed save is remembered and tried again at the next command and at quit (RIG-T4) |

## 7. Changing this page

- **Who decides.** This page is the Solution Architect's. A change to a ruled lifecycle (§2.0, §3.0, §4.0, §5.0, and LC-APP once it is ruled) is an information-model change (C8, the information model's §1.2), approved before it is built.
- **What makes a change.** A change of the information model of kind C1 (a new object or owner) or C3 (a new persisted file or field family) names the object's section here, or adds one in the same commit (§1.2)[^sa25-life]. Control AD-51 (`governance/controls/plan.md`) applies the same rule to every plan.
- **The "today" tables** describe the code, with file:line. A commit that changes a transition updates its row in the same commit, or says why not (proposed, for the Solution Architect). They are re-checked at each audit.
- **Audits.** The starting audit is [`lifecycle_audit_25nov`](../../docs/implementation/lifecycle_audit_25nov.md) (pinned to `15d41578`). A later audit is a new, dated record; this page links the latest.
- **Compliance.** A review of the plan (AD-51). An automated check, specified but not built: every persisted object of the information model (each OBJ-* whose row names a FILE-* or a SET-*) has a section here, or a written exemption under the scope rule. It is on the compliance gap list, which is not yet tracked in `governance/`; a tracked home for that list is proposed, for the Product Owner.

## 8. Change log

| Version | Date | Change | Approved |
|---|---|---|---|
| 1.0 | 25 Nov 2026 | Created as its own artefact (DEC-204): the owner's front matter and the scope rule; LC-ATHLETE, LC-SESSION, LC-SHOT and LC-RIG moved word for word from the information model's §5.4 (§2.0–§5.0); today's tables for the application, a session, a shot, an athlete and the Rig; LC-APP and the guarantees, proposed; the starting audit linked | Solution Architect, 25 Nov 2026[^sa25-life] |
| 1.1 (proposed) | 25 Nov 2026 | Activity diagrams added for the application, a session and a shot (§1.4, §2.4, §3.4), with one legend for every diagram; the five state diagrams checked against their state and transition tables, each state labelled with its id, and the missing states and transition ids added (SHOT-S5a, ATH-S2a, ATH-S5, ATH-T4; SES-T3 on every edge it covers; SHOT-T16 and SHOT-T17 spelled out), with a line under each saying what is not drawn and why | Proposed, for the Solution Architect |
| 1.2 | 25 Nov 2026 | #283 landed: SES-T2 enters Capture after the open, its row and the session's activity diagram no longer mark GAP-15 pending, and GU-12 covers every start path (the toolbar's re-arm after a Stop and Home's Start or Practise while a session runs, as well as a session's start) | Solution Architect, 25 Nov 2026[^sa25-start-paths] |
| 1.3 | 25 Nov 2026 | The End and quit waits (a878282f, AD-50) and the start paths (8f33e190, #283) landed; facts updated, no ruling changed. APP-S4, APP-T8, SES-S3, SES-T2, SES-T5, SES-T7, SES-T8, §3's spine, SHOT-S12, SHOT-T15, SHOT-T16, the application's, the session's and the shot's diagrams, GU-2, GU-5, GU-6, GU-7, GU-12 and the AD-50 and `shotSaving` notes now say what holds, citing the commit; GAP-6, GAP-13 and GAP-15 are closed. The #281 stopgap (SHOT-T2, GAP-2) is not landed and is unchanged | Proposed, for the Solution Architect |
| 1.4 | 25 Nov 2026 | #281's stopgap landed: SHOT-T2 (the badge says "not ready for the next swing" while the trigger is disarmed), SHOT-T18 (the missed-swing notice on a discarded reading), and the notice in the shot's activity diagram (§3.4). GAP-2 stays open: the swing is still not recorded | §7's update of the "today" rows in the change's own commit; the look and the notice's timing approved by the Design Lead and the Product Owner, 25 Nov 2026[^281s] |
| 1.5 | 25 Nov 2026 | SE-1b's quit pins landed (7590c7a4): APP-T3, APP-T9, APP-T11 and GU-10's "Today" carry what they observed (every start-up and warm-up point exits clean; a quit during a re-analysis waits for it with no window, #294). No ruling changed; GAP-20 and GAP-21 stay open | §7's update of the "today" rows in the change's own commit |
| 1.6 | 26 Nov 2026 | The quit pins catch work that runs on after the application object has gone (c88a6491): APP-T11 and GU-10's "Today" say GAP-21 is *observed* for a re-analysis (#294), and that the pins fail on it. No ruling changed; GAP-21 stays open | §7's update of the "today" rows in the change's own commit |
| 1.7 | 26 Nov 2026 | Three guarantees ruled. GU-3 is adopted (an accepted shot is never lost without a trace); LC-SHOT's §3.0 row is unchanged until its wording is approved. GU-10's "a few seconds" is 5 s, checked by the quit tests. GU-16 is not now: after the programme, #308. §6's heading and opening, and "How to read it", allow for ruled rows. No "today" row changed | the Product Owner and the Solution Architect, 26 Nov 2026[^gu3][^gu10][^gu16] |
| 1.8 | 26 Nov 2026 | #294's fix (7411b396): a quit during a re-analysis stops it and writes nothing. APP-T9, APP-T10, APP-T11, SHOT-S6, SHOT-T9, GU-10's "Today" and the application's diagram say what holds; GAP-20 and GAP-21 close for a re-analysis that reuses its recorded pose (pinned); they stay open for an export, the device paths, and, by reading, a re-analysis that runs pose again or loads the pose model, which can outlast the stop's budget. No state or transition added: a stop leaves SHOT-S6 with the document untouched, nothing counted and no signal | §7's update of the "today" rows in the change's own commit; the fix, (a1), the Product Owner and the Solution Architect, 26 Nov 2026[^gu10] |
| 1.9 | 26 Nov 2026 | Four guarantees adopted: GU-24 (deleting an athlete), GU-4 (a delete can be undone until housekeeping purges it), GU-6 (an empty session is discarded only when nothing was recorded, and the golfer is told) and GU-15 (an edit to a saved shot is on disk before it shows, and every view shows it). Each changes the information-model decisions it names (DEC-99, DEC-175, DEC-93, DEC-70; information model 1.12.20). LC-ATHLETE's delete and LC-SESSION's empty-session discard take the guarantees' wording; LC-SESSION's resume condition becomes the same coaching modality, planned, with no restriction by a session's kind until modalities exist (DEC-202). LC-SHOT is unchanged until its wording is approved, as with GU-3. The "today" cells that cited the old decisions (SES-T3, SES-T8, SHOT-T10, ATH-T10, and the "Today" of GU-4, GU-15 and GU-24) now attribute today's behaviour to the code and point to the change; nothing they say about the code changed. None of it is built, and GU-9 stays proposed | the Solution Architect and the Product Owner, 26 Nov 2026[^gu24][^gu4][^gu6][^gu15][^sa26-modality] |
| 1.10 | 26 Nov 2026 | The Zero button is removed from Settings → Motion Sensors and the sensor lab, and from the Settings search[^c5zero]. RIG-T9 no longer lists "Zero orientation" as a clear path, RIG-S8 no longer cites GAP-29, and GAP-29 closes. No state or transition added; no ruling changed | §7's update of the "today" rows in the change's own commit |
| 1.11 | 26 Nov 2026 | LC-SHOT (§3.0) gains GU-4's sentence: a delete can be undone until housekeeping purges it, even if the operating system would empty its own trash first (not built). GU-3's wording for the same row is still to come, with Stage D's teardown. SES-T6's "same type" (DEC-154) reads as the same coaching modality, planned, as LC-SESSION's resume does; what the code does is unchanged. GU-17 and GU-27 are adopted; each changes the Rig design §4.2 (PR-35) and adds an R-RIG rule (C11), whose id and wording are not yet written. GU-27 no longer names a zero among what makes a calibration invalid: the Zero button is removed, and the trunk calibration sets "straight". Information model 1.12.22. None of it is built | the Solution Architect, 26 Nov 2026[^sa26-afternoon][^gu17][^gu27]; the zero, the Product Owner and the Design Lead[^c5zero] |
| 1.12 | 26 Nov 2026 | The stand-in devices' shared part landed: the Debug-only build option, its two switches and the quit pins' Not Run rule. APP-T11 no longer says the device threads' quits are by hand at the studio (the ruling replaced them with quit pins on stand-in devices), and says a pin that needs a stand-in is Not Run, never passed, without it. No stand-in is built and no device thread is pinned yet; GAP-20 and GAP-21 stay open for the device paths. No state or transition added | §7's update of the "today" rows in the change's own commit, for the Not Run sentence; the hand-run quits' replacement and the microphone, speech and phone threads' sentence, proposed, for the Solution Architect (the ruling behind them: the Product Owner and the Solution Architect, 26 Nov 2026[^e1-standins]) |
| 1.13 | 27 Nov 2026 | The cameras cut over to the Rig (platform refactor C-5b): RIG-T4's "today" says a camera is configured through the Rig's commands and saved to `rig.json`, Impact kept exclusive by the Rig; its design column gains P4: a failed save is remembered and tried again at the next command and at quit, with no notice the golfer sees. APP-T10 and APP-T11 are unchanged: the retry runs after `exec()` returns and writes nothing when nothing is unsaved | Solution Architect, 27 Nov 2026[^sa27-p4] |
| 1.14 | 27 Nov 2026 | Each worn sensor's alignment recorded by the Rig for the run (platform refactor C-6b.2; the Rig design addendum's decision 4[^sa25-add4]): LC-RIG's built-by list gains the calibration sink; RIG-S8, RIG-T5, RIG-T9, RIG-T10 and RIG-T11 say what is built: the device object commits and clears its own record, a teardown clears it, a HackMotion leaving CALIBRATED without its signal clears it (GAP-30's missing signal stays), and a role released or moved keeps it. No ruling changed | the Solution Architect, 25 Nov 2026 (the addendum's decision 4)[^sa25-add4] |
| 1.15 | 28 Nov 2026 | One shot at a time, and the ready rule (#394, step 85): SHOT-S14 and SHOT-T2 say a swing while the trigger is disarmed is not recorded by design, and GAP-2 is closed as by design; SHOT-T1's armed gains the ready rule (every device's buffer active again since the resume); SHOT-T2's badge stays up after a shot until the trigger arms again. No state or transition added | the owner, 28 Nov 2026[^one-at-a-time] |
| 1.16 | 28 Nov 2026 | A shot exists from its trigger (#396 step 90; #188): LC-SHOT's row gains the allocation at the trigger and the allocation withdrawn (`Session::withdrawShot`), agreed; SHOT-T19 added; SHOT-T4 says the window is frozen at the planned pause (the trigger + the post-roll), not when the timer runs; the spine, SHOT-S1–S4, S12, SHOT-T3, T6, T15–T17, SES-T7, GU-3's "today" and the diagram say the shot is allocated at its commit in the session it was hit in, and that End anyway and Close anyway drop the shot before the session's End | the owner, 28 Nov 2026[^sa28-withdrawn] |
| 1.17 | 28 Nov 2026 | Late launch-monitor readings reach the shot only through the `Shot` (#396 step 92; #192): LC-SHOT's row says a shot capture wrote no document for gets its first document (device-only) from its reading through `Shot::completeCapture`, announced by its Session (EVT-01), and that a dropped shot's reading is never written; SHOT-S5a, SHOT-T7, SHOT-T8 and SHOT-T18 say the launch monitor writes no shot file, names the shot by its `ShotRef`, and how a dropped shot's reading is discarded | the owner, 28 Nov 2026[^own28-lm] |
| 1.18 | 29 Nov 2026 | A tool's open (the shot-ownership plan's phase 3): §2's introduction says a tool opens a session through the tools' one entry and moves it to no state, a session in progress is refused unless `--allow-in-progress`, read mode writes nothing, and an older report record is split into FILE-SESS-13 only when the app first opens the session | the owner, 29 Nov 2026 |
| 1.19 | 30 Nov 2026 | The shot-ownership plan's phase 5: LC-SESSION (a session no golfer holds is the Unassigned owner's; a move only through the `Session`), APP-T5 (the census first; the purge through `LibraryFiles`; a folder no `Athlete` holds refused), SES-T12 and SES-T13 (every write into a swing is its `Shot`'s archive command; the restore's rules and EVT-21/04/05), SES-T15 and ATH-T7 (`Session::moveTo`, refused while a `Shot` has a write out; the census's give-back), SHOT-T13 (its archive commands; FILE-SHOT-14), ATH-S9 and ATH-T12 (the census's holding writes nothing), GU-22's "Today" (pinned by `shot_commands_test` C34). Information model 1.12.45 (DEC-205) | the owner, 30 Nov 2026 |
| 1.20 | 30 Nov 2026 | A shot is allocated just after the buffer's pause, its session and trigger facts bound at its trigger (#425), so a slow allocation cannot make the pause late: the spine, LC-SHOT, SHOT-S1–S4, S12, SHOT-T3, T4, T6, T15, T16, T19, SES-T7, GU-3's "today" and both diagrams; the accepted loss of a first shot whose new session a re-pointed library ends in its post-roll | the owner, 30 Nov 2026 |
| 1.21 | 30 Nov 2026 | The Rig's tables caught up with the code as built (Stage C), at `4021cd49` (#422): §5's opening says what is built and what is not (the routines' step machines, #291; a camera's measured calibration, #74; the old settings keys' removal, Stage E); §5.1 and §5.2 lose their Stage C column, and each row says what holds today and marks what is "not built"; RIG-T2's "on disk" is `rig.json`, not the settings lists; RIG-T3 no longer cites GAP-7 (closed by #396 step 91); RIG-T13 has the shot's `rig` block (#379); GAP-25 and GAP-30 stay open; the diagram's "excluded list" is the Rig's enabled flag; "How to read it" and the legend follow. LC-RIG and GU-29 say an alias or an enabled flag emits EVT-24 (decision 8[^sa25-add8]), and GU-29 holds. No state, transition or ruling changed | the owner, 30 Nov 2026 |

[^e1-standins]: The Product Owner and the Solution Architect, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "Morning batch 4", E1): each long-lived thread gets an automatic quit test while it is busy, not a hand-run quit at the studio; narrowed to the camera and the sensors the same day; the stand-in devices built into the Debug app and refused outside it, approved by the Product Owner, with the Solution Architect's "no information-model change for the stand-ins", 26 Nov 2026.
[^c5zero]: The Product Owner and the Design Lead, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "C5, and the battery colours"): the Zero button is removed in all three of its places, and the trunk calibration sets "straight".
[^283]: The coordinator's account of #283 (25 Nov 2026): before refactor step 4-a, Start never switched the app to Capture either. It did not matter, because Start could not be reached while a saved session was on screen (the toolbar's review strip replaced the capture cluster). The set-up screen and the one start command made Start reachable from Replay, and the missing switch showed. The Solution Architect approved the two further paths the same day (the toolbar's re-arm after a Stop, and Home's Start or Practise while a session runs).
[^sa25-start-paths]: Solution Architect, 25 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, #283's extension): SES-T2 and GU-12 updated to every start path when #283 lands.
[^281s]: #281's stopgap, kept as the design since overlapping capture was rejected (28 Nov 2026[^one-at-a-time]). The Design Lead approved the badge's ⊘ and its width (about 344 px for the new words) as a changed look, and the Product Owner approved the notice showing during the automatic Replay after a shot, since capture is live then; both 25 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The #281 stopgap"). The gate, "struck while the pipeline was busy", is the Product Owner's (NOTES-281-stopgap §3).
[^ad50]: The Product Owner ruled on 25 Nov 2026 that losing a shot by quitting mid-session is the golfer's choice, if the prompt says so. The Solution Architect's simpler design and the Design Lead's warn tone followed the same day: End and quit wait for a shot being saved, and "End anyway" and "Close anyway" drop it by choice. Product control AD-50 records this (`governance/controls/product/capture-and-session.md`); built in NOTES-280 §9, §11 and committed in a878282f, 25 Nov 2026.
[^saving]: The Solution Architect, 25 Nov 2026 (NOTES-280 §11): `shotSaving` is one read-only fact, computed by the shot processor and shown on `app.state`. The Session still owns its shots. (The first wording, "owned by the session", was a slip, not a ruling.) Committed in a878282f, 25 Nov 2026.
[^dec-79]: Solution Architect, 14 Nov 2026 (DEC-79).
[^dec-99]: Ratified by the Solution Architect, 14 Nov 2026 (DEC-99).
[^dec-80]: Solution Architect, 14 Nov 2026 (DEC-80).
[^dec-78]: Solution Architect, 14 Nov 2026 (DEC-78).
[^dec-73]: Solution Architect, 14 Nov 2026 (DEC-73).
[^dec-77]: Solution Architect, 14 Nov 2026 (DEC-77).
[^dec-134]: Solution Architect, 15 Nov 2026 (DEC-134).
[^dec-22]: Solution Architect, 14 Nov 2026 (DEC-22).
[^dec-70]: Solution Architect, 14 Nov 2026 (DEC-70).
[^dec-71]: Solution Architect, 14 Nov 2026 (DEC-71).
[^dec-190]: Solution Architect, 15 Nov 2026 (DEC-190).
[^n1]: N1: the Solution Architect's 3.4a-ii answer (`build/refactor/step-3/3.4a/NOTES-3.4a-ii.md`).
[^dec-198]: Solution Architect, 22 Nov 2026 (DEC-198).
[^j-67-2]: The coordinator's ruling J-67, item 2, 22 Nov 2026; the Solution Architect agreed, 22 Nov 2026.
[^dec-93]: Ratified by the Solution Architect, 14 Nov 2026 (DEC-93).
[^dec-143]: Solution Architect, 15 Nov 2026 (DEC-143).
[^dec-168]: Solution Architect, 15 Nov 2026 (DEC-168: IM-S3-12).
[^dec-142]: Solution Architect, 15 Nov 2026 (DEC-142).
[^dec-103]: Solution Architect, 14 Nov 2026 (DEC-103, superseding DEC-62, DEC-94's earlier listing of `applyAnalysis` and `completeCapture` under the `Session`, and DEC-95's "saved, evented … by that `Session`").
[^dec-91]: Ratified by the Solution Architect, 14 Nov 2026 (DEC-91).
[^sa24-rig]: Solution Architect, 24 Nov 2026, "approve as recommended" (`build/platform/JUDGEMENT-CALLS.md`, PR-35): the Rig design (`docs/design/rig_design.md`), its information-model changes (§8: C1–C5, C7–C9, C11) and its answers to §9's nineteen questions, the ceremony file's owner (question 5) among them. SET-09's correction amends DEC-140's list: `imu/placement` is a derived view and `imu/mountOrientation` and `imu/calibration` hold no fact. Each row that states it names the Stage C item that builds it (`build/platform/C/PLAN-C.md`); until that item lands, the code is as "today" says. The command names are the design's.
[^sa25-add4]: The Solution Architect, 25 Nov 2026: the Rig design addendum's eleven decisions, ruled as recommended (`docs/design/rig_design_addendum.md`); decision 4: the record follows the live sensor's alignment, whatever changed it; the device object is the only caller of the sink; a teardown ends a record and a role released or moved does not.
[^sa25-add8]: The Solution Architect, 25 Nov 2026: the Rig design addendum's decision 8 (`docs/design/rig_design_addendum.md`): a change to an alias or an enabled flag emits a second event from the Rig, `RigDeviceLabelChanged` (EVT-24), after the save, carrying the device key and which of the two changed; it recomputes nothing and makes no new rig state. A learned prior emits nothing.
[^sa25-life]: Solution Architect, 25 Nov 2026 (option (a)): the lifecycle model is its own artefact; the information model's lifecycle rows move into it, and the information model points here. A C1 or C3 change names its section here, or adds one in the same commit; AD-51 cross-refers; a check for persisted objects without a section goes on the compliance gap list (DEC-204).
[^scope]: Solution Architect, 25 Nov 2026: the scope rule, as this page's owner (DEC-204).
[^gu3]: The Product Owner and the Solution Architect, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "Morning batch 1", ruling 4): GU-3 is adopted, so Stage D's teardown item stays (`[^ad50]` still covers a drop the golfer chose). Adopting it changes LC-SHOT, an information-model change (C8, §7): the wording LC-SHOT's §3.0 row gains is proposed, for the Solution Architect, with the teardown that builds it (Stage D, SD-8d and SD-8t).
[^gu10]: The Product Owner and the Solution Architect, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "Morning batch 1", ruling 3): "a few seconds" is 5 s, the limit the quit pins use (`src/Gui/tests/quit_pins/quit_pin.py`, `LIMIT_S`). For a re-analysis, ruling 1 fixes #294 by stopping it at quit with nothing written; telling the golfer is GU-16's, not now (`[^gu16]`). The rest of the row stays proposed.
[^gu16]: The Product Owner and the Solution Architect, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "Morning batch 1", ruling 2): telling the golfer that a re-analysis was dropped is not now; it is filed for after the platform programme as #308. The guarantee's wording stays proposed.
[^gu24]: The Solution Architect and the Product Owner, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's batch"): GU-24 is adopted, which changes DEC-99 and DEC-175 as it states. LC-ATHLETE's delete (§4.0) takes its wording; GU-9, which it leans on for ending a crashed session, stays proposed. Not built.
[^gu4]: The Solution Architect and the Product Owner, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's batch"): GU-4 is adopted, which changes DEC-175 as it states: a delete can be undone until housekeeping purges it, even if the OS would empty its own trash first. Not built.
[^gu6]: The Solution Architect and the Product Owner, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's batch"): GU-6 is adopted, which changes DEC-93 as it states; LC-SESSION's discard sentence (§2.0) takes its wording. Not built.
[^gu15]: The Solution Architect and the Product Owner, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's batch"): GU-15 is adopted, which changes DEC-70 as it states: a rating and a note gain an event. The event's name, id and what it recomputes are proposed with its design, for the Solution Architect. Not built.
[^sa26-modality]: The Solution Architect and the Product Owner, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's batch"): sessions will be classified by coaching modality (`docs/design/coaching_layer.md`), which replaces the old session type and steers coaching feedback only, never analysis or grading (DEC-202 holds). LC-SESSION's resume condition becomes "the same coaching modality", planned; until modalities exist, nothing restricts a resume by its kind. This changes DEC-134's type condition (information model 1.12.20).
[^sa26-afternoon]: The Solution Architect, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's afternoon batch", items 4, 5 and 8, each as recommended): LC-SHOT gains GU-4's sentence, worded as proposed in the guarantees' change; SES-T6's and DEC-154's "same session type" is read as the coaching modality (information model 1.12.22). An information-model change (C8). Not built.
[^gu17]: The Solution Architect, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's afternoon batch", item 8): GU-17 is adopted, which changes the Rig design §4.2 (PR-35) and adds an R-RIG rule, an information-model change (C11). "The golfer is told" is the Product Owner's, approved with REQ-DEV-12 (the Solution Architect and the Product Owner, 26 Nov 2026, "The Solution Architect's batch"). The rule's id and wording, and the Rig design's change, are not yet written (proposed, for the Solution Architect: with the design that builds it, as GU-3's LC-SHOT wording waits for its teardown). Not built.
[^gu27]: The Solution Architect, 26 Nov 2026 (`build/platform/JUDGEMENT-CALLS.md`, "The Solution Architect's afternoon batch", item 8): GU-27 is adopted, which changes the Rig design §4.2 (PR-35) and adds an R-RIG rule, an information-model change (C11). "The golfer is told" is the Product Owner's, approved with REQ-DEV-12 (the Solution Architect and the Product Owner, 26 Nov 2026, "The Solution Architect's batch"). The rule's id and wording, and the Rig design's change, are not yet written (proposed, for the Solution Architect: with the design that builds it). Not built.
[^sa27-p4]: The Solution Architect, 27 Nov 2026, attended questions (the rulings comment on #377, P4, as recommended): the Rig remembers that a change is unsaved and tries the save again at the next command and at quit; no notice the golfer sees in this step (that would be a design-system change, put to the Design Lead separately). RIG-T4 gets one sentence.
[^one-at-a-time]: The owner, 28 Nov 2026 (#394, step 85): "the next shot should only be captured once the current shot has been analysed and saved"; "there is no queue". Ready waits for no fill time, only for "the buffer [to be] active for all items on the rig": the trigger arms once every device source that has written this session has written again since the resume. Overlapping capture (the parked #281 patch) is rejected.
[^own28-stopped]: The owner, 28 Nov 2026 (#396, step 91's plan): a crash promises nothing, and End or Close honour the golfer's choice in the existing dialog (no "not saved" shot state); "End anyway" or "Close anyway" once the analysis is done finishes the save; a device change takes the shot's data from the buffer ("if the shot is being saved the data should come from the buffer"); a card whose document never lands refuses an edit and says why (#235 (1)). The LC-SHOT wording "Stopped part-way" is agreed as written.
[^own28-lm]: The owner, 28 Nov 2026 (#396, step 92's plan): the store is updated by its object, so a device-only first document goes through the `Shot` (`Shot::completeCapture`) and the launch monitor writes no shot file (D-5 closed); "if the shot has been dropped then there is no reason to save"; handedness is "critical to interpreting the LM data, so it should be in the shot" (J-101, in every shot document the `Shot` writes, the device-only one included).
[^sa28-withdrawn]: The owner, 28 Nov 2026 (#396, step 90's plan, Q1 (a) and Q2 (a)): the shot is allocated at the trigger, in `ShotProcessor::onShotDetected` after its guards; a shot dropped before anything of it is written gives the allocation back through `Session::withdrawShot` and the session store (the folder removed only while it is empty, the number kept issued, no event); End anyway and Close anyway drop a saving shot before the session's End. The new LC-SHOT transition "allocation withdrawn" is agreed.
