#!/bin/sh
# Build ttxtest.exe (Win16, Open Watcom): a WinTV-Prism teletext test through Hauppauge's
# WINTEXT.DLL (see ttxtest.c). Put it beside WINTEXT.DLL in the guest (Windows 3.1x).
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
export INCLUDE="$WATCOM/h${sep}$WATCOM/h/win"
mkdir -p "$here/out" && cd "$here/out" || exit 1
wcl -q -bt=windows -l=windows -ml -zW -fe=ttxtest.exe "$here/ttxtest.c" || exit 1
rm -f ./*.obj
ls -l ttxtest.exe
