#!/bin/sh
# Builds V1KPROBE.EXE and V2KPROBE.EXE (DOS, 386) with Open Watcom.
#   wsl -e sh tools/v1kprobe/build.sh      -> tools/v1kprobe/out/
# WATCOM defaults to ~/ow.
set -e
cd "$(dirname "$0")"
WATCOM=${WATCOM:-$HOME/ow}
export WATCOM
PATH="$WATCOM/binl64:$WATCOM/binl:$PATH"
export INCLUDE="$WATCOM/h"
mkdir -p out obj
wasm -zq -fo=obj/low.obj low.asm
wcl -zq -3 -os -s -ms -wx -we -bt=dos -bcl=dos -k4096 -fo=obj/ -fe=out/V1KPROBE.EXE v1kprobe.c obj/low.obj
wcl -zq -3 -os -s -ms -wx -we -dV2K -bt=dos -bcl=dos -k4096 -fo=obj/ -fe=out/V2KPROBE.EXE v1kprobe.c obj/low.obj
tr -d '\r' < README.TXT | sed 's/$/\r/' > out/README.TXT
