#!/usr/bin/env python3
"""Map a BEIGE_PROFILE sample file's generated-code samples to guest blocks.

usage: jit-block-report.py <profile file> [top N] [host lines per block]

The profiler (src/cpu/cpu_profile.c) counts each sample that lands in the
recompiler's code memory under the guest block that owned that code at that
moment (codegen_profile_sample(), codegen_block.c) and writes them as "#B"
lines: samples, block number, physical address, linear pc, CS base, status,
guest instruction count, whether the block was still the same at exit. The
hottest also carry their code memory chunks (C), 192 guest bytes from the
block's physical address (G) and the host code of each chunk (H0, H1...).

For each of the top blocks this prints its share of all samples, the guest
code (disassembled from its start, in 16- or 32-bit mode by its status) and
the host instructions the samples fell on. Needs capstone (pip install
capstone)."""
import sys

try:
    import capstone
except ImportError:
    sys.exit("needs capstone: pip install capstone")

CPU_STATUS_USE32 = 1


def main():
    prof = sys.argv[1]
    top = int(sys.argv[2]) if len(sys.argv) > 2 else 25
    host_lines = int(sys.argv[3]) if len(sys.argv) > 3 else 10
    total = 0
    rips = {}
    blocks = []
    routs = []
    for line in open(prof):
        if line.startswith("#R "):
            f = line.split()
            routs.append((int(f[2], 16), f[1]))
            continue
        if line.startswith("# samples"):
            total = int(line.split()[2])
        elif line.startswith("#B "):
            f = line.split()
            b = dict(count=int(f[1]), nr=int(f[2]), phys=int(f[3], 16), pc=int(f[4], 16), cs=int(f[5], 16),
                     status=int(f[6], 16), ins=int(f[7]), same=int(f[8]), chunks=[], guest=None, host={})
            i = 9
            while i < len(f):
                if f[i] == "C":
                    if (i + 1 < len(f)) and (f[i + 1] not in ("G",)) and not f[i + 1].startswith("H"):
                        b["chunks"] = [int(x, 16) for x in f[i + 1].split(",")]
                        i += 1
                    i += 1
                elif f[i] == "G":
                    b["guest"] = bytes.fromhex(f[i + 1])
                    i += 2
                elif f[i].startswith("H"):
                    b["host"][int(f[i][1:])] = bytes.fromhex(f[i + 1])
                    i += 2
                else:
                    i += 1
            blocks.append(b)
        elif line.startswith("#") or not line.strip():
            continue
        else:
            a, c = line.split()
            rips[int(a, 16)] = rips.get(int(a, 16), 0) + int(c)
    if not total:
        total = sum(rips.values())
    jit = sum(b["count"] for b in blocks)
    print("%d samples, %d in generated code (%.1f%%), %d blocks" % (total, jit, 100.0 * jit / max(total, 1), len(blocks)))
    shared = [b for b in blocks if b["same"] < 0]
    if shared:
        print("shared routines (link, exits, slow paths): %.2f%%" % (100.0 * shared[0]["count"] / total))
        routs.sort()
        by = {}
        for start in shared[0]["chunks"]:
            for a in range(start, start + 0x3c0):
                c = rips.get(a, 0)
                if c:
                    name = "(before the first named routine)"
                    for ra, rn in routs:
                        if ra <= a:
                            name = rn
                    by[name] = by.get(name, 0) + c
        for name, c in sorted(by.items(), key=lambda x: -x[1]):
            print("    %-34s %6.2f%%" % (name, 100.0 * c / total))
    acc = 0
    for n, b in enumerate(sorted(blocks, key=lambda b: -b["count"])[:top]):
        acc += b["count"]
        if b["same"] < 0:
            title = "shared routines"
        else:
            mode = 32 if (b["status"] & CPU_STATUS_USE32) else 16
            title = "phys %08x pc %08x (cs base %08x, off %08x) %d-bit status %04x, %s ins%s" % (
                b["phys"], b["pc"], b["cs"], (b["pc"] - b["cs"]) & 0xffffffff, mode, b["status"],
                b["ins"] if b["ins"] else "?", "" if b["same"] else ", recompiled since")
        print("\n#%d  %.2f%% (cumulative %.1f%%)  %s" % (n + 1, 100.0 * b["count"] / total, 100.0 * acc / total, title))
        if b["guest"] is not None:
            md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32 if (b["status"] & CPU_STATUS_USE32) else capstone.CS_MODE_16)
            k = 0
            for ins in md.disasm(b["guest"], (b["pc"] - b["cs"]) & 0xffffffff):
                print("    guest %08x  %-8s %s" % (ins.address, ins.mnemonic, ins.op_str))
                k += 1
                if k >= (b["ins"] or 16) or k >= 24:
                    break
        if b["chunks"] and b["host"]:
            md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
            hits = []
            for c, start in enumerate(b["chunks"]):
                code = b["host"].get(c)
                if code is None:
                    continue
                for ins in md.disasm(code, start):
                    cnt = sum(rips.get(a, 0) for a in range(ins.address, ins.address + ins.size))
                    if cnt:
                        hits.append((cnt, ins.address, ins.mnemonic, ins.op_str))
            hits.sort(reverse=True)
            for cnt, addr, mn, op in hits[:host_lines]:
                print("      host %5d  %016x  %-6s %s" % (cnt, addr, mn, op))


if __name__ == "__main__":
    main()
