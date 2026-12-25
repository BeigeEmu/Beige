#!/bin/bash
# Build Beige for Windows on the owner's second PC (the server) and bring the exe back.
#
#   tools/build-on-server.sh                 this checkout as it is, uncommitted changes included
#   tools/build-on-server.sh <branch|commit> that commit
#
# Git Bash on the main PC, in any checkout or worktree. The code goes over ssh as
# a git bundle (nothing goes to GitHub, nothing is committed or staged here) into
# a worktree of its own on the server, Worktrees\srv-<label> in the workspace;
# it stays there, so the next build of the same label compiles only what changed.
# The result is the static exe of a development build, stripped:
#   Builds\server\<label>\src\Beige.exe  (in the workspace here)
# so `tools/stage-rig.sh <that folder without \src>` can stage it.
#
#   -l <label>   name of the build (default: the branch, or the commit)
#   -g           through the server's gate for parallel builds (_build-tv.sh: at
#                most 3 at once, -j 4); default: the server's free cores less one
#   -c           from nothing: throw the server's build tree away first
#   -r           remove the label's worktree on the server and end
#
# It has nothing to do with GitHub's runners, nor with the Haiku builds
# (tools/haiku-release.sh, which use the Haiku VM on the same PC).
set -euo pipefail
SERVER=${BEIGE_SERVER:-server}
die() { echo "build-on-server: $*" >&2; exit 1; }
label='' gate=0 clean=0 remove=0
while getopts l:gcrh o; do
    case $o in l) label=$OPTARG ;; g) gate=1 ;; c) clean=1 ;; r) remove=1 ;; *) sed -n '2,25p' "$0"; exit 1 ;; esac
done
shift $((OPTIND - 1))
root=$(git rev-parse --show-toplevel)
cd "$root"
main=$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")
here=$(cd "$(dirname "$0")" && pwd)
export MSYS_NO_PATHCONV=1
ssh_opts=(-o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR)
remote() { ssh "${ssh_opts[@]}" -o ServerAliveInterval=20 -o ServerAliveCountMax=15 "$SERVER" "$@"; }

ref=${1:-HEAD}
sha=$(git rev-parse --verify -q "$ref^{commit}") || die "no commit $ref"
if [ -z "$label" ]; then
    label=${1:-$(git branch --show-current)}
    [ -n "$label" ] && [ "$label" != HEAD ] || label=${sha:0:9}
fi
label=$(tr -c 'A-Za-z0-9._\n-' - <<< "$label")
[[ $label =~ ^[A-Za-z0-9] ]] || die "bad label $label"

# The workspace has the same path on both PCs ($BEIGE_SERVER_WS if not).
ws=${BEIGE_SERVER_WS:-$(cygpath -m "$(cd "$main/.." && pwd)")}; ws=${ws%/}
job=$ws/Builds/server-jobs/$label
bash_there='"C:\Program Files\Git\bin\bash.exe"'
remote hostname >/dev/null || die "cannot reach $SERVER over ssh"
remote "if not exist ${job//\//\\} mkdir ${job//\//\\}"
scp -q "${ssh_opts[@]}" "$here/build-on-server-job.sh" "$SERVER:/$job/job.sh"
run() { remote "$bash_there $(cygpath -u "$job")/job.sh $*" < /dev/null; }

if [ $remove = 1 ]; then run remove "$label"; exit; fi

if [ $# = 0 ]; then
    # A commit of the changed files, made beside the branch and the stash list.
    wip=$(git stash create "server build of $label") || die "cannot record the uncommitted changes"
    if [ -n "$wip" ]; then
        sha=$wip
        echo "Uncommitted changes included, as commit ${sha:0:9} (on no branch)"
    fi
    new=$(git ls-files --others --exclude-standard -- src cmake CMakeLists.txt | head -5)
    [ -z "$new" ] || die "files git does not know yet would be missing there; 'git add' them first:"$'\n'"$new"
fi

# Only what the server lacks.
tmp=$(mktemp -d)
refname=refs/server-build/$label
trap 'rm -rf "$tmp"; git update-ref -d "$refname" 2>/dev/null || true' EXIT
git update-ref "$refname" "$sha"
known=$(run known | tr -d '\r' | grep -E '^[0-9a-f]{40}$' | git cat-file --batch-check='%(objectname) %(objecttype)' | awk '$2 == "commit" { print "^" $1 }')
if [ -n "$(git rev-list -n 1 "$sha" $known)" ]; then
    git bundle create -q "$(cygpath -m "$tmp")/src.bundle" "$refname" $known
    echo "Sending ${sha:0:9} ($(du -h "$tmp/src.bundle" | cut -f1)) to $SERVER"
    scp -q "${ssh_opts[@]}" "$tmp/src.bundle" "$SERVER:/$job/src.bundle"
else
    echo "$SERVER has ${sha:0:9} already"
fi
run build "$label" "$sha" "$(tr -dc 0-9 < "$main/.build-number" 2>/dev/null || echo 0)" $gate $clean || die "the build on $SERVER failed (above)"

out=$main/../Builds/server/$label
mkdir -p "$out/src"
scp -q "${ssh_opts[@]}" "$SERVER:/$job/Beige.exe" "$SERVER:/$job/BUILD.txt" "$tmp/"
(cd "$tmp" && sed -n 's/^sha256 //p' BUILD.txt | tr -d '\r' | sha256sum -c --quiet -) || die "Beige.exe was damaged on the way"
mv -f "$tmp/Beige.exe" "$out/src/Beige.exe" || die "cannot replace $out/src/Beige.exe (is it running?)"
mv -f "$tmp/BUILD.txt" "$out/"
echo "$(cygpath -w "$out/src/Beige.exe")"
