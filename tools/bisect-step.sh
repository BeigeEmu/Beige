#!/bin/sh
# Bisect a regression by hand: each step builds (or fetches from Builds\) the
# commit to test, puts it in the bisect rig (tools/bisect-rig.sh), restores the
# rig's disk, nvr and beige.cfg, and starts it with its Beige-Debug.bat -- so
# all there is to do is look at the machine and answer good or bad.
#
#   tools/bisect-step.sh start [-n] <bad> <good> [<good>...]
#                                  start a bisect (in the worktree Bisect\src)
#                                  and start the first commit to test (-n:
#                                  don't, for tools/bisect-run.sh)
#   tools/bisect-step.sh good|bad|skip
#                                  answer for the running commit; closes it
#                                  and starts the next one, or names the
#                                  first bad commit
#   tools/bisect-step.sh again     start the current commit again (fresh disk)
#   tools/bisect-step.sh status    the commit under test and the bisect log
#   tools/bisect-step.sh reset     end the bisect (closes the rig)
#
# A commit that does not build is skipped by itself.
set -e
. "$(dirname "$0")/bisect/common.sh"

usage() { sed -n '7,17p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 1; }
[ -n "$1" ] || usage
CMD=$1; shift

in_bisect() { [ -e "$SRC/.git" ] && [ -f "$(git -C "$SRC" rev-parse --git-path BISECT_START)" ]; }

# Build and start the worktree's HEAD in the rig; a commit that does not
# build is skipped, and the next one tried.
launch() {
    RIG=$(bisect_rig)
    while :; do
        H=$(short_hash HEAD "$SRC")
        echo
        echo "== $(git -C "$SRC" log -1 --format='%h %ad %s' --date=short HEAD)"
        RC=0
        EXE=$("$TOOLS/bisect-build.sh" "$H") || RC=$?
        [ "$RC" = 0 ] && break
        [ "$RC" = 125 ] || exit "$RC"
        echo "$H does not build: skipping it"
        OUT=$(git -C "$SRC" bisect skip 2>&1) || die "$OUT"
        echo "$OUT"
        found "$OUT" && exit 0
    done
    stop_rig "$RIG"
    restore_rig "$RIG"
    cp "$(cygpath -u "$EXE")" "$RIG/Beige.exe"
    write_debug_bat "$RIG"
    rm -f "$RIG/beige.log"
    echo "$H" >"$BISECT/testing"
    wincmd "$(cygpath -w "$RIG/Beige-Debug.bat")" </dev/null >/dev/null 2>&1  # Beige must not keep our output open
    echo "Started $H in $(cygpath -w "$RIG").  Then: tools/bisect-step.sh good | bad | skip"
}

# git bisect's answer names the culprit (or the candidates, after skips);
# newer gits quote it: "is the first 'bad' commit".
found() {
    echo "$1" | grep -q -E "is the first '?bad'? commit|first '?bad'? commit could be any of"
}

# The bisect has already named its culprit (its log ends with it).
finished() {
    git -C "$SRC" bisect log 2>/dev/null | grep -q -E "^# (first '?bad'? commit|only skipped commits left)"
}

case "$CMD" in
start)
    RUN=1
    [ "$1" = -n ] && { RUN=0; shift; }
    [ $# -ge 2 ] || usage
    RIG=$(bisect_rig)
    in_bisect && die "a bisect is already in progress (tools/bisect-step.sh reset ends it)"
    if [ ! -e "$SRC/.git" ]; then
        mkdir -p "$BISECT"
        git -C "$REPO" worktree add --detach "$SRC" "$1"
    fi
    git -C "$SRC" checkout -q --force --detach "$1"
    git -C "$SRC" bisect start "$@"
    if [ "$RUN" = 1 ]; then launch; else echo "Next: tools/bisect-run.sh <test-script>"; fi
    ;;
good|bad|skip)
    in_bisect || die "no bisect in progress: tools/bisect-step.sh start <bad> <good> first"
    RIG=$(bisect_rig)
    finished && die "the bisect is done: $(git -C "$SRC" bisect log | grep '^# first' | tail -n 1 | cut -c3-)
tools/bisect-step.sh reset ends it."
    stop_rig "$RIG"
    OUT=$(git -C "$SRC" bisect "$CMD" 2>&1) || die "$OUT"
    echo "$OUT"
    if found "$OUT"; then
        echo
        echo "Done.  tools/bisect-step.sh reset ends the bisect (the log: tools/bisect-step.sh status)."
        exit 0
    fi
    launch
    ;;
again)
    in_bisect || die "no bisect in progress"
    launch
    ;;
status)
    in_bisect || die "no bisect in progress"
    echo "Rig: $(cygpath -w "$(bisect_rig)")"
    echo "Under test: $(git -C "$SRC" log -1 --format='%h %ad %s' --date=short HEAD)"
    git -C "$SRC" bisect log
    ;;
reset)
    [ -f "$BISECT/rig" ] && stop_rig "$(cat "$BISECT/rig")"
    in_bisect && git -C "$SRC" bisect reset HEAD >/dev/null
    rm -f "$BISECT/testing"
    echo "Bisect ended."
    ;;
*) usage ;;
esac
