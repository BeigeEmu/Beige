#!/usr/bin/env python3
"""Turn a raw hard disk image into a fixed VHD that rigs can share as a
read-only base for differencing disks (see tools/new-rig.sh).

A fixed VHD is the raw image with a 512-byte footer at the end, so the copy is
byte for byte the original plus the footer.  The geometry written into the
footer is the rig's own (hdd_NN_parameters in its beige.cfg: spt, heads,
cylinders), which must cover the image exactly.  The source is never changed:
the VHD is written to a new file, which is then made read-only.

Usage: make-base-vhd.py <raw image> <new .vhd> <spt> <heads> <cylinders>
"""
import os
import shutil
import stat
import struct
import sys
import time
import uuid

VHD_EPOCH = 946684800  # 2000-01-01 00:00:00 UTC


def footer(size, cyl, heads, spt):
    f = bytearray(512)
    f[0:8] = b"conectix"
    struct.pack_into(">I", f, 8, 2)                    # features: reserved bit
    struct.pack_into(">I", f, 12, 0x00010000)          # format version 1.0
    struct.pack_into(">Q", f, 16, 0xFFFFFFFFFFFFFFFF)  # data offset: fixed disk
    struct.pack_into(">I", f, 24, int(time.time()) - VHD_EPOCH)
    f[28:32] = b"bge "                                 # creator application
    struct.pack_into(">I", f, 32, 0x00010000)          # creator version
    f[36:40] = b"Wi2k"                                 # creator host OS
    struct.pack_into(">Q", f, 40, size)                # original size
    struct.pack_into(">Q", f, 48, size)                # current size
    struct.pack_into(">HBB", f, 56, cyl, heads, spt)   # geometry
    struct.pack_into(">I", f, 60, 2)                   # disk type: fixed
    f[68:84] = uuid.uuid4().bytes
    struct.pack_into(">I", f, 64, (~sum(f)) & 0xFFFFFFFF)  # checksum
    return bytes(f)


def main():
    if len(sys.argv) != 6:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    spt, heads, cyl = (int(x) for x in sys.argv[3:6])
    size = os.path.getsize(src)
    if size != spt * heads * cyl * 512:
        sys.exit(f"{src} is {size} bytes, not {spt}*{heads}*{cyl}*512 = "
                 f"{spt * heads * cyl * 512}: wrong geometry")
    if cyl > 0xFFFF or heads > 0xFF or spt > 0xFF:
        sys.exit("geometry does not fit a VHD footer")
    with open(src, "rb") as f:
        f.seek(-512, os.SEEK_END)
        if f.read(8) == b"conectix":
            sys.exit(f"{src} is already a VHD")
    if os.path.exists(dst):
        sys.exit(f"{dst} exists: not overwritten")
    tmp = dst + ".part"
    shutil.copyfile(src, tmp)
    with open(tmp, "ab") as f:
        f.write(footer(size, cyl, heads, spt))
    os.replace(tmp, dst)
    os.chmod(dst, stat.S_IREAD)  # read-only: every child depends on it
    print(f"{dst}: fixed VHD, {size} bytes + footer, C/H/S {cyl}/{heads}/{spt}, read-only")


if __name__ == "__main__":
    main()
