#!/bin/sh
# Build dsprobe.exe (Win32 GUI, Open Watcom, runs on Windows 98 with DirectX 8 or later).
# It needs no runtime; put it on an ISO or in the guest and run it: see dsprobe.c.
here=$(cd "$(dirname "$0")" && pwd)
if [ -z "$WATCOM" ]; then
    if [ -d /c/WATCOM ]; then WATCOM=C:/WATCOM; else WATCOM="$HOME/ow"; fi
fi
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        bin="$(cygpath -u "$WATCOM")/binnt64"; [ -d "$bin" ] || bin="$(cygpath -u "$WATCOM")/binnt"
        sep=';' ;;
    *)
        bin="$WATCOM/binl64"; [ -d "$bin" ] || bin="$WATCOM/binl"
        sep=':' ;;
esac
export WATCOM PATH="$bin:$PATH"
export INCLUDE="$WATCOM/h${sep}$WATCOM/h/nt${sep}$WATCOM/h/nt/directx"
mkdir -p "$here/out" && cd "$here/out" || exit 1
wcc386 -q -bt=nt -5r -ox -s -zq -fo=dsprobe.obj "$here/dsprobe.c" || exit 1
cat > dsprobe.lnk <<LNK
system nt_win
runtime windows=4.0
option quiet, stack=256k
name dsprobe.exe
file dsprobe.obj
library ole32.lib, oleaut32.lib, strmiids.lib, uuid.lib
LNK
wlink @dsprobe.lnk || exit 1
rm -f dsprobe.lnk ./*.obj
ls -l dsprobe.exe
