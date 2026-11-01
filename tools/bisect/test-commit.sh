#!/bin/sh
# One step of an automatic bisect (what tools/bisect-run.sh hands to
# `git bisect run`): build or fetch the commit, put it in the bisect rig with
# a restored disk, start it held with the automation connection, run the test
# script against it, close it, and exit as git bisect run wants: 0 good,
# 1 bad, 125 skip (did not build, no automation, the test could not decide or
# took longer than $BISECT_TIMEOUT seconds, default 1800).
#
# The test script (a .py runs with Python; anything else is run as it is)
# gets, in its environment:
#   BEIGE_PORT        the automation port on 127.0.0.1
#   BEIGE_TOKEN_FILE  the token file (Windows path)
#   BEIGE_RIG         the bisect rig (Windows path)
#   BEIGE_COMMIT      the commit under test (9 hex digits)
#   BEIGE_RESULTS     a folder for its screenshots and notes (Windows path):
#                     Bisect\results\<hash>, which also gets Beige's log and
#                     the test's output
# and exits 0 good, 1 bad, 125 can't tell.  tools/bisect/beige_automation.py
# is a client for it.
#
# Usage: tools/bisect/test-commit.sh [--commit <c>] <test-script> [args...]
#        (run in the bisect worktree; --commit tests another commit, cached
#        or buildable, outside a bisect)
set -u
. "$(dirname "$0")/common.sh"

COMMIT=HEAD
[ "${1:-}" = --commit ] && { COMMIT=$2; shift 2; }
[ $# -ge 1 ] || die "usage: test-commit.sh [--commit <c>] <test-script> [args...]"
TEST=$1; shift
RIG=$(bisect_rig) || exit 125
[ -e "$SRC/.git" ] || git -C "$REPO" worktree add --detach "$SRC" HEAD >&2
H=$(short_hash "$COMMIT" "$SRC") || die "no commit $COMMIT"
SUBJECT=$(git -C "$SRC" log -1 --format='%ad %s' --date=short "$H")
echo
echo "== $H $SUBJECT"

RC=0
EXE=$("$TOOLS/bisect-build.sh" "$H") || RC=$?
if [ "$RC" != 0 ]; then
    echo "$H: no build: skip"
    exit 125
fi
EXE=$(cygpath -u "$EXE")
if ! grep -q -a 'automation-hold' "$EXE"; then
    echo "$H: built without the automation connection: skip"
    exit 125
fi

RES="$BISECT/results/$H"
rm -rf "$RES"
mkdir -p "$RES"
stop_rig "$RIG"
restore_rig "$RIG"
cp "$EXE" "$RIG/Beige.exe"
write_debug_bat "$RIG"
PORT=$(rig_port "$RIG")
TOKEN="$RIG/automation.token"

# Started held: no emulated time passes until the test steps it.
{
    echo '@echo off'
    echo "start \"\" \"$(cygpath -w "$RIG/Beige.exe")\" --logfile \"$(cygpath -w "$RES/beige.log")\" --automation tcp:$PORT --automation-hold --vmpath \"$(cygpath -w "$RIG")\""
} | sed 's/$/\r/' >"$RES/start.bat"
wincmd "$(cygpath -w "$RES/start.bat")" </dev/null >/dev/null 2>&1  # Beige must not keep our output open
i=0
while [ ! -s "$TOKEN" ]; do
    i=$((i + 1))
    if [ $i -gt 60 ]; then
        echo "$H: Beige did not open its automation connection in 30 s: skip"
        stop_rig "$RIG"
        exit 125
    fi
    sleep 0.5
done

export BEIGE_PORT=$PORT BEIGE_TOKEN_FILE="$(cygpath -w "$TOKEN")" BEIGE_RIG="$(cygpath -w "$RIG")" \
       BEIGE_COMMIT=$H BEIGE_RESULTS="$(cygpath -w "$RES")" PYTHONUNBUFFERED=1
case "$TEST" in
    *.py) set -- python "$TEST" "$@" ;;
    *)    set -- "$TEST" "$@" ;;
esac
{ timeout "${BISECT_TIMEOUT:-1800}" "$@" 2>&1; echo $? >"$RES/.rc"; } | tee "$RES/test.log"
RC=$(cat "$RES/.rc"); rm -f "$RES/.rc"
stop_rig "$RIG"
case "$RC" in
    0)   V=good ;;
    125) V=skip ;;
    124) V=skip; echo "$H: the test took longer than ${BISECT_TIMEOUT:-1800} s: skip" ;;
    *)   if [ "$RC" -gt 128 ]; then V=skip; else V=bad; fi ;;  # > 128: the test itself crashed
esac
printf '%s\t%s\t%s\n' "$H" "$V" "$SUBJECT" >>"$BISECT/results/summary.txt"
echo "$H: $V"
case "$V" in good) exit 0 ;; bad) exit 1 ;; *) exit 125 ;; esac
