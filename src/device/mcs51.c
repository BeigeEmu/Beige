/*
 * Beige  A fork of 86Box with extra features.
 *
 *        An MCS-51 (8051) core; see mcs51.h. Written for the ALR 6X6's
 *        front panel (an 80C552), checked against that firmware first
 *        in a Python model of the same instruction set.
 *
 *        Released under the GNU General Public License version 2 or
 *        later.  See COPYING for more information.
 */
#include <stdint.h>
#include <string.h>
#include <beige/mcs51.h>

#define PSW_CY 0x80
#define PSW_AC 0x40
#define PSW_OV 0x04
#define PSW_P  0x01

static inline uint8_t
code_byte(mcs51_t *c, uint16_t a)
{
    return c->code[a & c->code_mask];
}

static inline int
rbank(mcs51_t *c)
{
    return c->sfr[MCS51_SFR_PSW] & 0x18;
}

static inline uint8_t
sfr_get(mcs51_t *c, uint8_t a)
{
    uint8_t v = c->sfr[a];

    if (c->sfr_read)
        v = c->sfr_read(c->priv, a, v);
    return v;
}

static inline void
sfr_set(mcs51_t *c, uint8_t a, uint8_t v)
{
    c->sfr[a] = v;
    if (c->sfr_write)
        c->sfr_write(c->priv, a, v);
}

/* Direct addressing: 00h-7Fh internal RAM, 80h-FFh the SFRs. */
static inline uint8_t
dget(mcs51_t *c, uint8_t a)
{
    return (a < 0x80) ? c->iram[a] : sfr_get(c, a);
}

static inline void
dset(mcs51_t *c, uint8_t a, uint8_t v)
{
    if (a < 0x80)
        c->iram[a] = v;
    else
        sfr_set(c, a, v);
}

/* The latch for read-modify-write instructions on ports: what was written. */
static inline uint8_t
dget_rmw(mcs51_t *c, uint8_t a)
{
    if ((a >= 0x80) && ((a & 0x0f) == 0) && (a <= 0xb0))
        return c->sfr[a]; /* P0-P3 latches */
    return dget(c, a);
}

static inline uint8_t
reg(mcs51_t *c, int n)
{
    return c->iram[rbank(c) + n];
}

static inline void
reg_set(mcs51_t *c, int n, uint8_t v)
{
    c->iram[rbank(c) + n] = v;
}

static inline uint8_t
acc(mcs51_t *c)
{
    return c->sfr[MCS51_SFR_ACC];
}

static inline void
acc_set(mcs51_t *c, uint8_t v)
{
    c->sfr[MCS51_SFR_ACC] = v;
}

static inline int
cy(mcs51_t *c)
{
    return !!(c->sfr[MCS51_SFR_PSW] & PSW_CY);
}

static inline void
cy_set(mcs51_t *c, int v)
{
    c->sfr[MCS51_SFR_PSW] = (c->sfr[MCS51_SFR_PSW] & ~PSW_CY) | (v ? PSW_CY : 0);
}

static void
bit_addr(uint8_t b, uint8_t *a, int *n)
{
    if (b < 0x80) {
        *a = 0x20 + (b >> 3);
        *n = b & 7;
    } else {
        *a = b & 0xf8;
        *n = b & 7;
    }
}

static int
bit_get(mcs51_t *c, uint8_t b)
{
    uint8_t a;
    int     n;

    bit_addr(b, &a, &n);
    return (dget(c, a) >> n) & 1;
}

static void
bit_set(mcs51_t *c, uint8_t b, int v)
{
    uint8_t a;
    int     n;
    uint8_t x;

    bit_addr(b, &a, &n);
    x = dget_rmw(c, a);
    x = v ? (x | (1 << n)) : (x & ~(1 << n));
    dset(c, a, x);
}

static void
push(mcs51_t *c, uint8_t v)
{
    c->sfr[MCS51_SFR_SP]++;
    c->iram[c->sfr[MCS51_SFR_SP]] = v;
}

static uint8_t
pop(mcs51_t *c)
{
    uint8_t v = c->iram[c->sfr[MCS51_SFR_SP]];

    c->sfr[MCS51_SFR_SP]--;
    return v;
}

static void
do_add(mcs51_t *c, uint8_t v, int carry)
{
    uint8_t  a  = acc(c);
    unsigned r  = a + v + carry;
    int      ac = ((a & 0x0f) + (v & 0x0f) + carry) > 0x0f;
    int      ov = (((a ^ r) & (v ^ r)) & 0x80) != 0;
    uint8_t  p  = c->sfr[MCS51_SFR_PSW] & ~(PSW_CY | PSW_AC | PSW_OV);

    c->sfr[MCS51_SFR_PSW] = p | ((r > 0xff) ? PSW_CY : 0) | (ac ? PSW_AC : 0) | (ov ? PSW_OV : 0);
    acc_set(c, r);
}

static void
do_subb(mcs51_t *c, uint8_t v)
{
    uint8_t a     = acc(c);
    int     carry = cy(c);
    int     r     = a - v - carry;
    int     ac    = ((a & 0x0f) - (v & 0x0f) - carry) < 0;
    int     ov    = (((a ^ v) & (a ^ r)) & 0x80) != 0;
    uint8_t p     = c->sfr[MCS51_SFR_PSW] & ~(PSW_CY | PSW_AC | PSW_OV);

    c->sfr[MCS51_SFR_PSW] = p | ((r < 0) ? PSW_CY : 0) | (ac ? PSW_AC : 0) | (ov ? PSW_OV : 0);
    acc_set(c, r);
}

static inline uint16_t
dptr(mcs51_t *c)
{
    return (c->sfr[MCS51_SFR_DPH] << 8) | c->sfr[MCS51_SFR_DPL];
}

static inline void
dptr_set(mcs51_t *c, uint16_t v)
{
    c->sfr[MCS51_SFR_DPH] = v >> 8;
    c->sfr[MCS51_SFR_DPL] = v & 0xff;
}

static uint8_t
xread(mcs51_t *c, uint16_t a)
{
    return c->xread ? c->xread(c->priv, a) : 0xff;
}

static void
xwrite(mcs51_t *c, uint16_t a, uint8_t v)
{
    if (c->xwrite)
        c->xwrite(c->priv, a, v);
}

void
mcs51_reset(mcs51_t *c)
{
    memset(c->sfr, 0, sizeof(c->sfr));
    c->sfr[MCS51_SFR_SP] = 0x07;
    c->sfr[MCS51_SFR_P0] = 0xff;
    c->sfr[MCS51_SFR_P1] = 0xff;
    c->sfr[MCS51_SFR_P2] = 0xff;
    c->sfr[MCS51_SFR_P3] = 0xff;
    c->pc                = 0;
    c->in_service        = 0;
}

/* Timers 0 and 1 by machine cycles: modes 0 (13-bit), 1 (16-bit), 2 (8-bit
   auto-reload); mode 3 runs timer 0 as two 8-bit halves, TH0 on TR1/TF1. */
static void
timers(mcs51_t *c, int n)
{
    uint8_t tcon = c->sfr[MCS51_SFR_TCON];
    uint8_t tmod = c->sfr[MCS51_SFR_TMOD];

    for (int t = 0; t < 2; t++) {
        uint8_t  tr    = t ? 0x40 : 0x10;
        uint8_t  tf    = t ? 0x80 : 0x20;
        uint8_t  tl    = t ? MCS51_SFR_TL1 : MCS51_SFR_TL0;
        uint8_t  th    = t ? MCS51_SFR_TH1 : MCS51_SFR_TH0;
        int      mode  = (tmod >> (t * 4)) & 3;
        int      ct    = (tmod >> (t * 4)) & 4; /* counter mode: no input here */
        uint32_t v;

        if (!(tcon & tr) || ct)
            continue;
        if ((t == 1) && (((tmod & 3) == 3)))
            continue; /* timer 1 stops while timer 0 is in mode 3 */
        switch (mode) {
            case 0:
                v = ((c->sfr[th] << 5) | (c->sfr[tl] & 0x1f)) + n;
                if (v > 0x1fff)
                    c->sfr[MCS51_SFR_TCON] |= tf;
                v &= 0x1fff;
                c->sfr[th] = v >> 5;
                c->sfr[tl] = (c->sfr[tl] & 0xe0) | (v & 0x1f);
                break;
            case 1:
                v = ((c->sfr[th] << 8) | c->sfr[tl]) + n;
                if (v > 0xffff)
                    c->sfr[MCS51_SFR_TCON] |= tf;
                c->sfr[th] = (v >> 8) & 0xff;
                c->sfr[tl] = v & 0xff;
                break;
            case 2:
                v = c->sfr[tl] + n;
                while (v > 0xff) {
                    c->sfr[MCS51_SFR_TCON] |= tf;
                    v = v - 0x100 + c->sfr[th];
                }
                c->sfr[tl] = v;
                break;
            case 3:
                if (t == 0) {
                    v = c->sfr[tl] + n;
                    if (v > 0xff)
                        c->sfr[MCS51_SFR_TCON] |= 0x20;
                    c->sfr[tl] = v;
                    if (tcon & 0x40) {
                        v = c->sfr[th] + n;
                        if (v > 0xff)
                            c->sfr[MCS51_SFR_TCON] |= 0x80;
                        c->sfr[th] = v;
                    }
                }
                break;
        }
    }
}

static void
vector_to(mcs51_t *c, uint16_t vec, int prio)
{
    push(c, c->pc & 0xff);
    push(c, c->pc >> 8);
    c->in_service |= prio ? 2 : 1;
    c->pc = vec;
    c->cycles += 2;
}

static void
interrupts(mcs51_t *c)
{
    uint8_t ie = c->sfr[MCS51_SFR_IE];
    uint8_t ip = c->sfr[MCS51_SFR_IP];
    struct {
        uint16_t vec;
        int      prio;
    } cand[4];
    int      n = 0;
    uint16_t cv;
    int      cp = 0;

    if (!(ie & 0x80) || (c->in_service & 2))
        return;
    /* Timer 0 (vector 0Bh) and timer 1 (1Bh), cleared when taken. */
    if ((ie & 0x02) && (c->sfr[MCS51_SFR_TCON] & 0x20)) {
        cand[n].vec  = 0x0b;
        cand[n].prio = !!(ip & 0x02);
        n++;
    }
    if ((ie & 0x08) && (c->sfr[MCS51_SFR_TCON] & 0x80)) {
        cand[n].vec  = 0x1b;
        cand[n].prio = !!(ip & 0x08);
        n++;
    }
    if (c->irq_poll && (cv = c->irq_poll(c->priv, &cp))) {
        cand[n].vec  = cv;
        cand[n].prio = cp;
        n++;
    }
    for (int want = 1; want >= 0; want--) {
        for (int i = 0; i < n; i++) {
            if (cand[i].prio != want)
                continue;
            if (!want && c->in_service)
                return; /* a low one waits for whatever is in service */
            if (cand[i].vec == 0x0b)
                c->sfr[MCS51_SFR_TCON] &= ~0x20;
            else if (cand[i].vec == 0x1b)
                c->sfr[MCS51_SFR_TCON] &= ~0x80;
            else if (c->irq_ack)
                c->irq_ack(c->priv, cand[i].vec);
            vector_to(c, cand[i].vec, want);
            return;
        }
    }
}

#define REL(o) ((int8_t) (o))

/* One instruction; returns its machine cycles. */
static int
step(mcs51_t *c)
{
    uint16_t pc  = c->pc;
    uint8_t  op  = code_byte(c, pc);
    uint8_t  b1  = code_byte(c, pc + 1);
    uint8_t  b2  = code_byte(c, pc + 2);
    uint16_t npc = pc + 1;
    int      cyc = 1;
    int      lo  = op & 0x0f;
    int      hi  = op >> 4;
    uint8_t  v;
    uint16_t w;

    if (lo == 1) { /* AJMP / ACALL */
        uint16_t tgt = ((pc + 2) & 0xf800) | ((op & 0xe0) << 3) | b1;
        if (op & 0x10) {
            push(c, (pc + 2) & 0xff);
            push(c, (pc + 2) >> 8);
        }
        c->pc = tgt;
        return 2;
    }

    if (lo >= 6) {
        /* Register (R0-R7) and indirect (@R0/@R1) forms. */
        int     ind = lo < 8;
        uint8_t ia  = ind ? reg(c, lo - 6) : 0;
#define SRC (ind ? c->iram[ia] : reg(c, lo - 8))
#define DST(x)                     \
    do {                           \
        if (ind)                   \
            c->iram[ia] = (x);     \
        else                       \
            reg_set(c, lo - 8, (x)); \
    } while (0)
        switch (hi) {
            case 0x0:
                DST(SRC + 1);
                break;
            case 0x1:
                DST(SRC - 1);
                break;
            case 0x2:
                do_add(c, SRC, 0);
                break;
            case 0x3:
                do_add(c, SRC, cy(c));
                break;
            case 0x4:
                acc_set(c, acc(c) | SRC);
                break;
            case 0x5:
                acc_set(c, acc(c) & SRC);
                break;
            case 0x6:
                acc_set(c, acc(c) ^ SRC);
                break;
            case 0x7:
                DST(b1);
                npc = pc + 2;
                break;
            case 0x8:
                dset(c, b1, SRC);
                npc = pc + 2;
                cyc = 2;
                break;
            case 0x9:
                do_subb(c, SRC);
                break;
            case 0xa:
                DST(dget(c, b1));
                npc = pc + 2;
                cyc = 2;
                break;
            case 0xb:
                v = SRC;
                cy_set(c, v < b1);
                npc = pc + 3;
                if (v != b1)
                    npc += REL(b2);
                cyc = 2;
                break;
            case 0xc:
                v = SRC;
                DST(acc(c));
                acc_set(c, v);
                break;
            case 0xd:
                if (!ind) {
                    v = SRC - 1;
                    DST(v);
                    npc = pc + 2;
                    if (v)
                        npc += REL(b1);
                    cyc = 2;
                } else { /* XCHD */
                    v = c->iram[ia];
                    c->iram[ia] = (v & 0xf0) | (acc(c) & 0x0f);
                    acc_set(c, (acc(c) & 0xf0) | (v & 0x0f));
                }
                break;
            case 0xe:
                acc_set(c, SRC);
                break;
            case 0xf:
                DST(acc(c));
                break;
        }
#undef SRC
#undef DST
        goto done;
    }

    if ((lo == 4 || lo == 5) && ((hi >= 2 && hi <= 6) || hi == 9)) {
        v   = (lo == 4) ? b1 : dget(c, b1);
        npc = pc + 2;
        switch (hi) {
            case 2:
                do_add(c, v, 0);
                break;
            case 3:
                do_add(c, v, cy(c));
                break;
            case 4:
                acc_set(c, acc(c) | v);
                break;
            case 5:
                acc_set(c, acc(c) & v);
                break;
            case 6:
                acc_set(c, acc(c) ^ v);
                break;
            case 9:
                do_subb(c, v);
                break;
        }
        goto done;
    }

    switch (op) {
        case 0x00: /* NOP */
            break;
        case 0x02: /* LJMP */
            npc = (b1 << 8) | b2;
            cyc = 2;
            break;
        case 0x03: /* RR A */
            v = acc(c);
            acc_set(c, (v >> 1) | (v << 7));
            break;
        case 0x04:
            acc_set(c, acc(c) + 1);
            break;
        case 0x05:
            dset(c, b1, dget_rmw(c, b1) + 1);
            npc = pc + 2;
            break;
        case 0x10: /* JBC */
            npc = pc + 3;
            if (bit_get(c, b1)) {
                bit_set(c, b1, 0);
                npc += REL(b2);
            }
            cyc = 2;
            break;
        case 0x12: /* LCALL */
            push(c, (pc + 3) & 0xff);
            push(c, (pc + 3) >> 8);
            npc = (b1 << 8) | b2;
            cyc = 2;
            break;
        case 0x13: /* RRC A */
            v = acc(c);
            w = cy(c);
            cy_set(c, v & 1);
            acc_set(c, (v >> 1) | (w << 7));
            break;
        case 0x14:
            acc_set(c, acc(c) - 1);
            break;
        case 0x15:
            dset(c, b1, dget_rmw(c, b1) - 1);
            npc = pc + 2;
            break;
        case 0x20: /* JB */
            npc = pc + 3 + (bit_get(c, b1) ? REL(b2) : 0);
            cyc = 2;
            break;
        case 0x22: /* RET */
        case 0x32: /* RETI */
            w   = pop(c) << 8;
            w  |= pop(c);
            npc = w;
            cyc = 2;
            if (op == 0x32) {
                if (c->in_service & 2)
                    c->in_service &= ~2;
                else
                    c->in_service &= ~1;
            }
            break;
        case 0x23: /* RL A */
            v = acc(c);
            acc_set(c, (v << 1) | (v >> 7));
            break;
        case 0x30: /* JNB */
            npc = pc + 3 + (bit_get(c, b1) ? 0 : REL(b2));
            cyc = 2;
            break;
        case 0x33: /* RLC A */
            v = acc(c);
            w = cy(c);
            cy_set(c, v >> 7);
            acc_set(c, (v << 1) | w);
            break;
        case 0x40: /* JC */
            npc = pc + 2 + (cy(c) ? REL(b1) : 0);
            cyc = 2;
            break;
        case 0x42:
            dset(c, b1, dget_rmw(c, b1) | acc(c));
            npc = pc + 2;
            break;
        case 0x43:
            dset(c, b1, dget_rmw(c, b1) | b2);
            npc = pc + 3;
            cyc = 2;
            break;
        case 0x50: /* JNC */
            npc = pc + 2 + (cy(c) ? 0 : REL(b1));
            cyc = 2;
            break;
        case 0x52:
            dset(c, b1, dget_rmw(c, b1) & acc(c));
            npc = pc + 2;
            break;
        case 0x53:
            dset(c, b1, dget_rmw(c, b1) & b2);
            npc = pc + 3;
            cyc = 2;
            break;
        case 0x60: /* JZ */
            npc = pc + 2 + (acc(c) ? 0 : REL(b1));
            cyc = 2;
            break;
        case 0x62:
            dset(c, b1, dget_rmw(c, b1) ^ acc(c));
            npc = pc + 2;
            break;
        case 0x63:
            dset(c, b1, dget_rmw(c, b1) ^ b2);
            npc = pc + 3;
            cyc = 2;
            break;
        case 0x70: /* JNZ */
            npc = pc + 2 + (acc(c) ? REL(b1) : 0);
            cyc = 2;
            break;
        case 0x72: /* ORL C,bit */
            cy_set(c, cy(c) | bit_get(c, b1));
            npc = pc + 2;
            cyc = 2;
            break;
        case 0x73: /* JMP @A+DPTR */
            npc = acc(c) + dptr(c);
            cyc = 2;
            break;
        case 0x74:
            acc_set(c, b1);
            npc = pc + 2;
            break;
        case 0x75:
            dset(c, b1, b2);
            npc = pc + 3;
            cyc = 2;
            break;
        case 0x80: /* SJMP */
            npc = pc + 2 + REL(b1);
            cyc = 2;
            break;
        case 0x82: /* ANL C,bit */
            cy_set(c, cy(c) & bit_get(c, b1));
            npc = pc + 2;
            cyc = 2;
            break;
        case 0x83: /* MOVC A,@A+PC */
            acc_set(c, code_byte(c, acc(c) + pc + 1));
            cyc = 2;
            break;
        case 0x84: /* DIV AB */
            v = c->sfr[MCS51_SFR_B];
            c->sfr[MCS51_SFR_PSW] &= ~(PSW_CY | PSW_OV);
            if (!v)
                c->sfr[MCS51_SFR_PSW] |= PSW_OV;
            else {
                uint8_t a = acc(c);
                acc_set(c, a / v);
                c->sfr[MCS51_SFR_B] = a % v;
            }
            cyc = 4;
            break;
        case 0x85: /* MOV dir,dir: source first */
            dset(c, b2, dget(c, b1));
            npc = pc + 3;
            cyc = 2;
            break;
        case 0x90:
            dptr_set(c, (b1 << 8) | b2);
            npc = pc + 3;
            cyc = 2;
            break;
        case 0x92: /* MOV bit,C */
            bit_set(c, b1, cy(c));
            npc = pc + 2;
            cyc = 2;
            break;
        case 0x93: /* MOVC A,@A+DPTR */
            acc_set(c, code_byte(c, acc(c) + dptr(c)));
            cyc = 2;
            break;
        case 0x94:
            do_subb(c, b1);
            npc = pc + 2;
            break;
        case 0xa0: /* ORL C,/bit */
            cy_set(c, cy(c) | !bit_get(c, b1));
            npc = pc + 2;
            cyc = 2;
            break;
        case 0xa2: /* MOV C,bit */
            cy_set(c, bit_get(c, b1));
            npc = pc + 2;
            break;
        case 0xa3:
            dptr_set(c, dptr(c) + 1);
            cyc = 2;
            break;
        case 0xa4: { /* MUL AB */
            uint16_t r = acc(c) * c->sfr[MCS51_SFR_B];
            acc_set(c, r);
            c->sfr[MCS51_SFR_B] = r >> 8;
            c->sfr[MCS51_SFR_PSW] &= ~(PSW_CY | PSW_OV);
            if (r > 0xff)
                c->sfr[MCS51_SFR_PSW] |= PSW_OV;
            cyc = 4;
            break;
        }
        case 0xa5: /* reserved */
            break;
        case 0xb0: /* ANL C,/bit */
            cy_set(c, cy(c) & !bit_get(c, b1));
            npc = pc + 2;
            cyc = 2;
            break;
        case 0xb2: /* CPL bit */
            bit_set(c, b1, !bit_get(c, b1));
            npc = pc + 2;
            break;
        case 0xb3:
            cy_set(c, !cy(c));
            break;
        case 0xb4: /* CJNE A,#,rel */
            cy_set(c, acc(c) < b1);
            npc = pc + 3 + ((acc(c) != b1) ? REL(b2) : 0);
            cyc = 2;
            break;
        case 0xb5: /* CJNE A,dir,rel */
            v = dget(c, b1);
            cy_set(c, acc(c) < v);
            npc = pc + 3 + ((acc(c) != v) ? REL(b2) : 0);
            cyc = 2;
            break;
        case 0xc0: /* PUSH */
            push(c, dget(c, b1));
            npc = pc + 2;
            cyc = 2;
            break;
        case 0xc2: /* CLR bit */
            bit_set(c, b1, 0);
            npc = pc + 2;
            break;
        case 0xc3:
            cy_set(c, 0);
            break;
        case 0xc4: /* SWAP A */
            v = acc(c);
            acc_set(c, (v << 4) | (v >> 4));
            break;
        case 0xc5: /* XCH A,dir */
            v = dget(c, b1);
            dset(c, b1, acc(c));
            acc_set(c, v);
            npc = pc + 2;
            break;
        case 0xd0: /* POP */
            v = pop(c);
            dset(c, b1, v);
            npc = pc + 2;
            cyc = 2;
            break;
        case 0xd2: /* SETB bit */
            bit_set(c, b1, 1);
            npc = pc + 2;
            break;
        case 0xd3:
            cy_set(c, 1);
            break;
        case 0xd4: { /* DA A */
            unsigned a = acc(c);
            if (((a & 0x0f) > 9) || (c->sfr[MCS51_SFR_PSW] & PSW_AC))
                a += 0x06;
            if (((a >> 4) > 9) || cy(c) || (a > 0xff)) {
                a += 0x60;
            }
            if (a > 0xff)
                cy_set(c, 1);
            acc_set(c, a);
            break;
        }
        case 0xd5: /* DJNZ dir,rel */
            v = dget_rmw(c, b1) - 1;
            dset(c, b1, v);
            npc = pc + 3 + (v ? REL(b2) : 0);
            cyc = 2;
            break;
        case 0xe0: /* MOVX A,@DPTR */
            acc_set(c, xread(c, dptr(c)));
            cyc = 2;
            break;
        case 0xe2:
        case 0xe3: /* MOVX A,@Ri: P2 gives the high byte */
            acc_set(c, xread(c, (c->sfr[MCS51_SFR_P2] << 8) | reg(c, op & 1)));
            cyc = 2;
            break;
        case 0xe4:
            acc_set(c, 0);
            break;
        case 0xe5:
            acc_set(c, dget(c, b1));
            npc = pc + 2;
            break;
        case 0xf0:
            xwrite(c, dptr(c), acc(c));
            cyc = 2;
            break;
        case 0xf2:
        case 0xf3:
            xwrite(c, (c->sfr[MCS51_SFR_P2] << 8) | reg(c, op & 1), acc(c));
            cyc = 2;
            break;
        case 0xf4:
            acc_set(c, ~acc(c));
            break;
        case 0xf5:
            dset(c, b1, acc(c));
            npc = pc + 2;
            break;
        default: /* every opcode is covered above */
            break;
    }

done:
    {
        uint8_t a = acc(c);
        a ^= a >> 4;
        a ^= a >> 2;
        a ^= a >> 1;
        c->sfr[MCS51_SFR_PSW] = (c->sfr[MCS51_SFR_PSW] & ~PSW_P) | (a & 1);
    }
    c->pc = npc;
    return cyc;
}

int
mcs51_run(mcs51_t *c, int cycles)
{
    int ran = 0;

    while (ran < cycles) {
        int n = step(c);
        ran += n;
        c->cycles += n;
        timers(c, n);
        interrupts(c);
    }
    return ran;
}
