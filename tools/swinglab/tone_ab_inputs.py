#!/usr/bin/env python3
"""tone_ab_inputs - #183's analysis A/B: the population manifest and the input trees (plan section 4).

    python3 -I tools/swinglab/tone_ab_inputs.py --share <share> --library <session folder> [--library ...]
                                                [--root <share>/scratch/i183-ab] [--manifest-only | --verify-sources]

--share is the share's mount point (or the environment variable TONE_AB_SHARE); --library names each library
session folder to add, relative to the share or absolute (the run of 25 Nov added that day's six sessions,
9 swings). Nothing private is a default: both come from the caller.

Reads (never writes) the corpus (<share>/corpus/swings, the 139 swings with video) and the --library sessions,
and writes under --root (default <share>/scratch/i183-ab):
  manifest.json / manifest.csv  one row per swing: id, session, swing, golfer, cameras (face-on, DTL file),
                                raw sidecars, stored ball baseline, pin source (parity / pose3 / b1) and pin
                                paths, truth, launch-monitor clubhead speed, impactUs (parity_set.json)
  in/<session>/<swing>/         each session's chosen swings, without their raw sidecars, with the session's own files,
                                copied through the Session (Session::copyTo, file times kept)
  in_nobase/<session>/<swing>/  the same for the swings with a stored ball baseline, without it either
  sources.json                  size and mtime of every source file read, so a later check can show the
                                corpus and the library were untouched (--verify-sources)
The copies leave the excluded parts out while copying; nothing is ever deleted from a source.

Golfers are letters, never names: each athlete id (a session folder's second field, <date>_<athlete>_<kind>_<n>)
gets the next letter, A, B, C..., in the order of its first session, the corpus's in date order and then the
--library sessions. On the 25 Nov population that gives the report's A, B and C.
"""
import argparse
import csv
import json
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from pp_swingdoc import SwingDocError, copy_sessions, file_stamps, load_swing, media, truth  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
SHARE = ""            # set from --share in main()
CORPUS = ""
LIB_SESSIONS = []
PARITY_SET = os.path.join(REPO, "tools", "parity", "parity_set.json")
GOLFERS = {}          # athlete id -> letter, in order of first session (golfer_of)


def log(m):
    print(m, flush=True)


def golfer_of(session):
    """The letter of the session's athlete: the next free one the first time an athlete is seen."""
    parts = session.split("_")
    if len(parts) < 3:
        return "?"
    if parts[1] not in GOLFERS:
        GOLFERS[parts[1]] = chr(ord("A") + len(GOLFERS))
    return GOLFERS[parts[1]]


def lm_reading(doc):
    """The document's launchMonitor clubheadSpeed (mph), or None."""
    lm = doc.get("launchMonitor")
    if not isinstance(lm, dict):
        return None, "none"
    v = lm.get("clubheadSpeed")
    return (float(v) if isinstance(v, (int, float)) and v > 0 else None), lm.get("kind") or "?"


def has_media(wd, stream, part):
    try:
        media(wd, stream, part)
        return True
    except SwingDocError:
        return False


def swing_rows():
    pset = json.load(open(PARITY_SET))
    pins = {w["swing"]: w for w in pset["swings"]}
    rows = []
    sessions = []
    cs = os.path.join(CORPUS, "swings")
    for s in sorted(os.listdir(cs)):
        if os.path.isdir(os.path.join(cs, s)):
            sessions.append(("corpus", os.path.join(cs, s)))
    for s in LIB_SESSIONS:
        sessions.append(("library", s))
    for origin, sd in sessions:
        sname = os.path.basename(sd)
        for w in sorted(os.listdir(sd)):
            wd = os.path.join(sd, w)
            if not (w.startswith("swing_") and os.path.isdir(wd)):
                continue
            if not has_media(wd, "Face-On", "video"):
                continue                      # 2026-08-04: no video
            try:
                doc = load_swing(wd)
            except SwingDocError as e:
                log("skipping %s: %s" % (wd, e))
                continue
            vstreams = [st for st in doc.get("streams", []) if st.get("kind") == "video"]
            others = [st for st in vstreams if st.get("alias") != "Face-On" and has_media(wd, st, "video")]
            rel = os.path.relpath(wd, SHARE).replace(os.sep, "/")
            sid = "%s__%s" % (sname, w)
            r = {"id": sid, "origin": origin, "session": sname, "swing": w, "src": rel, "golfer": golfer_of(sname),
                 "dtlFile": os.path.basename(media(wd, others[0], "video")) if others else "",
                 "dtlAlias": others[0].get("alias", "") if others else "", "twoCamera": bool(others),
                 "raw": any(has_media(wd, st, "raw") for st in vstreams),
                 "baseline": has_media(wd, "Face-On", "ballbase"),
                 "truth": truth(wd) is not None}
            key = "swings/%s/%s" % (sname, w)
            if origin == "corpus" and key in pins:
                p = pins[key]
                r.update(pinSource="parity", pin="corpus/" + p["pose"],
                         dtlPin=("corpus/" + p["dtlPose"]) if p.get("dtlPose") else "",
                         impactUs=p.get("impactUs"))
            elif origin == "corpus" and os.path.exists(os.path.join(CORPUS, "pose3", sid + ".json")):
                r.update(pinSource="pose3", pin="corpus/pose3/%s.json" % sid, dtlPin="", impactUs=None)
            else:
                r.update(pinSource="b1", pin="", dtlPin="", impactUs=None)
            if r["twoCamera"] and r["pinSource"] != "b1" and not r["dtlPin"]:
                r["dtlPinNote"] = "two cameras but no pinned DTL pose"
            chs, kind = lm_reading(doc)
            r["lmClubheadMph"] = chs
            r["lmKind"] = kind
            rows.append(r)
    return rows


def copy_tree_of(session_src, dst_tree, swings, leave_out, record):
    """One session's chosen swings into <dst_tree>/<session>/, through its Session (pp_swingdoc.copy_sessions:
    Session::copyTo, file times kept), without the media parts in leave_out ("raw": each stream's raw sidecar;
    "ballbase": its stored ball baseline), with the session's own files. Every source file of what it carried, those
    left out too, goes into record (relative to the share: [size, mtime in seconds]). Returns the bytes copied."""
    got = copy_sessions([session_src], dst_tree, shots=swings, leave_out=leave_out, into_athlete_folder=True)
    copy = got["sessions"][0]
    dsts = []
    for path, size, mtime_ms in got["sources"]:
        record[os.path.relpath(path, SHARE)] = [int(size), mtime_ms / 1000.0]
        dsts.append(os.path.join(copy, os.path.relpath(path, session_src)))
    return sum(int(size) for _p, exists, size, _m in file_stamps(dsts) if exists)


def main():
    global SHARE, CORPUS, LIB_SESSIONS
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--share", default=os.environ.get("TONE_AB_SHARE", ""),
                    help="the share's mount point (default: $TONE_AB_SHARE)")
    ap.add_argument("--library", action="append", default=[],
                    help="a library session folder to add, relative to the share or absolute; repeatable")
    ap.add_argument("--root", help="the run's root (default <share>/scratch/i183-ab)")
    ap.add_argument("--manifest-only", action="store_true")
    ap.add_argument("--verify-sources", action="store_true",
                    help="re-stat every source file in sources.json and report any change")
    a = ap.parse_args()
    if not a.share or not os.path.isdir(os.path.join(a.share, "scratch")):
        log("refusing: --share (or TONE_AB_SHARE) must name the mounted share, the folder that holds scratch/")
        return 2
    SHARE = os.path.realpath(a.share)
    CORPUS = os.path.join(SHARE, "corpus")
    LIB_SESSIONS = [os.path.normpath(os.path.join(SHARE, s)) for s in a.library]
    root = os.path.realpath(a.root or os.path.join(SHARE, "scratch", "i183-ab"))
    if not root.startswith(os.path.join(os.path.realpath(SHARE), "scratch") + os.sep):
        log("refusing: --root must be inside the share's scratch")
        return 2
    if a.verify_sources:
        rec = json.load(open(os.path.join(root, "sources.json")))
        bad = 0
        rels = sorted(rec)
        # a stat of each through the backend (pp_swingdoc.file_stamps); the record's mtime is in seconds, the stamp's in ms
        for rel, (_p, exists, size, mtime_ms) in zip(rels, file_stamps([os.path.join(SHARE, r) for r in rels])):
            want_size, want_mtime = rec[rel]
            if not exists or size != want_size or abs(mtime_ms / 1000.0 - want_mtime) > 2e-3:
                bad += 1
                log("CHANGED %s" % rel)
        log("sources: %d files checked, %d changed" % (len(rec), bad))
        return 1 if bad else 0
    os.makedirs(root, exist_ok=True)
    rows = swing_rows()
    log("swings: %d (two-camera %d, face-on only %d; raw %d; baseline %d; truth %d; LM %d; pins parity %d, pose3 %d, b1 %d)"
        % (len(rows), sum(r["twoCamera"] for r in rows), sum(not r["twoCamera"] for r in rows),
           sum(r["raw"] for r in rows), sum(r["baseline"] for r in rows), sum(r["truth"] for r in rows),
           sum(r["lmClubheadMph"] is not None for r in rows),
           sum(r["pinSource"] == "parity" for r in rows), sum(r["pinSource"] == "pose3" for r in rows),
           sum(r["pinSource"] == "b1" for r in rows)))
    log("sessions: %d" % len({r["session"] for r in rows}))
    man = {"created": time.strftime("%Y-%m-%dT%H:%M:%S"), "swings": rows}
    with open(os.path.join(root, "manifest.json"), "w") as f:
        json.dump(man, f, indent=1, sort_keys=True)
    cols = ["id", "origin", "golfer", "twoCamera", "dtlFile", "raw", "baseline", "truth", "pinSource", "pin", "dtlPin",
            "impactUs", "lmClubheadMph", "lmKind"]
    with open(os.path.join(root, "manifest.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)
    if a.manifest_only:
        return 0
    record = {}
    t0 = time.time()
    tot = {"in": 0, "in_nobase": 0}
    by_session = {}
    for r in rows:
        by_session.setdefault(os.path.dirname(os.path.join(SHARE, r["src"])), []).append(r)
    for session_src, rs in sorted(by_session.items()):
        for tree, leave_out, chosen in (("in", ["raw"], rs), ("in_nobase", ["raw", "ballbase"], [r for r in rs if r["baseline"]])):
            if not chosen:
                continue
            try:
                tot[tree] += copy_tree_of(session_src, os.path.join(root, tree), [r["swing"] for r in chosen], leave_out, record)
            except SwingDocError as e:   # a used root (the session is already there), or a refused source
                log("refusing: %s into %s/: %s" % (os.path.basename(session_src), tree, e))
                return 2
        log("copied %s" % ", ".join(r["id"] for r in rs))
    with open(os.path.join(root, "sources.json"), "w") as f:
        json.dump(record, f, indent=0, sort_keys=True)
    log("copied in/ %.2f GB, in_nobase/ %.2f GB in %.0f s; %d source files recorded"
        % (tot["in"] / 1e9, tot["in_nobase"] / 1e9, time.time() - t0, len(record)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
