/* The Yamaha DS-1's engine (snd_ds1.c): one-shot and looped voices, the
   low-pass filter and its state, effect sends and slots, capture, the output
   to the sound handler, the rear pair, S/PDIF, the SB Pro mixer's levels and
   the SB DMA paths. The production code with guest memory and the few calls
   it makes stood in for. */
#include "../../src/sound/snd_ds1.c"

static unsigned checks, failures;

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        failures++; \
    } \
} while (0)

/* --- Stand-ins ----------------------------------------------------------- */

#define MEM_SIZE 0x100000

static uint8_t mem[MEM_SIZE];
static int     inputs_open;
static int     input_rate = 48000;
static int     attn_pcm = 32768, attn_master = 32768, attn_rear = 32768;
static int     board_sblink, ddma_mapped, pcpci_routed = 1;
static int     dma_calls;
static ds1_t   dev;
static sb_t    sb;
static ac97_codec_t *codec_there = (ac97_codec_t *) &mem[0]; /* only its address is used */

uint64_t  TIMER_USEC = 1ULL << 32;
uint64_t  tsc;

void dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int t) { (void) t; for (uint32_t i = 0; i < n; i++) d[i] = mem[(a + i) % MEM_SIZE]; }
void dma_bm_write(uint32_t a, const uint8_t *d, uint32_t n, int t) { (void) t; for (uint32_t i = 0; i < n; i++) mem[(a + i) % MEM_SIZE] = d[i]; }
uint32_t mem_readl_phys(uint32_t a) { uint32_t v; dma_bm_read(a, (uint8_t *) &v, 4, 4); return v; }
void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }
void sound_in_start_input(void) { inputs_open++; }
void sound_in_stop_input(void) { inputs_open--; }
int  sound_backend_input_get_rate(void) { return input_rate; }
int  pcpci_channel_is_routed(uint8_t ch) { return pcpci_routed && (ch == 1); }
int  ddma_channel_is_mapped(uint8_t ch, uint16_t base) { return ddma_mapped && (ch == 1) && (base == 0x0f00); }
uintptr_t machine_has_flags_64(int m, uintptr_t f) { (void) m; return board_sblink && (f == MACHINE_SBLINK); }
void picint_common(uint16_t n, int l, int s, uint8_t *i) { (void) n; (void) l; (void) s; (void) i; }
void pci_irq(uint8_t s, uint8_t p, int l, int set, uint8_t *st) { (void) s; (void) p; (void) l; (void) set; (void) st; }

void
ac97_codec_getattn(void *priv, uint8_t reg, int *l, int *r)
{
    (void) priv;
    *l = *r = (reg == 0x02) ? attn_master : ((reg == 0x18) ? attn_pcm : ((reg == 0x38) ? attn_rear : 32768));
}

void
ac97_codec_record_input(int16_t *dst, const int16_t *host, int f)
{
    memset(dst, 0, AC97_IN_CH * sizeof(int16_t));
    dst[AC97_IN_HOST]     = host[f * 2];
    dst[AC97_IN_HOST + 1] = host[f * 2 + 1];
}

void
ac97_codec_record_frame(ac97_codec_t *c, const int *in, const int *pcm, int *l, int *r)
{
    (void) c;
    (void) pcm;
    *l = in[AC97_IN_HOST];
    *r = in[AC97_IN_HOST + 1];
}

void sb_ct1345_mixer_reset(sb_t *s) { memset(s->mixer_sbpro.regs, 0, sizeof(s->mixer_sbpro.regs)); s->mixer_sbpro.index = 0; }
uint8_t sb_ct1345_mixer_read(uint16_t a, void *p) { sb_t *s = (sb_t *) p; return (a & 1) ? s->mixer_sbpro.regs[s->mixer_sbpro.index] & 0xee : s->mixer_sbpro.index; }

void
sb_ct1345_mixer_write(uint16_t a, uint8_t v, void *p)
{
    sb_t *s = (sb_t *) p;

    if (a & 1) {
        s->mixer_sbpro.regs[s->mixer_sbpro.index] = v;
        s->mixer_sbpro.master_l = s->mixer_sbpro.voice_l = s->mixer_sbpro.fm_l = 0.123; /* its own levels */
    } else
        s->mixer_sbpro.index = v;
}

/* --- The guest's side ---------------------------------------------------- */

#define TABLE   0x1000
#define BANKS   0x2000
#define RECTAB  0x3000
#define EFFTAB  0x3400
#define WAVE    0x10000
#define RECBUF  0x20000
#define ADCBUF  0x30000
#define EFFBUF  0x40000
#define ONE     0x40000000u
#define SPEED1  0x10000000u

static void put32(uint32_t a, uint32_t v) { memcpy(&mem[a], &v, 4); }
static uint32_t get32(uint32_t a) { uint32_t v; memcpy(&v, &mem[a], 4); return v; }
static void put16(uint32_t a, int v) { int16_t s = (int16_t) v; memcpy(&mem[a], &s, 2); }
static int get16(uint32_t a) { int16_t s; memcpy(&s, &mem[a], 2); return s; }
static void reg(uint32_t r, uint32_t v) { for (int i = 0; i < 4; i++) dev.mmio[r + i] = v >> (i * 8); }
static uint32_t bank(int n, int field) { return BANKS + (n * DS1_PLAY_BANK_SIZE * 4) + (field * 4); }
static void both(int field, uint32_t v) { put32(bank(0, field), v); put32(bank(1, field), v); }

static void
setup(int type)
{
    memset(mem, 0, sizeof(mem));
    memset(&dev, 0, sizeof(dev));
    memset(&sb, 0, sizeof(sb));
    inputs_open = 0;
    input_rate  = 48000;
    attn_pcm = attn_master = attn_rear = 32768;
    dev.type         = type;
    dev.sb           = &sb;
    dev.codec        = codec_there;
    dev.in_rate      = 48000;
    dev.sb_dma_state = -1;
    dev.pci_regs[4]  = 0x04;
    ds1_update_volumes(&dev);

    reg(REG_NATIVEDACOUTVOL, 0x3fff3fff);
    reg(REG_PLAYCTRLBASE, TABLE);
    reg(REG_RECCTRLBASE, RECTAB);
    reg(REG_EFFCTRLBASE, EFFTAB);
    put32(TABLE, 1);
    put32(TABLE + 4, BANKS);
    both(PB_BASE, WAVE);
    both(PB_LOOP_END, 100);
    both(PB_DELTA, SPEED1);
    both(PB_DELTA_END, SPEED1);
    both(PB_LPFK, ONE);
    both(PB_LPFK_END, ONE);
    both(PB_LPFQ, ONE);
    both(PB_EG_GAIN, ONE);
    both(PB_EG_GAIN_END, ONE);
    both(PB_LEFT_GAIN, ONE);
    both(PB_LEFT_GAIN_END, ONE);
    both(PB_RIGHT_GAIN, ONE);
    both(PB_RIGHT_GAIN_END, ONE);
}

static void
run(void)
{
    dev.mmio[REG_CONFIG] = 1;
    dev.mmio[REG_MODE]   = 3;
    ds1_engine_update(&dev);
}

/* A frame as the drivers run it: the switch asked for each time. */
static void
frame(void)
{
    dev.mmio[REG_MODE] |= 2;
    ds1_frame(&dev);
}

/* --- Tests --------------------------------------------------------------- */

static void
test_loop(void)
{
    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, i * 100);
    run();
    frame();
    CHECK(dev.mix[0] == 0.0);
    CHECK(dev.mix[2 * 99] == 9900.0);
    CHECK(dev.mix[2 * 100] == 0.0);
    CHECK(dev.mix[2 * 255 + 1] == 5500.0);
    /* The state is in the bank that plays next. */
    CHECK(dev.bank == 1);
    CHECK(get32(bank(1, PB_START)) == 56);
    CHECK(get32(bank(1, PB_LOOP_COUNT)) == 2);
    CHECK(get32(bank(0, PB_START)) == 0);
    CHECK(dev.status & 0x80000000);
    frame();
    CHECK(dev.mix[0] == 5600.0);
    CHECK(get32(bank(0, PB_START)) == (56 + 256) % 100);

    /* Not asked for: no switch and no interrupt; the voice goes on. */
    dev.status = 0;
    ds1_frame(&dev);
    CHECK(dev.bank == 0);
    CHECK(dev.status == 0);
    CHECK(get32(bank(0, PB_START)) == (12 + 256) % 100);

    /* Half speed interpolates, across the loop too. */
    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, i * 100);
    both(PB_DELTA, SPEED1 / 2);
    both(PB_DELTA_END, SPEED1 / 2);
    run();
    frame();
    CHECK(dev.mix[2 * 3] == 150.0);
    CHECK(dev.mix[2 * 199] == 4950.0);
}

static void
test_formats(void)
{
    setup(DS1_YMF724);
    /* 8-bit stereo, the right channel. */
    both(PB_FORMAT, 0x80010001);
    for (int i = 0; i < 100; i++) {
        mem[WAVE + i * 2]     = 0x80;
        mem[WAVE + i * 2 + 1] = 0xc0;
    }
    run();
    frame();
    CHECK(dev.mix[0] == 16384.0);
    CHECK(dev.mix[2 * 255] == 16384.0);

    /* The gains glide over the frame. */
    setup(DS1_YMF724);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 25600);
    both(PB_EG_GAIN, 0);
    run();
    frame();
    CHECK(dev.mix[0] == 0.0);
    CHECK(fabs(dev.mix[2 * 128] - 12800.0) < 0.01);
    CHECK(get32(bank(1, PB_EG_GAIN)) == ONE);
}

static void
test_oneshot(void)
{
    /* loop_start = loop_end: played once, then silent at the end. */
    setup(DS1_YMF754);
    both(PB_LOOP_START, 300);
    both(PB_LOOP_END, 300);
    for (int i = 0; i < 400; i++)
        put16(WAVE + i * 2, 1000);
    run();
    frame();
    CHECK(dev.mix[0] == 1000.0);
    CHECK(dev.mix[2 * 255] == 1000.0);
    CHECK(get32(bank(1, PB_LOOP_COUNT)) == 0);
    frame();
    CHECK(dev.mix[2 * 43] == 1000.0);
    CHECK(dev.mix[2 * 44] == 0.0);
    CHECK(dev.mix[2 * 255] == 0.0);
    CHECK(get32(bank(0, PB_START)) == 300);
    CHECK(get32(bank(0, PB_LOOP_COUNT)) == 1);
    frame();
    CHECK(dev.mix[0] == 0.0);
    CHECK(get32(bank(1, PB_START)) == 300);
    CHECK(get32(bank(1, PB_LOOP_COUNT)) == 1);

    /* No buffer: silence, whatever address 0 holds. */
    setup(DS1_YMF754);
    put16(0, 1234);
    both(PB_BASE, 0);
    run();
    frame();
    CHECK(dev.mix[0] == 0.0);
}

static double
sine_level(double hz, uint32_t k)
{
    double sum = 0.0;

    setup(DS1_YMF754);
    both(PB_LOOP_END, 4800);
    both(PB_LPFK, k);
    both(PB_LPFK_END, k);
    for (int i = 0; i < 4800; i++)
        put16(WAVE + i * 2, (int) lrint(10000.0 * sin(2.0 * M_PI * hz * i / 48000.0)));
    run();
    for (int f = 0; f < 40; f++) {
        frame();
        if (f >= 20)
            for (int i = 0; i < 256; i++)
                sum += dev.mix[i * 2] * dev.mix[i * 2];
    }
    return sqrt(sum / (20 * 256)) * sqrt(2.0) / 10000.0;
}

static void
test_filter(void)
{
    double split;

    /* Open: untouched. Linux's coefficient for an 8000 Hz voice: a low tone
       passes, a high one does not. */
    CHECK(fabs(sine_level(10000.0, ONE) - 1.0) < 0.001);
    CHECK(sine_level(200.0, 0x18b20000) > 0.95);
    CHECK(sine_level(12000.0, 0x18b20000) < 0.15);
    CHECK(sine_level(12000.0, 0x18b20000) < sine_level(4000.0, 0x18b20000));

    /* The state crosses frames in the bank: a step's rise goes on. */
    setup(DS1_YMF754);
    both(PB_LPFK, 0x00570000);
    both(PB_LPFK_END, 0x00570000);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 20000);
    run();
    frame();
    split = dev.mix[2 * 255];
    CHECK(split > 0.0 && split < 20000.0);
    CHECK((int32_t) get32(bank(1, PB_LPFD2)) != 0);
    CHECK((int32_t) get32(bank(0, PB_LPFD2)) == 0);
    frame();
    CHECK(dev.mix[0] > split);
    CHECK(dev.mix[0] - split < 200.0);

    /* Any lpfQ stays stable. */
    for (int q = 0; q < 6; q++) {
        static const uint32_t qs[6] = { 0, 1, 0x10000000, 0x31390000, 0x7fffffff, 0x80000000 };
        setup(DS1_YMF754);
        both(PB_LPFQ, qs[q]);
        both(PB_LPFK, ONE);
        for (int i = 0; i < 100; i++)
            put16(WAVE + i * 2, (i & 1) ? 32767 : -32768);
        run();
        for (int f = 0; f < 50; f++)
            frame();
        CHECK(fabs(dev.mix[2 * 200]) < 200000.0);
    }
}

static void
test_effects(void)
{
    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 8000);
    for (int e = 0; e < 3; e++) {
        both(PB_EFF1_GAIN + e, ONE >> (e + 1));
        both(PB_EFF1_GAIN_END + e, ONE >> (e + 1));
    }
    for (int s = 0; s < 5; s++)
        for (int b = 0; b < 2; b++) {
            put32(EFFTAB + ((s * 2 + b) * 16), EFFBUF + (s * 0x1000));
            put32(EFFTAB + ((s * 2 + b) * 16) + 4, 300);
        }
    reg(REG_MAPOFEFFECT, 0x1d); /* not slot 1 */
    run();
    frame();
    CHECK(get16(EFFBUF) == 4000);
    CHECK(get16(EFFBUF + 255 * 2) == 4000);
    CHECK(get16(EFFBUF + 256 * 2) == 0);
    CHECK(get16(EFFBUF + 0x1000) == 0);
    CHECK(get16(EFFBUF + 0x2000) == 1000);
    CHECK(get16(EFFBUF + 0x3000) == 2000);
    CHECK(get16(EFFBUF + 0x4000) == 1000);
    CHECK(get32(EFFTAB + 16 + 8) == 256); /* the next bank's start */
    CHECK(get32(EFFTAB + 8) == 0);
    frame();
    CHECK(get32(EFFTAB + 8) == 212);
    CHECK(get16(EFFBUF + 299 * 2) == 4000);
    CHECK(get16(EFFBUF + 300 * 2) == 0); /* wrapped, not past the end */
}

static void
rec_bank(int slot, uint32_t buf, uint32_t size)
{
    for (int b = 0; b < 2; b++) {
        put32(RECTAB + ((slot * 2 + b) * 16), buf);
        put32(RECTAB + ((slot * 2 + b) * 16) + 4, size);
    }
}

static void
feed(int n, int l, int r)
{
    int16_t buf[960 * 2];

    for (int i = 0; i < n; i++) {
        buf[i * 2]     = (int16_t) l;
        buf[i * 2 + 1] = (int16_t) r;
    }
    ds1_put_buffer(buf, n, &dev);
}

static void
test_capture(void)
{
    /* REC: the voices at the native loop volume, 16-bit stereo 48 kHz. */
    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 6000);
    reg(REG_NATIVEDACLOOPVOL, 0x3fff1fff);
    reg(REG_RECSLOTSR, 4095);
    reg(REG_RECFORMAT, 2);
    reg(REG_ADCSLOTSR, 4095);
    reg(REG_ADCFORMAT, 2);
    rec_bank(0, RECBUF, 1024 + 512);
    rec_bank(1, ADCBUF, 0x4000);
    reg(REG_MAPOFREC, 1);
    run();
    CHECK(inputs_open == 1);
    put32(RECTAB + 16 + 4, 2048); /* the driver's change to the next bank survives */
    frame();
    CHECK(get16(RECBUF) == 3000);
    CHECK(get16(RECBUF + 2) == 6000);
    CHECK(get32(RECTAB + 16 + 8) == 1024);
    CHECK(get32(RECTAB + 16 + 4) == 2048);
    CHECK(get32(RECTAB + 8) == 0);
    frame();
    CHECK(get32(RECTAB + 8) == 0); /* wrapped at 2048 */
    CHECK(get32(RECTAB + 12) == 1);

    /* The ADC: the host's input, after 40 ms in hand. REC takes it at its
       loop volume on top of the voices. */
    reg(REG_MAPOFREC, 3);
    reg(REG_PRIADCLOOPVOL, 0x3fff3fff);
    reg(REG_NATIVEDACLOOPVOL, 0x3fff3fff);
    feed(960, 1000, -2000);
    frame();
    CHECK(get16(ADCBUF) == 0);
    feed(960, 1000, -2000);
    feed(960, 1000, -2000);
    frame();
    CHECK(get16(ADCBUF + 1024) == 1000);
    CHECK(get16(ADCBUF + 1024 + 2) == -2000);
    frame();
    CHECK(get16(RECBUF) == 7000);
    CHECK(get16(RECBUF + 2) == 4000);

    /* The DS-1E's direct recording has no S/PDIF or ZV signal here. */
    reg(REG_GLOBALCTRL, GLOBALCTRL_DRECSRC);
    memset(&mem[ADCBUF], 0x55, 0x4000);
    frame();
    CHECK(get16(ADCBUF + 3 * 1024) == 0);

    /* The input closes with the engine. */
    dev.mmio[REG_MODE] = 0;
    ds1_engine_update(&dev);
    CHECK(inputs_open == 0);

    /* 8-bit mono at 24 kHz, a host at 44.1 kHz. */
    setup(DS1_YMF744);
    input_rate = 44100;
    reg(REG_ADCSLOTSR, 8191);
    reg(REG_ADCFORMAT, 1);
    rec_bank(1, ADCBUF, 0x4000);
    reg(REG_MAPOFREC, 2);
    run();
    for (int i = 0; i < 4; i++)
        feed(882, 0x2000, 0x4000);
    CHECK(dev.in_rate == 44100);
    frame();
    CHECK(get32(RECTAB + (3 * 16) + 8) == 128);
    CHECK(mem[ADCBUF + 100] == 0xb0);
    CHECK(dev.in_rd == 235); /* 256 frames at 48 kHz */
}

static void
test_output(void)
{
    int32_t out[960 * 2];
    int     bad = 0, first = -1;
    int     lvl;

    /* 256-frame production against 960-frame blocks: no gap once started,
       whichever way the blocks fall. */
    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 6000);
    run();
    for (int blk = 0, made = 0; blk < 200; blk++) {
        while (made + 256 <= (blk + 1) * 960) {
            frame();
            made += 256;
        }
        memset(out, 0, sizeof(out));
        ds1_get_buffer(out, 960, &dev);
        for (int i = 0; i < 960; i++) {
            if ((first < 0) && out[i * 2])
                first = blk * 960 + i;
            if ((first >= 0) && ((out[i * 2] != 6000) || (out[i * 2 + 1] != 6000)))
                bad++;
        }
    }
    CHECK(first >= 0 && first < 960);
    CHECK(bad == 0);
    CHECK(dev.ring_level > 0 && dev.ring_level < 2048);

    /* The volumes, the codec's and the chip's. */
    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 8000);
    attn_pcm    = 16384;
    attn_master = 16384;
    ds1_update_volumes(&dev);
    reg(REG_NATIVEDACOUTVOL, 0x3fff0000);
    run();
    frame();
    CHECK(dev.ring[0] == 0);
    CHECK(dev.ring[1] == 2000);

    /* Nobody listening: the oldest go, no overrun. */
    for (int i = 0; i < 100; i++)
        frame();
    CHECK(dev.ring_level == DS1_RING);

    /* The rear pair: only with 4CHEN, at half with the front. */
    for (int on = 0; on < 2; on++) {
        setup(DS1_YMF754);
        for (int i = 0; i < 100; i++)
            put16(WAVE + i * 2, 8000);
        both(PB_LEFT_GAIN, 0);
        both(PB_LEFT_GAIN_END, 0);
        both(PB_RIGHT_GAIN, 0);
        both(PB_RIGHT_GAIN_END, 0);
        both(PB_EFF2_GAIN, ONE);
        both(PB_EFF2_GAIN_END, ONE);
        both(PB_EFF3_GAIN, ONE / 2);
        both(PB_EFF3_GAIN_END, ONE / 2);
        reg(REG_SECCONFIG, on ? SECCONFIG_4CHEN : 0);
        run();
        frame();
        CHECK(dev.ring[20] == (on ? 4000 : 0));
        CHECK(dev.ring[21] == (on ? 2000 : 0));
    }

    /* S/PDIF: heard only when listened to; effect mode swaps sends 2 and 3;
       a DS-1L has none. */
    for (int mode = 0; mode < 5; mode++) {
        setup((mode == 4) ? DS1_YMF740 : DS1_YMF754);
        for (int i = 0; i < 100; i++)
            put16(WAVE + i * 2, 8000);
        both(PB_EFF2_GAIN, ONE / 4);
        both(PB_EFF2_GAIN_END, ONE / 4);
        both(PB_EFF3_GAIN, ONE / 2);
        both(PB_EFF3_GAIN_END, ONE / 2);
        dev.spdif_listen = 1;
        reg(REG_SPDIFOUTCTRL, (mode == 2) ? SPDIFOUT_EFFECT : ((mode == 0) ? 0 : SPDIFOUT_ENABLE));
        reg(REG_SPDIFOUTSTATUS, (mode == 3) ? SPDIFOUT_NONAUDIO : 0);
        run();
        frame();
        lvl = dev.ring[20];
        CHECK(lvl == ((mode == 1) ? 8000 : ((mode == 2) ? 4000 : 0)));
        CHECK(dev.ring[21] == ((mode == 1) ? 8000 : ((mode == 2) ? 2000 : 0)));
    }

    /* The S/PDIF input, from the host. */
    setup(DS1_YMF744);
    dev.spdif_in_host = 1;
    dev.spdif_listen  = 0;
    reg(REG_SPDIFINCTRL, SPDIFIN_ENABLE);
    reg(REG_SPDIFOUTVOL, 0x3fff3fff);
    run();
    CHECK(inputs_open == 1);
    for (int i = 0; i < 3; i++)
        feed(960, 3000, 4000);
    frame();
    CHECK(dev.ring[0] == 3000);
    CHECK(dev.ring[1] == 4000);
    CHECK(ds1_mmio_readb(REG_SPDIFINCTRL, &dev) == (SPDIFIN_ENABLE | SPDIFIN_RATE_48K));
    CHECK(ds1_mmio_readb(REG_SPDIFINSTATUS, &dev) == SPDIFIN_GENERAL);
    dev.spdif_in_host = 0;
    CHECK(ds1_mmio_readb(REG_SPDIFINCTRL, &dev) == (SPDIFIN_ENABLE | SPDIFIN_NO_LOCK));
    CHECK(ds1_mmio_readb(REG_SPDIFINSTATUS, &dev) == 0);
}

static void
test_table(void)
{
    /* A new play table takes over with the bank switch, not before. */
    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 500);
    put32(0x1800, 0); /* another table: no voices */
    run();
    reg(REG_PLAYCTRLBASE, 0x1800);
    dev.mmio[REG_MODE] &= ~2;
    ds1_frame(&dev);
    CHECK(dev.mix[0] == 500.0);
    frame();
    CHECK(dev.mix[0] == 500.0);
    frame();
    CHECK(dev.mix[0] == 0.0);
}

static void
test_mixer(void)
{
    const sb_ct1345_mixer_t *m = &sb.mixer_sbpro;

    setup(DS1_YMF754);
    ds1_sb_mixer_reset(&dev);
    /* The data sheets: voice 4/4 = 0A24h, MIDI 4/4 = 1013h, 7/7 = 2861h
       and 3FFFh; the formula is one unit off the first. */
    CHECK(labs(lrint(m->voice_l * 16383.0) - 0x0a24) <= 1);
    CHECK(lrint(m->fm_r * 16383.0) == 0x1013);
    CHECK(m->master_l == 1.0);
    ds1_sb_mixer_write(0x224, 0x22, &dev);
    ds1_sb_mixer_write(0x225, 0xff, &dev);
    ds1_sb_mixer_write(0x224, 0x04, &dev);
    ds1_sb_mixer_write(0x225, 0x0f, &dev);
    CHECK(m->voice_l == 0.0);
    CHECK(lrint(m->voice_r * 16383.0) == 0x2861);
    ds1_sb_mixer_write(0x224, 0x26, &dev);
    ds1_sb_mixer_write(0x225, 0xf0, &dev);
    CHECK(m->fm_l == 1.0);
    CHECK(ds1_sb_mixer_read(0x225, &dev) == 0xf1);
    ds1_sb_mixer_write(0x224, 0x00, &dev);
    ds1_sb_mixer_write(0x225, 0x00, &dev);
    CHECK(labs(lrint(m->voice_l * 16383.0) - 0x0a24) <= 1);
}

static int dsp_readb(void *priv) { (void) priv; dma_calls++; return 0x42; }

static void
test_dma(void)
{
    setup(DS1_YMF754);
    sb.dsp.sb_8_dmanum = 1;
    dev.sb_dma_readb   = dsp_readb;
    dma_calls = board_sblink = ddma_mapped = 0;

    CHECK(ds1_sb_dma_readb(&dev) == 0x42); /* the default works everywhere */
    dev.sb_dma_path = DS1_SB_DMA_WIRED;
    CHECK(ds1_sb_dma_readb(&dev) == DMA_NODATA);
    CHECK(dma_calls == 1);
    board_sblink = 1;
    CHECK(ds1_sb_dma_readb(&dev) == 0x42);
    pcpci_routed = 0; /* the chipset gives the channel to something else */
    CHECK(ds1_sb_dma_readb(&dev) == DMA_NODATA);
    pcpci_routed = 1;
    dev.sb_dma_path = DS1_SB_DMA_NO_CABLE;
    CHECK(ds1_sb_dma_readb(&dev) == DMA_NODATA);
    dev.pci_regs[0x43] = 2 << 3; /* D-DMA */
    dev.pci_regs[0x4c] = 0x01;
    dev.pci_regs[0x4d] = 0x0f;
    CHECK(ds1_sb_dma_readb(&dev) == DMA_NODATA);
    ddma_mapped = 1;
    CHECK(ds1_sb_dma_readb(&dev) == 0x42);
    dev.pci_regs[0x4c] = 0x00;
    CHECK(ds1_sb_dma_readb(&dev) == DMA_NODATA);
    dev.onboard = 1;
    CHECK(ds1_sb_dma_readb(&dev) == 0x42);
}

/* Volumes between the ends: Yamaha's Windows driver never writes 3FFFh, it
   leaves the DAC at 3FFEh. */
static void
test_volume(void)
{
    static const uint16_t vol[4] = { 0x3fff, 0x3ffe, 0x2000, 0x0001 };

    setup(DS1_YMF754);
    for (int i = 0; i < 100; i++)
        put16(WAVE + i * 2, 20000);
    run();
    for (int v = 0; v < 4; v++) {
        const int want = (int) lrint(20000.0 * vol[v] / 16383.0);
        int       last;

        reg(REG_NATIVEDACOUTVOL, vol[v] | (0x3fff << 16));
        frame();
        last = (dev.ring_rp + dev.ring_level - 1) % DS1_RING;
        CHECK(abs(dev.ring[last * 2] - want) <= 1);
        CHECK(abs(dev.ring[last * 2 + 1] - 20000) <= 1);
    }
}

int
main(void)
{
    test_loop();
    test_formats();
    test_oneshot();
    test_filter();
    test_effects();
    test_capture();
    test_output();
    test_volume();
    test_table();
    test_mixer();
    test_dma();

    if (failures) {
        fprintf(stderr, "ds1_src: %u of %u checks failed\n", failures, checks);
        return 1;
    }
    printf("ds1_src: %u checks passed\n", checks);
    return 0;
}
