"""parity_baseline_cli_test - a --self-test never becomes a real run (the shot-ownership plan's phase 3).

parity_baseline.py ran its self-test only when it was called with exactly `--self-test`; given a label as well
(`parity_baseline.py x --self-test`) argparse took the flag, nothing read it, and a real Mac half ran: the library's
sessions were copied into the share's scratch. Every path that would reach a library, the share or a tool is replaced
here by one that records the call and stops, so this test reaches nothing.

  C1 `--self-test` alone runs the self-test, exit 0, and reaches no run.
  C2 `--self-test` with a label, or with any other option, is refused (exit 2) and reaches no run.
  C3 a label with no --self-test reaches the run (the stand-in records it): the guard is not over-broad.
  C4 parity_diff.py likewise: --self-test alone runs its cases; with labels it is refused and reads no run tree.

Standard library only:  python3 -I tools/parity/tests/parity_baseline_cli_test.py
"""
import contextlib
import io
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))     # tools/parity
sys.path.insert(0, os.path.join(HERE, "..", ".."))  # tools/
import parity_baseline as pb  # noqa: E402
import parity_diff as pd  # noqa: E402

FAILS = 0


def check(ok, label):
    global FAILS
    FAILS += 0 if ok else 1
    print(f"  [{'PASS' if ok else 'FAIL'}] {label}")


class Reached(Exception):
    pass


def run(argv):
    """main() with argv, every run path stubbed: (exit code, the paths it reached)."""
    reached = []

    def stop(name):
        def f(*a, **k):
            reached.append(name)
            raise Reached(name)
        return f
    saved = (pb.mac_half, pb.analysis_half, pb.pc.require_scratch, pb.pc.read_json)
    pb.mac_half, pb.analysis_half = stop("mac_half"), stop("analysis_half")
    pb.pc.require_scratch, pb.pc.read_json = stop("require_scratch"), stop("read_json")
    old_argv = sys.argv
    sys.argv = ["parity_baseline.py"] + argv
    try:
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            try:
                rc = pb.main()
            except Reached:
                rc = None
            except SystemExit as e:
                rc = e.code
    finally:
        sys.argv = old_argv
        pb.mac_half, pb.analysis_half, pb.pc.require_scratch, pb.pc.read_json = saved
    return rc, reached


def main():
    rc, reached = run(["--self-test"])
    check(rc == 0 and not reached, "C1 --self-test alone: the self-test, exit 0, no run reached")
    for argv in (["x", "--self-test"], ["--self-test", "x"], ["--self-test", "--half", "analysis"],
                 ["x", "--half", "mac", "--self-test"]):
        rc, reached = run(argv)
        check(rc == 2 and not reached, f"C2 {' '.join(argv)}: refused (exit 2), no run reached")
    rc, reached = run(["x"])
    check(reached == ["require_scratch"], "C3 a label alone reaches the run (the guard is not over-broad)")
    saved_run, reached = pd.run, []
    old_argv = sys.argv
    try:
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            sys.argv = ["parity_diff.py", "--self-test"]   # its own cases, on its own temporary trees
            rc_alone = pd.main()
            pd.run = lambda *a, **k: reached.append(a) or 0   # a real comparison would land here
            sys.argv = ["parity_diff.py", "a", "b", "--self-test"]
            rc_with = pd.main()
    finally:
        sys.argv, pd.run = old_argv, saved_run
    check(rc_alone == 0 and rc_with == 2 and not reached,
          "C4 parity_diff: --self-test alone runs its cases; with labels refused (exit 2), no run tree read")
    print(f"\n{'PASS' if FAILS == 0 else 'FAIL'} ({FAILS} failure{'' if FAILS == 1 else 's'})")
    return 0 if FAILS == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
