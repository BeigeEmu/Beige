#!/usr/bin/env python3
"""Make the PC-98 test floppy: mkimage.py <image> (see boot.asm; needs NASM)."""
import os
import struct
import subprocess
import sys

here = os.path.dirname(os.path.abspath(__file__))
image = sys.argv[1]
subprocess.run(["nasm", "-f", "bin", "-o", image, os.path.join(here, "boot.asm")], check=True)
with open(image, "ab") as f:
    # Every sector after the first track starts and ends with its own number, for the read test.
    for sector in range(8, 77 * 2 * 8):
        number = struct.pack("<H", sector)
        f.write(number + bytes(1020) + number)
