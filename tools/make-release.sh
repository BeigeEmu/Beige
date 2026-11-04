#!/bin/sh
# Build Beige Release N, keep its zip and stage it in every rig.
#
#   tools/make-release.sh N      (run from the repo root, Git Bash)
#
# 1. Builds build-static with NEXT_RELEASE=N: the title bar reads
#    "Beige v<version>" (VERSION in CMakeLists.txt).
# 2. Packages the stripped Beige.exe and beigeisp.exe with COPYING as
#    Beige-Release-N-win64.zip in Versions\ beside the repository
#    (F:\Claude\Beige\Versions) -- it keeps every release's zip; an
#    existing one is never overwritten.
# 3. Stages that build in the rigs with tools/stage-rig.sh (Rigs\ and
#    Work-Rigs\, ROMs linked to the shared set).
#
# Publishing stays a separate step (it is printed at the end): tag the
# commit release-N and v<version> (development builds count from the newest
# v tag: "pos-v<version>"), push the tags, gh release create with the zip.
set -e
N=$1
case "$N" in
    "" | *[!0-9A-Za-z._-]*) echo "usage: tools/make-release.sh N" >&2; exit 1 ;;
esac
VERSION=$(sed -n 's/^[[:space:]]*VERSION \([0-9][0-9.]*\)[[:space:]]*$/\1/p' CMakeLists.txt | head -n 1)
[ -n "$VERSION" ] || { echo "no VERSION in CMakeLists.txt" >&2; exit 1; }
NAME=Beige-Release-$N
ARCHIVE=../Versions  # one zip per release, beside the repository
ZIP=$ARCHIVE/$NAME-win64.zip
UCRT=/c/msys64/ucrt64

[ -e "$ZIP" ] && { echo "$ZIP already exists" >&2; exit 1; }
[ -z "$(git status --porcelain --untracked-files=no)" ] || { echo "uncommitted changes: commit first" >&2; exit 1; }
if tasklist //FI "IMAGENAME eq Beige.exe" 2>/dev/null | grep -qi "Beige.exe" ||
   tasklist //FI "IMAGENAME eq beigeisp.exe" 2>/dev/null | grep -qi "beigeisp.exe"; then
    echo "Beige or beigeisp is running; close it first" >&2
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
"$UCRT/bin/strip" -o "$STAGE/$NAME/beigeisp.exe" build-static/beigeisp/beigeisp.exe
cp COPYING "$STAGE/$NAME/"
mkdir -p "$ARCHIVE"
ZIPWIN=$(cygpath -w "$(cd "$ARCHIVE" && pwd)")\\$NAME-win64.zip
SRCWIN=$(cygpath -w "$(pwd)/$STAGE/$NAME")
powershell -NoProfile -Command "Compress-Archive -Path '$SRCWIN' -DestinationPath '$ZIPWIN'"
[ -f "$ZIP" ] || { echo "no $ZIP made" >&2; exit 1; }
echo "Archived $ZIP"

# The rigs get the very build just archived (build-static, NEXT_RELEASE=N).
tools/stage-rig.sh build-static
rm -rf "$STAGE"

echo
echo "To publish:"
echo "  git tag -a release-$N -m \"Beige Release $N\" && git tag -a v$VERSION -m \"Beige v$VERSION\""
echo "  git push origin release-$N v$VERSION   (only when the owner says so)"
echo "  gh release create release-$N \"$ZIP\" -R BeigeEmu/Beige --title \"Beige Release $N\" --notes-file <notes.md> --verify-tag"
