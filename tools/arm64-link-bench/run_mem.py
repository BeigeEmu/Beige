"""Runs the arm64 load and store routines that mem_harness.c builds, the plain
build and the one in x86's order (mem_tso.h), in unicorn (an arm64 "max" CPU,
for LDAPR). Usage: run_mem.py mem_harness.o [-d]"""
import os
import random
import struct
import sys
from fractions import Fraction
from math import isqrt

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

    # The accesses made in the block: hit, tracked page, no entry, misaligned, abort
    KINDS = [('byte', 1), ('byte high', 1), ('word', 2), ('long', 4), ('quad', 8), ('single', 4), ('double', 8)]
    SLOW = 0x8877665544332211
    REG_START = 0xa1a2a3a4b1b2b3b4

    def single_bits(v):
        return struct.unpack('<Q', struct.pack('<d', struct.unpack('<f', struct.pack('<I', v))[0]))[0]

    def merged(kind, data):
        """The destination register after a load of data"""
        if kind == 0:
            return (REG_START & 0xffffff00) | data
        if kind == 1:
            return (REG_START & 0xffff00ff) | (data << 8)
        if kind == 2:
            return (REG_START & 0xffff0000) | data
        return single_bits(data) if kind == 5 else data

    def run_inl(addr, reg, fp):
        aborted = []

        def hook(uc, address, size, user):
            if address == q('h_inl_abort'):
                aborted.append(1)
                uc.emu_stop()
        h = mu.hook_add(UC_HOOK_CODE, hook)
        mu.reg_write(UC_ARM64_REG_X0, addr)
        mu.reg_write(UC_ARM64_REG_X29, q('h_cpu_states'))
        mu.reg_write(UC_ARM64_REG_X18, 0x7d000000)
        mu.reg_write(UC_ARM64_REG_X19, reg if not fp else 0)
        mu.reg_write(UC_ARM64_REG_Q8, reg if fp else 0)
        mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
        mu.reg_write(UC_ARM64_REG_LR, STOP)
        try:
            mu.emu_start(q('h_inl'), STOP, count=4000)
        except UcError as e:
            raise SystemExit('inline access: %s at pc %x' % (e, mu.reg_read(UC_ARM64_REG_PC)))
        mu.hook_del(h)
        if not aborted and mu.reg_read(UC_ARM64_REG_PC) != STOP:
            raise SystemExit('inline access did not return')
        return aborted, (mu.reg_read(UC_ARM64_REG_Q8) if fp else mu.reg_read(UC_ARM64_REG_X19)) & 0xffffffffffffffff

    def slow():
        return (rd32(byname['h_slow_addr']), rd32(byname['h_slow_size']), q('h_slow_data'))

    def setup():
        call('h_mem_setup')
        mu.mem_write(byname['h_slow_addr'], bytes(4))
        mu.mem_write(byname['h_slow_size'], bytes(4))
        mu.mem_write(byname['h_slow_data'], bytes(8))

    for o in range(2):
        for kind, (kname, size) in enumerate(KINDS):
            fp = kind >= 4
            mask = (1 << (8 * size)) - 1
            tag = 'inline %s %s' % ('ordered ' + acq if o else 'plain', kname)
            # Loads
            call('h_inl_build', o, 0, kind, 0)
            fast = [i.mnemonic for i in disasm(q('h_inl'), q('h_inl_fast'))]
            check('%s load: %s' % (tag, fast), sum(m.startswith(acq) for m in fast) == o
                  and (o or not any(m.startswith(('ldapr', 'ldar')) for m in fast)))
            keep = 0xffffffff if not fp else 0xffffffffffffffff
            setup()
            ab, r = run_inl(0x5048, REG_START, fp)
            check('%s load hit %x' % (tag, r), not ab and slow()[1] == 0
                  and r & keep == merged(kind, le(ram(0)[0x48:0x48 + size])))
            setup()
            ab, r = run_inl(0x7048, REG_START, fp)
            check('%s load, no entry %x' % (tag, r), not ab and slow()[:2] == (0x7048, size)
                  and r & keep == merged(kind, SLOW & mask))
            setup()
            call('h_set_abrt', 1)
            ab, r = run_inl(0x7048, REG_START, fp)
            check('%s load, abort' % tag, bool(ab))
            if size > 1:
                for a in (0x5049, 0x7049):
                    setup()
                    ab, r = run_inl(a, REG_START, fp)
                    check('%s load misaligned %x: %x' % (tag, a, r), not ab and slow()[:2] == (a, size)
                          and r & keep == merged(kind, SLOW & mask))
            # Stores, from a register and (integers) an immediate
            for imm in ((0,) if kind == 1 or fp else (0, 0x12345678 & mask)):
                call('h_inl_build', o, 1, kind, imm)
                fast = [i.mnemonic for i in disasm(q('h_inl'), q('h_inl_fast'))]
                check('%s store: %s' % (tag, fast), sum(m.startswith('stlr') for m in fast) == o)
                reg = single_bits(0x3fc00000) if kind == 5 else REG_START
                data = imm or (0x3fc00000 if kind == 5 else ((reg >> 8) & 0xff if kind == 1 else reg & mask))
                setup()
                exp = bytearray(ram(0))
                exp[0x48:0x48 + size] = data.to_bytes(size, 'little')
                ab, _ = run_inl(0x5048, reg, fp)
                check('%s store hit' % tag, not ab and slow()[1] == 0 and ram(0) == bytes(exp))
                setup()
                exp = bytearray(ram(1))
                exp[0x48:0x48 + size] = data.to_bytes(size, 'little')
                ab, _ = run_inl(0x6048, reg, fp)
                if fp:      # the routines take these to C
                    check('%s store tracked (C)' % tag, not ab and slow() == (0x6048, size | 0x100, data))
                else:
                    check('%s store tracked' % tag, not ab and slow()[1] == 0 and ram(1) == bytes(exp)
                          and call('h_dirty_mask_p') == 2)
                setup()
                ab, _ = run_inl(0x7048, reg, fp)
                check('%s store, no entry %x' % (tag, slow()[2]), not ab and slow() == (0x7048, size | 0x100, data))
                setup()
                call('h_set_abrt', 1)
                ab, _ = run_inl(0x7048, reg, fp)
                check('%s store, abort' % tag, bool(ab))
                if size > 1:
                    for a in (0x5049, 0x7049):
                        setup()
                        ab, _ = run_inl(a, reg, fp)
                        check('%s store misaligned %x' % (tag, a), not ab and slow() == (a, size | 0x100, data))

# The VGA window (plain routines only: with processors at the same time there is
# none), and what it does not take
for kind in range(3):
    for wide in (0, 1):
        for n, (size, val) in enumerate(((1, 0xab), (2, 0xbeef), (4, 0xdeadbeef))):
            for off in (0, 0x104, 0x3f8):
                base = 0x100 + (2 if kind == 2 else 0)
                call('h_mem_setup')
                call('h_vga_setup', kind, wide, base)
                mu.mem_write(byname['h_slow_size'], bytes(4))
                _, r1, _ = run(routs[0][8 + n], 0xa0000 + off, val)
                exp = bytearray(8192)
                for i in range(size):
                    o = off + i
                    at = base + (o if kind == 0 else ((o & ~3) << 2) + ((o >> 12) & 12) + (o & 3) if kind == 1 else o << 2)
                    exp[at] = (val >> (8 * i)) & 0xff
                first = base + (off if kind == 0 else (off & ~3) * 4 + (off & 3) if kind == 1 else off * 4)
                marks = bytes(mu.mem_read(byname['h_marks'], 512))
                want = bytearray(512)
                if wide:
                    want[(first >> 8) * 8:(first >> 8) * 8 + 8] = (0x1122334455667788).to_bytes(8, 'little')
                else:
                    want[first >> 12] = 0x5a
                check('vga window kind %d wide %d size %d at %x' % (kind, wide, size, off),
                      ram(0) + ram(1) == bytes(exp) and marks == bytes(want) and (r1 & 0xff) == 0
                      and rd32(byname['h_slow_size']) == 0 and call('h_cycles') == 1000 - (3, 5, 9)[n])
            for o, addr in ((0, 0x9fffc), (0, 0xb0000), (1, 0xa0000)):
                call('h_mem_setup')
                call('h_vga_setup', kind, wide, 0)
                run(routs[o][8 + n], addr, val)
                check('vga window not taken %d %x' % (o, addr), rd32(byname['h_slow_size']) == size | 0x100
                      and rd32(byname['h_slow_addr']) == addr and ram(0) == bytes(4096) and call('h_cycles') == 1000)

# The limit tests left to the slow path, before each routine
for o in range(2):
    for c in range(12):
        size = (1, 2, 4, 8, 4, 8)[c % 6]
        for k in range(3):
            rout = struct.unpack('<Q', mu.mem_read(byname['h_late'] + ((o * 12 + c) * 3 + k) * 8, 8))[0]
            low = 0x8000 if k else 0x7008
            for addr in (0, low - 8, low, 0xf000):
                call('h_mem_setup')
                call('h_limits', 0x7008, 0x8000)
                mu.mem_write(byname['h_slow_size'], bytes(4))
                _, r1, _ = run(rout, addr, 0x5a)
                bad = addr < low
                f = struct.unpack('<ii', mu.mem_read(byname['h_faults'], 8))
                check('late %d routine %d kind %d at %x: faults %s' % (o, c, k, addr, f),
                      f == ((int(bad and k == 0)), int(bad and k != 0)) and bool(r1 & 0xff) == bad
                      and rd32(byname['h_slow_size']) & 0xff == (0 if bad else size))

# Compiled softfloat x87's uops, built with processor 0 running and run on each
# processor: they reach that one's fpu_state, and a global wherever it runs
REGS = bytes((i * 7 + 3) & 0xff for i in range(128))
W19 = 0xb1b2b3b4
D8 = 0x1122334455667788


def run_ptr(cpu, a, b):
    mu.reg_write(UC_ARM64_REG_X29, call('h_ptr_state', cpu))
    mu.reg_write(UC_ARM64_REG_X19, W19)
    mu.reg_write(UC_ARM64_REG_Q8, D8)
    mu.reg_write(UC_ARM64_REG_X20, a)
    mu.reg_write(UC_ARM64_REG_X21, b)
    mu.reg_write(UC_ARM64_REG_LR, STOP)
    mu.emu_start(q('h_inl'), STOP, count=100)
    return mu.reg_read(UC_ARM64_REG_X19) & 0xffffffffffffffff, mu.reg_read(UC_ARM64_REG_Q8)


OPS = ['LOAD_PTR_IDX', 'STORE_PTR_IDX', 'STORE_PTR_REG', 'SWAP_PTR_IDX16']
for op, oname in enumerate(OPS):
    for size in ((16,) if op == 3 else (1, 2, 4, 8)):
        for far in (0, 1):
            for cpu in (0, 1):
                here_p = byname['h_ptr_global'] if far else call('h_ptr_fpu', cpu)
                other = call('h_ptr_fpu', 1 - cpu)
                mu.mem_write(here_p, REGS)
                mu.mem_write(other, bytes(128))
                call('h_ptr_build', op, size, far)
                r, v = run_ptr(cpu, 0x30, 0x50)
                exp = bytearray(REGS)
                ok = True
                if op == 0:
                    got = v if size == 8 else r
                    ok = got == le(REGS[0x30:0x30 + size])
                elif op == 3:
                    exp[0x30:0x40], exp[0x50:0x60] = REGS[0x50:0x60], REGS[0x30:0x40]
                else:
                    at = 0x30 if op == 1 else 0
                    val = D8 if size == 8 else W19
                    exp[at:at + size] = (val & ((1 << (8 * size)) - 1)).to_bytes(size, 'little')
                check('%s %d bytes, %s, processor %d' % (oname, size, 'global' if far else 'fpu_state', cpu),
                      ok and bytes(mu.mem_read(here_p, 128)) == bytes(exp) and bytes(mu.mem_read(other, 128)) == bytes(128))

# The x87 arithmetic under RC other than nearest, against exact arithmetic here
def rounded(x, bits, rc):
    """The Fraction x at bits of significand, by the x87 RC (0 nearest even, 1 down, 2 up, 3 chop)"""
    if x == 0:
        return x
    a = abs(x)
    e = a.numerator.bit_length() - a.denominator.bit_length() - bits
    while a / Fraction(2) ** e >= 1 << bits:
        e += 1
    while a / Fraction(2) ** e < 1 << (bits - 1):
        e -= 1
    n, rest = divmod(a / Fraction(2) ** e, 1)
    up = (rest > Fraction(1, 2) or (rest == Fraction(1, 2) and n & 1)) if rc == 0 else \
        rest != 0 and rc == (1 if x < 0 else 2)
    return (n + up) * Fraction(2) ** e * (-1 if x < 0 else 1)


def root(x, rc):
    """The square root of the Fraction x at 53 bits by RC: with far more bits and a sticky one"""
    s = 2 * ((x.denominator.bit_length() + 1) // 2 + 90)
    n = x * Fraction(2) ** s
    r = isqrt(int(n))
    sticky = r * r != n
    return rounded((Fraction(r) + (Fraction(1, 2) if sticky else 0)) / Fraction(2) ** (s // 2), 53, rc)


rnd = random.Random(1)
VALUES = [(1.0, 2.0 ** -60), (1.0, -2.0 ** -60), (-1.0, 2.0 ** -60), (1.0, 3.0), (0.1, 0.2), (1.0 + 2.0 ** -24, 1.0)]
VALUES += [(rnd.uniform(-1, 1) * 2.0 ** rnd.randint(-20, 20), rnd.uniform(-1, 1) * 2.0 ** rnd.randint(-20, 20)) for _ in range(40)]
for op, oname in enumerate(['FADD', 'FSUB', 'FMUL', 'FSQRT', 'FROUND_S', 'FST m32']):
    for pc24 in ((0, 1) if op < 4 else (1,)):
        call('h_x87_rc_build', op, pc24, 1)
        fast = [i.mnemonic for i in disasm(q('h_inl'), q('h_inl_fast'))]
        check('%s pc24 %d: one switch and back %s' % (oname, pc24, fast), sum(m == 'msr' for m in fast) == 2)
        for rc in range(4):
            bad = 0
            for a, b in VALUES:
                if op == 3:
                    a = abs(a)
                call('h_mem_setup')
                call('h_set_rc', rc)
                fa, fb = Fraction(a), Fraction(b)
                if op == 3:
                    want = root(fa, rc)
                elif op < 3:
                    want = rounded([fa + fb, fa - fb, fa * fb][op], 53, rc)
                else:
                    want = fa
                if pc24:
                    want = rounded(want, 24, rc)
                mu.reg_write(UC_ARM64_REG_X29, q('h_cpu_states'))
                mu.reg_write(UC_ARM64_REG_X18, 0x7d000000)
                mu.reg_write(UC_ARM64_REG_X19, 0x5000)
                mu.reg_write(UC_ARM64_REG_X20, 0x48)
                mu.reg_write(UC_ARM64_REG_Q8, le(struct.pack('<d', a)))
                mu.reg_write(UC_ARM64_REG_Q9, le(struct.pack('<d', b)))
                mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
                mu.reg_write(UC_ARM64_REG_LR, STOP)
                mu.reg_write(UC_ARM64_REG_FPCR, 0)
                mu.emu_start(q('h_inl'), STOP, count=1000)
                if op == 5:
                    got = struct.unpack('<f', ram(0)[0x48:0x4c])[0]
                else:
                    got = struct.unpack('<d', struct.pack('<Q', mu.reg_read(UC_ARM64_REG_Q8) & ((1 << 64) - 1)))[0]
                bad += Fraction(got) != want or mu.reg_read(UC_ARM64_REG_FPCR) != 0 or mu.reg_read(UC_ARM64_REG_PC) != STOP
            check('%s pc24 %d rc %d: %d wrong of %d' % (oname, pc24, rc, bad, len(VALUES)), bad == 0)

print('%d passed, %d failed' % (passes, fails))
sys.exit(1 if fails else 0)
