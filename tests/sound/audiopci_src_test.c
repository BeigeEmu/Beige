/* ES1371 Sample Rate Converter interface (10h): the SRC state bits 18:16 shown
   while SRC_STATE_EXPOSE is set. The production register handlers, a zeroed
   device and no machine around them. */
#include "../../src/sound/snd_audiopci.c"

static unsigned checks, failures;

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        failures++; \
    } \
} while (0)

#define STATE(v) ((v) & 0x00870000)

static es137x_t dev;

static uint32_t
rd(void)
{
    return es137x_inl(0x10, &dev);
}

static void
wr(uint32_t v)
{
    es137x_outl(0x10, v, &dev);
}

/* Linux snd_es1371_src_read(): address | 10000h, wait until (r & 870000h) == 10000h. */
static int
linux_src_read(uint8_t reg, uint16_t *data)
{
    wr(((uint32_t) reg << 25) | 0x10000);
    for (int i = 0; i < 0x1000; i++) {
        uint32_t r = rd();
        if (STATE(r) == 0x10000) {
            *data = r & 0xffff;
            wr((uint32_t) reg << 25);
            return i + 1;
        }
    }
    return 0;
}

/* Linux/FreeBSD codec write and Creative's NT4 ES137140.SYS: expose, wait for
   state 0, then for state 1. Returns reads used, 0 on a timeout. */
static int
codec_write_wait(void)
{
    int n = 0, i;
    wr(0x10000);
    for (i = 0; i < 0x1000; i++, n++)
        if (STATE(rd()) == 0)
            break;
    if (i == 0x1000)
        return 0;
    n++;
    for (i = 0; i < 0x1000; i++, n++)
        if (STATE(rd()) == 0x10000)
            break;
    if (i == 0x1000)
        return 0;
    return n + 1;
}

int
main(void)
{
    uint16_t data = 0;

    dev.type = AUDIOPCI_ES1371;

    /* Not exposed: bits 18:16 read 0, busy never set. */
    wr(0x7c << 25);
    CHECK(STATE(rd()) == 0);
    CHECK(STATE(rd()) == 0);

    /* RAM write, then a read the way Linux and Ensoniq's VxD do it: the first
       read after the expose write is state 1, with the RAM data. */
    wr((0x7cu << 25) | SRC_RAM_WE | 0x1234);
    CHECK(linux_src_read(0x7c, &data) == 1);
    CHECK(data == 0x1234);

    /* The state moves: 1, 0, 1, 0 ... while exposed. */
    wr(0x10000);
    CHECK(STATE(rd()) == 0x10000);
    CHECK(STATE(rd()) == 0);
    CHECK(STATE(rd()) == 0x10000);

    /* Creative's NT4 driver waits for 0 with no timeout, then for 1. */
    CHECK(codec_write_wait() > 0);
    CHECK(codec_write_wait() <= 3);

    /* Control bits 22:19 read back; busy (23) stays clear. */
    wr(0x00780000 | 0x10000);
    CHECK((rd() & 0x00f80000) == 0x00780000);
    CHECK((rd() & 0x00f80000) == 0x00780000);

    if (failures) {
        fprintf(stderr, "audiopci_src: %u of %u checks failed\n", failures, checks);
        return 1;
    }
    printf("audiopci_src: %u checks passed\n", checks);
    return 0;
}
