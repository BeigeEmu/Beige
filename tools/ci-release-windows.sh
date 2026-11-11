#!/bin/sh
# Beige: the Windows x64 release build, run by release.yml on the owner's PC
# (a self-hosted GitHub Actions runner, label beige-builder) from the
# workflow's checkout -- or by hand from a clean checkout.
#
#   NEXT_RELEASE=<N> SLUG=Release-<N> tools/ci-release-windows.sh <last build number> [jobs]
#
# Git Bash, with MSYS2 UCRT64 (qt6-static and the packages CLAUDE.md lists)
# in C:\msys64.  Builds a static Qt Beige.exe with build number <last> + 1
# and writes Beige-Windows-64-$SLUG.zip (Beige.exe, COPYING) in the checkout.
# The job limit (default 6) leaves the host's other cores to the owner and
# other sessions (ground rules).
set -eu
LAST=${1:?usage: tools/ci-release-windows.sh <last build number> [jobs]}
JOBS=${2:-6}
: "${NEXT_RELEASE:?NEXT_RELEASE is not set}"
: "${SLUG:?SLUG is not set}"
UCRT=/c/msys64/ucrt64
[ -x "$UCRT/bin/cmake.exe" ] || { echo "no MSYS2 UCRT64 at $UCRT" >&2; exit 1; }

# The MSYS2 compilers and tools first; git stays the host's (Git for Windows).
export PATH="$UCRT/bin:$PATH" MSYSTEM_PREFIX=C:/msys64/ucrt64

echo "$LAST" > .build-number
rm -rf build-release
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT=ON -DSTATIC_BUILD=ON \
    -DDYNAREC=ON -DLATEST_VERSIONS=OFF
cmake --build build-release -j "$JOBS"

d=Beige-Windows-64-$SLUG
rm -rf dist "$d.zip"
mkdir -p "dist/$d"
strip -o "dist/$d/Beige.exe" build-release/src/Beige.exe
cp COPYING "dist/$d/"
(cd dist && cmake -E tar cf "../$d.zip" --format=zip "$d")
echo "Packaged $d.zip"
