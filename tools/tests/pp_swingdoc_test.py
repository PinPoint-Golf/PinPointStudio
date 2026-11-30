"""pp_swingdoc_test — tools/pp_swingdoc.py over its C++ backend (the shot-ownership plan's phase 3), on a temporary library.
Standard library only; run by ctest (pp_swingdoc_test), which sets PP_SWINGDOC_BIN, PP_TRUTH_BIN and PP_LIVE_SWINGS_DIR.

  S1 load_swing: a shot's document as json.load of its file gives it, type for type (int and float apart); by its folder
     and by its swing.json path alike
  S2 has_swing / find_swing_dirs: the shots with a document, by an athlete folder, a session folder and a library root; a
     folder that is not a shot has none, and load_swing refuses it (SwingDocError)
  S3 truth and set_truth: none at first; written through the Shot (pps_truth) and read back through it; an existing hand
     truth is not replaced under only_replace_sources
  S6 copy_sessions with shots, leave_out and into_athlete_folder; file_stamps of its sources.
  S7 document_stamp: the document's size and mtime.
  S8 run_result / run_document: the newer of a run's result.json and its own document; a swing folder refused.
  S9 every session let go after every request: the backend holds 0 between requests, whatever was asked.
  S10 protocol 2: a backend that speaks another protocol is refused at its hello, with SwingDocError.
  S11 finding the backend by fixed rules: a PP_SWINGDOC_BIN naming no file, PATH, none, never the current folder, one
     build tree, two (ambiguous).
  S12 has_swing: False only for a path that names no shot; a missing backend and a refused shot raise.
  S13 the backend's stderr is the caller's: its warning of a refused request reaches the script's stderr.
  S14 a backend that ends mid-request: a clear SwingDocError, and the next call starts it again (and a killed one too).
  S15 PP_SWINGDOC_ALLOW_IN_PROGRESS, end to end: a session in progress is refused without it, read with it.
  S5 session_work_ons: a session's work_ons.json through Session::readWorkOns; None when it has none.
  S4 A FAILED TRUTH WRITE LOSES NOTHING (audit N6): a hand-marked truth.json survives a write that fails half way. The lab
     scripts' old in-place write (json.dump(obj, open(path, "w"))) empties the file first and loses it; with
     PP_SWINGDOC_TEST_OLD_WRITE=1 this test runs that old write instead, to show it red.

    python3 -I tools/tests/pp_swingdoc_test.py
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..")))
import pp_swingdoc  # noqa: E402

FAILS = 0


def check(ok, label):
    global FAILS
    print(f"  [{'PASS' if ok else 'FAIL'}] {label}")
    if not ok:
        FAILS += 1


def strict_equal(a, b):
    if type(a) is not type(b):
        return False
    if type(a) is float:
        return struct.pack("<d", a) == struct.pack("<d", b)
    if type(a) is dict:
        return a.keys() == b.keys() and all(strict_equal(a[k], b[k]) for k in a)
    if type(a) is list:
        return len(a) == len(b) and all(strict_equal(x, y) for x, y in zip(a, b))
    return a == b


def old_in_place_write(path, obj):
    """The lab scripts' write before phase 3 (stripe_annotate.py, club_track_v3.py, …), kept here to show the bug."""
    json.dump(obj, open(path, "w"), indent=1)


def child(code, env_over=None, env_drop=(), cwd=None):
    """`code` run in a fresh Python (its own backend, as a script gets one), tools/ on its path, in `cwd` (default this
    process's): (rc, stdout, stderr)."""
    env = dict(os.environ)
    for k in env_drop:
        env.pop(k, None)
    env.update(env_over or {})
    r = subprocess.run([sys.executable, "-I", "-c", "import sys; sys.path.insert(0, %r)\n" % os.path.join(HERE, "..") + code],
                       capture_output=True, text=True, env=env, timeout=300, cwd=cwd)
    return r.returncode, r.stdout, r.stderr


def fake_backend(path, body):
    """An executable stand-in for pps_swingdoc: a Python script whose `body` answers each request line. Windows runs no #!
    script, so there it is <path>.py, started by <path>.cmd with this Python, its exit code passed back; the .cmd is
    returned."""
    script = path + ".py" if os.name == "nt" else path
    with open(script, "w") as f:
        f.write("#!%s\nimport json, os, sys\n" % sys.executable + body)
    os.chmod(script, 0o755)
    if os.name != "nt":
        return path
    with open(path + ".cmd", "w") as f:
        f.write('@"%s" -I "%s" %%*\n@exit /b %%errorlevel%%\n' % (sys.executable, script))
    return path + ".cmd"


def stand_in(folder):
    """A file of the backend's name (pps_swingdoc, pps_swingdoc.exe on Windows) in `folder`: S11 asks only which one is
    found, never runs it."""
    os.makedirs(folder, exist_ok=True)
    p = os.path.join(folder, "pps_swingdoc" + pp_swingdoc._EXE)
    open(p, "wb").close()
    os.chmod(p, 0o755)
    return p


def main():
    fixtures = os.environ.get("PP_LIVE_SWINGS_DIR") or os.path.join(HERE, "..", "..", "src", "Diagnostics", "tests", "data",
                                                                    "live_swings")
    tmp = tempfile.mkdtemp(prefix="pp_swingdoc_test_")
    try:
        session = os.path.join(tmp, "lib", "Golfer", "2026-01-01_Golfer_Wrist_01")
        swings = []
        for i, name in enumerate(("lm_partial", "lm_7iron"), start=1):
            d = os.path.join(session, f"swing_{i:04d}")
            os.makedirs(d)
            shutil.copy(os.path.join(fixtures, name, "swing.json"), d)
            swings.append(d)

        print("S1 load_swing")
        want = json.load(open(os.path.join(swings[0], "swing.json"), encoding="utf-8"))   # the fixture is UTF-8 (°), not the locale's
        check(strict_equal(pp_swingdoc.load_swing(swings[0]), want), "S1a a shot's document, type for type, by its folder")
        check(strict_equal(pp_swingdoc.load_swing(os.path.join(swings[0], "swing.json")), want),
              "S1b …and by its swing.json path")

        print("S2 has_swing and find_swing_dirs")
        check(pp_swingdoc.has_swing(swings[1]) and not pp_swingdoc.has_swing(session), "S2a has_swing: a shot yes, a session no")
        refused = False
        try:
            pp_swingdoc.load_swing(session)
        except pp_swingdoc.SwingDocError:
            refused = True
        check(refused, "S2b load_swing refuses a folder that is not a shot")
        athlete = os.path.dirname(session)
        check(pp_swingdoc.find_swing_dirs(athlete) == swings and pp_swingdoc.find_swing_dirs(session) == swings
              and pp_swingdoc.find_swing_dirs(os.path.join(tmp, "lib")) == swings,
              "S2c find_swing_dirs: the shots, by an athlete folder, a session folder and a library root")

        print("S3 truth and set_truth")
        check(pp_swingdoc.truth(swings[0]) is None, "S3a no truth yet: None")
        t = {"meta": {"source": "instrumented", "tool": "test"}, "shaft": [{"t_us": 1, "theta": 0.5}]}
        pp_swingdoc.set_truth(swings[0], t)
        check(pp_swingdoc.truth(swings[0]) == t, "S3b written through the Shot and read back through it")
        hand = {"events": {"p7_s": 1.25}, "shaft": [{"t_us": 9, "grip": [1.0, 2.0]}]}
        pp_swingdoc.set_truth(swings[1], hand)
        refused = False
        try:
            pp_swingdoc.set_truth(swings[1], t, only_replace_sources=["instrumented"])
        except pp_swingdoc.SwingDocError:
            refused = True
        check(refused and pp_swingdoc.truth(swings[1]) == hand, "S3c a hand truth is not replaced under only_replace_sources")

        print("S4 a failed truth write loses nothing")
        path = os.path.join(swings[1], "truth.json")
        before = open(path, "rb").read()
        broken = {"meta": {"source": "instrumented"}, "shaft": [{"t_us": 1}, {"t_us": object()}]}   # fails half way
        try:
            if os.environ.get("PP_SWINGDOC_TEST_OLD_WRITE") == "1":
                old_in_place_write(path, broken)
            else:
                pp_swingdoc.set_truth(swings[1], broken)
        except (TypeError, pp_swingdoc.SwingDocError):
            pass
        check(open(path, "rb").read() == before, "S4 the hand-marked truth survives a write that fails half way")

        print("S5 session_work_ons")
        check(pp_swingdoc.session_work_ons(session) is None, "S5a a session with no work-ons summary: None")
        summary = {"shotCount": 2, "workOns": [{"id": "early-extension"}], "evidence": [{"id": "early-extension", "n": 2}]}
        with open(os.path.join(session, "work_ons.json"), "w") as f:   # the fixture, as the Session would have written it
            json.dump(summary, f)
        got = pp_swingdoc.session_work_ons(session)
        check(isinstance(got, dict) and got.get("shotCount") == 2 and got.get("workOns") == summary["workOns"],
              "S5b the session's work-ons summary, read through its Session")

        print("S6 copy_sessions: only the named shots, without the parts left out, its sources recorded")
        src_session = os.path.join(tmp, "lib", "Golfer", "2026-01-02_Golfer_Wrist_02")
        stream = {"alias": "Face-On", "kind": "video", "file": "Face-On.mp4", "raw": {"file": "Face-On.raw"},
                  "setup": {"ballDetection": {"baseline": {"file": "Face-On.ballbase.f32"}}}}
        for i in (1, 2):
            d = os.path.join(src_session, f"swing_{i:04d}")
            os.makedirs(d)
            doc = json.load(open(os.path.join(fixtures, "lm_7iron", "swing.json"), encoding="utf-8"))
            doc["streams"] = [stream]
            with open(os.path.join(d, "swing.json"), "w") as f:
                json.dump(doc, f)
            for name in ("Face-On.mp4", "Face-On.raw", "Face-On.ballbase.f32"):
                with open(os.path.join(d, name), "wb") as f:
                    f.write(b"x" * 16)
        scratch = os.path.join(tmp, "scratch", "in")
        got = pp_swingdoc.copy_sessions([src_session], scratch, shots=["swing_0002"], leave_out=["raw"],
                                        into_athlete_folder=True)
        copy = got["sessions"][0]
        check(copy == os.path.join(scratch, "2026-01-02_Golfer_Wrist_02") and sorted(os.listdir(copy)) == ["swing_0002"],
              "S6a only the named shot, into the copies' athlete folder itself")
        check(sorted(os.listdir(os.path.join(copy, "swing_0002"))) == ["Face-On.ballbase.f32", "Face-On.mp4", "swing.json"],
              "S6b the raw sidecar left out, the rest carried")
        srcs = {os.path.relpath(p_, src_session): (sz, mt) for p_, sz, mt in got["sources"]}
        check(sorted(srcs) == sorted(os.path.join("swing_0002", n) for n in
                                     ("Face-On.ballbase.f32", "Face-On.mp4", "Face-On.raw", "swing.json")),
              "S6c the sources: every file of the shot carried, the one left out too")
        stamps = pp_swingdoc.file_stamps([os.path.join(src_session, r) for r in sorted(srcs)])
        check(all(e and (sz, mt) == srcs[os.path.relpath(p_, src_session)] for p_, e, sz, mt in stamps),
              "S6d file_stamps: the sources as the copy read them (untouched)")
        nobase = pp_swingdoc.copy_sessions([src_session], os.path.join(tmp, "scratch", "in_nobase"),
                                           leave_out=["raw", "ballbase"], into_athlete_folder=True)["sessions"][0]
        check(sorted(os.listdir(os.path.join(nobase, "swing_0001"))) == ["Face-On.mp4", "swing.json"]
              and sorted(os.listdir(nobase)) == ["swing_0001", "swing_0002"],
              "S6e every shot, without the raw sidecar or the ball baseline")
        refused = False
        try:
            pp_swingdoc.copy_sessions([src_session], scratch, shots=["swing_0002"], into_athlete_folder=True)
        except pp_swingdoc.SwingDocError:
            refused = True
        check(refused, "S6f refused over a copy already there")

        print("S7 document_stamp")
        st = os.stat(os.path.join(swings[0], "swing.json"))
        ds = pp_swingdoc.document_stamp(swings[0])
        check(ds["exists"] and ds["size"] == st.st_size and ds["mtimeMs"] == int(st.st_mtime * 1000),
              "S7 the document's size and mtime, through its Shot")

        print("S8 run_result: the newer of a run's result.json and its own document")
        run = os.path.join(tmp, "runs", "Golfer__swing_0001")
        os.makedirs(run)
        with open(os.path.join(run, "result.json"), "w") as f:
            json.dump({"analysis": {"from": "result"}}, f)
        with open(os.path.join(run, "swing.json"), "w") as f:
            json.dump({"schema": "pinpoint.swing/2", "analysis": {"from": "document"}}, f)
        os.utime(os.path.join(run, "result.json"), (1_000_000_000, 1_000_000_000))
        doc, chosen, skipped = pp_swingdoc.run_result(run)
        check(chosen == "run document" and doc["analysis"]["from"] == "document" and skipped == ["result.json"],
              "S8a a stale result.json beside a newer run document: the document")
        os.utime(os.path.join(run, "swing.json"), (900_000_000, 900_000_000))
        doc, chosen, skipped = pp_swingdoc.run_result(run)
        check(chosen == "result.json" and doc["analysis"]["from"] == "result", "S8b the newer result.json")
        refused = False
        try:
            pp_swingdoc.run_document(swings[0])
        except pp_swingdoc.SwingDocError:
            refused = True
        check(refused, "S8c a swing folder's document is not a run's: refused (load_swing reads it)")

        print("S9 every session let go after every request")
        held = []
        asks = [lambda: pp_swingdoc.load_swing(swings[0]), lambda: pp_swingdoc.has_swing(swings[1]),
                lambda: pp_swingdoc.truth(swings[0]), lambda: pp_swingdoc.find_swing_dirs(athlete),
                lambda: pp_swingdoc.phase_grid(swings[1]), lambda: pp_swingdoc.session_diagnostics(session),
                lambda: pp_swingdoc.session_work_ons(session), lambda: pp_swingdoc.document_stamp(swings[0]),
                lambda: pp_swingdoc.inside_swing_folder(swings[0]), lambda: pp_swingdoc.inside_shot_folder(swings[0]),
                lambda: pp_swingdoc.file_stamps([os.path.join(swings[0], "swing.json")]),
                lambda: pp_swingdoc.run_document(run), lambda: pp_swingdoc.media(swings[0], "Face-On"),
                lambda: pp_swingdoc.copy_sessions([session], os.path.join(tmp, "scratch", "held"))]
        for ask in asks:
            try:
                ask()
            except pp_swingdoc.SwingDocError:
                pass   # a refused request (media of a shot with no streams) must let go of what it opened too
            held.append(pp_swingdoc._backend.ask({"op": "held"})["held"])
        check(len(held) == len(asks) and all(h == 0 for h in held),
              f"S9 0 sessions held after each of {len(asks)} kinds of request (doc, has, truth, swings, phase_grid, "
              f"diagnostics, work_ons, stamp, inside, inside_shot, stamps, run_document, media, copy_sessions): {held}")

        print("S10 protocol 2")
        old_proto = fake_backend(os.path.join(tmp, "old_backend"),
                                 "for line in sys.stdin:\n    print(json.dumps({'ok': True, 'protocol': 1}), flush=True)\n")
        rc, out, err = child("import pp_swingdoc\ntry:\n    pp_swingdoc.load_swing(%r)\n    print('READ')\n"
                             "except pp_swingdoc.SwingDocError as e:\n    print('REFUSED', e)\n" % swings[0],
                             {"PP_SWINGDOC_BIN": old_proto})
        check(out.startswith("REFUSED") and "protocol 1" in out and "pp_swingdoc 2" in out,
              "S10 a backend speaking protocol 1 is refused at its hello with SwingDocError")

        print("S11 finding the backend")
        real_bin = os.path.realpath(os.environ["PP_SWINGDOC_BIN"])
        rc, out, err = child("import pp_swingdoc\ntry:\n    pp_swingdoc.load_swing(%r)\n"
                             "except pp_swingdoc.SwingDocError as e:\n    print('REFUSED', e)\n" % swings[0],
                             {"PP_SWINGDOC_BIN": os.path.join(tmp, "no_such_backend")})
        check(out.startswith("REFUSED") and "names no executable file" in out,
              "S11a a PP_SWINGDOC_BIN that names no file: SwingDocError")
        rc, out, err = child("import pp_swingdoc\nprint('READ', len(pp_swingdoc.load_swing(%r)))\n" % swings[0],
                             {"PP_SWINGDOC_BIN": os.path.join(os.path.basename(os.path.dirname(real_bin)),
                                                              os.path.basename(real_bin))},
                             cwd=os.path.dirname(os.path.dirname(real_bin)))   # "Analysis/pps_swingdoc", as typed
        check(out.startswith("READ"), "S11a2 a PP_SWINGDOC_BIN relative to the current folder starts (the backend runs in "
                                      "its own folder)")
        bare = {"PATH": os.pathsep.join(["/usr/bin", "/bin"])}
        on_path = os.path.join(tmp, "path_dir")
        found_on_path = stand_in(on_path)
        rc, out, err = child("import pp_swingdoc\nprint(pp_swingdoc._find_binary('pps_swingdoc'))\n",
                             {"PATH": on_path + os.pathsep + bare["PATH"]}, ("PP_SWINGDOC_BIN",))
        check(out.strip() == found_on_path, "S11b with no PP_SWINGDOC_BIN, the one on PATH")
        repo = os.path.join(tmp, "repo")
        probe = ("import pp_swingdoc\npp_swingdoc._REPO = %r\ntry:\n    print('FOUND', pp_swingdoc._find_binary('pps_swingdoc'))\n"
                 "except pp_swingdoc.SwingDocError as e:\n    print('REFUSED', e)\n" % repo)
        rc, out, err = child(probe, bare, ("PP_SWINGDOC_BIN",))
        check(out.startswith("REFUSED") and "no pps_swingdoc binary" in out, "S11c no build tree holds it: refused")
        here = os.path.join(tmp, "cwd_dir")
        stand_in(here)
        rc, out, err = child(probe, bare, ("PP_SWINGDOC_BIN",), cwd=here)
        check(out.startswith("REFUSED") and "no pps_swingdoc binary" in out,
              "S11d one in the current folder is never taken (shutil.which on Windows looks there first)")
        in_tree = stand_in(os.path.join(repo, "build", "tests", "Analysis"))
        rc, out, err = child(probe, bare, ("PP_SWINGDOC_BIN",))
        check(out.strip() == "FOUND " + in_tree, "S11e one build tree holds it: that one")
        stand_in(os.path.join(repo, "build", "tools-tree"))
        rc, out, err = child(probe, bare, ("PP_SWINGDOC_BIN",))
        check(out.startswith("REFUSED") and "2 build trees hold pps_swingdoc" in out and "set PP_SWINGDOC_BIN" in out,
              "S11f two build trees hold it: refused as ambiguous, naming both (no newest-by-time guess)")

        print("S12 has_swing")
        check(pp_swingdoc.has_swing(session) is False and pp_swingdoc.has_swing(tmp) is False,
              "S12a a path that names no shot (a session folder, any folder): False")
        rc, out, err = child("import pp_swingdoc\ntry:\n    print('ANSWER', pp_swingdoc.has_swing(%r))\n"
                             "except pp_swingdoc.SwingDocError as e:\n    print('RAISED', e)\n" % swings[0],
                             {"PP_SWINGDOC_BIN": os.path.join(tmp, "no_such_backend")})
        check(out.startswith("RAISED"), "S12b a missing backend is not swallowed: has_swing raises")
        live = os.path.join(tmp, "lib", "Golfer", "2026-01-03_Golfer_Wrist_03")
        os.makedirs(os.path.join(live, "swing_0001"))
        shutil.copy(os.path.join(swings[0], "swing.json"), os.path.join(live, "swing_0001"))
        with open(os.path.join(live, "session.json"), "w") as f:
            json.dump({"schema": "pinpoint.session/1", "sessionId": "66666666-6666-4666-8666-666666666666",
                       "athleteId": "77777777-7777-4777-8777-777777777777", "type": "Wrist", "status": "inProgress",
                       "startedAt": "2026-01-03T10:00:00Z"}, f)
        raised = False
        try:
            pp_swingdoc.has_swing(os.path.join(live, "swing_0001"))
        except pp_swingdoc.SwingDocError:
            raised = True
        check(raised, "S12c a shot whose session is in progress (refused, not absent): has_swing raises")

        print("S13 the backend's stderr is the caller's")
        rc, out, err = child("import pp_swingdoc\ntry:\n    pp_swingdoc.load_swing(%r)\n"
                             "except pp_swingdoc.SwingDocError:\n    pass\n" % session)
        check("pps_swingdoc:" in err and "not a swing folder" in err,
              "S13 a refused request's warning from the backend reaches the caller's stderr")

        print("S14 a backend that ends mid-request")
        marker = os.path.join(tmp, "died_once")
        dying = fake_backend(os.path.join(tmp, "dying_backend"),
                             "for line in sys.stdin:\n    r = json.loads(line)\n"
                             "    if r['op'] == 'hello':\n        print(json.dumps({'ok': True, 'protocol': 2}), flush=True)\n"
                             "    elif not os.path.exists(%r):\n        open(%r, 'w').close()\n        sys.exit(7)\n"
                             "    else:\n        print(json.dumps({'ok': True, 'doc': {'again': 1}}), flush=True)\n"
                             % (marker, marker))
        rc, out, err = child("import pp_swingdoc\ntry:\n    pp_swingdoc.load_swing(%r)\n"
                             "except pp_swingdoc.SwingDocError as e:\n    print('FIRST', e)\n"
                             "print('SECOND', pp_swingdoc.load_swing(%r))\n" % (swings[0], swings[0]),
                             {"PP_SWINGDOC_BIN": dying})
        check("FIRST pps_swingdoc ended without answering 'doc' (exit 7)" in out and "SECOND {'again': 1}" in out,
              "S14a it ends mid-request: a clear SwingDocError naming the request and its exit; the next call starts it again")
        pp_swingdoc._backend.proc.kill()
        pp_swingdoc._backend.proc.wait()
        check(strict_equal(pp_swingdoc.load_swing(swings[0]), want), "S14b a killed backend is started again on the next call")

        print("S15 PP_SWINGDOC_ALLOW_IN_PROGRESS")
        probe = ("import pp_swingdoc\ntry:\n    print('READ', len(pp_swingdoc.load_swing(%r)))\n"
                 "except pp_swingdoc.SwingDocError as e:\n    print('REFUSED', e)\n" % os.path.join(live, "swing_0001"))
        rc, out, err = child(probe, None, ("PP_SWINGDOC_ALLOW_IN_PROGRESS",))
        check(out.startswith("REFUSED") and "--allow-in-progress" in out,
              "S15a without it, a shot of a session in progress is refused, and the reason names --allow-in-progress")
        rc, out, err = child(probe, {"PP_SWINGDOC_ALLOW_IN_PROGRESS": "1"})
        check(out.startswith("READ"), "S15b with PP_SWINGDOC_ALLOW_IN_PROGRESS=1 it is read")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"\n{'PASS' if FAILS == 0 else 'FAIL'} ({FAILS} failure{'' if FAILS == 1 else 's'})")
    return 0 if FAILS == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
