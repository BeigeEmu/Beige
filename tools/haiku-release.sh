#!/bin/bash
# Build the Haiku packages of a release on the owner's server and fetch them.
#
#   tools/haiku-release.sh <release> <last build number> [commit or tag] [output folder]
#   tools/haiku-release.sh weekly-YYYY-MM-DD <last build number> [commit] <output folder>
#
# Git Bash on the main PC. GitHub has no Haiku runner, so this sends the commit
# to the server over ssh (host "server", $HAIKU_SERVER), where
# tools/haiku-release-job.sh builds it in the Haiku beta6 VM. It makes only the
# .hpkg files: beige (Qt) and beige_native. The commit need not be on GitHub.
#   default commit: release-<release>;  default folder: ../Versions/Release-<release>
# A weekly's packages are versioned <last release>.<date>: after that release and
# before the next one, for pkgman. Their title bar shows the commit.
#   HAIKU_VARIANTS="qt" or "native"  only that one
#   HAIKU_SETUP=1                    install the build dependencies in the VM first
#                                    (after Beige began to need a new library)
#   HAIKU_JOBS=n                     compile jobs (default: the server's free cores, at most 6)
set -euo pipefail
RELEASE=${1:?usage: tools/haiku-release.sh <release> <last build number> [commit] [output folder]}
LAST=${2:?the last build number (.build-number)}
WEEKLY= PKGREV=1
if [[ $RELEASE =~ ^weekly-([0-9]{4})-([0-9]{2})-([0-9]{2})(-([0-9]+))?$ ]]; then
    WEEKLY=${BASH_REMATCH[1]}${BASH_REMATCH[2]}${BASH_REMATCH[3]} PKGREV=${BASH_REMATCH[5]:-1}
    REF=${3:-$RELEASE}
    : "${4:?a weekly needs an output folder}"
fi
REF=${REF:-${3:-release-$RELEASE}}
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
OUT=${4:-$(dirname "$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)")/../Versions/Release-$RELEASE}
SERVER=${HAIKU_SERVER:-server}
# The workspace has the same path on both PCs ($BEIGE_SERVER_WS if not).
WS=${BEIGE_SERVER_WS:-$(cygpath -m "$(cd "$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)/../.." && pwd)")}; WS=${WS%/}
WINJOB=$WS/Builds/haiku-release
drive=${WS%%:*}; WSLJOB=/mnt/${drive,,}${WINJOB#*:}
export MSYS_NO_PATHCONV=1
die() { echo "haiku-release: $*" >&2; exit 1; }
remote() { ssh -o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR -o ServerAliveInterval=20 -o ServerAliveCountMax=15 "$SERVER" "$@"; }

commit=$(git -C "$root" rev-parse --verify "$REF^{commit}") || die "no commit $REF"
version=$(git -C "$root" show "$commit:CMakeLists.txt" | tr -d '\r' | sed -n 's/^ *VERSION \([0-9][0-9.]*\)$/\1/p' | head -n 1)
last_release=$(git -C "$root" describe --tags --abbrev=0 --match 'v[0-9]*' "$commit") || die "no v<version> tag before $REF"
if [ -n "$WEEKLY" ]; then
    RELEASE=${last_release#v}.$WEEKLY
else
    [ "$version" = "$RELEASE" ] || die "CMakeLists.txt at $REF says $version, not $RELEASE"
fi
remote "hostname" >/dev/null || die "cannot reach $SERVER over ssh"

tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
# LF endings, whatever this PC's checkout uses.
git -C "$root" -c core.autocrlf=false -c core.eol=lf archive --format=tar "$commit" | gzip -1 > "$tmp/src.tar.gz"
git -C "$root" show "$commit:tools/haiku-release-job.sh" > "$tmp/job.sh" || die "$REF has no tools/haiku-release-job.sh"
jobs=${HAIKU_JOBS:-$(remote '"C:\Program Files\Git\bin\bash.exe" '"$(cygpath -u "$WS")/Worktrees/_build-jobs.sh" | tr -dc 0-9)}
[ "${jobs:-0}" -ge 1 ] || jobs=3
[ "$jobs" -le 6 ] || jobs=6   # the VM's processors
cat > "$tmp/job.env" <<EOF
RELEASE='$RELEASE'
LAST_BUILD='$LAST'
COMMIT='$(git -C "$root" rev-parse --short=9 "$commit")'
LAST_RELEASE='$last_release'
WEEKLY='$WEEKLY'
PKGREV='$PKGREV'
SHA256='$(sha256sum "$tmp/src.tar.gz" | cut -d' ' -f1)'
JOBS='$jobs'
VARIANTS='${HAIKU_VARIANTS:-qt native}'
SETUP='${HAIKU_SETUP:-}'
EOF

echo "Sending $REF ($(du -h "$tmp/src.tar.gz" | cut -f1)) to $SERVER"
remote "if not exist ${WINJOB//\//\\} mkdir ${WINJOB//\//\\}"
(cd "$tmp" && scp -q -o BatchMode=yes -o LogLevel=ERROR src.tar.gz job.sh job.env "$SERVER:/$WINJOB/")
remote "wsl -d Ubuntu -u root -- bash $WSLJOB/job.sh $WSLJOB" < /dev/null || die "the build on $SERVER failed (above)"

mkdir -p "$tmp/out" "$OUT"
(cd "$tmp" && scp -q -o BatchMode=yes -o LogLevel=ERROR "$SERVER:/$WINJOB/out/*" out/)
(cd "$tmp/out" && sha256sum -c SHA256SUMS) || die "a package was damaged on the way"
for f in "$tmp"/out/*.hpkg; do
    n=$(basename "$f")
    if [ -e "$OUT/$n" ] && ! cmp -s "$f" "$OUT/$n"; then
        die "$OUT/$n exists and is different: move it away first"
    fi
    cp "$f" "$OUT/"
    echo "$OUT/$n"
done
