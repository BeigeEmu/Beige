#!/bin/sh
# Builds the ASC-88 utilities (DOS, 8088) with Open Watcom and a 720 KB floppy holding them.
#   wsl -e sh tools/asc88-utils/build.sh      -> tools/asc88-utils/out/
# WATCOM defaults to ~/ow; needs mtools for the floppy.
set -e
cd "$(dirname "$0")"
WATCOM=${WATCOM:-$HOME/ow}
export WATCOM
PATH="$WATCOM/binl64:$WATCOM/binl:$PATH"
export INCLUDE="$WATCOM/h"
mkdir -p out obj
CF="-zq -0 -os -s -bt=dos -fo=obj/"
wcl $CF -mt -bcl=com -fe=out/SCSI_MAP.COM scsi_map.c asc.c scr.c
wcl $CF -mt -bcl=com -fe=out/SCSITEST.COM scsitest.c asc.c scr.c
wcl $CF -ms -bcl=dos -fe=out/ASC_MODE.EXE asc_mode.c asc.c scr.c
# text files with DOS line ends
for f in SCSI.HLP README.TXT; do
  tr -d '\r' < $f | sed 's/$/\r/' > out/$f
done
export MTOOLS_SKIP_CHECK=1
rm -f out/asc88utl.img
mformat -C -f 720 -v ASC88_UTIL -i out/asc88utl.img ::
for f in README.TXT ASC_MODE.EXE SCSITEST.COM SCSI.HLP SCSI_MAP.COM; do
  mcopy -i out/asc88utl.img out/$f ::$f
done
mdir -i out/asc88utl.img ::
