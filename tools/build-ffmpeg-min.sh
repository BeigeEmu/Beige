#!/usr/bin/env bash
# Build a minimal FFmpeg (LGPL) for Beige.
#   Windows x64, with the MSYS2 UCRT64 toolchain: static .a libraries that need only
#   Windows system libraries (plus zlib, which Beige already links statically).
#   Linux: shared libraries, which the AppImage takes along (TLS from OpenSSL).
#
# Usage: tools/build-ffmpeg-min.sh [tarball] [prefix] [-j N]
#   tarball  default Deps/src/ffmpeg-9.0.1.tar.xz beside the repository
#   prefix   default Deps/ffmpeg-min beside the repository  (include/, lib/, lib/pkgconfig)
#   -j N     parallel jobs, default 3
#
# The source is extracted next to the tarball (if not already) and built out of
# tree in <prefix>-build. No nasm on the host: x86 assembly is disabled unless
# nasm is found on PATH.
set -euo pipefail

TARBALL=""
PREFIX=""
JOBS=3
while [ $# -gt 0 ]; do
    case "$1" in
        -j) JOBS="$2"; shift 2 ;;
        -j*) JOBS="${1#-j}"; shift ;;
        *)
            if [ -z "$TARBALL" ]; then TARBALL="$1"
            elif [ -z "$PREFIX" ]; then PREFIX="$1"
            else echo "unexpected argument: $1" >&2; exit 2; fi
            shift ;;
    esac
done
if [ -z "$TARBALL" ] || [ -z "$PREFIX" ]; then
    # The workspace: the main checkout's parent, also from a worktree.
    DEPS=$(cd "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)/../.." && pwd)/Deps
    TARBALL="${TARBALL:-$DEPS/src/ffmpeg-9.0.1.tar.xz}"
    PREFIX="${PREFIX:-$DEPS/ffmpeg-min}"
fi

case "$(uname -s)" in
    Linux) HOST=linux ;;
    *)
        HOST=windows
        export PATH="/c/msys64/ucrt64/bin:/c/msys64/usr/bin:$PATH"
        export MSYSTEM=UCRT64 MSYSTEM_PREFIX=C:/msys64/ucrt64
        ;;
esac

SRCPARENT="$(cd "$(dirname "$TARBALL")" && pwd)"
SRCNAME="$(basename "$TARBALL")"; SRCNAME="${SRCNAME%.tar.*}"
SRC="$SRCPARENT/$SRCNAME"
if [ ! -x "$SRC/configure" ]; then
    echo "Extracting $TARBALL"
    tar -C "$SRCPARENT" -xf "$TARBALL"
fi

BUILD="${PREFIX}-build"
mkdir -p "$BUILD" "$PREFIX"

# gcc on Windows writes its temporaries to TMP/TEMP; some environments point
# those at a folder it may not write (C:\WINDOWS). Use one inside the build.
mkdir -p "$BUILD/tmp"
if [ "$HOST" = windows ]; then
    TMP="$(cygpath -m "$BUILD/tmp")"
    PLATFORM=(--target-os=mingw32 --arch=x86_64 --pkg-config-flags=--static --enable-static --disable-shared
              --enable-w32threads --enable-schannel --enable-indev=dshow)
else
    TMP="$BUILD/tmp"
    PLATFORM=(--disable-static --enable-shared --enable-pthreads --enable-openssl --enable-indev=v4l2)
fi
export TMP TEMP="$TMP" TMPDIR="$BUILD/tmp"

ASM="--disable-x86asm"
if command -v nasm >/dev/null 2>&1; then ASM="--x86asmexe=nasm"; fi

join() { local IFS=,; echo "$*"; }

DEMUXERS=(mov matroska avi mpegts mpegps mpegvideo hls flv mp3 aac ac3 eac3 wav ogg
          h264 hevc m4v vc1 ivf obu image2 image_png_pipe image_jpeg_pipe concat
          rtsp rtp sdp asf dv mjpeg)
DECODERS=(h264 hevc mpeg1video mpeg2video mpeg4 msmpeg4v1 msmpeg4v2 msmpeg4v3
          wmv1 wmv2 wmv3 vc1 vp8 vp9 theora mjpeg png rawvideo dvvideo cinepak
          indeo3 indeo4 indeo5
          aac aac_latm mp1 mp2 mp3 mp1float mp2float mp3float ac3 eac3 vorbis opus flac
          pcm_s16le pcm_s16be pcm_u8 pcm_s24le pcm_f32le pcm_mulaw pcm_alaw
          adpcm_ima_wav adpcm_ms wmav1 wmav2 dvbsub ccaption)
PARSERS=(h264 hevc mpegvideo mpeg4video mpegaudio aac aac_latm ac3 vp8 vp9 av1
         vc1 opus vorbis flac mjpeg png dvbsub)
PROTOCOLS=(file http https tls tcp udp rtp rtmp rtmps crypto data pipe cache async concat)
BSFS=(h264_mp4toannexb hevc_mp4toannexb aac_adtstoasc extract_extradata
      vp9_superframe_split av1_frame_split null)

cd "$BUILD"
set -x
"$SRC/configure" \
    --prefix="$PREFIX" \
    --pkg-config=pkg-config \
    --disable-autodetect --disable-everything \
    --disable-programs --disable-doc --disable-debug \
    $ASM "${PLATFORM[@]}" \
    --enable-zlib --enable-network \
    --enable-avutil --enable-avcodec --enable-avformat --enable-avdevice \
    --enable-swscale --enable-swresample --disable-avfilter \
    --enable-demuxer="$(join "${DEMUXERS[@]}")" \
    --enable-decoder="$(join "${DECODERS[@]}")" \
    --enable-parser="$(join "${PARSERS[@]}")" \
    --enable-protocol="$(join "${PROTOCOLS[@]}")" \
    --enable-bsf="$(join "${BSFS[@]}")"
set +x

# on the make line too: some shells do not hand an exported TMP/TEMP to make
make -j "$JOBS" TMP="$TMP" TEMP="$TEMP"
make install TMP="$TMP" TEMP="$TEMP"

echo "Installed to $PREFIX"
ls -l "$PREFIX/lib"
