#!/bin/zsh
# cabin_perf_baseline.sh — an on-demand performance baseline of origin/main's tip, taken on the studio PC (the cabin)
# from the Mac, appending ONE row per commit to a history CSV. Run it only when the cabin is idle, and tell the owner
# first: it holds the cabin for about an hour, a Release and a Debug build at jom -j16 among it.
#
#   tools/method/cabin_perf_baseline.sh [--csv <file>] [jobs N] [--no-build-times]
#   tools/method/cabin_perf_baseline.sh --dry-run [--csv <file>]    prints what it would do; no lock, ssh or share write
#   tools/method/cabin_perf_baseline.sh --self-test                 proves it against a fake cabin in a temporary
#                                                                   directory; never the real share, ssh or cabin
#
# --csv defaults to /mnt/swingdata/scratch/perf/history.csv. jobs N (1 to 24, default 16) is jom's job count for every
# build. --no-build-times leaves build_times.sh out (its columns "-", the notes say so).
#
# What it does, in order:
#  1. The commit: fetches origin/main; the row is for its tip, which the cabin pulls. A row for that commit already in
#     the CSV is refused (exit 26) before the cabin is touched: history is never rewritten. To measure a commit again,
#     delete its row by hand first.
#  2. Build times: tools/method/build_times.sh <repo> jobs N, as it is (it takes and drops the cabin lock itself, pulls
#     the cabin, and times build\tests-vs18's clean, two header touches and one link). Its table's rows go into the CSV
#     when its commit is the measured one; otherwise "-" with a note.
#  3. The measurement, under the cabin lock (/mnt/swingdata/scratch/cabin.lock, cabin_run.sh's lock and holder format,
#     lane perf-baseline), after the idle pre-flight: BUSY (exit 20) while a user is logged on (quser) or while
#     PinPointStudio.exe, or any image whose name holds Foresight, FSX or GSPro, runs; a wait while a jom.exe, ctest.exe,
#     or a cmd.exe running studio-build.cmd or a scratch .cmd runs (up to 30 min, then exit 24). A run dir on the share
#     (/mnt/swingdata/scratch/perf-<stamp>/) gets run.cmd (ASCII, CRLF), a copy of tools/method/cabin_perf.py and the
#     swing list; run.cmd is launched detached (Win32_Process Create) and polled through the share every 60 s for up to
#     2 h. On the cabin it pulls fast-forward, then studio-build.cmd "release" (build\Release-Installer's PinPointStudio
#     and swinglab_run at that commit, nothing installed: never "app") and "build" (build\tests-vs18, for
#     post_shot_bench), then cabin_perf.py, which takes the readings (its header says how) with the real stores checked
#     before and after.
#  4. The row: appended to the CSV (the header is written once, when the file is new or empty); the run dir is deleted.
#
# The columns: sha (8 characters), date (the Mac's, local), sim_running (y when the simulator or launch-monitor software
# was seen during the run; it is refused at the start, so n is the usual), startup_ms and session50_open_ms (always "-":
# PinPoint Studio is never launched on the cabin, so they are not measured; the notes say so), analysis_total_s and
# analysis_s_1..8 (swinglab_run, one process per swing, pose inferred on the GPU, over eight
# fixed corpus swings: tools/parity/parity_set.json's swings 0, 8, 16, 24, 32, 40, 48 and 56; analysis_set is a digest
# of their ids, so a changed set shows), peak_vram_gpu_mb and idle_vram_gpu_mb (nvidia-smi's whole-GPU memory.used:
# Windows gives no per-process figure), post_shot_*_ms_debug (post_shot_bench's p50 and p95 of each shot's "timed" and
# "span", 50 shots over the parity set's cam_imu_lm corpus session, read in place; a DEBUG build, the only one that has
# the tool), build_* (build_times.sh's seconds), notes. A reading that could not be taken is "-", never 0, and the notes
# say why.
#
# Exit: 0 a row appended; 2 usage; 5 the cabin's Release build failed; 11 its test-tree build failed; 13 a REAL STORE
# changed on the cabin (no row; the run dir is kept); 20 BUSY; 21 refused on the Mac (no share, the repo not on
# origin/main, a CSV it cannot read); 22 ssh or the launch failed, or no results; 23 the cabin run did not end within
# 2 h (left running, the lock kept); 24 a foreign build still ran after 30 min; 26 a row for this commit exists.
#
# Test hooks, for the self-test only, given first: --_test_share <dir>, --_test_ssh <cmd>, --_test_repo <dir>,
# --_test_build_times <cmd>, --_test_poll <s>. Flags, not environment variables; --_test_share refuses the real share.

SELF=${0:A}
HERE=${SELF:h}
setopt pipefail

HOST=developer@GOLFSIMPC.local
REAL_SHARE=/mnt/swingdata
WSHARE='C:\PinPointStudio'
WREPO='C:\Users\developer\Projects\PinPointStudio'
WPY='C:\Users\developer\.swinglab-venv\Scripts\python.exe'
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=20 -o ServerAliveInterval=15 -o ServerAliveCountMax=4)
SWING_IDX=(0 8 16 24 32 40 48 56)
FIXTURE_CATEGORY=cam_imu_lm SHOTS=50
POLL=60 PRE_MAX=1800 RUN_MAX=7200 LAUNCH_GRACE=600
CSV_COLUMNS="sha,date,sim_running,startup_ms,session50_open_ms,analysis_total_s,analysis_s_1,analysis_s_2,analysis_s_3,analysis_s_4,analysis_s_5,analysis_s_6,analysis_s_7,analysis_s_8,analysis_set,peak_vram_gpu_mb,idle_vram_gpu_mb,post_shot_timed_p50_ms_debug,post_shot_timed_p95_ms_debug,post_shot_span_p50_ms_debug,post_shot_span_p95_ms_debug,build_clean_s,build_header_pp_debug_s,build_header_swing_analysis_s,build_link_s,notes"

say() { print -r -- "cabin_perf_baseline: $*"; }
die() { local rc=$1; shift; print -u2 -r -- "cabin_perf_baseline: $*"; exit $rc; }
now() { date +%s; }
usage() { print -u2 "usage: cabin_perf_baseline.sh [--csv <file>] [jobs N] [--no-build-times] [--dry-run] | --self-test"; }

# ── the set and the CSV ───────────────────────────────────────────────────────────────────────────────────────────────
# swing_set <repo>: the fixed swings' corpus-relative paths, one per line; then "set <digest>" and "fixture <path>".
swing_set() {
    python3 -I - "$1/tools/parity/parity_set.json" ${SWING_IDX[@]} $FIXTURE_CATEGORY <<'EOF'
import hashlib, json, sys
d = json.load(open(sys.argv[1]))
idx, cat = [int(i) for i in sys.argv[2:-1]], sys.argv[-1]
sw = [d["swings"][i] for i in idx]
for s in sw:
    print(s["swing"])
print("set " + hashlib.sha1("\n".join(s["id"] for s in sw).encode()).hexdigest()[:8])
print("fixture swings/" + next(s["session"] for s in d["sessions"] if s["category"] == cat))
EOF
}
has_row() { [[ -s $1 ]] && cut -d, -f1 "$1" | grep -qx -- "$2"; }
# csv_row <results.json> <sha> <set> <build-times table|-> <extra note>: one CSV line.
csv_row() {
    python3 -I - "$@" <<'EOF'
import csv, io, json, re, sys, time
res, sha, aset, bt, extra = sys.argv[1:6]
r = json.load(open(res)) if res != "-" else {}
notes = list(r.get("notes") or [])
d = lambda v: "-" if v is None else (("%.2f" % v).rstrip("0").rstrip(".") if isinstance(v, float) else str(v))
an = r.get("analysis") or {}
secs = (an.get("seconds") or []) + [None] * 8
ps = r.get("post_shot") or {}
build = {"clean": None, "pp_debug": None, "swing_analysis": None, "link": None}
if bt != "-":
    # build_times.sh's table: the step's label in 52 columns, then seconds, compiles, links, peak MB, notes.
    for line in open(bt, encoding="utf-8", errors="replace"):
        label, rest = line[:52].rstrip(), line[52:].split()
        if not rest or "(repeat)" in label:
            continue
        key = "clean" if label.startswith("clean") else "link" if label.startswith("link") else \
              "pp_debug" if label == "header Core/pp_debug.h" else \
              "swing_analysis" if label == "header Vocabulary/Analysis/swing_analysis.h" else None
        if not key:
            continue
        try:
            build[key] = None if rest[0] == "-" else float(rest[0])
        except ValueError:
            notes.append("build_times row %r unreadable" % label)
notes.append("startup and the 50-shot open not measured: no app launch on the cabin")
if extra:
    notes.append(extra)
row = [sha, time.strftime("%Y-%m-%d %H:%M"), "y" if r.get("sim_running") else "n", "-", "-", d(an.get("total"))] \
    + [d(s) for s in secs[:8]] + [aset, d(r.get("vram_peak_mb")), d(r.get("vram_idle_mb")),
       d(ps.get("timed_p50")), d(ps.get("timed_p95")), d(ps.get("span_p50")), d(ps.get("span_p95"))] \
    + [d(build[k]) for k in ("clean", "pp_debug", "swing_analysis", "link")] + ["; ".join(notes)]
out = io.StringIO()
csv.writer(out, lineterminator="\n").writerow(row)
sys.stdout.write(out.getvalue())
EOF
}

# ── the lock (cabin_run.sh's format and protocol, as build_times.sh keeps it) ─────────────────────────────────────────
HAVE_LOCK=0 LIVE=0
field() { sed -n "s/^$1=//p" "$2" 2>/dev/null | head -1 | tr -d '\r'; }
holder_text() {
    print -r -- "lane=perf-baseline
pid=$$
host=$(hostname -s)
start=$LOCK_START
started=$LOCK_STARTED
ceiling=$LOCK_CEIL
token=$TOKEN${1:+
run=$1}"
}
lock_take() {
    local i t tok start ceil run pid host lane started moved why
    while true; do
        if mkdir "$LOCK" 2>/dev/null; then
            LOCK_START=$(now) LOCK_STARTED=$(date '+%Y-%m-%d %H:%M:%S')
            for i in {1..30}; do
                holder_text > "$LOCK/holder" 2>/dev/null
                t=$(field token "$LOCK/holder")
                [[ $t == "$TOKEN" ]] && { HAVE_LOCK=1; say "took the cabin lock ($LOCK)"; return 0; }
                [[ -n $t || ! -e $LOCK ]] && break
                sleep 1
            done
            continue
        fi
        lane=$(field lane "$LOCK/holder"); pid=$(field pid "$LOCK/holder"); host=$(field host "$LOCK/holder")
        start=$(field start "$LOCK/holder"); started=$(field started "$LOCK/holder"); ceil=$(field ceiling "$LOCK/holder")
        tok=$(field token "$LOCK/holder"); run=$(field run "$LOCK/holder")
        [[ $start == <-> ]] || start=$(stat -f %m "$LOCK" 2>/dev/null || now)
        [[ $ceil == <-> ]] || ceil=9600
        why=
        if (( $(now) - start > ceil )); then why="over its ceiling"
        elif [[ -n $tok && -n $run && -s $SHARE/scratch/$run/rc.txt ]] &&
             { [[ $host == "$(hostname -s)" && $pid == <-> ]] && ! kill -0 $pid 2>/dev/null ||
               (( $(now) - $(stat -f %m "$SHARE/scratch/$run/rc.txt") > LAUNCH_GRACE )); }; then
            why="kept for its cabin run $run, which is over"
        fi
        if [[ -n $why && -n $tok ]]; then
            moved="$LOCK.stale.$TOKEN"
            if mv "$LOCK" "$moved" 2>/dev/null; then
                if [[ $(field token "$moved/holder") == "$tok" ]]; then
                    rm -rf "$moved"; say "reclaimed the cabin lock ($why): lane ${lane:-?}, since ${started:-?}"
                elif [[ ! -e $LOCK ]]; then mv "$moved" "$LOCK" 2>/dev/null
                fi
            fi
            sleep 1; continue
        fi
        say "waiting for the cabin lock: held by lane ${lane:-?} (pid ${pid:-?} on ${host:-?}) since ${started:-?}${run:+, for cabin run $run}; looking again in ${POLL} s"
        sleep $POLL
    done
}
lock_note() { [[ $(field token "$LOCK/holder") == "$TOKEN" ]] && holder_text "$1" > "$LOCK/holder"; }
lock_drop() {
    (( HAVE_LOCK )) || return 0
    if (( LIVE )); then say "the cabin run may still be live, so the cabin lock is KEPT for it (a waiter reclaims it once its rc.txt is there)"; return 0; fi
    HAVE_LOCK=0
    [[ $(field token "$LOCK/holder") == "$TOKEN" ]] && rm -rf "$LOCK"
}

# ── the cabin, over ssh ───────────────────────────────────────────────────────────────────────────────────────────
images() {
    local out
    out=$("${SSH[@]}" "$HOST" 'cmd /c tasklist /fo csv /nh' 2>/dev/null) || return 1
    out=$(print -r -- "$out" | tr -d '\r' | sed -n 's/^"\([^"]*\)".*/\1/p')
    [[ -n $out ]] || return 1
    print -r -- "$out"
}
# users: who is logged on (quser's USERNAME column), one per line; nothing when nobody is; fails when quser answers
# neither.
users() {
    local out
    out=$("${SSH[@]}" "$HOST" 'cmd /c "quser 2>&1"' 2>/dev/null | tr -d '\r') || [[ -n $out ]] || return 1
    [[ $out == *"No User exists"* ]] && return 0
    print -r -- "$out" | grep -q '^ *USERNAME' || return 1
    print -r -- "$out" | grep -v '^ *USERNAME' | awk 'NF { sub(/^>/, "", $1); print $1 }'
}
cabin_cmds() {
    local ps b64 out
    ps="\$n = @(Get-CimInstance Win32_Process -Filter \"Name='cmd.exe'\" | Where-Object { \$_.CommandLine -match 'studio-build\\.cmd|\\\\scratch\\\\[^ ]+\\.cmd' }).Count; 'CMDCOUNT=' + \$n"
    b64=$(print -rn -- "$ps" | iconv -f UTF-8 -t UTF-16LE | base64 | tr -d '\n')
    out=$("${SSH[@]}" "$HOST" "powershell -NoProfile -NonInteractive -EncodedCommand $b64" 2>/dev/null | tr -d '\r' | sed -n 's/^CMDCOUNT=//p' | head -1)
    [[ $out == <-> ]] || return 1
    print -r -- $out
}
# preflight: 0 idle, 20 busy, 22 ssh failed, 24 a foreign build outlasted the wait.
preflight() {
    local imgs busy who builds ncmd t0=$(now)
    while true; do
        imgs=$(images) || { say "ssh to the cabin failed, or its tasklist listed nothing"; return 22; }
        busy=$(print -r -- "$imgs" | grep -i -E '^pinpointstudio\.exe$|foresight|fsx|gspro' | sort -u | paste -sd ' ' -)
        [[ -n $busy ]] && { say "BUSY: $busy is running on the cabin"; return 20; }
        who=$(users) || { say "the cabin's quser answered neither a user list nor 'No User exists'"; return 22; }
        [[ -n $who ]] && { say "BUSY: a user is logged on to the cabin ($(print -r -- $who | paste -sd ' ' -))"; return 20; }
        builds=$(print -r -- "$imgs" | grep -i -x -E 'jom\.exe|ctest\.exe' | sort | uniq -c | awk '{print $2 " x" $1}' | paste -sd ' ' -)
        ncmd=$(cabin_cmds) || { say "the cabin's cmd.exe query failed or gave no count"; return 22; }
        (( ncmd > 0 )) && builds="${builds:+$builds }studio-build.cmd/scratch .cmd x$ncmd"
        [[ -z $builds ]] && return 0
        (( $(now) - t0 >= PRE_MAX )) && { say "still running on the cabin after 30 min: $builds"; return 24; }
        say "waiting: the cabin is already building or testing ($builds); looking again in ${POLL} s"
        sleep $POLL
    done
}
launch() {
    local wrun=$1 ps b64 out
    ps="\$r = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = 'cmd.exe /c $wrun\\run.cmd'; CurrentDirectory = '$wrun' }; 'CIM ReturnValue=' + \$r.ReturnValue + ' ProcessId=' + \$r.ProcessId"
    b64=$(print -rn -- "$ps" | iconv -f UTF-8 -t UTF-16LE | base64 | tr -d '\n')
    out=$("${SSH[@]}" "$HOST" "powershell -NoProfile -NonInteractive -EncodedCommand $b64" 2>/dev/null | tr -d '\r')
    [[ $out == *"CIM ReturnValue=0 "* ]] && { say "launched detached on the cabin: cmd.exe /c $wrun\\run.cmd"; return 0; }
    say "the detached launch failed: $out"; return 1
}

# write_wrapper <file> <wrun> <fixture>: the CRLF, ASCII run.cmd.
write_wrapper() {
    local f=$1 wrun=$2 fixture=${3//\//\\}
    print -r -- "@echo off
rem cabin_perf_baseline.sh's wrapper, written on the Mac (tools/method/cabin_perf_baseline.sh). ASCII, CRLF.
rem It pulls first, so studio-build.cmd never pulls a new copy of itself underneath its own run.
setlocal
set \"RUN=$wrun\"
set \"REPO=$WREPO\"
set RC=0
> \"%RUN%\\console.log\" echo perf: wrapper start %DATE% %TIME%
cd /d \"%REPO%\"
set DIRTY=
for /f %%i in ('git status --short ^| find /c /v \"\"') do set DIRTY=%%i
if not \"%DIRTY%\"==\"0\" goto nopull
>> \"%RUN%\\console.log\" echo perf: git pull --ff-only
git pull --ff-only >> \"%RUN%\\console.log\" 2>&1
if errorlevel 1 ( >> \"%RUN%\\console.log\" echo perf: PULL FAILED & set \"RC=4\" & goto done )
goto pulled
:nopull
>> \"%RUN%\\console.log\" echo perf: the checkout is not clean, so it is not pulled; studio-build.cmd refuses it
:pulled
for /f %%i in ('git rev-parse HEAD') do >> \"%RUN%\\console.log\" echo perf: HEAD %%i
call \"%REPO%\\tools\\studio\\studio-build.cmd\" release nopull jobs $JOBS >> \"%RUN%\\console.log\" 2>&1
set RC=%ERRORLEVEL%
>> \"%RUN%\\console.log\" echo perf: release exit %RC%
if not \"%RC%\"==\"0\" goto done
call \"%REPO%\\tools\\studio\\studio-build.cmd\" build nopull jobs $JOBS >> \"%RUN%\\console.log\" 2>&1
set RC=%ERRORLEVEL%
>> \"%RUN%\\console.log\" echo perf: build exit %RC%
if not \"%RC%\"==\"0\" goto done
\"$WPY\" -I \"%RUN%\\cabin_perf.py\" --run-dir \"%RUN%\" --repo \"%REPO%\" --share \"$WSHARE\" --swings \"%RUN%\\swings.txt\" --fixture-session \"$fixture\" --shots $SHOTS >> \"%RUN%\\console.log\" 2>&1
set RC=%ERRORLEVEL%
:done
>> \"%RUN%\\console.log\" echo perf: wrapper end %DATE% %TIME% - exit %RC%
> \"%RUN%\\rc.tmp\" echo %RC%
move /y \"%RUN%\\rc.tmp\" \"%RUN%\\rc.txt\" >nul
exit /b %RC%" | sed 's/$/\r/' > "$f"
}

# ── the run ───────────────────────────────────────────────────────────────────────────────────────────────────────────
main() {
    if [[ $1 == --self-test ]]; then self_test; exit $?; fi
    local testing=0 bt_cmd=$HERE/build_times.sh
    REPO=${HERE:h:h} SHARE=$REAL_SHARE
    while [[ $1 == --_test_* ]]; do
        case $1 in
            --_test_share) SHARE=${2:A}; testing=1; shift 2 ;;
            --_test_ssh) SSH=($2); shift 2 ;;
            --_test_repo) REPO=${2:A}; shift 2 ;;
            --_test_build_times) bt_cmd=$2; shift 2 ;;
            --_test_poll) POLL=$2; shift 2 ;;
            *) die 2 "unknown test hook $1" ;;
        esac
    done
    if (( testing )); then
        [[ $SHARE != ${REAL_SHARE:A} && $SHARE != ${REAL_SHARE:A}/* ]] || die 2 "--_test_share may not name the real share"
        [[ ${SSH[1]} != ssh ]] || die 2 "--_test_share needs --_test_ssh: a test never reaches the real cabin"
    elif [[ ${SSH[1]} != ssh || $REPO != ${HERE:h:h} || $bt_cmd != $HERE/build_times.sh ]]; then
        die 2 "the --_test_* hooks need --_test_share"
    fi
    local csv= dry=0 nobt=0
    JOBS=16
    while (( $# )); do
        case $1 in
            --csv) [[ -n $2 ]] || { usage; exit 2; }; csv=$2; shift 2 ;;
            --dry-run) dry=1; shift ;;
            --no-build-times) nobt=1; shift ;;
            jobs) [[ $2 == <-> ]] && (( $2 >= 1 && $2 <= 24 )) || die 2 "jobs: '$2' is not 1 to 24"; JOBS=$2; shift 2 ;;
            *) usage; exit 2 ;;
        esac
    done
    [[ -n $csv ]] || csv=$SHARE/scratch/perf/history.csv
    csv=${csv:a}
    local set_out swings aset fixture
    set_out=$(swing_set "$REPO") || die 21 "cannot read $REPO/tools/parity/parity_set.json"
    swings=(${(f)"$(print -r -- "$set_out" | grep -v -E '^(set|fixture) ')"})
    aset=$(print -r -- "$set_out" | sed -n 's/^set //p') fixture=$(print -r -- "$set_out" | sed -n 's/^fixture //p')
    (( ${#swings} == 8 )) && [[ -n $aset && -n $fixture ]] || die 21 "the fixed set could not be read from parity_set.json"

    if (( dry )); then
        say "dry run: nothing is locked, launched or written to the share"
        say "CSV: $csv ($( [[ -s $csv ]] && print "exists, $(( $(wc -l < "$csv") - 1 )) row(s)" || print "new: the header is written first"))"
        say "1. build_times.sh $REPO jobs $JOBS$( (( nobt )) && print ' (left out: --no-build-times)')"
        say "2. under the cabin lock, after the idle pre-flight: run.cmd, cabin_perf.py, swings.txt in $SHARE/scratch/perf-<stamp>/"
        say "   analysis set $aset: ${#swings} swings; post_shot_bench fixture $fixture, $SHOTS shots"
        T=$(mktemp -d "${TMPDIR:-/tmp}/cabin_perf_dry.XXXXXX")
        write_wrapper $T/run.cmd "$WSHARE\\scratch\\perf-DRY" "$fixture"
        tr -d '\r' < $T/run.cmd | sed 's/^/    /'
        rm -rf $T
        say "3. the row's columns: $CSV_COLUMNS"
        exit 0
    fi

    [[ -d $SHARE/scratch && -w $SHARE/scratch ]] || die 21 "the share is not mounted: no writable $SHARE/scratch"
    if [[ -e $csv ]]; then
        [[ -r $csv && -w $csv ]] || die 21 "cannot read and write $csv"
        if [[ -s $csv ]] && [[ $(head -1 "$csv") != "$CSV_COLUMNS" ]]; then
            die 21 "$csv's header is not this script's columns; give another --csv rather than mix two layouts"
        fi
    fi
    git -C "$REPO" fetch -q origin main 2>/dev/null || die 21 "git fetch origin main failed in $REPO"
    git -C "$REPO" merge-base --is-ancestor HEAD origin/main || die 21 "$REPO's HEAD is not on origin/main (build_times.sh refuses it)"
    local sha=$(git -C "$REPO" rev-parse --short=8 origin/main)
    has_row "$csv" "$sha" && die 26 "$csv already has a row for $sha; delete it by hand to measure that commit again"
    say "measuring origin/main's tip $sha; the row goes to $csv"

    # 2. Build times (its own lock).
    local bt_table=- bt_note=
    if (( nobt )); then bt_note="build times not run (--no-build-times)"
    else
        local bt_out bt_rc
        # build_times.sh's own exit, not tee's: shown live on stderr through a temp file (tee /dev/stderr fails where
        # stderr cannot be opened, and pipefail then hid BUSY's 20)
        local bt_log=$(mktemp -t cabin_perf_bt)
        "$bt_cmd" "$REPO" jobs $JOBS 2>&1 | tee "$bt_log" >&2; bt_rc=${pipestatus[1]}
        bt_out=$(<"$bt_log"); rm -f "$bt_log"
        if (( bt_rc == 20 )); then say "BUSY: build_times.sh found the cabin in use; nothing measured"; exit 20; fi
        bt_table=$(print -r -- "$bt_out" | sed -n 's/^build_times: table written to //p' | tail -1)
        local bt_sha=$(sed -n 's/^commit \([0-9a-f]*\) .*/\1/p' "$bt_table" 2>/dev/null | head -1)
        if [[ -z $bt_table || ! -f $bt_table ]]; then bt_note="build_times.sh exit $bt_rc, no table"; bt_table=-
        elif [[ $sha != ${bt_sha[1,8]}* ]]; then bt_note="build_times measured ${bt_sha:-?}, not $sha"; bt_table=-
        elif (( bt_rc )); then bt_note="build_times.sh exit $bt_rc (its failed rows are -)"
        fi
    fi

    # 3. The measurement, under the lock.
    LOCK=$SHARE/scratch/cabin.lock TOKEN="$$-$RANDOM$RANDOM-$(now)" LOCK_CEIL=$(( RUN_MAX + PRE_MAX + 600 ))
    trap 'lock_drop' EXIT
    trap 'lock_drop; exit 129' HUP
    trap 'lock_drop; exit 130' INT
    trap 'lock_drop; exit 143' TERM
    lock_take
    local rc
    preflight; rc=$?
    (( rc )) && { lock_drop; exit $rc; }
    local stamp=$(date '+%Y%m%d-%H%M%S') run rundir wrun
    run=perf-$stamp rundir=$SHARE/scratch/perf-$stamp wrun="$WSHARE\\scratch\\perf-$stamp"
    mkdir "$rundir" || die 21 "cannot make $rundir"
    cp "$REPO/tools/method/cabin_perf.py" "$rundir/" || die 21 "cannot copy cabin_perf.py"
    print -rl -- $swings | sed 's/$/\r/' > "$rundir/swings.txt"
    write_wrapper "$rundir/run.cmd" "$wrun" "$fixture"
    say "run dir $rundir"
    lock_note "$run"; LIVE=1
    launch "$wrun" || { say "the launch may still have started it: the lock is kept"; exit 22; }
    local t0=$(now) seen=0 n
    while true; do
        if [[ -f $rundir/console.log ]]; then
            n=$(wc -l < "$rundir/console.log" | tr -d ' ')
            if (( n > seen )); then
                sed -n "$(( seen + 1 )),${n}p" "$rundir/console.log" | tr -d '\r' | grep -E '^(perf|cabin_perf|release|tests): ' | sed 's/^/  cabin| /'
                seen=$n
            fi
        fi
        [[ -s $rundir/rc.txt ]] && break
        if [[ ! -f $rundir/console.log ]] && (( $(now) - t0 > LAUNCH_GRACE )); then say "the wrapper did not start"; LIVE=0; exit 22; fi
        (( $(now) - t0 > RUN_MAX )) && { say "the cabin run has not ended after 2 h; left running, the lock kept, run dir $rundir"; exit 23; }
        sleep $POLL
    done
    LIVE=0
    rc=$(tr -dc '0-9' < "$rundir/rc.txt")
    lock_drop
    local head=$(tr -d '\r' < "$rundir/console.log" | sed -n 's/^perf: HEAD //p' | head -1)
    case $rc in
        0) ;;
        20) say "BUSY: the cabin was in use when the measurement began; no row (run dir $rundir)"; exit 20 ;;
        10) say "BUSY: studio-build.cmd found the studio in use; no row (run dir $rundir)"; exit 20 ;;
        5) say "the cabin's Release build failed; no row (run dir $rundir)"; exit 5 ;;
        11) say "the cabin's test-tree build failed; no row (run dir $rundir)"; exit 11 ;;
        13) say "A REAL STORE CHANGED on the cabin (see $rundir/console.log); no row, run dir kept"; exit 13 ;;
        *) say "the cabin run ended $rc; no row (run dir $rundir)"; exit 22 ;;
    esac
    [[ -s $rundir/results.json ]] || { say "no results.json in $rundir; no row"; exit 22; }
    [[ $head == $sha* ]] || { say "the cabin measured ${head[1,8]:-?}, not $sha (origin/main moved?); no row, run dir kept"; exit 22; }
    has_row "$csv" "$sha" && { say "a row for $sha appeared meanwhile; no row (run dir $rundir)"; exit 26; }
    local row
    row=$(csv_row "$rundir/results.json" "$sha" "$aset" "$bt_table" "$bt_note") || { say "the row could not be made; run dir kept"; exit 22; }
    mkdir -p "${csv:h}"
    [[ -s $csv ]] || print -r -- "$CSV_COLUMNS" > "$csv"
    print -r -- "$row" >> "$csv"
    say "row appended to $csv:"
    print -r -- "$CSV_COLUMNS"; print -r -- "$row"
    rm -rf "$rundir"
    exit 0
}

# ── the self-test ─────────────────────────────────────────────────────────────────────────────────────────────────────
self_test() {
    local T fails=0 out rc
    T=$(mktemp -d "${TMPDIR:-/tmp}/cabin_perf_selftest.XXXXXX") || { print "FAIL - no temporary directory"; return 1; }
    T=${T:A}
    ok()  { print -r -- "ok   - $1"; }
    bad() { print -r -- "FAIL - $1"; (( fails++ )); }
    local S=$T/share W=$T/repo O=$T/origin.git
    mkdir -p $S/scratch $T/bin
    print -r -- "#!/bin/sh
touch '$T/REAL-SSH-CALLED'; exit 255" > $T/bin/ssh; chmod +x $T/bin/ssh
    path=($T/bin $path)

    # The repo fixture: the real parity_set.json and cabin_perf.py, a bare origin, HEAD on origin/main.
    git init -q --bare -b main $O && git clone -q $O $W 2>/dev/null
    mkdir -p $W/tools/parity $W/tools/method
    cp $HERE/../parity/parity_set.json $W/tools/parity/ && cp $HERE/cabin_perf.py $W/tools/method/
    git -C $W add -A && git -C $W -c user.name=t -c user.email=t@t commit -q -m base && git -C $W push -q origin main 2>/dev/null
    local SHA=$(git -C $W rev-parse --short=8 HEAD) FULL=$(git -C $W rev-parse HEAD)

    # The fake cabin: tasklist and quser from their .seq files (each call takes the first line; the last one sticks);
    # a launch plays scenario.seq: console.log, results.json, rc.txt.
    print -r -- "#!/bin/zsh
T='$T'; S='$S'; FULL='$FULL'" > $T/fake_ssh
    cat >> $T/fake_ssh <<'EOF'
print -r -- "$(date +%s) $*" >> $T/ssh.log
pop() { local f=$1 l; l=$(head -1 $f); (( $(wc -l < $f) > 1 )) && sed -i '' 1d $f; print -r -- $l; }
cmd=$2
case $cmd in
  *tasklist*)
    case $(pop $T/tasklist.seq) in
      idle) print '"System Idle Process","0","Services","0","8 K"\r'; print '"explorer.exe","4100","Console","1","90,000 K"\r' ;;
      pps)  print '"explorer.exe","4100","Console","1","90,000 K"\r'; print '"PinPointStudio.exe","5100","Console","1","900,000 K"\r' ;;
      sim)  print '"explorer.exe","4100","Console","1","90,000 K"\r'; print '"Foresight.Premier.exe","5100","Console","1","900,000 K"\r' ;;
      none) ;;
    esac ;;
  *quser*)
    case $(pop $T/quser.seq) in
      none) print 'No User exists for *\r' ;;
      user) print ' USERNAME              SESSIONNAME        ID  STATE   IDLE TIME  LOGON TIME\r'; print '>developer             console             1  Active      none   01/12/2026 20:00\r' ;;
    esac ;;
  *-EncodedCommand*)
    ps=$(print -r -- ${cmd##* } | base64 -D | iconv -f UTF-16LE -t UTF-8)
    [[ $ps == *Get-CimInstance* ]] && { n=$(pop $T/cmd.seq); print "CMDCOUNT=${n:-0}\r"; exit 0; }
    run=${ps#*\\scratch\\}; run=${run%%\\run.cmd*}
    [[ -f $S/scratch/$run/run.cmd ]] || { print "no run.cmd in: $ps"; exit 1; }
    sc=$(pop $T/scenario.seq)
    (
      R=$S/scratch/$run
      print -r -- "start $run" >> $T/cabin.log
      { print 'perf: wrapper start'; print "perf: HEAD $FULL"; print 'perf: release exit 0'; print 'perf: build exit 0'; } | sed 's/$/\r/' > $R/console.log
      case $sc in
        ok)    cp $T/results_ok.json $R/results.json; rc=0 ;;
        fail)  cp $T/results_fail.json $R/results.json; rc=0 ;;
        store) cp $T/results_ok.json $R/results.json; print 'cabin_perf: REAL STORE CHANGED - recycle\r' >> $R/console.log; rc=13 ;;
        busy)  print 'cabin_perf: BUSY - a user is logged on (developer); nothing measured\r' >> $R/console.log; rc=20 ;;
        relfail) rc=5 ;;
      esac
      sleep 0.5
      print -r -- "end $run" >> $T/cabin.log
      print "$rc\r" > $R/rc.txt
    ) > /dev/null 2>&1 &
    print 'CIM ReturnValue=0 ProcessId=4242\r' ;;
  *) exit 255 ;;
esac
EOF
    chmod +x $T/fake_ssh
    print -r -- '{"post_shot": {"shots": 50, "timed_p50": 182.5, "timed_p95": 240.0, "span_p50": 2210.0, "span_p95": 2400.0, "fixtures": 6, "shots_asked": 50},
 "analysis": {"swings": 8, "seconds": [12.5, 11.0, 10.25, 9.0, 13.0, 12.0, 11.5, 10.0], "total": 89.25},
 "vram_idle_mb": 571, "vram_peak_mb": 4321, "sim_running": false, "stores_changed": [], "notes": []}' > $T/results_ok.json
    print -r -- '{"post_shot": {"shots": null, "timed_p50": null, "timed_p95": null, "span_p50": null, "span_p95": null},
 "analysis": {"swings": 8, "seconds": [12.5, null, 10.25, 9.0, 13.0, 12.0, 11.5, 10.0], "total": null},
 "vram_idle_mb": 571, "vram_peak_mb": null, "sim_running": true, "stores_changed": [],
 "notes": ["analysis swing 2 of 8: exit 3", "post_shot_bench timed out after 1800 s, with, a comma", "the simulator or launch-monitor software ran during the run (the GPU is shared)"]}' > $T/results_fail.json
    # The build_times.sh stand-in: a table for the cabin's commit, its rows printed with build_times.sh's own format
    # (BT_FAIL: the link step failed, so its row is build_times.sh's failed row, "-" for the seconds and the counts).
    print -r -- "#!/bin/zsh
SHA=\${BT_SHA:-$SHA}; f=\$1/build/build-times/\$SHA.txt
mkdir -p \${f:h}
row() { printf '%-52s %8s %9s %6s %8s  %s\n' \"\$@\"; }
{
  print -r -- 'build_times.sh: cabin, build\\tests-vs18 (Debug, NMake JOM, tests/ umbrella), jom -j16, no compiler cache'
  print -r -- \"commit \$SHA (cabin HEAD; origin/main on the Mac at the start: $SHA); run x; run dir y; exit 0\"
  row step seconds compiles links 'peak MB' notes
  row 'clean (jom clean, then build)' 1234 2000 300 - 'jom clean 20 s exit 0; studio-build exit 0'
  row 'header Core/pp_debug.h' 456 1500 250 - 'studio-build exit 0'
  row 'header Vocabulary/Analysis/swing_analysis.h' 123 300 80 - 'studio-build exit 0'
  if [[ -n \$BT_FAIL ]]; then row 'link (touch session_summary_test.cpp)' - - - - 'build failed, exit 11'
  else row 'link (touch session_summary_test.cpp)' 45 1 1 - 'studio-build exit 0'
       row 'header Vocabulary/Analysis/swing_analysis.h (repeat)' 125 300 80 - 'drift +1.6% from the first; studio-build exit 0'; fi
} > \$f
print -r -- \"build_times: table written to \$f\"
exit \${BT_RC:-0}" > $T/fake_bt; chmod +x $T/fake_bt
    local H=(--_test_share $S --_test_ssh $T/fake_ssh --_test_repo $W --_test_build_times $T/fake_bt --_test_poll 0.2)
    local CSV=$S/scratch/perf/history.csv
    setup() { print -r -- "$1" | tr ' ' '\n' > $T/tasklist.seq; print -r -- "$2" | tr ' ' '\n' > $T/quser.seq
              print -r -- "$3" | tr ' ' '\n' > $T/scenario.seq; print -r -- "${4:-0}" | tr ' ' '\n' > $T/cmd.seq
              : > $T/cabin.log; : > $T/ssh.log; }

    # 0. The hooks refuse the real share; a hook without --_test_share is refused.
    "$SELF" --_test_share $REAL_SHARE --_test_ssh $T/fake_ssh > $T/o0 2>&1; rc=$?
    [[ $rc == 2 && ! -s $T/ssh.log ]] && ok "--_test_share refuses the real share" || bad "--_test_share on the real share gave $rc"
    "$SELF" --_test_ssh $T/fake_ssh > $T/o0 2>&1; rc=$?
    [[ $rc == 2 ]] && ok "a test hook without --_test_share is refused" || bad "a lone --_test_ssh gave $rc"

    # 1. An idle run: the header once, one row, the readings, the build times, "-" for what is not measured.
    setup "idle" "none" "ok"
    out=$("$SELF" $H 2>&1); rc=$?
    local row=$(sed -n 2p $CSV 2>/dev/null)
    [[ $rc == 0 && $(head -1 $CSV) == "$CSV_COLUMNS" && $(wc -l < $CSV | tr -d ' ') == 2 ]] && ok "an idle run appends the header and one row" \
        || bad "the idle run gave $rc: $(print -r -- $out | tail -3 | tr '\n' ' ')"
    [[ $row == "$SHA,"*",n,-,-,89.25,12.5,11,10.25,9,13,12,11.5,10,"*",4321,571,182.5,240,2210,2400,1234,456,123,45,"* ]] \
        && ok "the row: sha, n, startup and open '-', the analysis, VRAM, post_shot and build times" || bad "the row is wrong: $row"
    [[ $row == *"startup and the 50-shot open not measured: no app launch on the cabin"* ]] && ok "the notes say why startup and the open are '-'" || bad "no note for the unmeasured columns"
    [[ -z $(ls $S/scratch | grep '^perf-') && ! -e $S/scratch/cabin.lock ]] && ok "the run dir is deleted and the lock released" \
        || bad "a run dir or the lock was left: $(ls $S/scratch)"

    # 2. The same commit again: refused before the cabin is touched, the CSV unchanged.
    setup "idle" "none" "ok"; cp $CSV $T/csv.before
    out=$("$SELF" $H 2>&1); rc=$?
    [[ $rc == 26 && ! -s $T/ssh.log ]] && cmp -s $CSV $T/csv.before && ok "a second run at the same commit is refused (26), the cabin untouched, the CSV unchanged" \
        || bad "the second run gave $rc"

    # 3. BUSY: PinPoint Studio, the simulator, a user logged on; nothing launched, no row, the lock released.
    local CSV2=$T/h2.csv
    for case in "pps none" "sim none" "idle user"; do
        setup ${=case} "ok"
        out=$("$SELF" $H --csv $CSV2 --no-build-times 2>&1); rc=$?
        [[ $rc == 20 && ! -s $CSV2 && ! -e $S/scratch/cabin.lock ]] && ! grep -q 'Create' $T/ssh.log \
            && ok "BUSY ($case): exit 20, nothing launched, no row, the lock released" || bad "BUSY ($case) gave $rc"
    done
    setup "none" "none" "ok"
    out=$("$SELF" $H --csv $CSV2 --no-build-times 2>&1); rc=$?
    [[ $rc == 22 && ! -s $CSV2 ]] && ok "a tasklist that lists nothing fails closed (22)" || bad "an empty tasklist gave $rc"

    # 4. The lock: held by another lane, the run waits and says so; a stale one is reclaimed.
    mkdir $S/scratch/cabin.lock && print -r -- "lane=wt-other
pid=1
host=elsewhere
start=$(now)
started=now
ceiling=9600
token=other" > $S/scratch/cabin.lock/holder
    setup "idle" "none" "ok"
    "$SELF" $H --csv $T/h4.csv --no-build-times > $T/o4 2>&1 &
    local pt=$! i
    for i in {1..50}; do grep -q "waiting for the cabin lock: held by lane wt-other" $T/o4 && break; sleep 0.1; done
    grep -q "waiting for the cabin lock: held by lane wt-other" $T/o4 && ! grep -q Create $T/ssh.log \
        && ok "a lock held by another lane: it waits, says so, and launches nothing" || bad "no wait on a held lock: $(cat $T/o4)"
    kill -TERM $pt; wait $pt
    [[ $(field token $S/scratch/cabin.lock/holder) == other ]] && ok "the other lane's lock is left as it was" || bad "the other lane's lock was touched"
    print -r -- "lane=wt-old
pid=1
host=elsewhere
start=$(( $(now) - 20000 ))
started=yesterday
ceiling=9600
token=old" > $S/scratch/cabin.lock/holder
    setup "idle" "none" "ok"
    out=$("$SELF" $H --csv $T/h4.csv --no-build-times 2>&1); rc=$?
    [[ $rc == 0 && $out == *"reclaimed the cabin lock (over its ceiling): lane wt-old"* ]] && ok "a lock over its ceiling is reclaimed, with a line" \
        || bad "the stale lock gave $rc"
    [[ $(sed -n 2p $T/h4.csv) == *",-,-,-,-,"*"build times not run (--no-build-times)"* ]] && ok "--no-build-times: the build columns are '-', with a note" \
        || bad "--no-build-times row: $(sed -n 2p $T/h4.csv)"

    # 4b. TERM while it holds the lock (waiting on a foreign studio-build.cmd): the lock is released, exit 143.
    setup "idle" "none" "ok" "1"
    "$SELF" $H --csv $T/h4b.csv --no-build-times > $T/o4b 2>&1 &
    pt=$!
    for i in {1..50}; do grep -q "already building or testing" $T/o4b && break; sleep 0.1; done
    kill -TERM $pt; wait $pt; rc=$?
    [[ $rc == 143 && ! -e $S/scratch/cabin.lock && ! -s $T/h4b.csv ]] && ! grep -q Create $T/ssh.log \
        && ok "TERM while holding the lock (waiting on a foreign build): exit 143, the lock released, nothing launched" \
        || bad "TERM while holding the lock gave $rc; lock left: $([[ -e $S/scratch/cabin.lock ]] && echo yes || echo no)"
    rm -rf $S/scratch/cabin.lock

    # 5. Failed readings: "-" never 0, the notes quoted with their commas, sim y.
    setup "idle" "none" "fail"
    out=$("$SELF" $H --csv $T/h5.csv 2>&1); rc=$?
    row=$(sed -n 2p $T/h5.csv)
    [[ $rc == 0 && $row == "$SHA,"*",y,-,-,-,12.5,-,10.25,"*",-,571,-,-,-,-,1234,"* && $row == *'"'*"with, a comma"*'"' ]] \
        && ok "failed readings are '-', never 0; sim y; the notes are one quoted field" || bad "the failed row: $row"
    python3 -I -c "import csv,sys; r=list(csv.reader(open('$T/h5.csv'))); sys.exit(0 if len(r)==2 and len(r[0])==len(r[1])==26 else 1)" \
        && ok "the CSV parses with as many fields in the row as in the header" || bad "the CSV does not parse evenly"

    # 6. A real store changed, the cabin's own BUSY, a Release build failure: no row, the run dir kept.
    local sc want
    for sc in "store 13" "busy 20" "relfail 5"; do
        setup "idle" "none" "${sc%% *}"; rm -f $T/h6.csv
        out=$("$SELF" $H --csv $T/h6.csv --no-build-times 2>&1); rc=$?; want=${sc##* }
        [[ $rc == $want && ! -s $T/h6.csv && -n $(ls $S/scratch | grep '^perf-') ]] \
            && ok "cabin exit ${sc%% *}: exit $want, no row, the run dir kept" || bad "cabin ${sc%% *} gave $rc"
        rm -rf $S/scratch/perf-*
    done

    # 7. build_times measured another commit, or was BUSY.
    setup "idle" "none" "ok"
    out=$(BT_SHA=deadbeef "$SELF" $H --csv $T/h7.csv 2>&1); rc=$?
    [[ $rc == 0 && $(sed -n 2p $T/h7.csv) == *",-,-,-,-,"*"build_times measured deadbeef, not $SHA"* ]] \
        && ok "build times of another commit are '-', with a note" || bad "the other-commit build times: $(sed -n 2p $T/h7.csv)"
    setup "idle" "none" "ok"
    out=$(BT_RC=20 "$SELF" $H --csv $T/h7b.csv 2>&1); rc=$?
    [[ $rc == 20 && ! -s $T/h7b.csv && ! -s $T/ssh.log ]] && ok "build_times.sh BUSY: exit 20, nothing launched" || bad "build_times BUSY gave $rc"

    # 7b. build_times.sh's own failed row (its seconds "-") and its exit: "-" for that column, the others kept, a note.
    setup "idle" "none" "ok"
    out=$(BT_FAIL=1 BT_RC=11 "$SELF" $H --csv $T/h7c.csv 2>&1); rc=$?
    row=$(sed -n 2p $T/h7c.csv)
    [[ $rc == 0 && $row == *",1234,456,123,-,"*"build_times.sh exit 11"* ]] \
        && ok "a failed build_times row is '-', the other build columns kept, with a note" || bad "the failed build_times row: $row"

    # 8. A CSV of another layout is refused; --dry-run touches nothing.
    print -r -- "a,b,c" > $T/h8.csv; setup "idle" "none" "ok"
    out=$("$SELF" $H --csv $T/h8.csv 2>&1); rc=$?
    [[ $rc == 21 && ! -s $T/ssh.log ]] && ok "a CSV with another header is refused (21)" || bad "another header gave $rc"
    setup "idle" "none" "ok"
    out=$("$SELF" $H --dry-run --csv $T/h9.csv 2>&1); rc=$?
    [[ $rc == 0 && ! -s $T/ssh.log && ! -e $T/h9.csv && $out == *'studio-build.cmd" release nopull jobs 16'* && $out != *' app '* ]] \
        && ok "--dry-run prints the wrapper (release, never app) and touches nothing" || bad "--dry-run gave $rc"

    # 9. A HEAD not on origin/main is refused before anything runs.
    print x > $W/x; git -C $W add x; git -C $W -c user.name=t -c user.email=t@t commit -q -m local
    setup "idle" "none" "ok"
    out=$("$SELF" $H --csv $T/h10.csv 2>&1); rc=$?
    [[ $rc == 21 && ! -s $T/ssh.log ]] && ok "a HEAD not on origin/main is refused (21)" || bad "a local commit gave $rc"

    [[ ! -e $T/REAL-SSH-CALLED ]] && ok "the real ssh was never called" || bad "the real ssh was called"
    rm -rf $T
    if (( fails == 0 )); then print "self-test: all cases hold"; return 0; fi
    print "self-test: $fails FAILED"; return 1
}

main "$@"
