#!/usr/bin/env python3
"""cabin_perf.py: the cabin side of tools/method/cabin_perf_baseline.sh. It takes the performance readings on the
studio PC (the cabin) and writes them to <run dir>/results.json. Standard library only. On the cabin it runs with the
swinglab venv's python, from a copy the Mac puts in the run dir, so the cabin runs the Mac's copy, committed or not.

  python -I cabin_perf.py --run-dir <C:\\PinPointStudio\\scratch\\perf-...> --repo <checkout> --share <C:\\PinPointStudio>
                          --swings <file: one corpus-relative swing path per line> --fixture-session <corpus-relative>
                          [--shots 50]
  python3 -I cabin_perf.py --self-test       proves the guards and the parsing on the Mac; touches no real store

What it measures, in this order, with the run dir as the only place it writes:
  1. The real stores before: the settings file's sha256 (%APPDATA%\\PinPointStudio\\PinPointStudio.ini), the Recycle Bin's
     item count, the Credential Manager's entry count (as studio-build.cmd's tests mode does).
  2. The idle guard: BUSY (exit 20) while a user is logged on (quser), or while PinPointStudio.exe, or any image whose
     name holds Foresight, FSX or GSPro, runs. It never kills anything.
  3. post_shot_bench (build\\tests-vs18, a DEBUG tree: the only tree that builds it) with --fixtures the corpus session
     (read through its Shots by the tools' one entry, which writes nothing there), --shots N, a new library in the run
     dir. From its [PostShot] lines: the p50 and p95
     (nearest rank) of "timed" (the GUI-thread steps summed) and of "span" (the whole window, which holds the 1.5 s
     debounced write). Debug figures, and named so.
  4. The analysis: build\\Release-Installer\\swinglab_run.exe <swing> --out <run dir>\\analysis\\<n>, one process per swing,
     in place (Qt's bin and the tree on PATH), pose inferred on the GPU (no --pose). Wall time per swing; the total only
     when every swing succeeded. While it runs, nvidia-smi samples the whole GPU's memory.used every 250 ms (Windows'
     WDDM gives no per-process figure: --query-compute-apps answers [N/A]); the idle level is the median of 2 s before
     the first swing; the peak is the highest sample.
  5. The real stores after. A change is exit 13: the readings are kept in results.json but the Mac writes no row.
  The simulator and launch-monitor images are looked for every 10 s during 3 and 4, and at the end.

A reading that could not be taken is null in results.json (the CSV's "-"), never 0, with its reason in "notes".
Exit: 0 done (some readings may be null), 2 refused (arguments, a path outside the scratch root), 13 a real store
changed, 20 BUSY.
"""

import argparse
import hashlib
import json
import math
import os
import re
import statistics
import subprocess
import sys
import tempfile
import threading
import time

BUSY_RE = re.compile(r"^pinpointstudio\.exe$|foresight|fsx|gspro", re.I)
SIM_RE = re.compile(r"foresight|fsx|gspro", re.I)
POSTSHOT_RE = re.compile(r"^\[PostShot\] \S+ span ([0-9.]+) ms, timed ([0-9.]+) ms")


class Refused(Exception):
    pass


# ── the machine, behind one seam so the self-test can stand in for it ────────────────────────────────────────────────
class Machine:
    """The real cabin: commands through subprocess, the real store paths."""

    def __init__(self):
        self.appdata = os.environ.get("APPDATA", "")

    def run(self, argv, timeout=60):
        """(exit code, stdout then stderr): quser says "No User exists" on stderr."""
        try:
            p = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, errors="replace")
            return p.returncode, p.stdout + p.stderr
        except (OSError, subprocess.SubprocessError) as e:
            return -1, str(e)

    def images(self):
        rc, out = self.run(["tasklist", "/fo", "csv", "/nh"])
        names = [m.group(1) for m in re.finditer(r'^"([^"]*)"', out, re.M)]
        if rc != 0 or not names:
            raise Refused("tasklist failed or listed nothing, so the idle guard cannot see")
        return names

    def users(self):
        # quser exits 1 with "No User exists for *" when nobody is logged on.
        rc, out = self.run(["quser"])
        lines = [l for l in out.splitlines() if l.strip() and not l.lstrip().upper().startswith("USERNAME")]
        if rc != 0 and "no user exists" in out.lower():
            return []
        if rc != 0 and not lines:
            raise Refused("quser failed, so the idle guard cannot see who is logged on")
        return [l.split()[0].lstrip(">") for l in lines]

    def settings_file(self):
        return os.path.join(self.appdata, "PinPointStudio", "PinPointStudio.ini") if self.appdata else ""

    def recycle_count(self):
        rc, out = self.run(["powershell", "-NoProfile", "-Command",
                            "(New-Object -ComObject Shell.Application).Namespace(10).Items().Count"])
        out = out.strip()
        return out if rc == 0 and out.isdigit() else "unknown"

    def credential_count(self):
        rc, out = self.run(["cmdkey", "/list"])
        return str(out.count("Target:")) if rc == 0 else "unknown"

    def gpu_sampler(self):
        return ["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits", "-lms", "250"]


def sha256_of(path):
    if not path or not os.path.isfile(path):
        return "none"
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def stores(machine):
    return {"settings": sha256_of(machine.settings_file()), "recycle": machine.recycle_count(),
            "credentials": machine.credential_count()}


def busy_reasons(machine):
    why = ["a user is logged on (%s)" % ", ".join(machine.users())] if machine.users() else []
    hits = sorted({n for n in machine.images() if BUSY_RE.search(n)})
    return why + ["%s is running" % n for n in hits]


def sim_running(machine):
    try:
        return any(SIM_RE.search(n) for n in machine.images())
    except Refused:
        return None


# ── paths ────────────────────────────────────────────────────────────────────────────────────────────────────────────
def strictly_under(path, root):
    """True when path is strictly beneath root, compared after resolving, with no '..' component given."""
    if ".." in re.split(r"[\\/]", path):
        return False
    p = os.path.normcase(os.path.realpath(path))
    r = os.path.normcase(os.path.realpath(root))
    return p != r and p.startswith(r.rstrip("\\/") + os.sep)


def check_paths(run_dir, share, machine):
    scratch = os.path.join(share, "scratch")
    if not strictly_under(run_dir, scratch):
        raise Refused("--run-dir %s is not strictly beneath the scratch root %s" % (run_dir, scratch))
    ini = machine.settings_file()
    if ini and os.path.normcase(os.path.realpath(run_dir)).startswith(
            os.path.normcase(os.path.realpath(os.path.dirname(ini)))):
        raise Refused("--run-dir %s is inside the real settings folder" % run_dir)


# ── parsing ──────────────────────────────────────────────────────────────────────────────────────────────────────────
def nearest_rank(values, p):
    if not values:
        return None
    s = sorted(values)
    return s[max(0, math.ceil(p / 100.0 * len(s)) - 1)]


def postshot_stats(text):
    span, timed = [], []
    for line in text.splitlines():
        m = POSTSHOT_RE.match(line.strip())
        if m:
            span.append(float(m.group(1)))
            timed.append(float(m.group(2)))
    return {"shots": len(span),
            "timed_p50": nearest_rank(timed, 50), "timed_p95": nearest_rank(timed, 95),
            "span_p50": nearest_rank(span, 50), "span_p95": nearest_rank(span, 95)}


# ── the steps ────────────────────────────────────────────────────────────────────────────────────────────────────────
class Watch:
    """Samples the GPU (nvidia-smi, its own process, ended by us) and the simulator images while a step runs."""

    def __init__(self, machine, notes):
        self.machine, self.notes = machine, notes
        self.samples, self.sim_seen, self.proc, self._stop = [], False, None, threading.Event()

    def start(self):
        try:
            self.proc = subprocess.Popen(self.machine.gpu_sampler(), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                         text=True)
            threading.Thread(target=self._read, daemon=True).start()
        except OSError as e:
            self.notes.append("nvidia-smi could not start (%s), so no VRAM reading" % e)
        threading.Thread(target=self._sim, daemon=True).start()

    def _read(self):
        for line in self.proc.stdout:
            line = line.strip()
            if line.isdigit():
                self.samples.append((time.monotonic(), int(line)))

    def _sim(self):
        while not self._stop.wait(10):
            if sim_running(self.machine):
                self.sim_seen = True

    def stop(self):
        self._stop.set()
        if self.proc:
            self.proc.kill()   # our own sampler only
            self.proc.wait()


def timed_run(argv, cwd, env, timeout, log):
    t0 = time.perf_counter()
    with open(log, "w", encoding="utf-8", errors="replace") as out:
        try:
            p = subprocess.Popen(argv, cwd=cwd, env=env, stdout=out, stderr=subprocess.STDOUT)
        except OSError as e:
            return None, "could not start (%s)" % e
        try:
            rc = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            p.kill()   # the process this run started, nothing else
            p.wait()
            return None, "timed out after %d s" % timeout
    secs = time.perf_counter() - t0
    return (secs, None) if rc == 0 else (None, "exit %d" % rc)


def measure(a, machine, notes, res):
    env = dict(os.environ)
    qt_bin = r"C:\Qt\6.11.0\msvc2022_64\bin"
    ri = os.path.join(a.repo, "build", "Release-Installer")
    tests = os.path.join(a.repo, "build", "tests-vs18")
    corpus = os.path.join(a.share, "corpus")
    watch = Watch(machine, notes)
    watch.start()
    try:
        # post_shot_bench, Debug.
        bench = a.bench or os.path.join(tests, "Analysis", "post_shot_bench.exe")
        fx = os.path.join(corpus, a.fixture_session)
        if not os.path.isfile(bench):
            notes.append("post_shot_bench: no %s" % bench)
        elif not os.path.isdir(fx):
            notes.append("post_shot_bench: no fixture session %s in the corpus" % a.fixture_session)
        else:
            log = os.path.join(a.run_dir, "post_shot_bench.log")
            benv = dict(env, PATH=qt_bin + os.pathsep + os.path.dirname(bench) + os.pathsep + env.get("PATH", ""))
            secs, why = timed_run([bench, "--fixtures", fx, "--library", os.path.join(a.run_dir, "bench_library"),
                                   "--shots", str(a.shots)], a.run_dir, benv, a.bench_timeout, log)
            with open(log, encoding="utf-8", errors="replace") as f:
                st = postshot_stats(f.read())
            if why:
                notes.append("post_shot_bench %s" % why)
            elif st["shots"] != a.shots:
                notes.append("post_shot_bench printed %d [PostShot] lines of %d" % (st["shots"], a.shots))
            if why or st["shots"] != a.shots:
                st = {k: None for k in st}
            res["post_shot"] = dict(st, shots_asked=a.shots)

        # The analysis, with the GPU sampled.
        exe = a.swinglab or os.path.join(ri, "swinglab_run.exe")
        swings = [l.strip() for l in open(a.swings, encoding="utf-8") if l.strip() and not l.startswith("#")]
        res["analysis"] = {"swings": len(swings), "seconds": [], "total": None}
        if not os.path.isfile(exe):
            notes.append("analysis: no %s" % exe)
            res["analysis"]["seconds"] = [None] * len(swings)
        else:
            time.sleep(2)
            t_first = time.monotonic()
            idle = [v for t, v in watch.samples if t >= t_first - 2]
            res["vram_idle_mb"] = int(statistics.median(idle)) if idle else None
            aenv = dict(env, PATH=qt_bin + os.pathsep + ri + os.pathsep + env.get("PATH", ""))
            for i, rel in enumerate(swings, 1):
                out = os.path.join(a.run_dir, "analysis", str(i))
                os.makedirs(os.path.dirname(out), exist_ok=True)
                secs, why = timed_run([exe, os.path.join(corpus, rel), "--out", out], os.path.dirname(exe), aenv, a.swing_timeout,
                                      os.path.join(a.run_dir, "analysis_%d.log" % i))
                if not why and not os.path.isfile(os.path.join(out, "result.json")):
                    secs, why = None, "exit 0 but no result.json"
                if why:
                    notes.append("analysis swing %d of %d: %s" % (i, len(swings), why))
                res["analysis"]["seconds"].append(round(secs, 2) if secs is not None else None)
            ok = [s for s in res["analysis"]["seconds"] if s is not None]
            if swings and len(ok) == len(swings):
                res["analysis"]["total"] = round(sum(ok), 2)
            during = [v for t, v in watch.samples if t >= t_first]
            res["vram_peak_mb"] = max(during) if during else None
            if not during:
                notes.append("no nvidia-smi sample during the analysis, so no VRAM reading")
    finally:
        watch.stop()
    end_sim = sim_running(machine)
    res["sim_running"] = bool(watch.sim_seen or end_sim)
    if res["sim_running"]:
        notes.append("the simulator or launch-monitor software ran during the run (the GPU is shared)")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--run-dir")
    ap.add_argument("--repo")
    ap.add_argument("--share")
    ap.add_argument("--swings")
    ap.add_argument("--fixture-session")
    ap.add_argument("--shots", type=int, default=50)
    ap.add_argument("--swing-timeout", type=int, default=900)
    ap.add_argument("--bench-timeout", type=int, default=1800)
    # Test seams (the self-test only): stand-in executables.
    ap.add_argument("--_test_swinglab", dest="swinglab")
    ap.add_argument("--_test_bench", dest="bench")
    a = ap.parse_args(argv)
    if a.self_test:
        return self_test()
    return run(a, Machine())


def run(a, machine):
    for k in ("run_dir", "repo", "share", "swings", "fixture_session"):
        if not getattr(a, k):
            print("cabin_perf: REFUSED - --%s is required" % k.replace("_", "-"))
            return 2
    notes, res = [], {"post_shot": None, "analysis": None, "vram_idle_mb": None, "vram_peak_mb": None}
    out = os.path.join(a.run_dir, "results.json")
    try:
        check_paths(a.run_dir, a.share, machine)
        before = stores(machine)
        print("cabin_perf: stores before - settings %s, Recycle Bin %s, Credential Manager %s"
              % (before["settings"][:16], before["recycle"], before["credentials"]), flush=True)
        busy = busy_reasons(machine)
        if busy:
            print("cabin_perf: BUSY - %s; nothing measured" % "; ".join(busy), flush=True)
            return 20
    except Refused as e:
        print("cabin_perf: REFUSED - %s" % e, flush=True)
        return 2
    measure(a, machine, notes, res)
    after = stores(machine)
    changed = [k for k in before if before[k] != after[k]]
    res["stores_changed"] = changed
    res["notes"] = notes
    with open(out, "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    print("cabin_perf: stores after - settings %s, Recycle Bin %s, Credential Manager %s"
          % (after["settings"][:16], after["recycle"], after["credentials"]), flush=True)
    if changed:
        print("cabin_perf: REAL STORE CHANGED - %s" % ", ".join(changed), flush=True)
        return 13
    print("cabin_perf: done - results in %s" % out, flush=True)
    return 0


# ── the self-test ────────────────────────────────────────────────────────────────────────────────────────────────────
def self_test():
    fails = []

    def check(ok, what):
        print(("ok   - " if ok else "FAIL - ") + what)
        if not ok:
            fails.append(what)

    class Fake(Machine):
        def __init__(self, root):
            self.appdata = os.path.join(root, "appdata")
            self.imgs, self.who, self.recycle, self.gpu = ["explorer.exe"], [], "3", None

        def images(self):
            if not self.imgs:
                raise Refused("tasklist listed nothing")
            return list(self.imgs)

        def users(self):
            return list(self.who)

        def recycle_count(self):
            return self.recycle

        def credential_count(self):
            return "7"

        def gpu_sampler(self):
            # 5200 MB while a stand-in swing runs (it holds the marker file), 600 MB otherwise.
            return self.gpu or [sys.executable, "-c",
                                "import os, time\nwhile True:\n print(5200 if os.path.exists(%r) else 600, flush=True)"
                                "\n time.sleep(0.05)" % os.path.join(os.path.dirname(self.appdata), "gpu-busy")]

    with tempfile.TemporaryDirectory() as t:
        t = os.path.realpath(t)
        share = os.path.join(t, "share")
        corpus = os.path.join(share, "corpus")
        os.makedirs(os.path.join(share, "scratch"))
        m = Fake(t)
        os.makedirs(os.path.dirname(m.settings_file()))
        with open(m.settings_file(), "w") as f:
            f.write("[%General]\nathleteLibraryPath=C:/real/library\n")
        for i in (1, 2):
            os.makedirs(os.path.join(corpus, "swings", "fx", "swing_000%d" % i))
            os.makedirs(os.path.join(corpus, "swings", "s", "swing_000%d" % i))
        swings = os.path.join(t, "swings.txt")
        with open(swings, "w") as f:
            f.write("# the set\nswings/s/swing_0001\nswings/s/swing_0002\n")
        bench = os.path.join(t, "bench.py")
        with open(bench, "w") as f:
            f.write("import sys\nfor i in range(1, 5):\n"
                    "    print('[PostShot] ab/%d span %d ms, timed %d ms: save 1' % (i, 2000 + i * 100, i * 10))\n")
        sl = os.path.join(t, "swinglab.py")
        with open(sl, "w") as f:
            f.write("import os, sys, time\nmark = %r\nopen(mark, 'w').close()\ntime.sleep(0.4)\nos.remove(mark)\n"
                    "out = sys.argv[sys.argv.index('--out') + 1]\nos.makedirs(out, exist_ok=True)\n"
                    "if not (sys.argv[1].endswith('0001') and 'NORESULT' in os.environ):\n"
                    "    open(os.path.join(out, 'result.json'), 'w').close()\n"
                    "sys.exit(3 if sys.argv[1].endswith('0002') and 'FAILTWO' in os.environ else 0)\n"
                    % os.path.join(t, "gpu-busy"))
        # Stand-ins run through the python that runs this test.
        if os.name != "nt":
            for p in (bench, sl):
                with open(p) as f:
                    body = f.read()
                with open(p, "w") as f:
                    f.write("#!%s\n%s" % (sys.executable, body))
                os.chmod(p, 0o755)

        def args(run_dir, extra=()):
            ap = ["--run-dir", run_dir, "--repo", os.path.join(t, "repo"), "--share", share, "--swings", swings,
                  "--fixture-session", "swings/fx", "--shots", "4", "--_test_swinglab", sl, "--_test_bench", bench]
            p = argparse.ArgumentParser()
            for k in ("--run-dir", "--repo", "--share", "--swings", "--fixture-session"):
                p.add_argument(k)
            p.add_argument("--shots", type=int)
            p.add_argument("--_test_swinglab", dest="swinglab")
            p.add_argument("--_test_bench", dest="bench")
            ns = p.parse_args(list(ap) + list(extra))
            ns.swing_timeout, ns.bench_timeout = 30, 30
            return ns

        def fresh(name):
            d = os.path.join(share, "scratch", name)
            os.makedirs(d)
            return d

        # Paths.
        check(run(args(share), m) == 2, "a run dir that is the share itself is refused (2)")
        check(run(args(os.path.join(share, "scratch")), m) == 2, "a run dir that is the scratch root itself is refused (2)")
        check(run(args(os.path.join(share, "scratch", "..", "corpus")), m) == 2, "a run dir with '..' is refused (2)")
        check(run(args(os.path.join(t, "elsewhere")), m) == 2, "a run dir outside the scratch root is refused (2)")
        # Busy.
        m.imgs = ["explorer.exe", "PinPointStudio.exe"]
        d = fresh("busy1")
        check(run(args(d), m) == 20 and not os.path.exists(os.path.join(d, "results.json")),
              "PinPoint Studio running: BUSY (20), nothing measured")
        m.imgs = ["explorer.exe", "Foresight.Premier.exe"]
        check(run(args(fresh("busy2")), m) == 20, "the simulator running: BUSY (20)")
        m.imgs, m.who = ["explorer.exe"], ["developer"]
        check(run(args(fresh("busy3")), m) == 20, "a user logged on: BUSY (20)")
        m.who, m.imgs = [], []
        check(run(args(fresh("blind")), m) == 2, "a tasklist that lists nothing fails closed (2)")
        m.imgs = ["explorer.exe"]
        # A full run.
        d = fresh("ok")
        rc = run(args(d), m)
        r = json.load(open(os.path.join(d, "results.json")))
        check(rc == 0, "an idle run ends 0")
        check(r["post_shot"]["timed_p50"] == 20 and r["post_shot"]["timed_p95"] == 40
              and r["post_shot"]["span_p50"] == 2200 and r["post_shot"]["span_p95"] == 2400,
              "post_shot p50/p95 by nearest rank of timed and span: %s" % r["post_shot"])
        check(not os.listdir(os.path.join(corpus, "swings", "fx", "swing_0001")), "nothing is written into the corpus")
        check(len(r["analysis"]["seconds"]) == 2 and all(s and s > 0.3 for s in r["analysis"]["seconds"])
              and r["analysis"]["total"] is not None, "each swing is timed and the total given: %s" % r["analysis"])
        check(r["vram_peak_mb"] == 5200 and r["vram_idle_mb"] == 600,
              "VRAM: the peak of the samples during the analysis, the idle median before (%s, %s)"
              % (r["vram_peak_mb"], r["vram_idle_mb"]))
        check(r["sim_running"] is False and r["stores_changed"] == [], "simulator not seen; stores unchanged")
        # A failed swing: its time and the total are null, never 0, with a note.
        os.environ["FAILTWO"] = "1"
        try:
            d = fresh("fail")
            rc = run(args(d), m)
        finally:
            del os.environ["FAILTWO"]
        r = json.load(open(os.path.join(d, "results.json")))
        check(rc == 0 and r["analysis"]["seconds"][1] is None and r["analysis"]["total"] is None
              and any("swing 2 of 2: exit 3" in n for n in r["notes"]),
              "a failed swing is null (not 0), the total null, and a note says why")
        # Exit 0 without a result.json is a failure, not a time.
        os.environ["NORESULT"] = "1"
        try:
            d = fresh("noresult")
            run(args(d), m)
        finally:
            del os.environ["NORESULT"]
        r = json.load(open(os.path.join(d, "results.json")))
        check(r["analysis"]["seconds"][0] is None and any("swing 1 of 2: exit 0 but no result.json" in n for n in r["notes"]),
              "a swing that exits 0 with no result.json is null, with a note")
        # No GPU sampler.
        m.gpu = [os.path.join(t, "no-such-nvidia-smi")]
        d = fresh("nogpu")
        run(args(d), m)
        r = json.load(open(os.path.join(d, "results.json")))
        check(r["vram_peak_mb"] is None and any("nvidia-smi" in n for n in r["notes"]),
              "no nvidia-smi: the VRAM readings are null, with a note")
        m.gpu = None
        # A bench that prints fewer lines than shots asked.
        d = fresh("short")
        run(args(d, ["--shots", "9"]), m)
        r = json.load(open(os.path.join(d, "results.json")))
        check(r["post_shot"]["timed_p50"] is None and any("4 [PostShot] lines of 9" in n for n in r["notes"]),
              "a bench short of its shots gives null percentiles, with a note")

        # A store that changes during the run: exit 13.
        class Changing(Fake):
            n = 0

            def recycle_count(self):
                Changing.n += 1
                return "3" if Changing.n == 1 else "4"

        c = Changing(t)
        check(run(args(fresh("store")), c) == 13, "the Recycle Bin's count changing is exit 13 (a real store changed)")
        check(postshot_stats("noise\n[PostShot] x span 5 ms, timed 1.5 ms: a")["timed_p50"] == 1.5,
              "a [PostShot] line among other output is parsed")
        check(nearest_rank([], 50) is None, "no values: no percentile (null, never 0)")
    print("self-test: all cases hold" if not fails else "self-test: %d FAILED" % len(fails))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
