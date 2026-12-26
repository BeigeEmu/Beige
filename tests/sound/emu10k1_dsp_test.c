/* Beige: the SB Live!'s EMU10K1 DSP operations (richardg867's, snd_emu10k1.c), on
   the production code with no machine around it: the cases his commits name
   (MACS1/MACW1 with X = Y = 0x80000000, LOG of 0 and -1 at exponent 31, INTERP's
   Y - A up to 2^32, the 36-bit accumulator, the borrow flag), the arithmetic of
   the multiply-accumulates, LOG/EXP at exponent 0 and their round trip, and the
   tests (LIMIT, TSTNEG, SKIP); and the decode of a microcode word's fields (his file
   took the opcode's bit position from EMU_NAME, which made every instruction MACS here). */
#include "../../src/sound/snd_emu10k1.c"

static unsigned checks, failures;

#define CHECK(expr)                                                \
    do {                                                           \
        checks++;                                                  \
        if (!(expr)) {                                             \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                            \
        }                                                          \
    } while (0)

#define FLAG_S 0x10
#define FLAG_B 0x02
#define FLAG_N 0x01

static emu10k1_dsp_state_t st;

static int32_t
run(int op, int64_t a, int32_t x, int32_t y)
{
    memset(&st, 0, sizeof(st));
    return emu10k1_dsp_op(&st, op, a, x, y);
}

static void
test_mac(void)
{
    /* 0.5 * 0.5 = 0.25 in Q31. */
    CHECK(run(0x0, 0, 0x40000000, 0x40000000) == 0x20000000);
    CHECK(!(st.flags & FLAG_S));
    /* MACS1 subtracts. */
    CHECK(run(0x1, 0x20000000, 0x40000000, 0x40000000) == 0);

    /* X = Y = 0x80000000: -1 * -1 = 1 saturates in MACS... */
    CHECK(run(0x0, 0, (int32_t) 0x80000000, (int32_t) 0x80000000) == 0x7fffffff);
    CHECK(st.flags & FLAG_S);
    /* ...and is exactly -1 in MACS1 (negated after widening). */
    CHECK(run(0x1, 0, (int32_t) 0x80000000, (int32_t) 0x80000000) == (int32_t) 0x80000000);
    CHECK(!(st.flags & FLAG_S));
    CHECK(st.acc == -2147483648LL);

    /* MACW wraps instead of saturating, but still sets S. */
    CHECK(run(0x2, 0x7fffffff, 0x40000000, 0x40000000) == (int32_t) (0x7fffffffu + 0x20000000u));
    CHECK(st.flags & FLAG_S);
    CHECK(run(0x3, 0, (int32_t) 0x80000000, (int32_t) 0x80000000) == (int32_t) 0x80000000);

    /* The product's low bits stay in the accumulator's fraction, unsaturated. */
    run(0x0, 0, 1, 1); /* 2^-62 of full scale: integer 0, fraction 1 */
    CHECK(st.acc == 0);
    CHECK(st.frac == 1);

    /* The accumulator's integer part is 36 bits and wraps around. */
    CHECK(emu10k1_dsp_wrap(1LL << 35) == -(1LL << 35));
    CHECK(emu10k1_dsp_wrap((1LL << 35) - 1) == (1LL << 35) - 1);

    /* Borrow: set with both operands positive or zero, never with both negative,
       and with mixed signs when the result is negative. */
    run(0x0, 1, 0, 0);
    CHECK(st.flags & FLAG_B);
    run(0x0, -1, (int32_t) 0x80000000, 0x40000000);
    CHECK(!(st.flags & FLAG_B));
    run(0x0, -2, 0x40000000, 0x40000000); /* -2 + 2^29: positive */
    CHECK(!(st.flags & FLAG_B));
    run(0x0, 1, (int32_t) 0x80000000, 0x40000000); /* 1 - 2^30: negative */
    CHECK(st.flags & FLAG_B);
}

static void
test_logexp(void)
{
    /* LOG passes 0 and -1 through with the maximum exponent of 31. */
    CHECK(run(0xc, 0, 31, 0) == 0);
    CHECK(run(0xc, -1, 31, 0) == -1);

    /* Exponent 0: LOG halves, EXP doubles (and adds 1 to a negative value). */
    CHECK(run(0xc, 0x1000, 0, 0) == 0x800);
    CHECK(run(0xd, 0x800, 0, 0) == 0x1000);
    CHECK(run(0xd, -0x800, 0, 0) == -0x1000 + 1);

    /* EXP undoes LOG to within the bits LOG keeps, for values the exponent
       reaches (below that, LOG has a fixed step instead). */
    for (int exp = 1; exp < 32; exp++) {
        for (int64_t vv = 0x00010000; vv < 0x7fff0000; vv = vv * 3 + 0x1235) {
            int32_t v = (int32_t) vv;
            if ((exp - (31 - emu10k1_msb(v))) < 0)
                continue;
            int32_t l = run(0xc, v, exp, 0);
            int32_t e = run(0xd, l, exp, 0);
            int     bits = 31 - (emu10k1_msb(exp) + 1); /* mantissa bits after the exponent */
            int64_t err  = (int64_t) v - e;
            if (err < 0)
                err = -err;
            CHECK(err <= ((int64_t) v >> (bits - 1)) + 1);
            if (err > ((int64_t) v >> (bits - 1)) + 1) {
                fprintf(stderr, "  exp %d v %08X log %08X exp %08X\n", exp, (unsigned) v, (unsigned) l, (unsigned) e);
                return;
            }
        }
    }
}

static void
test_interp(void)
{
    /* A + X * (Y - A). */
    CHECK(run(0xe, 0, 0x40000000, 0x40000000) == 0x20000000);
    CHECK(run(0xe, 0x40000000, 0, 0) == 0x40000000);
    /* Y - A reaches 2^32 - 1 without wrapping negative: A = -1.0, Y = ~1.0, X = 0.5. */
    CHECK(run(0xe, (int32_t) 0x80000000, 0x40000000, 0x7fffffff) == -1);
}

static void
test_tests(void)
{
    /* LIMIT: X if A >= Y, else Y; LIMIT1 the other way round. */
    CHECK(run(0xa, 10, 111, 5) == 111);
    CHECK(!(st.flags & FLAG_B));
    CHECK(run(0xa, 3, 111, 5) == 5);
    CHECK(st.flags & FLAG_B);
    CHECK(run(0xb, 10, 111, 5) == 5);
    CHECK(run(0xb, 3, 111, 5) == 111);

    /* TSTNEG: X, complemented when A < Y. */
    CHECK(run(0x9, 10, 0x1234, 5) == 0x1234);
    CHECK(run(0x9, 3, 0x1234, 5) == ~0x1234);

    /* ANDXOR. */
    CHECK(run(0x8, 0xff00ff, 0x0f0f0f, 0x101010) == ((0xff00ff & 0x0f0f0f) ^ 0x101010));

    /* SKIP: with no flags, the always-skip pattern 0x7fffffff skips Y instructions. */
    run(0xf, 0, 0x7fffffff, 3);
    CHECK(st.skip == 3);
    /* An OR of an empty AND never skips. */
    run(0xf, 0, 0, 3);
    CHECK(st.skip == 0);
}

static void
test_decode(void)
{
    /* Microcode: odd word = op << 20 | R << 10 | A, even word = X << 10 | Y. */
    emu10k1_t *dev = calloc(1, sizeof(emu10k1_t));
    for (int op = 0; op < 16; op++) {
        int pc = op * 3;
        int r = 0x100 + op, a = 0x120 + op, x = 0x140 + op, y = 0x160 + op;
        dev->indirect_regs[0x400 + (pc << 1)]     = (x << 10) | y;
        dev->indirect_regs[0x400 + (pc << 1) + 1] = (op << 20) | (r << 10) | a;
        emu10k1_dsp_decode_insn(dev, pc);
        CHECK(dev->dsp.code[pc].op == op);
        CHECK(dev->dsp.code[pc].r == r);
    }
    free(dev);
}

/* Interrupt flags: a forced interrupt lasts as long as its enable bit, and enabling
   the MIDI transmit interrupt raises it, as the transmit buffer is always empty.
   Flattened, so that the register write folds to these two registers and the rest
   of the card need not be linked. */
__attribute__((flatten)) static void
test_irq(void)
{
    emu10k1_t *dev = calloc(1, sizeof(emu10k1_t));

    dev->type = EMU10K1;
    emu10k1_writeb_io(0x0e, 0x10, dev); /* INTE_FORCEINT */
    CHECK(AS_U32(dev->io_regs[0x08]) == 0x00400000);
    emu10k1_writeb_io(0x0e, 0x00, dev);
    CHECK(AS_U32(dev->io_regs[0x08]) == 0);

    emu10k1_writeb_io(0x0c, 0x02, dev); /* INTE_MIDITXENABLE */
    CHECK(AS_U32(dev->io_regs[0x08]) == 0x00000100);
    emu10k1_writeb_io(0x09, 0x01, dev); /* acknowledged: not raised again while it stays enabled */
    emu10k1_writeb_io(0x0c, 0x02, dev);
    CHECK(AS_U32(dev->io_regs[0x08]) == 0);

    /* Linux's handler writes the next byte, then acknowledges: the byte's own
       interrupt comes once it has left, and only while enabled. */
    emu10k1_writeb_io(0x18, 0x90, dev);
    CHECK(AS_U32(dev->io_regs[0x08]) == 0);
    emu10k1_writeb_io(0x09, 0x01, dev);
    emu10k1_mpu0_tx_empty(dev);
    CHECK(AS_U32(dev->io_regs[0x08]) == 0x00000100);
    emu10k1_writeb_io(0x09, 0x01, dev);
    emu10k1_writeb_io(0x0c, 0x00, dev);
    emu10k1_mpu0_tx_empty(dev);
    CHECK(AS_U32(dev->io_regs[0x08]) == 0);
    free(dev);
}

int
main(void)
{
    test_irq();
    test_decode();
    test_mac();
    test_logexp();
    test_interp();
    test_tests();

    printf("emu10k1_dsp: %u checks, %u failed\n", checks, failures);
    return failures ? 1 : 0;
}
