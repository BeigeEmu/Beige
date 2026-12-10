#!/bin/sh
# Build ddyv12.exe (Win32 GUI, Open Watcom, runs on Windows 95/98 with DirectDraw).
# It needs no runtime: put it on a floppy (a folder mounted as one) and run it: see ddyv12.c.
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
wcc386 -q -bt=nt -5r -ox -s -zq -fo=ddyv12.obj "$here/ddyv12.c" || exit 1
cat > ddyv12.lnk <<LNK
system nt_win
runtime windows=4.0
option quiet, stack=256k
name ddyv12.exe
file ddyv12.obj
library ddraw.lib
LNK
wlink @ddyv12.lnk || exit 1
rm -f ddyv12.lnk ./*.obj
ls -l ddyv12.exe
