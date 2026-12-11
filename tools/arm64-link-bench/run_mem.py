"""Runs the arm64 load and store routines that mem_harness.c builds, the plain
build and the one in x86's order (mem_tso.h), in unicorn (an arm64 "max" CPU,
for LDAPR). Usage: run_mem.py mem_harness.o [-d]"""
import os
import struct
import sys

# The link bench's COFF loader, up to its first call
here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, 'run_harness.py')).read().split("\ncall('h_build')")[0]
src = src.replace("mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)\n",
                  "mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)\nmu.ctl_set_cpu_model(UC_CPU_ARM64_MAX)\n")
exec(compile(src, 'run_harness.py', 'exec'))

from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
NAMES = ['load_byte', 'load_word', 'load_long', 'load_word_ea', 'load_long_ea', 'load_quad', 'load_single',
         'load_double', 'store_byte', 'store_word', 'store_long', 'store_quad', 'store_single', 'store_double']
fails = 0
passes = 0


def check(what, ok):
    global fails, passes
    if ok:
        passes += 1
    else:
        fails += 1
        print('FAIL', what)


def ram(i):
    return bytes(mu.mem_read(q('h_ram_p') + i * 4096, 4096))


def run(rout, x0, x1=0, v0=0):
    cpu_states = q('h_cpu_states')
    mu.reg_write(UC_ARM64_REG_X0, x0)
    mu.reg_write(UC_ARM64_REG_X1, x1)
    mu.reg_write(UC_ARM64_REG_X29, cpu_states)
    mu.reg_write(UC_ARM64_REG_Q0, v0)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
    mu.reg_write(UC_ARM64_REG_LR, STOP)
    try:
        mu.emu_start(rout, STOP, count=2000)
    except UcError as e:
        raise SystemExit('routine %x: %s at pc %x' % (rout, e, mu.reg_read(UC_ARM64_REG_PC)))
    if mu.reg_read(UC_ARM64_REG_PC) != STOP:
        raise SystemExit('routine %x did not return' % rout)
    return (mu.reg_read(UC_ARM64_REG_X0), mu.reg_read(UC_ARM64_REG_X1), mu.reg_read(UC_ARM64_REG_Q0))


def disasm(start, end):
    return list(md.disasm(bytes(mu.mem_read(start, end - start)), start))


def le(b):
    return int.from_bytes(b, 'little')


for rcpc in (1, 0):
    mu.mem_write(byname['codegen_arm64_rcpc'], struct.pack('<i', rcpc))
    call('h_mem_build')
    routs = [[struct.unpack('<Q', mu.mem_read(byname['h_mem_rout'] + (o * 14 + n) * 8, 8))[0]
              for n in range(14)] for o in range(2)]
    reps = [struct.unpack('<Q', mu.mem_read(byname['h_mem_rep'] + o * 8, 8))[0] for o in range(2)]
    ends = [struct.unpack('<Q', mu.mem_read(byname['h_mem_end'] + o * 8, 8))[0] for o in range(2)]
    acq = 'ldapr' if rcpc else 'ldar'
    for o in range(2):
        tag = '%s %s' % ('ordered' if o else 'plain', acq if o else '')
        # Loads through the table (guest page 5 = h_ram[0])
        for n, addr, size in ((0, 0x5003, 1), (1, 0x5002, 2), (2, 0x5004, 4), (3, 0x5003, 2), (4, 0x5005, 4),
                              (3, 0x5006, 2), (4, 0x5008, 4)):
            call('h_mem_setup')
            r0, r1, _ = run(routs[o][n], addr)
            want = le(ram(0)[addr - 0x5000:addr - 0x5000 + size])
            check('%s %s %x: %x, want %x' % (tag, NAMES[n], addr, r0 & ((1 << (8 * size)) - 1), want),
                  (r0 & ((1 << (8 * size)) - 1)) == want and (r1 & 0xff) == 0)
        for n, addr, size in ((5, 0x5008, 8), (6, 0x500c, 4), (7, 0x5010, 8)):
            call('h_mem_setup')
            _, r1, v = run(routs[o][n], addr)
            want = le(ram(0)[addr - 0x5000:addr - 0x5000 + size])
            check('%s %s %x' % (tag, NAMES[n], addr), (v & ((1 << (8 * size)) - 1)) == want and (r1 & 0xff) == 0)
        # Stores through the table
        for n, addr, size, val in ((8, 0x5003, 1, 0xab), (9, 0x5002, 2, 0xbeef), (10, 0x5004, 4, 0xdeadbeef)):
            call('h_mem_setup')
            before = ram(0)
            _, r1, _ = run(routs[o][n], addr, val)
            after = ram(0)
            exp = bytearray(before)
            exp[addr - 0x5000:addr - 0x5000 + size] = val.to_bytes(size, 'little')
            check('%s %s %x' % (tag, NAMES[n], addr), after == bytes(exp) and (r1 & 0xff) == 0)
        for n, addr, size, val in ((11, 0x5008, 8, 0x1122334455667788), (12, 0x500c, 4, 0x3f800000),
                                   (13, 0x5010, 8, 0x400921fb54442d18)):
            call('h_mem_setup')
            before = ram(0)
            _, r1, _ = run(routs[o][n], addr, 0, val)
            after = ram(0)
            exp = bytearray(before)
            exp[addr - 0x5000:addr - 0x5000 + size] = val.to_bytes(size, 'little')
            check('%s %s %x' % (tag, NAMES[n], addr), after == bytes(exp) and (r1 & 0xff) == 0)
        # Stores to the tracked RAM page (guest page 6 = h_ram[1]): data, dirty bits
        for n, addr, size, val, chunk, bits in ((8, 0x6003, 1, 0x99, 0, 0x8), (9, 0x6042, 2, 0x1234, 1, 0xc),
                                                (10, 0x6084, 4, 0xcafef00d, 2, 0xf0)):
            call('h_mem_setup')
            before = ram(1)
            _, r1, _ = run(routs[o][n], addr, val)
            after = ram(1)
            exp = bytearray(before)
            exp[addr - 0x6000:addr - 0x6000 + size] = val.to_bytes(size, 'little')
            dm = call('h_dirty_mask_p')
            bdm = call('h_bdm_word', chunk)
            check('%s tracked %s %x: dirty %x byte %x' % (tag, NAMES[n], addr, dm, bdm),
                  after == bytes(exp) and (r1 & 0xff) == 0 and dm == (1 << chunk) and bdm == bits)
        # The same data again: nothing stored, nothing dirty
        call('h_mem_setup')
        same = le(ram(1)[4:8])
        _, r1, _ = run(routs[o][10], 0x6004, same)
        check('%s tracked unchanged' % tag, call('h_dirty_mask_p') == 0 and (r1 & 0xff) == 0)
        # The instructions: ordered loads acquire, stores release, REP between barriers
        starts = sorted(routs[o]) + [reps[o]]
        insns = {}
        for n in range(14):
            end = starts[starts.index(routs[o][n]) + 1]
            insns[n] = [i.mnemonic for i in disasm(routs[o][n], end)]
        flat = sum(insns.values(), [])
        acquires = sum(1 for m in flat if m.startswith(acq))
        releases = sum(1 for m in flat if m.startswith('stlr'))
        dmbld = sum(1 for m in flat if m == 'dmb')
        rep_dmb = sum(1 for i in disasm(reps[o], ends[o]) if i.mnemonic == 'dmb')
        if o:
            check('%s: %d acquires (8), %d releases (9), %d dmb (2), REP %d dmb (2)' % (tag, acquires, releases, dmbld, rep_dmb),
                  acquires == 8 and releases == 9 and dmbld == 2 and rep_dmb == 2)
        else:
            check('plain: no acquire, release or dmb', acquires == 0 and releases == 0 and dmbld == 0 and rep_dmb == 0
                  and not any(m.startswith('ldapr') or m.startswith('ldar') for m in flat))
        if '-d' in sys.argv and o:
            for n in (0, 4, 5, 8, 12):
                print('--- %s %s' % (tag, NAMES[n]))
                end = starts[starts.index(routs[o][n]) + 1]
                for i in disasm(routs[o][n], end):
                    print('%x: %s %s' % (i.address, i.mnemonic, i.op_str))

print('%d passed, %d failed' % (passes, fails))
sys.exit(1 if fails else 0)
