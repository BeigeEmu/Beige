#!/bin/sh
# Bisect a regression automatically: `git bisect run` in the bisect worktree,
# each step building (or fetching from Builds\) the commit, starting it in the
# bisect rig on a restored disk, held, with the automation connection, and
# running a test script against it (tools/bisect/test-commit.sh says what the
# script gets and must answer; tools/bisect/tests/ has examples).
#
#   tools/bisect-rig.sh "Windows 98 SE"
#   tools/bisect-step.sh start -n <bad> <good>
#   tools/bisect-run.sh tools/bisect/tests/desktop-size.py --expect 1024x768
#
# Or test one commit, to try a test script on a known good and bad commit:
#   tools/bisect-run.sh --once <commit> <test-script> [args...]
#
# Each commit's output, Beige log and screenshots are in Bisect\results\<hash>;
# Bisect\results\summary.txt lists every verdict.
#
# Usage: tools/bisect-run.sh [--once <commit>] <test-script> [args...]
set -e
. "$(dirname "$0")/bisect/common.sh"

if [ "$1" = --once ]; then
    [ $# -ge 3 ] || die "usage: tools/bisect-run.sh --once <commit> <test-script> [args...]"
    C=$2; shift 2
    T=$(cd "$(dirname "$1")" && pwd)/$(basename "$1"); shift
    exec "$TOOLS/bisect/test-commit.sh" --commit "$C" "$T" "$@"
fi
[ $# -ge 1 ] || die "usage: tools/bisect-run.sh [--once <commit>] <test-script> [args...]"
[ -e "$SRC/.git" ] && [ -f "$(git -C "$SRC" rev-parse --git-path BISECT_START)" ] ||
    die "no bisect in progress: tools/bisect-step.sh start -n <bad> <good> first"
bisect_rig >/dev/null
# The test by its full path: git bisect run runs in the worktree, whose
# checkout changes under it (and may not have these tools at all).
T=$(cd "$(dirname "$1")" && pwd)/$(basename "$1"); shift
git -C "$SRC" bisect run "$TOOLS/bisect/test-commit.sh" "$T" "$@"
echo
git -C "$SRC" bisect log | tail -n 3
echo "tools/bisect-step.sh reset ends the bisect."
