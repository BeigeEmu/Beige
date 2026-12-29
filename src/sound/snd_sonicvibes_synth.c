/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The S3 SonicVibes' synthesizer: an interpreter for the signal
 *          processor in the chip. Nothing about it is published; the
 *          instruction set was worked out from the chip's program, whose
 *          self-test passes on it, and from recordings of a card.
 *
 *          The processor has 16-bit instructions, some with a second word,
 *          sixteen 16-bit registers, a 40-bit accumulator, 16,384 words of
 *          program and 4,096 + 2,048 words of data (X and Y). Data and jump
 *          addresses count bytes. A delayed jump runs the next two words
 *          first. Registers 14 and 15 can become streams from Y or X.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <beige/snd_sonicvibes_synth.h>

#define SVS_ENTRY_OUTPUT 0x18  /* interrupts, in words: an output sample is due, */
#define SVS_ENTRY_MIDI   0x10  /* a MIDI byte is there */
#define SVS_STARTUP      400000 /* instructions before the program is ready */
#define SVS_MAIN         0x7d   /* interrupts are not taken before this address */

#define SVS_LOOPS        16
#define SVS_DELAYS       4
#define SVS_STACK        64
#define SVS_MIDI_QUEUE   64
#define SVS_REVERB_WORDS 0x4000

/* Port 01h, the calculation mode. */
#define MODE_SAT16  0x08 /* registers saturate */
#define MODE_SAT32  0x10 /* so does the accumulator */
#define MODE_DOUBLE 0x20 /* products are doubled */

struct svs_t {
    uint16_t program[SVS_PROGRAM_WORDS];
    uint16_t x[0x1000];
    uint16_t y[0x1000];
    uint16_t port[0x100];
    uint16_t r[16];
    int64_t  acc;
    int64_t  res; /* what the conditions test */
    int      carry;
    int      overflow;
    int      pc; /* in words */
    int      repeat;
    int      active; /* something happened since the last short jump back */

    /* The phase and gain unit. */
    uint32_t phase;
    uint16_t gain;
    int64_t  sine;
    uint8_t  stream_on[2];

    struct {
        int start;
        int end;
        int count;
    } loops[SVS_LOOPS];
    int nloops;
    struct {
        int count;
        int target;
    } delays[SVS_DELAYS];
    int ndelays;
    int stack[SVS_STACK];
    int nstack;

    /* The other register set, while an interrupt runs. */
    struct {
        int64_t  acc;
        int64_t  res;
        int      carry;
        int      overflow;
        uint16_t r[16];
        uint16_t mode;
    } saved;
    int in_irq;

    /* Sample memory, through the mu-law adder or as it is. */
    uint32_t   fetch_addr;
    int        fetch_first;
    int        fetch_value;
    svs_read_t read;
    void      *priv;

    /* The reverb's memory. */
    uint16_t ring[SVS_REVERB_WORDS];
    uint16_t ring_latch;
    int      reverb;

    uint8_t  midi[SVS_MIDI_QUEUE];
    unsigned midi_head;
    unsigned midi_count;

    int16_t  out[2];
    int      startup;
    int      budget;
    int      frac;
    int      clock;

    /* The last short jump back, to tell a wait. */
    int      wait_pc;
    int64_t  wait_acc;
    int64_t  wait_res;
    uint16_t wait_r[16];

    const char *error;
    uint16_t    error_pc;
};

static int
s16(int v)
{
    return (int16_t) v;
}

static int64_t
s40(int64_t v)
{
    return (int64_t) ((uint64_t) v << 24) >> 24;
}

static int64_t
shl40(int64_t v, int n)
{
    return (int64_t) ((uint64_t) v << n);
}

static void
svs_fail(svs_t *s, const char *what)
{
    if (s->error == NULL) {
        s->error    = what;
        s->error_pc = (uint16_t) (s->pc * 2);
    }
}

/* --- Ports ---------------------------------------------------------------- */

/* A step of the samples: mu-law, to a quarter. */
static int
svs_ulaw(uint8_t b)
{
    int v;

    b = ~b;
    v = ((((b & 0x0f) << 3) + 132) << ((b >> 4) & 7)) - 132;
    return ((b & 0x80) ? -v : v) / 4;
}

/* The reverb memory's port n goes through position 8Dh - (n & 3), which moves
   on with bit 2 of n. */
static uint16_t *
svs_ring_pos(svs_t *s, int n)
{
    return &s->port[0x8d - (n & 3)];
}

static uint16_t
svs_in(svs_t *s, int n)
{
    switch (n) {
        case 0x95:
            /* From ROM, wavetable; bit 1 is the reverb memory. */
            return 0x10 | (s->reverb ? 0x02 : 0x00);

        case 0x65:
            s->active = 1;
            return s->read(s->fetch_addr++, s->priv);

        case 0x63:
            {
                const int step = svs_ulaw(s->read(s->fetch_addr++, s->priv));

                s->active = 1;
                /* The first byte after a new address is not added. */
                if (s->fetch_first)
                    s->fetch_first = 0;
                else {
                    s->fetch_value += step;
                    if (s->fetch_value > 32767)
                        s->fetch_value = 32767;
                    else if (s->fetch_value < -32768)
                        s->fetch_value = -32768;
                }
                return (uint16_t) s->fetch_value;
            }

        case 0x50:
        case 0x51:
            {
                uint8_t ret = 0xfe;

                s->active = 1;
                if (s->midi_count) {
                    ret          = s->midi[s->midi_head];
                    s->midi_head = (s->midi_head + 1) % SVS_MIDI_QUEUE;
                    s->midi_count--;
                }
                return ret;
            }

        case 0x80 ... 0x87:
            {
                uint16_t      *pos = svs_ring_pos(s, n);
                const uint16_t ret = s->ring_latch;

                s->active     = 1;
                s->ring_latch = s->ring[*pos % SVS_REVERB_WORDS];
                if (n & 4)
                    *pos = (*pos + 1) % SVS_REVERB_WORDS;
                return ret;
            }

        default:
            return s->port[n];
    }
}

static void
svs_out(svs_t *s, int n, uint16_t v)
{
    s->port[n] = v;
    s->active  = 1;

    switch (n) {
        case 0x2f:
            if (!(v & 0x4000))
                s->stream_on[0] = 0;
            if (!(v & 0x8000))
                s->stream_on[1] = 0;
            break;

        case 0x48:
        case 0x49:
            s->out[n & 1] = (int16_t) v;
            break;

        case 0x60:
            s->fetch_addr  = ((uint32_t) s->port[0x61] << 16) | v;
            s->fetch_first = 1;
            break;

        case 0x63:
            s->fetch_value = s16(v);
            break;

        case 0x80 ... 0x87:
            {
                uint16_t *pos = svs_ring_pos(s, n);

                s->ring[*pos % SVS_REVERB_WORDS] = v;
                if (n & 4)
                    *pos = (*pos + 1) % SVS_REVERB_WORDS;
            }
            break;

        default:
            break;
    }
}

/* --- The arithmetic ------------------------------------------------------- */

static int
svs_cond(svs_t *s, int c)
{
    int v = 0;

    switch (c & 7) {
        case 0:
            v = 1;
            break;
        case 1:
            v = (s->res == 0);
            break;
        case 2:
            v = (s->res > 0);
            break;
        case 3:
            v = (s->res < 0);
            break;
        case 4:
            v = s->carry;
            break;
        case 5:
            v = s->overflow;
            break;
        default:
            svs_fail(s, "condition");
            break;
    }

    return v != !!(c & 8);
}

static void
svs_set_r(svs_t *s, int d, int64_t v)
{
    s->overflow = (v > 32767) || (v < -32768);
    if (s->overflow && (s->port[1] & MODE_SAT16))
        v = (v > 0) ? 32767 : -32768;
    s->r[d] = (uint16_t) v;
    s->res  = s16((int) v);
}

static void
svs_set_acc(svs_t *s, int64_t v)
{
    s->overflow = (v > 0x7fffffffLL) || (v < -0x80000000LL);
    if (s->overflow && (s->port[1] & MODE_SAT32))
        v = (v > 0) ? 0x7fffffffLL : -0x80000000LL;
    s->acc = s->res = s40(v);
}

static int64_t
svs_mul(const svs_t *s, int64_t a, int64_t b)
{
    return a * b * ((s->port[1] & MODE_DOUBLE) ? 2 : 1);
}

/* The left shift that brings a value to full scale. */
static int
svs_exponent(int64_t v, int bits)
{
    const int64_t half = 1LL << (bits - 2);
    int           n    = 0;

    if ((v == 0) || (v == -1))
        return bits - 1;
    if ((v >= -2 * half) && (v < 2 * half)) {
        while ((shl40(v, n) >= -half) && (shl40(v, n) < half))
            n++;
    } else {
        while (((v >> -n) < -2 * half) || ((v >> -n) >= 2 * half))
            n--;
    }
    return n;
}

/* --- Memory --------------------------------------------------------------- */

/* The next word of a stream: ports 20h-23h or 28h-2Bh hold the step, the
   length, the address and the start of its ring. */
static void
svs_stream(svs_t *s, int q)
{
    uint16_t       *p   = &s->port[(q == 14) ? 0x20 : 0x28];
    const uint16_t *mem = ((q == 15) && (s->port[0x2f] & 0x8000)) ? s->x : s->y;
    const int       len = p[1] ? p[1] : 0x10000;
    int             a   = p[2];

    if ((q < 14) || !s->stream_on[q - 14])
        return;

    s->r[q] = mem[(a >> 1) & 0xfff];
    a += s16(p[0]);
    if (a >= (p[3] + len))
        a -= len;
    p[2]      = (uint16_t) a;
    s->active = 1;
}

static void
svs_load(svs_t *s, int m, int d, int addr)
{
    const int i = (addr >> 1) & 0xfff;

    switch (m) {
        case 0:
            s->r[d] = s->x[i];
            break;
        case 1:
            s->r[d] = s->y[i];
            break;
        case 2:
            s->acc = (s->acc & ~0xffffLL) | s->x[i];
            break;
        case 3:
            s->acc = (int64_t) s16(s->x[i]) * 65536;
            break;
        default:
            svs_fail(s, "load");
            break;
    }
}

static void
svs_store(svs_t *s, int m, int d, int addr)
{
    const int i = (addr >> 1) & 0xfff;

    s->active = 1;
    switch (m) {
        case 0:
            s->x[i] = s->r[d];
            break;
        case 1:
            s->y[i] = s->r[d];
            break;
        case 2:
            s->x[i] = (uint16_t) s->acc;
            break;
        case 3:
            s->x[i] = (uint16_t) (s->acc >> 16);
            break;
        case 5:
            {
                /* The waveform unit; only its "sine", a parabola, is used. */
                const int q = (addr * 2) & 0xffff;

                s->sine = svs_mul(s, s16(q ^ 0x7fff), (q & 0x8000) ? (~q & 0xffff) : q);
            }
            break;
        case 6:
        case 7:
            s->stream_on[m - 6] = 1;
            break;
        default:
            svs_fail(s, "store");
            break;
    }
}

/* --- Program flow --------------------------------------------------------- */

static void
svs_push(svs_t *s, int pc)
{
    if (s->nstack < SVS_STACK)
        s->stack[s->nstack++] = pc;
    else
        svs_fail(s, "stack overflow");
}

static int
svs_pop(svs_t *s)
{
    if (s->nstack)
        return s->stack[--s->nstack];
    svs_fail(s, "stack underflow");
    return 0;
}

static void
svs_jump(svs_t *s, int target, int delayed)
{
    if (!delayed)
        s->pc = target;
    else if (s->ndelays < SVS_DELAYS) {
        s->delays[s->ndelays].count    = 2;
        s->delays[s->ndelays++].target = target;
    } else
        svs_fail(s, "delayed jumps");
}

static uint16_t
svs_imm(svs_t *s)
{
    return s->program[(s->pc++) & (SVS_PROGRAM_WORDS - 1)];
}

static int
svs_can_interrupt(const svs_t *s)
{
    return !s->ndelays && !s->repeat && !s->in_irq;
}

static void
svs_interrupt(svs_t *s, int entry)
{
    s->saved.acc      = s->acc;
    s->saved.res      = s->res;
    s->saved.carry    = s->carry;
    s->saved.overflow = s->overflow;
    s->saved.mode     = s->port[1];
    memcpy(s->saved.r, s->r, sizeof(s->r));
    s->in_irq = 1;
    s->active = 1;
    svs_push(s, s->pc);
    s->pc = entry;
}

static void
svs_return(svs_t *s)
{
    s->pc = svs_pop(s);
    if (s->in_irq) {
        s->acc      = s->saved.acc;
        s->res      = s->saved.res;
        s->carry    = s->saved.carry;
        s->overflow = s->saved.overflow;
        s->port[1]  = s->saved.mode;
        memcpy(s->r, s->saved.r, sizeof(s->r));
        s->in_irq = 0;
        s->active = 1;
    }
}

/* --- Instructions, by their top four bits --------------------------------- */

static void
svs_op_acc(svs_t *s, int d, int m, int q)
{
    const int64_t a  = s16(s->r[d]);
    const int64_t b  = s16(s->r[q]);
    const int64_t ub = s->r[q];

    switch (m) {
        case 0:
            s->acc      = 0;
            s->res      = 0;
            s->overflow = 0;
            break;
        case 1:
            svs_set_acc(s, s->acc + (b * 65536) + s->r[d]);
            break;
        case 2:
            svs_set_acc(s, s->acc - ((b * 65536) + s->r[d]));
            break;
        case 3:
            s->res      = s->acc;
            s->overflow = (s->acc < -0x80000000LL) || (s->acc > 0x7fffffffLL);
            break;
        case 4:
            svs_set_acc(s, svs_mul(s, s16((int) (s->acc >> 16)), ub));
            break;
        case 5:
            svs_set_acc(s, svs_mul(s, s16((int) (s->acc >> 16)), b));
            break;
        case 6:
            svs_set_acc(s, (s->acc < 0) ? -s->acc : s->acc);
            break;
        case 7:
            svs_set_acc(s, -s->acc);
            break;
        case 8:
            /* Signed too in the saturating mode: an assumption, which the
               reverb needs to die away. */
            svs_set_acc(s, svs_mul(s, a, (s->port[1] & MODE_SAT32) ? b : ub));
            break;
        case 9:
            svs_set_acc(s, svs_mul(s, a, b));
            break;
        case 10:
            svs_set_acc(s, s->acc + svs_mul(s, a, ub));
            break;
        case 11:
            svs_set_acc(s, s->acc + svs_mul(s, a, b));
            break;
        case 12:
            svs_set_acc(s, -svs_mul(s, a, ub));
            break;
        case 13:
            svs_set_acc(s, -svs_mul(s, a, b));
            break;
        case 14:
            svs_set_acc(s, s->acc - svs_mul(s, a, b));
            break;
        default:
            {
                /* A step of a division. */
                const int64_t v   = s->acc & 0x1ffffffffLL;
                const int64_t div = ub << 16;

                s->acc = ((v >= div) ? (((v - div) << 1) | 1) : (v << 1)) & 0x1ffffffffLL;
            }
            break;
    }
}

static void
svs_op_shift_acc(svs_t *s, int d, int m, int q)
{
    const int n = (m & 1) ? q : (s->r[q] & 31);

    switch (m) {
        case 0:
            s->acc = (int64_t) s16(s->r[q]) * 65536;
            break;
        case 1:
            s->acc = (s->acc & ~0xffffLL) | s->r[d];
            break;
        case 3:
            {
                const int k = s16(s->r[q]);

                svs_set_acc(s, (k >= 0) ? shl40(s->acc, (k > 39) ? 39 : k) : (s->acc >> ((k < -39) ? 39 : -k)));
            }
            break;
        case 4:
        case 5:
            svs_set_acc(s, shl40(s->acc, n));
            break;
        case 6:
        case 7:
            svs_set_acc(s, s->acc >> n);
            break;
        case 8:
        case 9:
            s->r[d] = (uint16_t) (shl40(s->acc, n) >> 16);
            break;
        case 10:
        case 11:
            s->r[d] = (uint16_t) ((s->acc >> n) >> 16);
            break;
        case 12:
        case 13:
            s->r[d] = (uint16_t) shl40(s->acc, n);
            break;
        case 14:
        case 15:
            s->r[d] = (uint16_t) (s->acc >> n);
            break;
        default:
            svs_fail(s, "accumulator shift");
            break;
    }
}

static void
svs_op_flow(svs_t *s, int w, int d, int m, int q, int at)
{
    switch (w) {
        case 0x40a0: /* nothing */
            return;
        case 0x4060:
            s->pc = svs_pop(s);
            return;
        case 0x40e0:
            svs_jump(s, svs_pop(s), 1);
            return;
        case 0x4070:
            svs_return(s);
            return;
        default:
            break;
    }

    if ((m == 2) && (d == 0))
        s->repeat = s->r[q];
    else if ((m == 3) && (d == 0))
        s->repeat = q;
    else if ((m == 1) || (m == 9) || (m == 13)) {
        if (svs_cond(s, d))
            svs_jump(s, s->r[q] / 2, m != 1);
    } else if (m == 4) {
        svs_push(s, at + 1);
        s->pc = s->r[q] / 2;
    } else if ((m == 0) || (m == 8) || (m == 12)) {
        if (svs_cond(s, d))
            svs_jump(s, at + (s16(s->r[q]) / 2), m != 0);
    } else
        svs_fail(s, "jump");
}

static void
svs_op_bits(svs_t *s, int d, int m, int q)
{
    const int a = s->r[d];
    const int b = (m & 1) ? (1 << q) : s->r[q];
    int       v = a;

    switch (m >> 1) {
        case 1:
        case 4: /* a test alone */
            v = a & b;
            break;
        case 2:
            v = a | b;
            break;
        case 3:
            v = a ^ b;
            break;
        case 5:
            v = a & ~b;
            break;
        default:
            svs_fail(s, "bits");
            break;
    }

    if ((m >> 1) == 4)
        s->res = v;
    else {
        s->r[d] = (uint16_t) v;
        s->res  = s16(v);
    }
    s->overflow = 0;
}

static void
svs_op_add(svs_t *s, int d, int m, int q)
{
    const int a  = s16(s->r[d]);
    const int b  = ((m == 1) || (m == 9) || (m == 13)) ? q : s16(s->r[q]);
    const int ua = a & 0xffff;
    const int ub = b & 0xffff;
    int       c;

    switch (m) {
        case 0:
        case 1:
            s->carry = (ua + ub) > 0xffff;
            svs_set_r(s, d, a + b);
            break;
        case 2:
            c        = s->carry;
            s->carry = (ua + ub + c) > 0xffff;
            svs_set_r(s, d, a + b + c);
            break;
        case 4:
            s->r[d] = s->r[q];
            break;
        case 5:
            s->r[d] = ~s->r[q];
            s->res  = s16(s->r[d]);
            break;
        case 6:
            s->r[d] = 1 << q;
            break;
        case 7:
            s->r[d] = ~(1 << q);
            break;
        case 8:
        case 9:
            s->carry = ua >= ub;
            svs_set_r(s, d, a - b);
            break;
        case 10:
            c        = !s->carry;
            s->carry = ua >= (ub + c);
            svs_set_r(s, d, a - b - c);
            break;
        case 12:
        case 13:
            s->carry    = ua >= ub;
            s->res      = a - b;
            s->overflow = 0;
            break;
        case 14:
            svs_set_r(s, d, -b);
            break;
        case 15:
            svs_set_r(s, d, (b < 0) ? -b : b);
            break;
        default:
            svs_fail(s, "addition");
            break;
    }
}

static void
svs_op_shift(svs_t *s, int d, int m, int q)
{
    const int a = s16(s->r[d]);
    const int k = (m & 1) ? q : s16(s->r[q]);
    const int n = k & 31;

    switch (m) {
        case 0:
        case 1:
            svs_set_r(s, d, shl40(a, n));
            break;
        case 2:
        case 3:
            s->r[d] = (n > 15) ? 0 : (s->r[d] >> n);
            s->res  = s16(s->r[d]);
            break;
        case 6:
        case 7:
            svs_set_r(s, d, a >> n);
            break;
        case 8:
            svs_set_r(s, d, (k >= 0) ? shl40(a, n) : (a >> (-k & 31)));
            break;
        default:
            svs_fail(s, "shift");
            break;
    }
}

static void
svs_op_mul(svs_t *s, int d, int m, int q)
{
    const int64_t v = svs_mul(s, (m & 8) ? s16(s->r[d]) : s->r[d], s->r[q]);

    switch (m & 7) {
        case 0:
        case 1:
            svs_set_acc(s, v);
            break;
        case 2:
        case 3:
            svs_set_acc(s, s->acc + v);
            break;
        case 6:
            svs_set_acc(s, s->acc - v);
            break;
        default:
            svs_fail(s, "multiplication");
            break;
    }
}

static void
svs_op_flow_imm(svs_t *s, int d, int m, int q)
{
    const int target = svs_imm(s) / 2;

    switch (m) {
        case 1:
        case 5:
        case 9:
        case 13:
            if (svs_cond(s, d))
                svs_jump(s, target, m > 8);
            break;
        case 2:
        case 3:
            if (s->nloops < SVS_LOOPS) {
                s->loops[s->nloops].start   = s->pc;
                s->loops[s->nloops].end     = target;
                s->loops[s->nloops++].count = (m == 2) ? s->r[q] : q;
            } else
                svs_fail(s, "loops");
            break;
        case 4:
            if (svs_cond(s, d)) {
                svs_push(s, s->pc);
                s->pc = target;
            }
            break;
        case 12:
            if (svs_cond(s, d)) {
                svs_push(s, s->pc + 2);
                svs_jump(s, target, 1);
            }
            break;
        default:
            svs_fail(s, "long jump");
            break;
    }
}

static void
svs_op_memory(svs_t *s, int d, int m, int q)
{
    if (m < 8)
        svs_load(s, m, d, s->r[q]);
    else {
        svs_store(s, m & 7, d, s->r[q]);
        s->r[q] += s->port[5];
    }
}

static void
svs_op_memory_imm(svs_t *s, int d, int m, int q)
{
    const int v = svs_imm(s);

    if (m < 4)
        svs_load(s, m, d, v);
    else if ((m >= 8) && (m < 12))
        svs_store(s, m & 7, d, v);
    else if (m == 12) {
        s->active                    = 1;
        s->x[(s->r[q] >> 1) & 0xfff] = (uint16_t) v;
        s->r[q] += s->port[5];
    } else
        svs_fail(s, "long load");
}

/* The phase (13 fraction bits) and gain that step through a sample. */
static void
svs_op_phase(svs_t *s, int d, int m, int q)
{
    switch (m) {
        case 0:
            s->phase += s->r[d];
            s->gain += s->r[q];
            s->active = 1;
            break;
        case 1:
            s->phase = (s->phase & 0x0000ffff) | ((uint32_t) s->r[q] << 16);
            break;
        case 2:
            s->phase = (s->phase & 0xffff0000) | s->r[q];
            break;
        case 3:
            s->gain = s->r[q];
            break;
        case 4:
        case 5:
            s->r[d] = s->gain;
            break;
        case 6:
            s->r[d] = (uint16_t) (s->phase >> (s->r[q] & 31));
            break;
        case 7:
            s->r[d] = (uint16_t) (s->phase >> q);
            break;
        case 8:
            s->r[d] = (uint16_t) ((s->phase >> 16) >> (s->r[q] & 15));
            break;
        case 9:
            s->r[d] = (uint16_t) ((s->phase >> 16) >> q);
            break;
        case 10:
            s->r[d] = (s->phase & 0x1fff) << 2;
            break;
        case 11:
            svs_set_acc(s, s->sine);
            break;
        case 12:
            svs_set_acc(s, svs_mul(s, s16(s->r[d]), s16(s->gain) + 1));
            break;
        case 13:
            svs_set_acc(s, svs_mul(s, s16((int) (s->acc >> 16)), s16(s->gain) + 1) >> ((s->port[0x10] & 4) ? 2 : 0));
            break;
        case 14:
            s->r[d] = (uint16_t) svs_exponent(s16(s->r[q]), 16);
            break;
        default:
            s->r[d] = (uint16_t) svs_exponent(s->acc, 32);
            break;
    }
}

static void
svs_execute(svs_t *s, int w, int at)
{
    const int d = (w >> 8) & 15;
    const int m = (w >> 4) & 15;
    const int q = w & 15;

    switch (w >> 12) {
        case 0x0:
            if (svs_cond(s, d))
                s->pc = at + ((int8_t) (w & 0xff) / 2);
            break;
        case 0x1:
            s->r[d] = (uint16_t) (int8_t) (w & 0xff);
            break;
        case 0x2:
            svs_op_acc(s, d, m, q);
            break;
        case 0x3:
            svs_op_shift_acc(s, d, m, q);
            break;
        case 0x4:
            svs_op_flow(s, w, d, m, q, at);
            break;
        case 0x5:
            svs_op_bits(s, d, m, q);
            break;
        case 0x6:
            svs_op_add(s, d, m, q);
            break;
        case 0x7:
            svs_op_shift(s, d, m, q);
            break;
        case 0x8:
            s->r[d] = svs_in(s, w & 0xff);
            break;
        case 0x9:
            svs_out(s, w & 0xff, s->r[d]);
            break;
        case 0xa:
            svs_op_memory(s, d, m, q);
            break;
        case 0xb:
            svs_op_mul(s, d, m, q);
            break;
        case 0xc:
            svs_op_flow_imm(s, d, m, q);
            break;
        case 0xd:
            s->r[d] = svs_imm(s);
            break;
        case 0xe:
            svs_op_memory_imm(s, d, m, q);
            break;
        default:
            svs_op_phase(s, d, m, q);
            break;
    }
}

/* A stream's register takes its next word before an instruction that reads it. */
static void
svs_streams(svs_t *s, int w)
{
    const int d = (w >> 8) & 15;
    const int m = (w >> 4) & 15;
    const int q = w & 15;

    if ((w >> 12) == 2) {
        svs_stream(s, q);
        if ((m >= 8) && (d != q))
            svs_stream(s, d);
    } else if ((w >> 12) == 6) {
        if (!(m & 3) && (q >= 14) && s->stream_on[q - 14])
            svs_stream(s, q);
        else if (m == 12)
            svs_stream(s, d);
    }
}

static void
svs_step(svs_t *s)
{
    const int at      = s->pc;
    const int w       = s->program[at & (SVS_PROGRAM_WORDS - 1)];
    const int words   = ((w >> 12) >= 0xc) && ((w >> 12) <= 0xe) ? 2 : 1;
    const int ndelays = s->ndelays;
    int       repeat  = s->repeat;
    const int streams = s->stream_on[0] || s->stream_on[1];

    s->repeat = 0;
    if (streams)
        svs_streams(s, w);
    s->pc = at + 1;
    svs_execute(s, w, at);
    while (repeat-- > 0) {
        s->active = 1;
        if (streams && ((w >> 12) == 2))
            svs_streams(s, w);
        s->pc = at + 1;
        svs_execute(s, w, at);
    }

    for (int i = 0; i < ndelays; i++) {
        s->delays[i].count -= words;
        if (s->delays[i].count <= 0) {
            s->pc = s->delays[i].target;
            s->ndelays--;
            for (int j = i; j < s->ndelays; j++)
                s->delays[j] = s->delays[j + 1];
            return;
        }
    }

    while (s->nloops && (at == s->loops[s->nloops - 1].end) && ((s->pc == (at + 1)) || (s->pc == (at + 2)))) {
        if (s->loops[s->nloops - 1].count > 0) {
            s->loops[s->nloops - 1].count--;
            s->pc     = s->loops[s->nloops - 1].start;
            s->active = 1;
            return;
        }
        s->nloops--;
    }
}

/* True when the program came back to where it was a moment ago with nothing
   changed: it waits for an interrupt, and the time until then can be skipped. */
static int
svs_waiting(svs_t *s, int from)
{
    if ((s->pc > from) || ((from - s->pc) > 32) || s->ndelays || s->repeat)
        return 0;

    if (!s->active && (s->pc == s->wait_pc) && (s->acc == s->wait_acc) && (s->res == s->wait_res) &&
        !memcmp(s->r, s->wait_r, sizeof(s->r)))
        return 1;

    s->active   = 0;
    s->wait_pc  = s->pc;
    s->wait_acc = s->acc;
    s->wait_res = s->res;
    memcpy(s->wait_r, s->r, sizeof(s->r));
    return 0;
}

/* --- From outside --------------------------------------------------------- */

/* An interrupt, from the first instruction where it can come to its return. */
static void
svs_run_interrupt(svs_t *s, int entry)
{
    int guard = 0;

    while ((!svs_can_interrupt(s) || (s->pc < SVS_MAIN)) && !s->error && (guard++ < SVS_STARTUP)) {
        svs_step(s);
        s->budget--;
    }
    svs_interrupt(s, entry);
    while (s->in_irq && !s->error && (guard++ < SVS_STARTUP)) {
        svs_step(s);
        s->budget--;
    }
    if (s->in_irq)
        svs_fail(s, "interrupt without end");
}

/* The next output sample, at the given sample rate. */
void
svs_sample(svs_t *s, int rate, int16_t *l, int16_t *r)
{
    s->out[0] = s->out[1] = 0;

    if (!s->error && (rate > 0)) {
        s->frac += s->clock % rate;
        s->budget += (s->clock / rate) + (s->frac / rate);
        s->frac %= rate;

        while ((s->budget > 0) && !s->error) {
            const int from = s->pc;

            svs_step(s);
            s->budget--;
            if (s->startup > 0)
                s->startup--;
            else if (svs_waiting(s, from))
                s->budget = 0;
        }

        if (!s->startup) {
            svs_run_interrupt(s, SVS_ENTRY_OUTPUT);
            /* One byte an interrupt; the UART paces them. */
            if (s->midi_count)
                svs_run_interrupt(s, SVS_ENTRY_MIDI);
        }
    }

    *l = s->out[0];
    *r = s->out[1];
}

void
svs_midi(svs_t *s, uint8_t val)
{
    if (s->midi_count < SVS_MIDI_QUEUE) {
        s->midi[(s->midi_head + s->midi_count) % SVS_MIDI_QUEUE] = val;
        s->midi_count++;
    }
}

void
svs_set_reverb(svs_t *s, int fitted)
{
    s->reverb = !!fitted;
}

/* An instruction a clock. That is what makes the chip a 32-voice one: at half
   of it the program runs out of time and lets notes go from eight on with the
   reverb and the chorus. */
void
svs_set_clock(svs_t *s, int hz)
{
    s->clock = hz;
}

const char *
svs_error(const svs_t *s, uint16_t *pc)
{
    if (pc != NULL)
        *pc = s->error_pc;
    return s->error;
}

/* The program checks the processor itself: every failure jumps to one place,
   from where the test goes on here. It ends in a jump to itself. */
int
svs_selftest(svs_t *s, int *failed)
{
    const int start = 0x6758 / 2;
    const int fail  = 0x76b0 / 2;
    int       n     = 0;
    int       end   = 0;

    svs_reset(s);
    *failed = 0;
    s->pc   = start;

    for (int i = 0; (i < 200000) && !end && !s->error; i++) {
        const int at    = s->pc;
        const int check = ((s->program[at & 0x3fff] & 0xf07f) == 0xc010) && (s->program[(at + 1) & 0x3fff] == (fail * 2));

        svs_step(s);
        end = (s->pc == at);
        if (check) {
            n++;
            if ((s->pc == fail) || s->ndelays) {
                (*failed)++;
                s->ndelays = 0;
                s->pc      = at + 2;
            }
        }
    }

    return end ? n : 0;
}

void
svs_reset(svs_t *s)
{
    memset(s->x, 0, sizeof(s->x));
    memset(s->y, 0, sizeof(s->y));
    memset(s->port, 0, sizeof(s->port));
    memset(s->r, 0, sizeof(s->r));
    memset(s->ring, 0, sizeof(s->ring));
    memset(s->out, 0, sizeof(s->out));
    s->acc = s->sine = 0;
    s->res           = 1;
    s->carry = s->overflow = s->pc = s->repeat = 0;
    s->phase                                   = 0;
    s->gain                                    = 0;
    s->stream_on[0] = s->stream_on[1] = 0;
    s->nloops = s->ndelays = s->nstack = s->in_irq = 0;
    s->fetch_addr                                  = 0;
    s->fetch_first = s->fetch_value = 0;
    s->ring_latch                   = 0;
    s->midi_head = s->midi_count = 0;
    s->startup                   = SVS_STARTUP;
    s->budget = s->frac = 0;
    s->active           = 1;
    s->wait_pc          = -1;
    s->error            = NULL;
    s->error_pc         = 0;
}

svs_t *
svs_init(const uint16_t *program, svs_read_t read, void *priv)
{
    svs_t *s = calloc(1, sizeof(svs_t));

    memcpy(s->program, program, sizeof(s->program));
    s->read = read;
    s->priv = priv;
    s->clock = SVS_CLOCK;
    svs_reset(s);

    return s;
}

void
svs_close(svs_t *s)
{
    free(s);
}
