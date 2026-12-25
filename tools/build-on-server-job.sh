#!/bin/bash
# The server's half of tools/build-on-server.sh, which sends and runs it (Git Bash
# on the second PC). Not for running by hand.
#   job.sh known                                          commits this PC has
#   job.sh build <label> <commit> <last build> <gate> <clean>
#   job.sh remove <label>
set -euo pipefail
job=$(cd "$(dirname "$0")" && pwd)   # <workspace>/Builds/server-jobs/<label>
ws=$(cd "$job/../../.." && pwd) repo=$ws/Github
die() { echo "server: $*" >&2; exit 1; }
[ -d "$repo/.git" ] || die "no checkout in $repo"
cmd=$1; shift

if [ "$cmd" = known ]; then
    git -C "$repo" for-each-ref --format='%(objectname)' refs/heads refs/remotes/origin refs/server-build
    exit
fi

label=$1 wt=$ws/Worktrees/srv-$1
lock=$job/lock
if ! mkdir "$lock" 2>/dev/null; then
    kill -0 "$(cat "$lock/pid" 2>/dev/null || echo 0)" 2>/dev/null && die "$label is being built already"
    rm -rf "$lock"; mkdir "$lock"
fi
echo $$ > "$lock/pid"; trap 'rm -rf "$lock"' EXIT

if [ "$cmd" = remove ]; then
    [ ! -d "$wt" ] || git -C "$repo" worktree remove --force "$wt"
    git -C "$repo" update-ref -d "refs/server-build/$label"
    rm -f "$job/src.bundle" "$job/Beige.exe" "$job/BUILD.txt"
    echo "removed $wt"
    exit
fi

[ "$cmd" = build ] || die "what is $cmd?"
sha=$2 last=$3 gate=$4 clean=$5
if [ -f "$job/src.bundle" ]; then
    git -C "$repo" fetch -q --no-tags "$job/src.bundle" "+refs/server-build/$label:refs/server-build/$label"
    rm -f "$job/src.bundle"
fi
git -C "$repo" cat-file -e "$sha^{commit}" || die "commit $sha did not arrive"
git -C "$repo" update-ref "refs/server-build/$label" "$sha"
if [ -d "$wt" ]; then
    # Only files that differ are written, so only they are compiled again.
    git -C "$wt" checkout -q --force --detach "$sha"
else
    git -C "$repo" worktree prune
    git -C "$repo" worktree add -q --detach "$wt" "$sha"
fi
cd "$wt"
[ "$clean" = 0 ] || rm -rf build-static
echo "$last" > .build-number

# The owner's work on this PC comes first; the compilers inherit it.
powershell.exe -NoProfile -NonInteractive -Command "(Get-Process -Id $(cat /proc/$$/winpid)).PriorityClass = 'Idle'" || true
export PATH=/c/msys64/ucrt64/bin:$PATH MSYSTEM=UCRT64 MSYSTEM_PREFIX=C:/msys64/ucrt64
unset NEXT_RELEASE
[ -f build-static/build.ninja ] || bash "$ws/Second-PC/configure-build-static.sh" "$(cygpath -m "$wt")" "$(cygpath -m "$wt")/build-static"
start=$(date +%s)
if [ "$gate" = 1 ]; then
    bash "$ws/Worktrees/_build-tv.sh" "srv-$label" cmake --build build-static --target Beige
else
    jobs=$(bash "$ws/Worktrees/_build-jobs.sh")
    echo "Building $label (${sha:0:9}) on $(hostname), -j $jobs"
    cmake --build build-static --target Beige -j "$jobs"
fi
exe=build-static/src/Beige.exe
! grep -qa Qt6Widgets.dll $exe || die "Beige.exe is not static"
strip -o "$job/Beige.exe" $exe
{
    echo "label $label"
    echo "commit $sha"
    echo "build $(cat .build-number)"
    echo "built on $(hostname), $(date '+%Y-%m-%d %H:%M')"
    echo "sha256 $(cd "$job" && sha256sum Beige.exe)"
} > "$job/BUILD.txt"
echo "Built in $(($(date +%s) - start)) s"
