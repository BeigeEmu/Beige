#!/bin/sh
# Build Beige Guest Tools and pack them as a floppy image and a CD image.
#
# Needs (Debian/Ubuntu, e.g. WSL): gcc-mingw-w64-i686, binutils-mingw-w64-i686,
# mtools, xorriso, python3-pil, and Open Watcom (WATCOM, default ~/ow).
#
#   guest-tools/build.sh            -> guest-tools/out/
#
# From Windows: wsl -e sh guest-tools/build.sh
set -eu

here=$(cd "$(dirname "$0")" && pwd)
out="$here/out"
obj="$out/obj"
proto="$here/../src/include/beige"
icon="$here/../src/qt/icons/Beige-green.ico"
cross=${CROSS:-i686-w64-mingw32-}

mkdir -p "$out" "$obj"

# A new revision whenever the sources changed (bump-revision.py).
version=$(python3 "$here/bump-revision.py")
echo "Beige Guest Tools $version"

# ---- Windows agent (Windows 95 / NT 4.0 and later) ----
python3 "$here/windows/mkicon.py" "$icon" "$obj/gtagent.ico"
cp "$here/windows/gtagent.rc" "$here/windows/gtagent.h" "$obj/"
"${cross}windres" -I"$obj" -I"$proto" -O coff -o "$obj/gtagent_res.o" "$obj/gtagent.rc"

"${cross}gcc" -std=gnu99 -Os -march=i386 -mtune=i686 -Wall -Wextra -Wno-unused-parameter \
    -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns \
    -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident \
    -I"$proto" -I"$here/windows" \
    -nostdlib -mwindows \
    -Wl,-e,_entry -Wl,--subsystem,windows:4.0 \
    -Wl,--major-os-version,4 -Wl,--minor-os-version,0 \
    -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--no-insert-timestamp \
    -s -o "$out/BEIGEGT.EXE" \
    "$here/windows/gtagent.c" "$obj/gtagent_res.o" \
    -lkernel32 -luser32 -ladvapi32 -lshell32 -lwinmm -lole32 -luuid -lgcc

# ---- Windows 3.x agent (Open Watcom; WATCOM defaults to ~/ow) ----
WATCOM=${WATCOM:-$HOME/ow}
export WATCOM
PATH="$WATCOM/binl64:$WATCOM/binl:$PATH"
INCLUDE="$WATCOM/h:$WATCOM/h/win"
export PATH INCLUDE
python3 "$here/windows/mkicon.py" "$icon" "$obj/gtwin.ico" --win16
cp "$here/win16/gtwin.rc" "$obj/"
wcc -q -bt=windows -zW -ms -2 -os -s -wx -we -i="$proto" -fo="$obj/gtwin.obj" "$here/win16/gtwin.c"
(cd "$obj" && wrc -q -r -bt=windows -i="$proto" -fo=gtwin.res gtwin.rc)
# In out/: the linker writes the name it is given, path and all, into the exe.
(cd "$out" && wlink option quiet system windows name GTWIN.EXE file obj/gtwin.obj \
    option resource=obj/gtwin.res option stack=8k option heapsize=4k \
    segment class "'CODE'" preload fixed)

# ---- OS/2 agent (Open Watcom; Warp 3 and later, eComStation, ArcaOS) ----
INCLUDE="$WATCOM/h:$WATCOM/h/os2"
python3 "$here/windows/mkicon.py" "$icon" "$obj/gtos2.ico" --os2
cp "$here/os2/gtos2.rc" "$obj/"
wcc386 -q -bt=os2 -bm -mf -5r -os -s -wx -we -i="$proto" -fo="$obj/gtos2.obj" "$here/os2/gtos2.c"
(cd "$obj" && wrc -q -r -bt=os2 -fo=gtos2.res gtos2.rc)
# The description is what BLDLEVEL shows; wlink takes quotes only from a file.
printf "option description '@#Beige:%s#@Beige Guest Tools agent for OS/2'\n" "$version" > "$obj/gtos2.lnk"
(cd "$out" && wlink option quiet system os2v2_pm name GTOS2.EXE file obj/gtos2.obj \
    option stack=64k @obj/gtos2.lnk)
# (wlink ignores "option resource" for OS/2's LX programs.)
(cd "$out" && wrc -q -bt=os2 obj/gtos2.res GTOS2.EXE)

# ---- Disk images ----
# Dates and serial follow the version: the same files give the same images, so
# the copies the emulator embeds (images/, committed) change only when the
# tools do -- and each version's media differ, or Windows 98 keeps running a
# cached exe from the previous CD (same serial, same size).  The dates are
# 2026-01-01 plus a second per version step (1.1.4: 101004 s, about 28 hours).
IFS=. read -r v_major v_minor v_rev <<EOF
$version
EOF
v_step=$(( (v_major * 100 + v_minor) * 1000 + v_rev ))
export SOURCE_DATE_EPOCH=$(( 1767225600 + v_step ))
stamp=$(date -u -d "@$SOURCE_DATE_EPOCH" '+%Y-%m-%d %H:%M:%S')
isodate=$(date -u -d "@$SOURCE_DATE_EPOCH" '+%Y%m%d%H%M%S00')
serial=$(printf '%08X' $(( 0xBE160000 + (v_step & 0xFFFF) )))

readme="$obj/README.TXT"
sed 's/$/\r/' "$here/README.TXT" > "$readme"
autorun="$obj/AUTORUN.INF"
printf '[autorun]\r\nopen=BEIGEGT.EXE\r\nicon=BEIGEGT.EXE\r\nlabel=Beige Guest Tools\r\n' > "$autorun"
files="$out/BEIGEGT.EXE $out/GTWIN.EXE $out/GTOS2.EXE $readme"
touch -d "$stamp" $files "$autorun"

rm -f "$out/beige-guest-tools.img"
mformat -C -f 1440 -v GUESTTOOLS -N "$serial" -i "$out/beige-guest-tools.img" ::
mcopy -m -i "$out/beige-guest-tools.img" $files ::

rm -f "$out/beige-guest-tools.iso"
rm -rf "$obj/iso"
mkdir -p "$obj/iso"
cp -p $files "$autorun" "$obj/iso/"
touch -d "$stamp" "$obj/iso"
xorriso -as mkisofs -quiet -iso-level 1 -J -V GUESTTOOLS \
    --modification-date="$isodate" \
    -o "$out/beige-guest-tools.iso" "$obj/iso"

mkdir -p "$here/images"
cp "$out/beige-guest-tools.img" "$out/beige-guest-tools.iso" "$here/images/"

ls -l "$out/BEIGEGT.EXE" "$out/GTWIN.EXE" "$out/GTOS2.EXE" "$here/images/"
