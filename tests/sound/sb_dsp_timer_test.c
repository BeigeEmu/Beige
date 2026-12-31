/* The SB16's DSP timer (commands 4Eh and 4Fh), through the DSP's own ports. */
#include "../../src/sound/snd_sb_dsp.c"

/* Host services the ports above can reach but this test does not use. */
uint64_t TIMER_USEC;
uint64_t tsc;
int      sound_pos_global;

void azt2316a_enable_wss(uint8_t enable, void *priv) { (void) enable; (void) priv; abort(); }
void azt2320_enable_wss(uint8_t enable, void *priv) { (void) enable; (void) priv; abort(); }
void aztpr16_wss_mode(uint8_t mode, void *priv) { (void) mode; (void) priv; abort(); }
void dma_set_drq(int channel, int set) { (void) channel; (void) set; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }
void fifo_reset(void *priv) { (void) priv; }
void midi_tx_write(midi_tx_t *tx, uint8_t val) { (void) tx; (void) val; abort(); }
void mpu401_setirq(mpu_t *mpu, int irq) { (void) mpu; (void) irq; abort(); }
int sound_clock_pos(const int *clock) { (void) clock; return 0; }

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    (void) start_timer;
    timer->callback = callback;
    timer->priv     = priv;
}

void
timer_enable(pc_timer_t *timer)
{
    timer->flags |= TIMER_ENABLED;
}

void
timer_disable(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
}

static unsigned checks, failures;
static int      line, edges;

#define CHECK(expr)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(expr)) {                                                  \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);  \
            failures++;                                                 \
        }                                                               \
    } while (0)

static void
irq_line(void *priv, int set)
{
    (void) priv;
    if (set && !line)
        edges++;
    line = set;
}

static void
make(sb_dsp_t *dsp, int type, int subtype)
{
    memset(dsp, 0, sizeof(*dsp));
    dsp->sb_type      = type;
    dsp->sb_subtype   = subtype;
    dsp->sb_data_stat = -1;
    dsp->state        = DSP_S_NORMAL;
    dsp->irq_update   = irq_line;
    timer_add(&dsp->wb_timer, NULL, dsp, 0);
    timer_add(&dsp->dsp_timer, sb_dsp_timer_poll, dsp, 0);
    line = edges = 0;
}

static void
command(sb_dsp_t *dsp, uint8_t cmd, int count)
{
    sb_write(0x22c, cmd, dsp);
    if (count >= 0) {
        sb_write(0x22c, count & 0xff, dsp);
        sb_write(0x22c, count >> 8, dsp);
    }
}

/* Let the timer run out, as the emulator's timer list does. */
static void
expire(sb_dsp_t *dsp)
{
    dsp->dsp_timer.flags &= ~TIMER_ENABLED;
    sb_dsp_timer_poll(dsp);
}

int
main(void)
{
    static sb_dsp_t dsp;

    TIMER_USEC = 1000;

    /* What the OS/2 driver sends: 4Eh 0001h, then 4Fh 07D0h, one tick per millisecond. */
    make(&dsp, SBAWE32_DSP_413, SB_SUBTYPE_DEFAULT);
    command(&dsp, 0x4e, 1);
    CHECK(timer_is_enabled(&dsp.dsp_timer) && !dsp.dsp_timer_reload);
    CHECK(dsp.dsp_timer_period == 1000); /* 2 counts of 0.5 us */
    command(&dsp, 0x4f, 2000);
    CHECK(timer_is_enabled(&dsp.dsp_timer) && dsp.dsp_timer_reload);
    CHECK(dsp.dsp_timer_period == 1000500);
    CHECK(!line);

    /* It repeats, and 2xDh acknowledges it. */
    for (int i = 1; i <= 3; i++) {
        expire(&dsp);
        CHECK(line && (edges == i) && dsp.sb_irq_dsptimer);
        CHECK(timer_is_enabled(&dsp.dsp_timer));
        sb_read(0x22d, &dsp);
        CHECK(!line && !dsp.sb_irq_dsptimer);
    }

    /* 4Fh while it repeats stops it and takes no count: the next byte is a command. */
    sb_write(0x22c, 0x4f, &dsp);
    CHECK(!timer_is_enabled(&dsp.dsp_timer) && !dsp.dsp_timer_reload);
    CHECK(dsp.sb_data_stat == -1);
    command(&dsp, 0x4f, 100);
    CHECK(timer_is_enabled(&dsp.dsp_timer) && dsp.dsp_timer_reload);

    /* 4Eh turns the repeating timer into a single run. */
    command(&dsp, 0x4e, 0xffff);
    CHECK(dsp.dsp_timer_period == 32768000);
    expire(&dsp);
    CHECK(line && !timer_is_enabled(&dsp.dsp_timer));
    sb_read(0x22d, &dsp);
    CHECK(!line);

    /* With an 8-bit transfer's interrupt waiting too, each acknowledges only its own. */
    sb_irq(&dsp, 1);
    expire(&dsp);
    CHECK(line && dsp.sb_irq8 && dsp.sb_irq_dsptimer);
    sb_read(0x22e, &dsp);
    CHECK(line && !dsp.sb_irq8 && dsp.sb_irq_dsptimer);
    CHECK(edges == 6); /* 3 ticks, the single run, the transfer, and raised again for the timer */
    sb_irq(&dsp, 1);
    sb_read(0x22d, &dsp);
    CHECK(line && dsp.sb_irq8 && !dsp.sb_irq_dsptimer);
    sb_read(0x22e, &dsp);
    CHECK(!line);

    /* A Sound Blaster Pro and a clone have no such timer. */
    make(&dsp, SBPRO_DSP_302, SB_SUBTYPE_DEFAULT);
    sb_write(0x22c, 0x4f, &dsp);
    CHECK(!timer_is_enabled(&dsp.dsp_timer) && (dsp.sb_data_stat == -1));
    make(&dsp, SB16_DSP_405, SB_SUBTYPE_YMF7XX);
    sb_write(0x22c, 0x4e, &dsp);
    CHECK(!timer_is_enabled(&dsp.dsp_timer) && (dsp.sb_data_stat == -1));

    printf("%u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
