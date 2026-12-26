#!/bin/bash
# build.sh -- build T9400.EXE (DOS, 16 bit) with Open Watcom on Windows, from Git Bash or MSYS2.
#   WATCOM=C:/WATCOM sh build.sh [output folder]
set -e
cd "$(dirname "$0")"
export WATCOM=${WATCOM:-C:/WATCOM}
export INCLUDE=$WATCOM/h
export PATH=$(cygpath -u "$WATCOM")/binnt:$PATH
out=${1:-out}
mkdir -p "$out"
wcl -zq -bt=dos -ms -0 -os -wx -k4096 "-fo=$(cygpath -m "$out")/t9400.obj" "-fe=$(cygpath -m "$out")/T9400.EXE" t9400.c
rm -f "$out/t9400.obj"
cp README.TXT "$out/"
ls -l "$out/T9400.EXE"
