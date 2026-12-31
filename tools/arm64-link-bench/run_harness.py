"""Loads harness.o (an arm64 COFF object) into unicorn and runs the block
link routine it builds, for the BSP and for an AP. Usage: run_harness.py harness.o"""
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UcError
from unicorn.arm64_const import *

BASE = 0x10000000
EXT_BASE = 0x40000000
EXT_SIZE = 0x40000          # each undefined symbol's zeroed region
BIG = {'cpu_states': 0x1000000, 'codeblock': 0x4000000, 'codeblock_hash': 0x1000000}
STACK = 0x7f000000
STOP = 0x7e000000

obj = open(sys.argv[1], 'rb').read()
machine, nsec, _, symoff, nsym, opthdr, _ = struct.unpack_from('<HHIIIHH', obj, 0)
assert machine == 0xAA64, hex(machine)
strtab = symoff + nsym * 18


def cstr(off):
    end = obj.index(b'\0', off)
    return obj[off:end].decode()


def name8(raw):
    if raw[:4] == b'\0\0\0\0':
        return cstr(strtab + struct.unpack_from('<I', raw, 4)[0])
    return raw.rstrip(b'\0').decode()


secs = []
off = 20 + opthdr
for i in range(nsec):
    raw = obj[off:off + 40]
    nm = raw[:8]
    if nm[:1] == b'/':
        nm = cstr(strtab + int(nm[1:].rstrip(b'\0')))
    else:
        nm = nm.rstrip(b'\0').decode()
    vsize, vaddr, rsize, rptr, relptr, _, nrel, _, ch = struct.unpack_from('<IIIIIIHHI', raw, 8)
    if ch & 0x01000000 and nrel == 0xffff:
        nrel = struct.unpack_from('<I', obj, relptr)[0]
        relptr += 10
        nrel -= 1
    secs.append(dict(name=nm, size=rsize, rptr=rptr, relptr=relptr, nrel=nrel, ch=ch))
    off += 40

# Place the sections
addr = BASE
for s in secs:
    align = 1 << (((s['ch'] >> 20) & 0xf) - 1) if (s['ch'] >> 20) & 0xf else 16
    align = max(align, 16)
    addr = (addr + align - 1) & ~(align - 1)
    s['addr'] = addr
    addr += s['size']
img_end = (addr + 0xfff) & ~0xfff

mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
mu.mem_map(BASE, img_end - BASE)
for s in secs:
    if s['rptr'] and not (s['ch'] & 0x80):     # not uninitialized data
        mu.mem_write(s['addr'], obj[s['rptr']:s['rptr'] + s['size']])

# Symbols
syms = []
byname = {}
ext_next = EXT_BASE
i = 0
while i < nsym:
    raw = obj[symoff + i * 18: symoff + i * 18 + 18]
    nm = name8(raw[:8])
    value, secnum, typ, cls, naux = struct.unpack_from('<IhHBB', raw, 8)
    if secnum > 0:
        a = secs[secnum - 1]['addr'] + value
    elif secnum == 0:
        if nm in byname:
            a = byname[nm]
        else:
            size = max(BIG.get(nm, EXT_SIZE), (value + 0xfff) & ~0xfff)
            a = ext_next
            mu.mem_map(a, size)
            ext_next += size + 0x1000
    else:
        a = value
    syms.append(a)
    if cls in (2, 3) and secnum != -2:
        if nm not in byname or cls == 2:
            byname[nm] = a
    for _ in range(naux):
        syms.append(None)
    i += 1 + naux


def rd32(a):
    return struct.unpack('<I', mu.mem_read(a, 4))[0]


def wr32(a, v):
    mu.mem_write(a, struct.pack('<I', v & 0xffffffff))


def sx(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


for s in secs:
    for r in range(s['nrel']):
        va, si, typ = struct.unpack_from('<IIH', obj, s['relptr'] + r * 10)
        p = s['addr'] + va
        S = syms[si]
        ins = rd32(p)
        if typ == 0x0E:     # ADDR64
            a = struct.unpack('<Q', mu.mem_read(p, 8))[0]
            mu.mem_write(p, struct.pack('<Q', S + a))
        elif typ == 0x01:   # ADDR32
            wr32(p, S + ins)
        elif typ == 0x02:   # ADDR32NB
            wr32(p, S - BASE + ins)
        elif typ == 0x11:   # REL32
            wr32(p, S + ins - (p + 4))
        elif typ == 0x03:   # BRANCH26
            a = sx(ins & 0x3ffffff, 26) * 4
            d = (S + a - p) >> 2
            wr32(p, (ins & 0xfc000000) | (d & 0x3ffffff))
        elif typ == 0x0F:   # BRANCH19
            a = sx((ins >> 5) & 0x7ffff, 19) * 4
            d = (S + a - p) >> 2
            wr32(p, (ins & 0xff00001f) | ((d & 0x7ffff) << 5))
        elif typ == 0x10:   # BRANCH14
            a = sx((ins >> 5) & 0x3fff, 14) * 4
            d = (S + a - p) >> 2
            wr32(p, (ins & 0xfff8001f) | ((d & 0x3fff) << 5))
        elif typ == 0x04:   # PAGEBASE_REL21 (ADRP)
            a = sx(((ins >> 29) & 3) | (((ins >> 5) & 0x7ffff) << 2), 21)
            pg = ((S + a) >> 12) - (p >> 12)
            wr32(p, (ins & 0x9f00001f) | ((pg & 3) << 29) | (((pg >> 2) & 0x7ffff) << 5))
        elif typ == 0x06:   # PAGEOFFSET_12A
            a = (ins >> 10) & 0xfff
            wr32(p, (ins & ~(0xfff << 10)) | (((S + a) & 0xfff) << 10))
        elif typ == 0x07:   # PAGEOFFSET_12L
            size = ins >> 30
            if (ins & 0x04800000) == 0x04800000:
                size += 4
            a = ((ins >> 10) & 0xfff) << size
            wr32(p, (ins & ~(0xfff << 10)) | ((((S + a) & 0xfff) >> size) << 10))
        elif typ in (0x08, 0x09, 0x0A, 0x0B, 0x0D, 0x0C):
            pass            # section-relative/TLS/token: not used by the code run here
        else:
            raise SystemExit('relocation type %x' % typ)

mu.mem_map(STACK - 0x100000, 0x100000)
mu.mem_map(STOP, 0x1000)
mu.mem_map(0x7d000000, 0x10000)   # x18: a stand-in TEB


def call(name, *args):
    for n, v in enumerate(args):
        mu.reg_write(UC_ARM64_REG_X0 + n, v & 0xffffffffffffffff)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
    mu.reg_write(UC_ARM64_REG_LR, STOP)
    mu.reg_write(UC_ARM64_REG_X18, 0x7d000000)
    try:
        mu.emu_start(byname[name], STOP)
    except UcError as e:
        pc = mu.reg_read(UC_ARM64_REG_PC)
        fp = struct.unpack('<Q', mu.mem_read(byname['h_fatal'], 8))[0]
        msg = ''
        if fp:
            msg = bytes(mu.mem_read(fp, 120)).split(b'\0')[0].decode(errors='replace')
        raise SystemExit('%s: %s at pc %x %s' % (name, e, pc, msg))
    return mu.reg_read(UC_ARM64_REG_X0)


def q(name):
    return struct.unpack('<Q', mu.mem_read(byname[name], 8))[0]


call('h_build')
rout, rout_one, hit, miss = q('h_rout'), q('h_rout_one'), q('h_hit'), q('h_miss')
cpu_states, state_size = q('h_cpu_states'), q('h_state_size')

if '-d' in sys.argv:
    from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    for name, r in (('one processor', rout_one), ('several', rout)):
        print('--- link routine, %s' % name)
        for i in md.disasm(bytes(mu.mem_read(r, 1000)), r):
            print('%x: %s %s' % (i.address, i.mnemonic, i.op_str))
            if i.mnemonic == 'br':
                break

OUT = '<QQQQIIIIIIII'


def run(ap, t, target, irr, one=False, st=0, mutating=0, moved=0):
    slot = call('h_setup', ap, t, target, irr, st, mutating, moved)
    ended = []

    def hook(uc, address, size, user):
        if address in (hit, miss):
            ended.append('hit' if address == hit else 'miss')
            uc.emu_stop()
    h = mu.hook_add(UC_HOOK_CODE, hook)
    mu.reg_write(UC_ARM64_REG_X0, slot)
    mu.reg_write(UC_ARM64_REG_X29, cpu_states + st * state_size)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
    mu.emu_start(rout_one if one else rout, STOP, count=2000)
    mu.hook_del(h)
    call('h_result')
    vals = struct.unpack(OUT, mu.mem_read(byname['h_out'], struct.calcsize(OUT)))
    keys = 'tsc timer_target own_tsc tsc_old cycles_old oldcs oldcpl fetch halted used runs_left slot0'.split()
    return (ended[0] if ended else 'none'), dict(zip(keys, vals))


fails = 0


def check(label, got, want, **fields):
    global fails
    res, v = got
    ok = res == want and all(v[k] == x for k, x in fields.items())
    if not ok:
        fails += 1
    print('%-58s %-4s %s' % (label, res, 'ok' if ok else 'FAIL %s' % {k: v[k] for k in fields}))


# The BSP: its TSC is tsc, its target timer_target
check('BSP, all checks pass: hit, stores', run(0, 5000, 6000, -1), 'hit', tsc=5010, tsc_old=5010, cycles_old=990,
      oldcs=0x1000, oldcpl=0, fetch=0, halted=0, used=1, runs_left=4)
check('BSP, timer due within the block: miss', run(0, 5000, 5010, -1), 'miss', tsc=5000)
check('BSP, timer just past the block: hit', run(0, 5000, 5011, -1), 'hit', tsc=5010)
# An AP in its turn: own TSC and target, tsc untouched
check('AP, all checks pass: own TSC moves, tsc does not', run(1, 90000, 1 << 62, -1), 'hit', own_tsc=90010, tsc=5000,
      tsc_old=90010, cycles_old=990)
check('AP, own TSC past the machine target (6000): hit', run(1, 90000, 1 << 62, -1), 'hit', timer_target=6000)
check('AP, own target due: miss', run(1, 90000, 90005, -1), 'miss', own_tsc=90000)
# Interrupts: the running processor's IRR bit only
check('BSP, its IRR bit set: miss', run(0, 5000, 6000, 1), 'miss')
check('BSP, only the AP\'s IRR bit set: hit', run(0, 5000, 6000, 2), 'hit')
check('AP, its IRR bit set: miss', run(1, 90000, 1 << 62, 2), 'miss')
check('AP, only the BSP\'s IRR bit set: hit', run(1, 90000, 1 << 62, 1), 'hit')
check('AP, no IRR bit set: hit', run(1, 90000, 1 << 62, 0), 'hit')
# An AP whose TSC equals the machine's (as at the start of its turn): the
# machine's tsc must not move, and the AP's own IRR bit decides
check('AP, own TSC = tsc: own moves, tsc stays', run(1, 5000, 1 << 62, 0), 'hit', own_tsc=5010, tsc=5000)
check('AP, own TSC = tsc, its IRR bit set: miss', run(1, 5000, 1 << 62, 2), 'miss', tsc=5000)
check('AP, own TSC = tsc, machine timer due: hit (not its timer)', run(1, 5000, 1 << 62, -1), 'hit', tsc=5000, timer_target=6000)
# The one-processor routine: tsc and timer_target themselves
check('one CPU, all checks pass: hit, stores', run(0, 5000, 6000, -1, one=True), 'hit', tsc=5010, tsc_old=5010,
      cycles_old=990, oldcs=0x1000, oldcpl=0, fetch=0, halted=0, used=1, runs_left=4)
check('one CPU, timer due within the block: miss', run(0, 5000, 5010, -1, one=True), 'miss', tsc=5000)
check('one CPU, its IRR bit set: miss', run(0, 5000, 6000, 1, one=True), 'miss')
check('one CPU, codegen_mutating ignored: hit', run(0, 5000, 6000, -1, one=True, mutating=1), 'hit')
# Several processors: a holder of the code lock stops the chain
check('BSP, codegen_mutating set: miss', run(0, 5000, 6000, -1, mutating=1), 'miss', tsc=5000)
# An AP on a thread of its own: X29 = &cpu_states[1], cpu_states[0] untouched
check('AP on its thread: hit, own state only', run(1, 90000, 1 << 62, -1, st=1), 'hit', own_tsc=90010, tsc=5000,
      tsc_old=90010, cycles_old=990, oldcs=0x1000, fetch=0, halted=0, slot0=0)
check('AP on its thread, own target due: miss', run(1, 90000, 90005, -1, st=1), 'miss', own_tsc=90000, slot0=0)
check('AP on its thread, its IRR bit set: miss', run(1, 90000, 1 << 62, 2, st=1), 'miss', slot0=0)
check('AP on its thread, only the BSP\'s IRR bit: hit', run(1, 90000, 1 << 62, 1, st=1), 'hit', slot0=0)
check('AP on its thread, codegen_mutating set: miss', run(1, 90000, 1 << 62, -1, st=1, mutating=1), 'miss', slot0=0)
# The TSC moved within the block (RDTSC, a device read): its cycles counted once
for one in (False, True):
    n = 'one CPU' if one else 'BSP'
    check('%s, 4 of 10 cycles counted already: hit' % n, run(0, 5004, 6000, -1, one=one, moved=4), 'hit', tsc=5010,
          tsc_old=5010, cycles_old=990)
    check('%s, 4 counted, timer due at the end: miss' % n, run(0, 5004, 5010, -1, one=one, moved=4), 'miss', tsc=5004)
    check('%s, all 10 counted: miss' % n, run(0, 5010, 6000, -1, one=one, moved=10), 'miss', tsc=5010)
    check('%s, 12 counted: miss' % n, run(0, 5012, 6000, -1, one=one, moved=12), 'miss', tsc=5012)
check('AP on its thread, 4 counted: hit, own TSC only', run(1, 90004, 1 << 62, -1, st=1, moved=4), 'hit', own_tsc=90010,
      tsc=5000, tsc_old=90010, slot0=0)
# A block's prologue: from its start X29 = X0 - 128; from the link entry X29
# stays (X0 is the exit's slot there; 2026-12-11, the macOS segfault)
call('h_prologue')
pro, pro_entry, pro_end = q('h_pro'), q('h_pro_entry'), q('h_pro_end')


def run_prologue(start, x0, x29):
    def hook(uc, address, size, user):
        if address == pro_end:
            uc.emu_stop()
    h = mu.hook_add(UC_HOOK_CODE, hook)
    mu.reg_write(UC_ARM64_REG_X0, x0)
    mu.reg_write(UC_ARM64_REG_X29, x29)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
    mu.emu_start(start, STOP, count=100)
    mu.hook_del(h)
    return mu.reg_read(UC_ARM64_REG_X29)


def check_x29(label, got, want):
    global fails
    ok = got == want
    if not ok:
        fails += 1
    print('%-58s %-4s %s' % (label, '', 'ok' if ok else 'FAIL X29 %x, want %x' % (got, want)))


st1 = cpu_states + state_size
check_x29('prologue from the start: X29 = X0 - 128', run_prologue(pro, st1 + 128, 0x1111), st1)
check_x29('prologue from the link entry: X29 kept', run_prologue(pro_entry, 0xdead0000, st1), st1)
print('FAILED %d' % fails if fails else 'all passed')
sys.exit(1 if fails else 0)
