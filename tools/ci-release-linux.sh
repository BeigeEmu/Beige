#!/bin/bash
# Beige: the Linux x86_64 release or weekly build (an AppImage), run by packages.yml on
# GitHub's Ubuntu 24.04 runner -- or by hand on Ubuntu 24.04.
#
#   tools/ci-release-linux.sh deps
#       packages from apt; SDL3 (24.04 has none) and the minimal FFmpeg are
#       built into $DEPS/prefix, once
#   NEXT_RELEASE=<N> SLUG=Release-<N> tools/ci-release-linux.sh build <last build number> [jobs]
#       (a weekly: SLUG=Weekly-<date> alone)
#       writes Beige-Linux-x86_64-$SLUG.AppImage in the checkout
#
# The AppImage runs on distributions with Ubuntu 24.04's glibc (2.39) or newer:
# build it on a newer Ubuntu or Debian and it stops running on 24.04.
set -euo pipefail
DEPS=${DEPS:-$HOME/beige-deps}
PREFIX=$DEPS/prefix
SDL=SDL3-3.4.22
SDL_SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
FFMPEG=${FFMPEG:-ffmpeg-9.0.1}
FFMPEG_SHA256=${FFMPEG_SHA256:-cf38e0e28c7e5605942c4a77755349b0145804a397af37eb1fb4c77cb237f635}
SUDO=; [ "$(id -u)" = 0 ] || SUDO=sudo
here=$(cd "$(dirname "$0")/.." && pwd)

fetch() {  # url file sha256
    [ -f "$2" ] || curl -fsSL --retry 3 -o "$2" "$1"
    echo "$3  $2" | sha256sum -c -
}

case ${1:-} in
deps)
    export DEBIAN_FRONTEND=noninteractive
    $SUDO apt-get update -q
    $SUDO apt-get install -qy --no-install-recommends \
        build-essential cmake ninja-build pkg-config git ca-certificates curl file patchelf nasm xz-utils \
        libfreetype-dev libpng-dev zlib1g-dev libzstd-dev libopenal-dev librtmidi-dev libfluidsynth-dev \
        libslirp-dev libsndfile1-dev libserialport-dev libarchive-dev libusb-1.0-0-dev libvulkan-dev \
        libevdev-dev libssl-dev libxkbcommon-dev libxkbcommon-x11-dev libgl-dev libegl-dev \
        libx11-dev libxext-dev libxcursor-dev libxi-dev libxfixes-dev libxrandr-dev libxss-dev libxtst-dev \
        libwayland-dev wayland-protocols libdecor-0-dev libdbus-1-dev libudev-dev \
        libasound2-dev libpulse-dev libpipewire-0.3-dev \
        qt6-base-dev qt6-base-private-dev qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools \
        qt6-translations-l10n qt6-wayland libqt6opengl6-dev xvfb xauth
    mkdir -p "$DEPS/src" "$PREFIX"
    if [ ! -f "$PREFIX/lib/pkgconfig/sdl3.pc" ]; then
        fetch "https://github.com/libsdl-org/SDL/releases/download/release-${SDL#SDL3-}/$SDL.tar.gz" "$DEPS/src/$SDL.tar.gz" "$SDL_SHA256"
        tar -C "$DEPS/src" -xf "$DEPS/src/$SDL.tar.gz"
        cmake -S "$DEPS/src/$SDL" -B "$DEPS/src/$SDL-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
        cmake --build "$DEPS/src/$SDL-build" -j "${JOBS:-$(nproc)}"
        cmake --install "$DEPS/src/$SDL-build"
    fi
    if [ ! -f "$PREFIX/lib/pkgconfig/libavcodec.pc" ]; then
        fetch "https://ffmpeg.org/releases/$FFMPEG.tar.xz" "$DEPS/src/$FFMPEG.tar.xz" "$FFMPEG_SHA256"
        bash "$here/tools/build-ffmpeg-min.sh" "$DEPS/src/$FFMPEG.tar.xz" "$PREFIX" -j "${JOBS:-$(nproc)}"
    fi
    ;;
build)
    LAST=${2:?usage: tools/ci-release-linux.sh build <last build number> [jobs]}
    JOBS=${3:-$(nproc)}
    : "${SLUG:?SLUG is not set}"
    # A weekly's title bar shows the commit, a release's its version (NEXT_RELEASE).
    case $SLUG in
        Weekly-*) unset NEXT_RELEASE ;;
        *) : "${NEXT_RELEASE:?NEXT_RELEASE is not set}" ;;
    esac
    cd "$here"
    export PKG_CONFIG_PATH=$PREFIX/lib/pkgconfig LD_LIBRARY_PATH=$PREFIX/lib
    out=Beige-Linux-x86_64-$SLUG.AppImage
    echo "$LAST" > .build-number
    rm -rf build-release AppDir "$out"
    cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT=ON -DDYNAREC=ON -DAUTOMATION=ON \
        -DLATEST_VERSIONS=OFF -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_PREFIX_PATH="$PREFIX" -DFFMPEG_ROOT="$PREFIX"
    grep -q '^FFMPEG_FOUND:INTERNAL=1' build-release/CMakeCache.txt || { echo "no FFmpeg in this build" >&2; exit 1; }
    cmake --build build-release -j "$JOBS" -- -k 0   # every error at once
    DESTDIR=$PWD/AppDir cmake --install build-release --strip

    # linuxdeploy brings in the libraries and Qt's plugins.
    base=https://github.com/linuxdeploy tools=$DEPS/linuxdeploy
    mkdir -p "$tools"
    for t in linuxdeploy linuxdeploy-plugin-qt; do
        [ -x "$tools/$t-x86_64.AppImage" ] ||
            curl -fsSL --retry 3 -o "$tools/$t-x86_64.AppImage" "$base/$t/releases/download/continuous/$t-x86_64.AppImage"
        chmod +x "$tools/$t-x86_64.AppImage"
    done
    export APPIMAGE_EXTRACT_AND_RUN=1 QMAKE=/usr/lib/qt6/bin/qmake OUTPUT=$out
    export EXTRA_PLATFORM_PLUGINS="libqwayland-egl.so;libqwayland-generic.so"
    export EXTRA_QT_PLUGINS="wayland-shell-integration;wayland-decoration-client;wayland-graphics-integration-client"
    "$tools/linuxdeploy-x86_64.AppImage" --appdir AppDir \
        --desktop-file AppDir/usr/share/applications/net.beige.Beige.desktop \
        --icon-file AppDir/usr/share/icons/hicolor/256x256/apps/net.beige.Beige.png \
        --plugin qt
    # The host's GL is used, but not every host has libglvnd's libOpenGL and
    # libGLX (Debian's libopengl0): point those at libGL.so.1, which carries
    # both (upstream's AppImages use a shim library for this).
    find AppDir -type f | while IFS= read -r f; do
        needed=$(patchelf --print-needed "$f" 2>/dev/null) || continue
        args=
        for lib in libOpenGL.so.0 libGLX.so.0; do
            echo "$needed" | grep -qFx "$lib" || continue
            if [ -z "$args" ] && ! echo "$needed" | grep -qFx libGL.so.1; then
                args="--replace-needed $lib libGL.so.1"
            else
                args="$args --remove-needed $lib"
            fi
        done
        [ -z "$args" ] || { echo "GL: $f $args"; patchelf $args "$f"; }
    done
    "$tools/linuxdeploy-x86_64.AppImage" --appdir AppDir --output appimage
    chmod +x "$out"

    # It must start with nothing from the build: --list-hardware writes the
    # devices compiled in and exits.
    (unset LD_LIBRARY_PATH
     mkdir -p build-release/smoke/roms
     timeout 120 xvfb-run -a "./$out" --vmpath "$PWD/build-release/smoke" --rompath "$PWD/build-release/smoke/roms" \
         --list-hardware "$PWD/build-release/smoke/hardware.txt" --noconfirm)
    lines=$(wc -l < build-release/smoke/hardware.txt)
    [ "$lines" -gt 1000 ] || { echo "the AppImage listed only $lines devices" >&2; exit 1; }
    ls -l "$out"
    echo "Packaged $out ($lines hardware lines)"
    ;;
*)
    sed -n '2,14p' "$0"
    exit 1
    ;;
esac
