"""pp_swingdoc — the ONE way Python reaches a PinPoint shot's, session's or athlete's files.

Since the shot-ownership plan's phase 3 (29 Nov 2026) no script under tools/ parses a swing document or opens a shot's
files itself: it asks this module, and this module asks the C++ backend, `pps_swingdoc --serve`
(tools/swingdoc/pps_swingdoc.cpp), which opens the library through the tools' one entry (tools/entry/tool_entry.h) and
reads through the owning objects (the Shot's documentText, markupTruth, …). The backend READS ONLY: every store refuses
every write (its one exception: copy_sessions, a tools-only copy into a scratch library). A shot's truth is written
through `set_truth`, which runs `pps_truth` (Shot::setMarkupTruth).

    load_swing, has_swing, find_swing_dirs   a shot's document, and the shots under a root
    document_stamp                           its document's size and mtime (to tell a rewrite)
    truth, set_truth, phase_grid             its markup truth and its phase grid
    media                                    a stream's media file, read-only (Python tools only)
    session_diagnostics, session_work_ons    a session's diagnostics.json and its work-ons summary
    copy_sessions, file_stamps               a scratch copy of sessions; the stamps its sources are checked against
    load_document                            a tool's own JSON output (never inside a swing folder)
    run_document, run_result                 a run folder's own swing-format document; the newer of it and result.json

    import sys, os
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))  # tools/
    from pp_swingdoc import load_swing, has_swing, find_swing_dirs

A swing is named by its folder: a swing_NNNN folder inside a session folder (the library's, or the corpus's
corpus/swings/<session>/swing_NNNN). A '<swing>/swing.json' or '<swing>/swing.ppsw' path names its folder. Anything else
is not a shot and is refused; a tool's own output document (a run tree's result.json) is read with load_document.

load_swing() returns what json.load() of the swing.json would have: plain dicts, lists and numbers, the int / double
distinction kept as the file holds it (a real-valued array that held a whole number such as 37 reads back from swing.ppsw
as 37.0). It needs only the standard library.

FINDING THE BACKEND, by fixed rules: $PP_SWINGDOC_BIN (an executable file, or SwingDocError); else pps_swingdoc on PATH
(the folders PATH names, never the current folder);
else the one build/<tree>/ (or build/<tree>/<dir>/) of this checkout that holds pps_swingdoc[.exe], two or more being
refused as ambiguous. A backend whose protocol is not this module's is refused at its hello. Its stderr is the caller's.
On Windows it runs in place, beside its DLLs (the Release tree's), with Qt's bin folder on PATH, as swinglab_run.exe does
(tools/parity/run_analysis_golfsimpc.cmd); without Qt it ends before its hello (exit 3221225781, a DLL not found). Paths
it hands back are in the platform's own spelling (backslashes on Windows).
"""
import glob
import json
import os
import subprocess
import sys

PROTOCOL = 2   # 2: the stage-4 ops (stamp, work_ons, run_document, inside_shot, stamps, held) and the copy options
_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.normpath(os.path.join(_HERE, ".."))
_EXE = ".exe" if os.name == "nt" else ""
_DOC_NAMES = ("swing.ppsw", "swing.json")


class SwingDocError(RuntimeError):
    """The backend refused (not a shot, in progress, no document) or could not be reached."""


def _native(path):
    """A path the backend hands back (Qt's form, "C:/Users/..." on Windows) in this platform's own spelling, so it equals
    the os.path.join spelling a script built for the same file."""
    return os.path.normpath(path)


def _on_path(file_name):
    """`file_name` in a folder named on PATH, the first that holds it, or None. Never the current folder: shutil.which on
    Windows looks there first, so a script run from a folder holding an older backend would take that one."""
    for d in os.environ.get("PATH", "").split(os.pathsep):
        p = os.path.join(d, file_name)
        if d and os.path.isabs(d) and os.path.isfile(p) and os.access(p, os.X_OK):
            return p
    return None


def _find_binary(name):
    """The backend binary, by fixed rules, never by guessing: $PP_SWINGDOC_BIN (or $PP_TRUTH_BIN), which must name an
    executable file; else `name` on PATH; else the one build/<tree>/ or build/<tree>/<dir>/ of this checkout that holds
    it. Two or more such trees are refused as ambiguous (name the one with the variable); none is refused."""
    var = "PP_SWINGDOC_BIN" if name == "pps_swingdoc" else "PP_TRUTH_BIN"
    env = os.environ.get(var)
    if env:
        if not (os.path.isfile(env) and os.access(env, os.X_OK)):
            raise SwingDocError(f"{var}={env} names no executable file")
        return os.path.abspath(env)   # it runs in its own folder (cwd), so a path relative to ours would not resolve
    on_path = _on_path(name + _EXE)
    if on_path:
        return on_path
    found = sorted(p for p in glob.glob(os.path.join(_REPO, "build", "*", name + _EXE))
                   + glob.glob(os.path.join(_REPO, "build", "*", "*", name + _EXE)) if os.path.isfile(p))
    if not found:
        raise SwingDocError(f"no {name} binary: build its target, or set {var}")
    if len(found) > 1:
        raise SwingDocError(f"{len(found)} build trees hold {name} ({', '.join(found)}): set {var} to the one to use")
    return found[0]


class _Backend:
    """One `pps_swingdoc --serve` per process, started on first use, kept, and started again after it has ended. Its
    stderr is the caller's: what it warns of reaches the script's own stderr."""

    def __init__(self):
        self.proc = None

    def _start(self):
        exe = _find_binary("pps_swingdoc")
        args = [exe, "--serve"]
        if os.environ.get("PP_SWINGDOC_ALLOW_IN_PROGRESS") == "1":
            args.append("--allow-in-progress")
        try:
            self.proc = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=None,
                                         cwd=os.path.dirname(os.path.abspath(exe)))
        except OSError as e:
            self.proc = None
            raise SwingDocError(f"cannot start {exe}: {e}") from e
        hello = self._send({"op": "hello"})
        if hello.get("protocol") != PROTOCOL:
            self.proc.kill()
            self.proc.wait()
            self.proc = None
            raise SwingDocError(f"{exe} speaks protocol {hello.get('protocol')}, pp_swingdoc {PROTOCOL}: rebuild it")

    def ask(self, request):
        if self.proc is None or self.proc.poll() is not None:
            self._start()
        return self._send(request)

    def _send(self, request):
        try:
            self.proc.stdin.write((json.dumps(request) + "\n").encode("utf-8"))
            self.proc.stdin.flush()
            line = self.proc.stdout.readline()
        except OSError:
            line = b""
        if not line:
            rc = self.proc.wait()
            self.proc = None   # the next call starts it again
            raise SwingDocError(f"pps_swingdoc ended without answering {request.get('op')!r} (exit {rc}); "
                                f"the next call starts it again")
        reply = json.loads(line)
        if not reply.get("ok"):
            raise SwingDocError(reply.get("error") or "pps_swingdoc refused")
        return reply


_backend = _Backend()


def _swing_folder(path):
    """The swing folder a path names: the folder itself, or the folder of a swing.json / swing.ppsw path."""
    path = os.path.abspath(os.fspath(path))
    if os.path.basename(path) in _DOC_NAMES:
        return os.path.dirname(path)
    return path


def is_document_name(name):
    """True when `name` (a file name, or a path's last part) is a shot's document's: what a tool told "--file <the
    document>" reads as "the shots", through load_swing, rather than walking for the file itself."""
    return os.path.basename(os.fspath(name)) in _DOC_NAMES


def has_swing(path):
    """True when the path names a shot that has a document; False when it names no shot (a session folder, any other
    folder) or a shot with no document yet. A shot that cannot be read (its session in progress, unopenable) and every
    failure of the backend (none found, a protocol mismatch, an ended process) raise SwingDocError."""
    return bool(_backend.ask({"op": "has", "swing": _swing_folder(path)}).get("has"))


def load_swing(path):
    """The swing document as json.load would give it. `path` is a swing folder, or its swing.json / swing.ppsw path."""
    return _backend.ask({"op": "doc", "swing": _swing_folder(path)})["doc"]


def document_stamp(path):
    """The shot's document's stamp now, through its Shot (Shot::documentStamp: a stat, no read): {"exists", "size",
    "mtimeMs"}. What a tool compares to tell a rewrite (a refused write-back left the document as it was; a run's
    result.json older than the document it was made from)."""
    r = _backend.ask({"op": "stamp", "swing": _swing_folder(path)})
    return {"exists": bool(r.get("exists")), "size": int(r.get("size") or 0), "mtimeMs": int(r.get("mtimeMs") or 0)}


def truth(path, view="faceon"):
    """The shot's markup truth (truth.json, or truth_dtl.json for view="dtl"), through its Shot; None when it has none."""
    return _backend.ask({"op": "truth", "swing": _swing_folder(path), "view": view}).get("truth")


def set_truth(path, obj, view="faceon", only_replace_sources=None):
    """Write the shot's markup truth through its Shot (pps_truth → Shot::setMarkupTruth: whole, atomically, under the
    session's lock). `only_replace_sources`: a list of meta.source values a truth already there may have to be replaced
    (["instrumented"]); any other existing truth is refused and left as it is. Raises SwingDocError when refused."""
    exe = _find_binary("pps_truth")
    args = [exe, _swing_folder(path), "--view", view, "--in", "-"]
    if only_replace_sources:
        args += ["--only-replace-source", ",".join(only_replace_sources)]
    r = subprocess.run(args, input=json.dumps(obj, indent=1).encode("utf-8"), capture_output=True,
                       cwd=os.path.dirname(os.path.abspath(exe)))
    if r.returncode != 0:
        raise SwingDocError((r.stderr or r.stdout).decode("utf-8", "replace").strip() or "pps_truth refused")


def find_swing_dirs(root):
    """Every shot with a document under root, sorted: root a swing's session folder, an athlete folder (the corpus's
    swings/ included) or a library root. Sessions in progress are left out."""
    return [_native(p) for p in _backend.ask({"op": "swings", "root": os.path.abspath(os.fspath(root))})["swings"]]


def media(path, stream, part="video"):
    """A shot's media file, read-only, FOR PYTHON TOOLS ONLY (the owner, 29 Nov 2026): its path as the Shot hands it out
    from its own stream entry (Shot::mediaPath), never built by hand. `stream`: the stream's camera (its alias, e.g.
    "Face-On") or view ("FaceOn", "DownTheLine"), or the stream's dict from the document; `part`: "video", "raw" (its raw
    Bayer sidecar), "ballbase" (its ball baseline) or "thumbnail" (the shot's thumbnail; `stream` ignored)."""
    if isinstance(stream, dict):
        stream = stream.get("alias") or (stream.get("setup") or {}).get("perspectiveName") or ""
    return _native(_backend.ask({"op": "media", "swing": _swing_folder(path), "stream": stream or "", "part": part})["path"])


def phase_grid(path):
    """The shot's phase grid in its sidecar's form (swing_phasegrid.json's shape), through its Shot: the sidecar when it is
    current, else one parse of the document, and nothing written. None when the shot has none."""
    return _backend.ask({"op": "phase_grid", "swing": _swing_folder(path)}).get("grid")


def session_diagnostics(session):
    """The session's diagnostics.json as read through its Session (Session::readDiagnostics); None when it has none."""
    return _backend.ask({"op": "diagnostics", "session": os.path.abspath(os.fspath(session))}).get("diagnostics")


def session_work_ons(session):
    """The session's work-ons summary (work_ons.json) as read through its Session (Session::readWorkOns); None when it
    has none or it does not open."""
    return _backend.ask({"op": "work_ons", "session": os.path.abspath(os.fspath(session))}).get("workOns")


def copy_sessions(sessions, dest_library, athlete_files=False, shots=None, leave_out=(), into_athlete_folder=False):
    """A TOOLS-ONLY COPY INTO A SCRATCH LIBRARY (Session::copyTo, Athlete::copyRecordTo): each session folder, file times
    kept, into dest_library/<its athlete folder>/ (into dest_library itself with into_athlete_folder), with each athlete's
    athlete.json (and, with athlete_files, its other plain files; never with into_athlete_folder). `shots`: the swing
    folders' names to carry (None: every shot); `leave_out`: media parts not copied, "raw" (each stream's raw sidecar)
    and "ballbase" (its stored ball baseline). Refused into the library they came from, into a swing folder or over a
    folder already there. Returns {"sessions": [copy…], "athleteFiles": [file…], "sources": [[path, size, mtimeMs]…]},
    the sources every file of what was carried (those left out too) as read before the copy."""
    req = {"op": "copy_sessions", "sessions": [os.path.abspath(os.fspath(p)) for p in sessions],
           "dest": os.path.abspath(os.fspath(dest_library)), "athleteFiles": bool(athlete_files),
           "leaveOut": list(leave_out), "intoAthleteFolder": bool(into_athlete_folder)}
    if shots is not None:
        req["shots"] = list(shots)
    r = _backend.ask(req)
    return {"sessions": [_native(p) for p in r["sessions"]], "athleteFiles": [_native(p) for p in r["athleteFiles"]],
            "sources": [[_native(s[0])] + list(s[1:]) for s in r.get("sources", [])]}


def file_stamps(paths):
    """Each path's [path, exists, size, mtimeMs] now (a stat, no read): what a "the sources were left untouched" check
    compares with the sources a copy_sessions recorded."""
    stamps = _backend.ask({"op": "stamps", "paths": [os.path.abspath(os.fspath(p)) for p in paths]})["stamps"]
    return [[_native(s[0])] + list(s[1:]) for s in stamps]


def inside_swing_folder(path):
    """True when `path` is a swing folder or inside one by the --out guard's rule (a folder holding a swing document, or
    swing_NNNN in a session folder): where no tool writes."""
    return bool(_backend.ask({"op": "inside", "path": os.path.abspath(os.fspath(path))}).get("inside"))


def inside_shot_folder(path):
    """True when `path` is a SHOT's folder or inside one (swing_NNNN holding a document, or in a session folder): whose
    files no tool reads but through its Shot. An older run folder holding its own document is not a shot."""
    return bool(_backend.ask({"op": "inside_shot", "path": os.path.abspath(os.fspath(path))}).get("inside"))


def load_document(path):
    """A tool's OWN JSON document (a run tree's result.json, a pinned pose, a dump): json.load of it, refused inside a
    shot's folder, whose files are read only through the Shot (load_swing, truth, …)."""
    path = os.path.abspath(os.fspath(path))
    if inside_shot_folder(path):
        raise SwingDocError(f"{path} is inside a shot's folder: read a shot's files with load_swing / truth / media")
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def run_document(folder, with_doc=True):
    """A TOOL'S OWN RUN DOCUMENT: the swing-format document (a .ppsw or a swing.json) swinglab_run wrote into its output
    folder beside result.json in older run trees, read through the backend (never a shot's: refused in or inside a swing
    folder, whose document is load_swing's). {"exists", "mtimeMs", "doc"} ("doc" None unless with_doc and there)."""
    r = _backend.ask({"op": "run_document", "folder": os.path.abspath(os.fspath(folder)), "withDoc": bool(with_doc)})
    return {"exists": bool(r.get("exists")), "mtimeMs": int(r.get("mtimeMs") or 0), "doc": r.get("doc")}


def run_result(folder):
    """A RUN FOLDER'S ANSWER: the newer of its result.json and its run document (run_document). An older swinglab_run's
    rename onto an existing result.json could fail silently and leave a stale one beside a fresh document, so the newer
    file is the run's answer (swinglab_run now writes result.json atomically). Returns (doc, chosen, skipped): chosen
    "result.json" or "run document", skipped the other when both are there; (None, None, []) when neither is."""
    folder = os.path.abspath(os.fspath(folder))
    rp = os.path.join(folder, "result.json")
    cands = []
    if os.path.isfile(rp):
        cands.append((os.path.getmtime(rp) * 1000.0, "result.json"))
    rd = run_document(folder, with_doc=False)
    if rd["exists"]:
        cands.append((float(rd["mtimeMs"]), "run document"))
    if not cands:
        return None, None, []
    cands.sort(reverse=True)
    chosen = cands[0][1]
    doc = load_document(rp) if chosen == "result.json" else run_document(folder)["doc"]
    return doc, chosen, [c[1] for c in cands[1:]]


def analysis_origin_us(doc):
    """The origin every analysis time of `doc` is read against: the C++ documentAnalysisOriginUs
    (src/Vocabulary/Analysis/swing_analysis.h), ported. A stamped document (analysis.timeBase "window") is
    window time already: 0. An unstamped one gives its clock.t0_us."""
    an = doc.get("analysis") if isinstance(doc, dict) else None
    if isinstance(an, dict) and an.get("timeBase") == "window":
        return 0
    return int((doc.get("clock") or {}).get("t0_us") or 0)


def window_time_us(t, t0):
    """THE ONE RULE, ported (windowTimeUs, swing_analysis.h): an instant at or after the window's
    start on its clock comes back to window time; a value below it (already relative, or an unset
    marker) passes through unchanged."""
    return t - t0 if t >= t0 else t
