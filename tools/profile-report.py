#!/usr/bin/env python3
"""Map a BEIGE_PROFILE sample file (src/cpu/cpu_profile.c) to functions.

usage: profile-report.py <profile file> <Beige.exe> [top N]

Addresses outside the exe's functions (the recompiler's generated code, the
C runtime and system DLLs) are counted as "(outside Beige.exe)".
"""
import bisect
import collections
import re
import subprocess
import sys


def main():
    prof, exe = sys.argv[1], sys.argv[2]
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    base = None
    samples = []
    with open(prof) as f:
        for line in f:
            if line.startswith("# base"):
                base = int(line.split()[2], 16)
            elif line.startswith("#") or not line.strip():
                continue
            else:
                addr, count = line.split()
                samples.append((int(addr, 16), int(count)))
    if base is None:
        sys.exit("no base address in the profile file")

    nm = subprocess.run(["nm", "--defined-only", exe], capture_output=True, text=True, check=True).stdout
    syms = []
    for line in nm.splitlines():
        m = re.match(r"([0-9a-fA-F]+) [tT] (.+)", line)
        if m:
            syms.append((int(m.group(1), 16), m.group(2)))
    syms.sort()
    starts = [a for a, _ in syms]
    # The image base nm's addresses are relative to (the PE default).
    image_base = 0x140000000 if starts and starts[0] >= 0x140000000 else 0x400000
    text_end = starts[-1] + 0x10000 if starts else 0

    funcs = collections.Counter()
    total = 0
    for addr, count in samples:
        total += count
        va = addr - base + image_base
        i = bisect.bisect_right(starts, va) - 1
        if (i < 0) or (va > text_end) or (addr < base):
            funcs["(outside Beige.exe)"] += count
        else:
            funcs[syms[i][1]] += count
    print("%d samples" % total)
    for name, count in funcs.most_common(top):
        print("%6.2f%%  %6d  %s" % (100.0 * count / max(total, 1), count, name))


if __name__ == "__main__":
    main()
