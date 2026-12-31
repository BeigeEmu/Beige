#!/bin/sh
# Beige: the Windows x64 release or weekly build, run by packages.yml on GitHub's Windows
# runner -- or by hand from a clean checkout.
#
#   NEXT_RELEASE=<N> SLUG=Release-<N> tools/ci-release-windows.sh <last build number> [jobs]
#   SLUG=Weekly-<date> tools/ci-release-windows.sh <last build number> [jobs]
#
# Git Bash, with MSYS2 UCRT64 (qt6-static and the packages CLAUDE.md lists)
# in C:\msys64.  Builds a static Qt Beige.exe with build number <last> + 1
# and writes Beige-Windows-64-$SLUG.zip (Beige.exe, COPYING) in the checkout.
# The job limit (default 6) is for a run on the owner's PC, where other
# sessions work too (ground rules).
set -eu
LAST=${1:?usage: tools/ci-release-windows.sh <last build number> [jobs]}
JOBS=${2:-6}
: "${SLUG:?SLUG is not set}"
# A weekly's title bar shows the commit, a release's its version (NEXT_RELEASE).
case $SLUG in
    Weekly-*) unset NEXT_RELEASE ;;
    *) : "${NEXT_RELEASE:?NEXT_RELEASE is not set}" ;;
esac
UCRT=/c/msys64/ucrt64
[ -x "$UCRT/bin/cmake.exe" ] || { echo "no MSYS2 UCRT64 at $UCRT" >&2; exit 1; }

# The MSYS2 compilers and tools first; git stays the host's (Git for Windows).
export PATH="$UCRT/bin:$PATH" MSYSTEM_PREFIX=C:/msys64/ucrt64

# The TV channel sources' FFmpeg: the minimal static build of
# tools/build-ffmpeg-min.sh (without it a fresh configure takes MSYS2's FFmpeg
# and its many libraries). The default is Deps/ffmpeg-min beside
# the main checkout; FFMPEG_ROOT overrides it.
FFMPEG_ROOT=${FFMPEG_ROOT:-$(dirname "$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")")/Deps/ffmpeg-min}
[ -f "$FFMPEG_ROOT/lib/pkgconfig/libavcodec.pc" ] || { echo "no minimal FFmpeg at $FFMPEG_ROOT (tools/build-ffmpeg-min.sh)" >&2; exit 1; }

echo "$LAST" > .build-number
rm -rf build-release
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT=ON -DSTATIC_BUILD=ON \
    -DDYNAREC=ON -DLATEST_VERSIONS=OFF -DAUTOMATION=ON -DFFMPEG_ROOT="$FFMPEG_ROOT"
cmake --build build-release -j "$JOBS" --target Beige

# One exe that needs nothing but Windows: neither Qt's DLLs nor MSYS2's.
if objdump -p build-release/src/Beige.exe | grep -iE 'DLL Name: (Qt|lib|zlib|SDL|av(codec|format|util|device)|sw(scale|resample))'; then
    echo "Beige.exe is not static" >&2
    exit 1
fi

d=Beige-Windows-64-$SLUG
rm -rf dist "$d.zip"
mkdir -p "dist/$d"
strip -o "dist/$d/Beige.exe" build-release/src/Beige.exe
cp COPYING "dist/$d/"

# It must start: --list-hardware writes the devices compiled in and exits.
rm -rf build-release/smoke
mkdir -p build-release/smoke/roms
smoke=$(cygpath -m "$PWD/build-release/smoke")
PATH=/usr/bin:/c/Windows/System32 timeout 90 "dist/$d/Beige.exe" --vmpath "$smoke" --rompath "$smoke/roms" \
    --list-hardware "$smoke/hardware.txt" --noconfirm
lines=$(wc -l < build-release/smoke/hardware.txt)
[ "$lines" -gt 1000 ] || { echo "Beige.exe listed only $lines devices" >&2; exit 1; }
(cd dist && cmake -E tar cf "../$d.zip" --format=zip "$d")
echo "Packaged $d.zip"
