#!/bin/sh
# Builds the kit for owners of a real Verite V2100 or V2200: the DOS and the Windows part.
#   wsl -e sh tools/v2kit/build.sh      -> tools/v2kit/out/V2KIT/
# Needs Open Watcom (WATCOM, default ~/ow) and i686-w64-mingw32-gcc.
set -e
cd "$(dirname "$0")"
mkdir -p out/V2KIT/DOS out/V2KIT/WIN98
sh ../v1kprobe/build.sh
cp ../v1kprobe/out/V2KPROBE.EXE out/V2KIT/DOS/
for t in v2kwin gdichk ddchk d3dchk glchk; do
    src=../cardtest/win/$t.c
    libs="-luser32 -lgdi32 -lkernel32 -ladvapi32 -lshell32"
    [ $t = v2kwin ] && src=v2kwin.c
    case $t in ddchk|d3dchk) libs="-ldxguid $libs" ;; esac
    i686-w64-mingw32-gcc -Os -s -march=i586 -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe \
        -nostdlib -mwindows -Wall -Wno-unused-function -Wl,-e,_entry@0 -Wl,--major-subsystem-version,4 \
        -Wl,--minor-subsystem-version,0,--major-os-version,4,--minor-os-version,0 \
        -o "out/V2KIT/WIN98/$(echo $t | tr a-z A-Z).EXE" "$src" $libs -lgcc
done
[ -f README.TXT ] && tr -d '\r' < README.TXT | sed 's/$/\r/' > out/V2KIT/README.TXT
ls -lR out/V2KIT
