#!/bin/sh
# Make a new rig from a machine in Source Images, the way the ground rules
# want it, and stage the current build in it (tools/stage-rig.sh, that rig
# alone).
#
#   tools/new-rig.sh [--full] <source machine folder> <new rig folder>
#   e.g. tools/new-rig.sh "../Source Images/Windows 98 SE 2" ../Work-Rigs/nv10/nvx-w98
#
# The machine's beige.cfg and nvr/ are copied (never the originals changed),
# the uuid line dropped (Beige writes the new folder's), and stage-rig adds
# the roms junction, Beige.exe and Beige-Debug.bat and drops CD/floppy images.
#
# Hard disks: a disk with a base in Source Images\Bases (same name, .vhd: a
# read-only fixed VHD made by tools/make-base-vhd.py) is not copied.  The rig
# gets a differencing VHD on that base instead: hdd_NN_fn names a .vhd in the
# rig that does not exist yet and hdd_NN_vhd_parent the base, and Beige
# creates the child at its first start (hdd_image.c).  The child holds only
# the sectors the rig writes, so a rig costs megabytes, not the whole image.
# Any other disk, or every disk with --full, is copied whole.  Never write to
# a base: every rig made from it reads it.
#
# The rig's name must be one no other rig uses (its automation port comes from
# it): give rigs made for a work a prefix of that work.
set -e
FULL=0
[ "$1" = "--full" ] && { FULL=1; shift; }
[ $# -eq 2 ] || { sed -n '6,7p' "$0" >&2; exit 1; }
SRC=$(cd "$1" && pwd)
DST=$2
WS=$(cd "$(git rev-parse --git-common-dir)/../.." && pwd)
BASES="$WS/Source Images/Bases"

[ -e "$DST" ] && { echo "$DST exists: pick another folder" >&2; exit 1; }
CFG_SRC=
for c in beige.cfg Beige.cfg 86box.cfg; do
    [ -f "$SRC/$c" ] && { CFG_SRC="$SRC/$c"; break; }
done
[ -n "$CFG_SRC" ] || { echo "no beige.cfg in $SRC" >&2; exit 1; }
NAME=$(basename "$DST")
for root in "$WS/Rigs" "$WS/Work-Rigs"; do
    if find "$root" -maxdepth 2 -type d -name "$NAME" 2>/dev/null | grep -q .; then
        echo "a rig named $NAME already exists under $root: pick a unique name" >&2
        exit 1
    fi
done

mkdir -p "$DST"
DST=$(cd "$DST" && pwd)
[ -d "$SRC/nvr" ] && cp -r "$SRC/nvr" "$DST/nvr"

# beige.cfg: no uuid, disks on their bases where there is one.
awk -v BINMODE=3 -v src="$SRC" -v dst="$DST" -v bases="$BASES" -v full="$FULL" '
    function exists(f) { return system("test -f \"" f "\"") == 0 }
    {
        line = $0; sub(/\r$/, "", line)
        if (line ~ /^[ \t]*uuid[ \t]*=/) next
        if (line ~ /^[ \t]*hdd_[0-9][0-9]_vhd_parent[ \t]*=/) next
        if (line ~ /^[ \t]*hdd_[0-9][0-9]_fn[ \t]*=/) {
            key = line; sub(/[ \t]*=.*/, "", key); sub(/^[ \t]*/, "", key)
            fn = line; sub(/^[^=]*=[ \t]*/, "", fn); sub(/[ \t]+$/, "", fn)
            n = split(fn, parts, /[\/\\]/); base = parts[n]
            stem = base; sub(/\.[^.]*$/, "", stem)
            parent = bases "/" stem ".vhd"
            if (!full && exists(parent)) {
                print key " = " stem ".vhd"
                p = key; sub(/_fn$/, "_vhd_parent", p)
                print p " = " parent
                printf "%s: differencing disk on %s\n", key, parent > "/dev/stderr"
                next
            }
            path = (fn ~ /^([A-Za-z]:|[\/\\])/) ? fn : src "/" fn
            print path > (dst "/.copy-list")
            print key " = " base
            next
        }
        print
    }' "$CFG_SRC" >"$DST/beige.cfg"
if [ -f "$DST/.copy-list" ]; then
    while IFS= read -r f; do
        echo "copying $(basename "$f") (whole)"
        cp "$f" "$DST/"
    done <"$DST/.copy-list"
    rm -f "$DST/.copy-list"
fi

# Base paths in Windows form for Beige (forward slashes, as it saves them).
sed -i "s#^\(hdd_[0-9][0-9]_vhd_parent = \)/\([a-zA-Z]\)/#\1\U\2:/#" "$DST/beige.cfg"

if [ -f build-static/src/Beige.exe ]; then
    BEIGE_ONLY_RIG="$DST" sh tools/stage-rig.sh build-static
else
    echo "no build-static/src/Beige.exe: build, then BEIGE_ONLY_RIG=\"$DST\" tools/stage-rig.sh" >&2
fi
echo "New rig: $DST"
