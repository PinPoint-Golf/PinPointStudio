#!/bin/bash
# library_checks.sh — the visit's library steps, moved to the desk (BT-43), on a scratch copy of real sessions.
#
# Runs src/Gui/tests/probes/library_round_trip.qml in the real app, headless, through run_headless.sh (AG-15), twice:
#   phase one   an old session opens with its videos; review edits survive leaving Replay; archive, then restore,
#               keeps the shots and the edits; a shot is trashed; a golfer's session is refused a move
#   (between)   on disk: the trashed shot is in the library's own trash and is put back by hand, as a golfer would;
#   phase two   a fresh launch: every shot listed again, the edits read from disk
#
#   library_checks.sh --app <PinPointStudio binary> --athlete <athlete folder> --work <scratch dir>
#                     --edit <session> --old <session>
#
#   --athlete  a golfer's folder in a library: READ ONLY. Its athlete.json and the two sessions are copied out.
#   --work     the scratch directory, emptied and remade: under this repository's build/ or the agent scratchpad.
#   --edit     a session with at least two shots: edited, archived, restored, one shot trashed and put back.
#   --old      a session recorded by an older build: only opened.
# Exit 0 = every check passed. Run it through tools/method/one_at_a_time.sh.

set -u
PROG=library_checks
say()  { printf '%s: %s\n' "$PROG" "$*" >&2; }
die()  { say "$*"; exit 2; }

APP= ATHLETE= WORK= EDIT= OLD=
while [ $# -gt 0 ]; do
    case "$1" in
        --app) APP=$2; shift 2 ;;
        --athlete) ATHLETE=${2%/}; shift 2 ;;
        --work) WORK=${2%/}; shift 2 ;;
        --edit) EDIT=$2; shift 2 ;;
        --old) OLD=$2; shift 2 ;;
        *) die "unknown argument $1" ;;
    esac
done
[ -n "$APP" ] && [ -n "$ATHLETE" ] && [ -n "$WORK" ] && [ -n "$EDIT" ] && [ -n "$OLD" ] \
    || die "usage: --app --athlete --work --edit --old (see the header)"
[ -x "$APP" ] || die "no app at $APP"
[ -f "$ATHLETE/athlete.json" ] || die "$ATHLETE is not a golfer's folder (no athlete.json)"
for s in "$EDIT" "$OLD"; do [ -f "$ATHLETE/$s/session.json" ] || die "no session $s in $ATHLETE"; done
case "$WORK" in
    "$ATHLETE"|"$ATHLETE"/*) die "--work is inside the golfer's folder" ;;
esac

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd -P)
REPO=$(cd "$SCRIPT_DIR/../.." && pwd -P)
PROBE=$REPO/src/Gui/tests/probes/library_round_trip.qml
GOLFER=$(basename "$ATHLETE")

# The scratch library: the golfer's record and two of their sessions.
# --work is emptied: only beneath this repository's build/ or the agent session scratchpad (two of run_headless.sh's
# scratch roots), checked after resolving symlinks.
mkdir -p "$WORK" || die "cannot make $WORK"
WORK=$(cd "$WORK" && pwd -P)
case "$WORK" in
    "$REPO"/build/?*|/private/tmp/claude-"$(id -u)"/?*|/tmp/claude-"$(id -u)"/?*) ;;
    *) die "--work $WORK is not under build/ or the agent scratchpad" ;;
esac
case "$WORK" in *..*|*" "*) die "--work has '..' or a space" ;; esac
rm -rf "$WORK/lib" "$WORK/archive" "$WORK/home" "$WORK/settings" "$WORK"/phase-*.log
mkdir -p "$WORK/lib/$GOLFER" "$WORK/archive" "$WORK/home" "$WORK/settings/PinPointStudio"
cp "$ATHLETE/athlete.json" "$WORK/lib/$GOLFER/" || die "copy failed"
cp -R "$ATHLETE/$EDIT" "$ATHLETE/$OLD" "$WORK/lib/$GOLFER/" || die "copy failed"
cat >"$WORK/settings/PinPointStudio/PinPointStudio.ini" <<EOF
[%General]
athleteLibraryPath=$WORK/lib

[storage]
archiveLocation=$WORK/archive
EOF

EDIT_DIR=$WORK/lib/$GOLFER/$EDIT
OLD_DIR=$WORK/lib/$GOLFER/$OLD
SHOTS=$(ls -d "$EDIT_DIR"/swing_* 2>/dev/null | wc -l | tr -d ' ')
[ "$SHOTS" -ge 2 ] || die "the edit session needs at least two shots ($SHOTS)"

FAIL=0
disk() { if [ "$1" = ok ]; then echo "DISK: PASS $2"; else echo "DISK: FAIL $2"; FAIL=1; fi; }
run() {   # run <phase> [app args]
    local phase=$1; shift
    "$SCRIPT_DIR/run_headless.sh" --app "$APP" --home "$WORK/home" --settings "$WORK/settings/PinPointStudio/PinPointStudio.ini" \
        --probe "$PROBE" --timeout 420 --log "$WORK/phase-$phase.log" -- \
        --probe-phase "$phase" --probe-edit "$EDIT_DIR" --probe-old "$OLD_DIR" \
        --probe-shots "$SHOTS" "$@" >/dev/null 2>&1
    local rc=$?
    # Each probe line reaches the log twice (the app's log and Qt's own message): shown once.
    grep -h 'PROBE: \(PASS\|FAIL\|RESULT\)' "$WORK/phase-$phase.log" | sed 's/^.*PROBE: //' | awk '!seen[$0]++'
    [ $rc -eq 0 ] || { echo "phase $phase: the app exited $rc (log $WORK/phase-$phase.log)"; FAIL=1; }
}

echo "== phase one"
run one

# The old session's videos as the app listed them, against the files on disk.
while read -r dir state; do
    if ls "$dir"/*.mp4 >/dev/null 2>&1; then want=video; else want=novideo; fi
    [ "$state" = "$want" ] && disk ok "OLD $(basename "$dir") $state, as on disk" || disk fail "OLD $(basename "$dir") listed $state, on disk $want"
done < <(grep -o 'PROBE: OLDSHOT .*' "$WORK/phase-one.log" | sed 's/^PROBE: OLDSHOT //' | awk '!seen[$0]++')
want=$(ls -d "$OLD_DIR"/swing_* | wc -l | tr -d ' ')
got=$(grep -o 'PROBE: OLD [0-9]* shots' "$WORK/phase-one.log" | awk '{print $3}' | head -1)
[ "$got" = "$want" ] && disk ok "OLD $got shots listed, $want on disk" || disk fail "OLD ${got:-no} shots listed, $want on disk"

# The trashed shot: gone from its session, in the library's own trash; put back by hand.
TRASHED=$(grep -o 'PROBE: TRASHED .*' "$WORK/phase-one.log" | sed 's/^PROBE: TRASHED //' | head -1)
if [ -n "$TRASHED" ]; then
    [ ! -e "$TRASHED" ] && disk ok "TRASH $(basename "$TRASHED") left its session" || disk fail "TRASH $(basename "$TRASHED") is still in its session"
    IN_TRASH=$(ls -d "$WORK/lib/.pinpoint-trash/$GOLFER/"*"_${EDIT}_$(basename "$TRASHED")" 2>/dev/null | head -1)
    if [ -n "$IN_TRASH" ]; then
        disk ok "TRASH it is in the library's trash: $(basename "$IN_TRASH")"
        mv "$IN_TRASH" "$TRASHED" && disk ok "TRASH put back by hand into its session" || disk fail "TRASH could not put it back"
    else
        disk fail "TRASH it is not in the library's trash"
    fi
else
    disk fail "TRASH no shot was trashed"
fi

echo "== phase two"
# What phase one set on shot 1, for phase two to read back from disk.
read -r SET_RATING SET_CLUB < <(grep -o 'PROBE: EDITSET .*' "$WORK/phase-one.log" | sed 's/^PROBE: EDITSET //' | head -1)
run two --probe-rating "${SET_RATING:--1}" --probe-club "${SET_CLUB:-}"

grep -h 'PROBE: FAIL\|RESULT FAIL' "$WORK"/phase-*.log >/dev/null && FAIL=1
[ $FAIL -eq 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
exit $FAIL
