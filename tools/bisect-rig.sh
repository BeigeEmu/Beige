#!/bin/sh
# Make a bisect rig from one of the owner's rigs: Work-Rigs\<name>-bisect.
#
# The rig's beige.cfg, nvr\ and disk images (the hdd_NN_fn files) are copied
# together, and a pristine copy of them is kept in its .bisect-pristine\, from
# which every bisect step restores them -- so each commit starts the machine
# from the same state, whatever the previous one did to the disk.  Its roms
# is a junction to the shared set, as in every rig.  CD/DVD and floppy images
# are dropped from its beige.cfg, as tools/stage-rig.sh does.
#
# Its .stage-branch names no branch, so tools/stage-rig.sh leaves it alone:
# only the bisect scripts put exes in it.  It becomes the rig the bisect
# scripts use (Bisect\rig); running this again for a rig already made only
# selects it ($BISECT_RIG_FRESH=1 copies it again).
#
# Usage: tools/bisect-rig.sh <rig-name>   (a folder of Rigs\ beside the repository, or a path)
set -e
. "$(dirname "$0")/bisect/common.sh"

[ -n "$1" ] || die "usage: tools/bisect-rig.sh <rig-name>"
FROM=$1
[ -d "$FROM" ] || FROM="$WS/Rigs/$1"
[ -d "$FROM" ] || die "no rig $1 in $(cygpath -w "$WS/Rigs")"
FROM=$(cd "$FROM" && pwd)
NAME=$(basename "$FROM")
RIG="$WS/Work-Rigs/$NAME-bisect"
CFG="$FROM/beige.cfg"
[ -f "$CFG" ] || die "$FROM has no beige.cfg"
[ -d "$FROM/nvr" ] || die "$FROM has no nvr folder (the machine would stop with an invalid CMOS)"

mkdir -p "$BISECT"
if [ -d "$RIG/.bisect-pristine" ] && [ -z "$BISECT_RIG_FRESH" ]; then
    echo "$RIG" >"$BISECT/rig"
    echo "Using the bisect rig $(cygpath -w "$RIG") (made before; BISECT_RIG_FRESH=1 copies it again)"
    exit 0
fi
[ -z "$(pids_in "$FROM")" ] || die "Beige is running from $FROM; close it first (its disk must not change while it is copied)"
[ ! -d "$RIG" ] || [ -z "$(pids_in "$RIG")" ] || die "Beige is running from $RIG; close it first"

# The disk images: every hdd_NN_fn, relative to the rig or absolute.
IMAGES=$(sed -n 's/\r$//; s/^[ \t]*hdd_[0-9][0-9]_fn[ \t]*=[ \t]*//p' "$CFG")
P="$RIG/.bisect-pristine"
mkdir -p "$P"
echo "$IMAGES" | while IFS= read -r img; do
    [ -n "$img" ] || continue
    case "$img" in
        [A-Za-z]:*|/*) die "$img: an absolute disk image path; only images inside the rig are supported" ;;
    esac
    case "$img" in */*|*\\*) die "$img: an image in a subfolder of the rig is not supported" ;; esac
    [ -f "$FROM/$img" ] || die "$FROM/$img: no such disk image"
    echo "Copying $img ($(( $(stat -c %s "$FROM/$img") / 1048576 )) MB)"
    cp -p "$FROM/$img" "$P/$img"
done
rm -rf "$P/nvr"
cp -rp "$FROM/nvr" "$P/nvr"

# beige.cfg without CD/floppy images (and their histories).
sed -b -E '/^[ \t]*(cdrom_[0-9][0-9]_(image_path|iso_path|image_history_[0-9][0-9])|fdd_[0-9][0-9]_(fn|image_history_[0-9][0-9]))[ \t]*=/d' \
    "$CFG" >"$P/beige.cfg"

# The live copy, then roms and the markers.
restore_rig "$RIG"
if [ ! -e "$RIG/roms" ]; then
    MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*' "$(cygpath -u "$SYSTEMROOT")/System32/cmd.exe" /c \
        mklink /J "$(cygpath -w "$RIG/roms")" "$(cygpath -w "$ROMS")" >/dev/null
fi
printf 'bisect-rig (not staged)\n' >"$RIG/.stage-branch"
echo "$FROM" >"$RIG/.bisect-source"
echo "$RIG" >"$BISECT/rig"
echo "Bisect rig ready: $(cygpath -w "$RIG") (from $(cygpath -w "$FROM"))"
