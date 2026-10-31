#!/bin/sh
# Build one commit for a bisect, or fetch it from the cache.
#
# Every Beige.exe built here or staged by tools/stage-rig.sh is kept
# (stripped) in Builds\<hash>\Beige.exe beside the repository
# (F:\Claude\Beige\Builds; <hash> is the commit's 9 hex digits), so a commit
# that comes up again needs no build.  A commit not there is built in the
# bisect worktree, Bisect\src (made on first use), in one persistent build
# directory, Bisect\build, configured as build-static is -- so after the first
# (full) build every step is an incremental one.
#
# A commit that does not build gets Builds\<hash>\FAILED (its build log beside
# it) and exit status 125, which `git bisect run` takes as "skip"; later runs
# skip it at once ($BISECT_REBUILD=1 tries again).
#
# The last line printed is the exe's path; the build's output goes to
# Builds\<hash>\build.log and, with -v, to the terminal too.
#
# Usage: tools/bisect-build.sh [-v] [<commit>]   (default: the worktree's HEAD)
set -e
. "$(dirname "$0")/bisect/common.sh"

VERBOSE=0
[ "$1" = -v ] && { VERBOSE=1; shift; }
COMMIT=${1:-}

# The worktree, made on first use (detached, so it holds no branch).
if [ ! -e "$SRC/.git" ]; then
    mkdir -p "$BISECT"
    git -C "$REPO" worktree add --detach "$SRC" "${COMMIT:-HEAD}" >&2
fi
[ -n "$COMMIT" ] || COMMIT=HEAD
H=$(short_hash "$COMMIT" "$SRC") || die "no commit $COMMIT"
OUT="$BUILDS/$H"

if [ -f "$OUT/Beige.exe" ]; then
    echo "$H: cached" >&2
    cygpath -w "$OUT/Beige.exe"
    exit 0
fi
if [ -f "$OUT/FAILED" ] && [ -z "$BISECT_REBUILD" ]; then
    echo "$H: did not build before (log: $(cygpath -w "$OUT/build.log")); skipped" >&2
    exit 125
fi

# Put the commit in the worktree.  During a bisect, git bisect has already
# put it there; checking out another commit would confuse it.
CUR=$(short_hash HEAD "$SRC")
if [ "$CUR" != "$H" ]; then
    if [ -f "$(git -C "$SRC" rev-parse --git-path BISECT_START)" ]; then
        die "a bisect is in progress in $SRC at $CUR: $H is not cached and can't be checked out now"
    fi
    git -C "$SRC" checkout -q --force --detach "$H"
fi

mkdir -p "$OUT"
rm -f "$OUT/FAILED"
LOG="$OUT/build.log"
echo "$H: building in $(cygpath -w "$BUILD") (log: $(cygpath -w "$LOG"))" >&2

build() {
    export PATH="$UCRT/bin:$PATH" MSYSTEM_PREFIX=C:/msys64/ucrt64
    unset NEXT_RELEASE  # a development build: the title bar shows the commit
    if [ ! -f "$BUILD/CMakeCache.txt" ]; then
        cmake -S "$(cygpath -m "$SRC")" -B "$(cygpath -m "$BUILD")" -G Ninja \
            -DCMAKE_BUILD_TYPE=Release -DQT=ON -DSTATIC_BUILD=ON -DAUTOMATION=ON || return 1
    fi
    cmake --build "$(cygpath -m "$BUILD")" --target Beige
}

START=$(date +%s)
if [ "$VERBOSE" = 1 ]; then
    { build 2>&1; echo $? >"$OUT/status"; } | tee "$LOG" >&2
    RC=$(cat "$OUT/status"); rm -f "$OUT/status"
else
    RC=0; build >"$LOG" 2>&1 || RC=$?
fi
EXE="$BUILD/src/Beige.exe"
if [ "$RC" != 0 ] || [ ! -f "$EXE" ]; then
    : >"$OUT/FAILED"
    echo "$H: build failed after $(( $(date +%s) - START )) s; last lines of the log:" >&2
    tail -n 15 "$LOG" >&2
    exit 125
fi
"$UCRT/bin/strip" -o "$OUT/Beige.exe" "$EXE"
git -C "$SRC" log -1 --format='%H%n%ad%n%s' --date=iso "$H" >"$OUT/COMMIT.txt"
echo "built by tools/bisect-build.sh" >>"$OUT/COMMIT.txt"
echo "$H: built in $(( $(date +%s) - START )) s" >&2
cygpath -w "$OUT/Beige.exe"
