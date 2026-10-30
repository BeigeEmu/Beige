#!/bin/sh
# Build Beige Release N, keep its zip and stage it in every rig.
#
#   tools/make-release.sh N      (run from the repo root, Git Bash)
#
# 1. Builds build-static with NEXT_RELEASE=N: the title bar reads
#    "Beige 7.0 - Release N".
# 2. Packages the stripped Beige.exe and isp-server.exe with COPYING as
#    Releases-archive/Beige-Release-N-win64.zip -- the archive keeps
#    every release's zip; an existing one is never overwritten.
# 3. Stages exactly those exes: Beige.exe into every rig in Latest/
#    (as tools/stage-rig.sh picks them), isp-server.exe into Latest/.
#
# Publishing stays a separate step (it is printed at the end): tag the
# commit release-N, push the tag, gh release create with the zip.
set -e
N=$1
case "$N" in
    "" | *[!0-9A-Za-z._-]*) echo "usage: tools/make-release.sh N" >&2; exit 1 ;;
esac
NAME=Beige-Release-$N
ARCHIVE=Releases-archive  # one zip per release, in the repo root, git-ignored
ZIP=$ARCHIVE/$NAME-win64.zip
OUT=Latest  # the rigs: Latest/ in the repo root, git-ignored
UCRT=/c/msys64/ucrt64

[ -e "$ZIP" ] && { echo "$ZIP already exists" >&2; exit 1; }
[ -z "$(git status --porcelain --untracked-files=no)" ] || { echo "uncommitted changes: commit first" >&2; exit 1; }
if tasklist //FI "IMAGENAME eq Beige.exe" 2>/dev/null | grep -qi "Beige.exe" ||
   tasklist //FI "IMAGENAME eq Beige.exe" 2>/dev/null | grep -qi "Beige.exe" ||
   tasklist //FI "IMAGENAME eq isp-server.exe" 2>/dev/null | grep -qi "isp-server.exe"; then
    echo "Beige or isp-server is running; close it first" >&2
    exit 2
fi

# The build, with git off the MSYS2 PATH (see CLAUDE.md).
(
    export PATH="$UCRT/bin:/c/msys64/usr/bin:$PATH" MSYSTEM=UCRT64
    NEXT_RELEASE=$N cmake --build build-static
)

# Inside the build tree, not mktemp's /tmp: Git Bash and the native strip
# would each take /tmp for a different folder.
STAGE=build-static/release-stage
rm -rf "$STAGE"
mkdir -p "$STAGE/$NAME"
"$UCRT/bin/strip" -o "$STAGE/$NAME/Beige.exe" build-static/src/Beige.exe
"$UCRT/bin/strip" -o "$STAGE/$NAME/isp-server.exe" build-static/isp-server/isp-server.exe
cp COPYING "$STAGE/$NAME/"
mkdir -p "$ARCHIVE"
ZIPWIN=$(cygpath -w "$(cd "$ARCHIVE" && pwd)")\\$NAME-win64.zip
SRCWIN=$(cygpath -w "$(pwd)/$STAGE/$NAME")
powershell -NoProfile -Command "Compress-Archive -Path '$SRCWIN' -DestinationPath '$ZIPWIN'"
[ -f "$ZIP" ] || { echo "no $ZIP made" >&2; exit 1; }
echo "Archived $ZIP"

for d in "$OUT"/*/; do
    d=${d%/}
    if [ -f "$d/beige.cfg" ] || [ -f "$d/Beige.exe" ] || [ -f "$d/Beige.exe" ]; then
        cp "$STAGE/$NAME/Beige.exe" "$d/Beige.exe"
        rm -f "$d/Beige.exe"  # the exe's name before Beige
        echo "Staged Release $N in $d"
    fi
done
mkdir -p "$OUT"
cp "$STAGE/$NAME/isp-server.exe" "$OUT/isp-server.exe"
echo "Staged isp-server in $OUT"
rm -rf "$STAGE"

echo
echo "To publish:"
echo "  git tag -a release-$N -m \"Beige Release $N\" && git push origin release-$N"
echo "  gh release create release-$N \"$ZIP\" -R Xeon3D/Beige --title \"Beige Release $N\" --notes-file <notes.md> --verify-tag"
