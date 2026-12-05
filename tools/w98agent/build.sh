#!/bin/sh
# Builds w98agent.exe with Open Watcom: a Win32 GUI exe (no console window) for
# Windows 95/98/ME/NT4 and later, statically linked with Watcom's C library.
# Windows hosts: WATCOM defaults to C:/WATCOM. WSL/Linux: set WATCOM (e.g. ~/ow).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out="$here/out"
mkdir -p "$out"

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

cd "$out"
# Pentium code (-5r: any P5 or later), Win32 GUI subsystem 4.0 (no console window).
wcc386 -q -bt=nt -5r -ox -s -zq -fo=w98agent.obj "$here/w98agent.c"
cat > w98agent.lnk <<LNK
system nt_win
runtime windows=4.0
option quiet, stack=256k
name w98agent.exe
file w98agent.obj
library wsock32.lib, ddraw.lib
LNK
wlink @w98agent.lnk
rm -f w98agent.lnk
rm -f ./*.obj
ls -l w98agent.exe
