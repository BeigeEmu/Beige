/* The S3 SonicVibes (snd_sonicvibes.c): register defaults, both bus master
   channels in every format, the interrupt counters, the status and mask
   registers, pause and the DMA gates, rates, levels, the record sources, the
   Sound Blaster's mixer and DMA paths, the PCI space, and the synthesizer
   behind the MIDI UART, with a program of a few instructions made here. With
   BEIGE_SONICVIBES_ROM set to a dump of the chip's program, its self-test runs
   too. The production code with guest memory and the few calls it makes stood
   in for. */
#include "../../src/sound/snd_sonicvibes.c"
#include "../../src/sound/snd_sonicvibes_synth.c"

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

static uint8_t      mem[MEM_SIZE];
static uint32_t     last_addr;
static int          inputs_open;
static int          irq_line;
static int          ddma_mapped;
static int          dma_calls;
static int          own_reads;
static double       src_rate;
static int          music_pos;
static int32_t      opl_buf[64];
static sonicvibes_t dev;
static sb_t         sb;

uint64_t TIMER_USEC = 1ULL << 32;
uint64_t tsc;
int      sound_pos_global;

uint8_t mem_readb_phys(uint32_t a) { last_addr = a; return mem[a % MEM_SIZE]; }
void    mem_writeb_phys(uint32_t a, uint8_t v) { last_addr = a; mem[a % MEM_SIZE] = v; }
void    mem_writew_phys(uint32_t a, uint16_t v) { last_addr = a; mem[a % MEM_SIZE] = v & 0xff; mem[(a + 1) % MEM_SIZE] = v >> 8; }
void    timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void    timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }
void    sound_in_start_input(void) { inputs_open++; }
void    sound_in_stop_input(void) { inputs_open--; }
void    sound_source_set_rate(void *s, double r) { (void) s; src_rate = r; }
uint64_t sound_source_phase_delay(void *s, pc_timer_t *t, uint64_t l) { (void) s; (void) t; return l; }
const int *sound_source_get_pos_ptr(void *s) { (void) s; return &music_pos; }
int sound_clock_pos(const int *clock) { return *clock; }
int     ddma_channel_is_mapped(uint8_t ch, uint16_t base) { return ddma_mapped && (ch == 1) && (base == 0x0f00); }
uint8_t ddma_slave_read(uint8_t ch, uint16_t a) { (void) ch; (void) a; own_reads++; return 0x5a; }
int     dma_channel_read(int ch) { dma_calls += ch; return 0x42; }
int     dma_channel_write(int ch, uint16_t v) { (void) v; dma_calls += ch; return 0; }
void    pci_irq(uint8_t s, uint8_t p, int l, int set, uint8_t *st) { (void) s; (void) p; (void) l; (void) st; irq_line = set; }
void    sb_ct1345_mixer_reset(sb_t *s) { memset(s->mixer_sbpro.regs, 0, sizeof(s->mixer_sbpro.regs)); s->mixer_sbpro.index = 0; }
uint8_t sb_ct1345_mixer_read(uint16_t a, void *p) { sb_t *s = (sb_t *) p; return (a & 1) ? (s->mixer_sbpro.regs[s->mixer_sbpro.index] & 0xee) : s->mixer_sbpro.index; }

void
sb_ct1345_mixer_write(uint16_t a, uint8_t v, void *p)
{
    sb_t *s = (sb_t *) p;

    if (a & 1)
        s->mixer_sbpro.regs[s->mixer_sbpro.index] = v;
    else
        s->mixer_sbpro.index = v;
}

/* The sound worker, at once. */
struct snd_worker_t {
    int wpos;
};

static snd_worker_t worker;
static int          wt_pos;
static int          wt_src_rate;
static int          txd_bytes;
static const char  *rom_file;
static mpu_t        mpu;
uint8_t            *ram = mem;
uint32_t            mem_size = MEM_SIZE >> 10;

void
snd_worker_advance(snd_worker_t *w, int pos)
{
    if (pos > w->wpos) {
        sv_wt_render(&dev.wt, w->wpos, pos);
        w->wpos = pos;
    }
}

void  snd_worker_sync(snd_worker_t *w, int pos) { snd_worker_advance(w, pos); }
void  snd_worker_reset(snd_worker_t *w) { w->wpos = 0; }
void  timer_on_auto(pc_timer_t *timer, double period) { (void) timer; (void) period; }
void  snd_worker_write(snd_worker_t *w, int pos, uint32_t a, uint8_t v) { snd_worker_advance(w, pos); sv_wt_apply(&dev.wt, a, v); }
int   sound_source_get_rate(void *src) { (void) src; return wt_src_rate; }
void  midi_tx_write(midi_tx_t *tx, uint8_t val) { (void) tx; (void) val; txd_bytes++; }
FILE *rom_fopen(const char *fn, char *mode) { (void) fn; return rom_file ? fopen(rom_file, mode) : NULL; }

static void opl_write(uint16_t a, uint8_t v, void *priv) { (void) a; (void) v; (void) priv; }
static int32_t *opl_update(void *priv) { (void) priv; return opl_buf; }

/* --- The guest's side ---------------------------------------------------- */

static void    wr(int r, uint8_t v) { sv_enh_write(0xe000 + r, v, &dev); }
static uint8_t rd(int r) { return sv_enh_read(0xe000 + r, &dev); }
static void    cx(int i, uint8_t v) { wr(CM_INDEX, i); wr(CM_DATA, v); }
static uint8_t cxr(int i) { wr(CM_INDEX, i); return rd(CM_DATA); }
static void    fmt(uint8_t v) { wr(CM_INDEX, CX_FORMAT | INDEX_MCE); wr(CM_DATA, v); wr(CM_INDEX, 0); }
static void    put16(uint32_t a, int v) { mem[a] = v & 0xff; mem[a + 1] = (v >> 8) & 0xff; }
static int     get16(uint32_t a) { return (int16_t) (mem[a] | (mem[a + 1] << 8)); }
static int     near_to(double a, double b) { return fabs(a - b) <= (fabs(b) * 1e-6) + 1e-9; }

static void
setup(void)
{
    memset(mem, 0, sizeof(mem));
    memset(&dev, 0, sizeof(dev));
    memset(&sb, 0, sizeof(sb));
    memset(opl_buf, 0, sizeof(opl_buf));
    dev.sb = &sb;
    sb.opl.update = opl_update;
    sb.dsp.sb_8_dmanum = 1;
    dev.in_rate = 48000;
    inputs_open = irq_line = ddma_mapped = dma_calls = own_reads = 0;
    dev.dma_a.io_base = 0x0f00;
    dev.dma_c.io_base = 0x0f10;
    sv_chip_reset(&dev);
    dev.pci_regs[0x40] = 0x09; /* on, extended addressing */
    dev.pci_regs[0x41] = 0x0f;
    dev.pci_regs[0x48] = 0x11;
    dev.pci_regs[0x49] = 0x0f;
    wr(CM_CONTROL, CTRL_ENHANCED | CTRL_INTA);
}

/* A buffer as the open drivers set it: address, count, mode; no mask. */
static void
set_dma(uint16_t base, uint32_t addr, uint32_t count, uint8_t mode)
{
    for (int i = 0; i < 4; i++)
        sv_dma_write(base + i, addr >> (i * 8), &dev);
    for (int i = 0; i < 3; i++)
        sv_dma_write(base + 4 + i, count >> (i * 8), &dev);
    sv_dma_write(base + 0x0b, mode, &dev);
}

static uint32_t
dma_reg(uint16_t base, int bytes)
{
    uint32_t v = 0;

    for (int i = 0; i < bytes; i++)
        v |= (uint32_t) sv_dma_read(base + i, &dev) << (i * 8);
    return v;
}

static void play(int frames) { for (int i = 0; i < frames; i++) sv_play_timer(&dev); }
static void rec(int frames) { for (int i = 0; i < frames; i++) sv_rec_timer(&dev); }

/* Constant inputs, enough of them. */
static void
feed(int host_l, int host_r, int line, int cd, int with_line)
{
    for (int i = 0; i < SV_IN_RING; i++) {
        int16_t *f = &dev.in_ring[i * SV_IN_CH];

        f[0] = host_l;
        f[1] = host_r;
        f[2] = line;
        f[3] = -line;
        f[4] = cd;
        f[5] = -cd;
    }
    dev.in_rd   = 0;
    dev.in_wr   = SV_IN_RING - 1;
    dev.in_line = with_line;
}

/* --- Tests --------------------------------------------------------------- */

static void
test_registers(void)
{
    setup();
    sv_chip_reset(&dev);
    CHECK(rd(CM_CONTROL) == 0x20);
    CHECK(rd(CM_IRQMASK) == 0x48);
    CHECK(rd(CM_INDEX) == 0x40);
    CHECK(cxr(0x00) == 0xc0);
    CHECK(cxr(0x08) == 0x88);
    CHECK(cxr(0x0e) == 0x07);
    CHECK(cxr(0x10) == 0x80);
    CHECK(cxr(0x1e) == 0x99 && cxr(0x1f) == 0x75);
    CHECK(cxr(0x2a) == 0x05);
    CHECK(near_to(sv_play_rate(&dev), 48000.0 * 0x7599 / 65536.0)); /* 22.05 kHz */

    /* Undefined bits do not stick, and the revision is read-only. */
    cx(0x04, 0xff);
    CHECK(cxr(0x04) == 0x9f);
    cx(0x15, 0xff);
    CHECK(cxr(0x15) == SV_REVISION);

    /* The format only under the mode change bit. */
    cx(CX_FORMAT, 0x33);
    CHECK(cxr(CX_FORMAT) == 0x00);
    fmt(0x33);
    CHECK(cxr(CX_FORMAT) == 0x33);

    /* The reset bit does not stay. */
    wr(CM_CONTROL, CTRL_RESET);
    CHECK(rd(CM_CONTROL) == 0x20);
    CHECK(cxr(CX_FORMAT) == 0x00);
}

static void
test_playback(void)
{
    /* 16-bit stereo, looped, an interrupt every 8 frames. */
    setup();
    for (int i = 0; i < 64; i++)
        put16(0x10000 + i * 2, i * 100 - 3000);
    fmt(0x03);
    set_dma(0x0f00, 0x10000, 127, 0x18);
    cx(CX_COUNT_A_HI, 0);
    cx(CX_COUNT_A_LO, 31);
    wr(CM_IRQMASK, 0x7f & ~IRQ_DMA_A);
    cx(CX_ENABLE, EN_PLAY);
    CHECK(timer_is_enabled(&dev.play_timer));
    CHECK(sv_dma_read(0x0f08, &dev) == 0xf0);
    play(1);
    CHECK(dev.play_l == -3000 && dev.play_r == -2900);
    CHECK(dma_reg(0x0f00, 4) == 0x10004);
    CHECK(dma_reg(0x0f04, 3) == 123);
    play(6);
    CHECK(irq_line == 0);
    play(1);
    CHECK(irq_line == 1);
    CHECK(rd(CM_STATUS) == IRQ_DMA_A);
    CHECK(irq_line == 0);
    CHECK(rd(CM_STATUS) == 0);
    play(24);
    CHECK(dev.play_l == 62 * 100 - 3000);
    CHECK(dma_reg(0x0f00, 4) == 0x10000); /* round again */
    CHECK(dma_reg(0x0f04, 3) == 127);
    CHECK((sv_dma_read(0x0f08, &dev) & 0x0f) == 0x0f);
    CHECK((sv_dma_read(0x0f08, &dev) & 0x0f) == 0x00);
    play(1);
    CHECK(dev.play_l == -3000);

    /* Pause holds the place; the timer starts again by itself. */
    cx(CX_ENABLE, EN_PLAY | EN_PAUSE);
    dev.play_timer.flags = 0;
    play(3);
    CHECK(dev.play_l == 0);
    CHECK(dma_reg(0x0f00, 4) == 0x10004);
    cx(CX_ENABLE, EN_PLAY);
    CHECK(timer_is_enabled(&dev.play_timer));
    play(1);
    CHECK(dev.play_l == -2800);

    /* The mask, the request gate and the PCI enable each stop it. */
    sv_dma_write(0x0f0f, 1, &dev);
    play(2);
    CHECK(dev.play_l == 0);
    sv_dma_write(0x0f0f, 0, &dev);
    wr(CM_INDEX, INDEX_TRD);
    play(2);
    wr(CM_INDEX, 0);
    dev.pci_regs[0x40] = 0x08;
    play(2);
    dev.pci_regs[0x40] = 0x09;
    CHECK(dma_reg(0x0f00, 4) == 0x10008);
    play(1);
    CHECK(dev.play_l == -2600);

    /* Mono 8-bit, offset binary, once through. */
    setup();
    mem[0x20000] = 0x80;
    mem[0x20001] = 0xff;
    mem[0x20002] = 0x00;
    fmt(0x00);
    set_dma(0x0f00, 0x20000, 2, 0x08);
    cx(CX_ENABLE, EN_PLAY);
    play(1);
    CHECK(dev.play_l == 0 && dev.play_r == 0);
    play(1);
    CHECK(dev.play_l == 0x7f00 && dev.play_r == 0x7f00);
    play(1);
    CHECK(dev.play_l == -32768);
    play(1);
    CHECK(dev.play_l == 0 && dev.dma_a.done);

    /* Status bits set although masked; no interrupt then, nor with INTA off. */
    setup();
    cx(CX_COUNT_A_LO, 0);
    wr(CM_IRQMASK, 0xff);
    set_dma(0x0f00, 0x20000, 99, 0x18);
    cx(CX_ENABLE, EN_PLAY);
    play(2);
    CHECK(irq_line == 0);
    wr(CM_IRQMASK, 0xfe);
    CHECK(irq_line == 1);
    wr(CM_CONTROL, CTRL_ENHANCED);
    CHECK(irq_line == 0);
    CHECK(rd(CM_STATUS) & IRQ_DMA_A);

    /* Without extended addressing: 24 address bits, 16 of count. */
    setup();
    dev.pci_regs[0x40] = 0x01;
    set_dma(0x0f00, 0x05020000, 0x030001, 0x08);
    CHECK(dma_reg(0x0f00, 4) == 0x00020000);
    CHECK(dma_reg(0x0f04, 3) == 1);
    cx(CX_ENABLE, EN_PLAY);
    play(1);
    CHECK(last_addr == 0x20000);
    play(1);
    CHECK(dev.dma_a.done);
    dev.pci_regs[0x40] = 0x09;
    set_dma(0x0f00, 0x05020000, 9, 0x08);
    play(1);
    CHECK(last_addr == 0x05020000);

    /* The rate follows its registers. */
    cx(CX_PCM_RATE_LO, 0x00);
    cx(CX_PCM_RATE_HI, 0x80);
    CHECK(near_to(src_rate, 24000.0));
    cx(CX_PCM_RATE_LO, 0xff);
    cx(CX_PCM_RATE_HI, 0xff);
    CHECK(near_to(src_rate, 48000.0 * 65535 / 65536));
    cx(CX_PCM_RATE_HI, 0x00);
    cx(CX_PCM_RATE_LO, 0x00);
    CHECK(near_to(src_rate, 1000.0));
}

static void
test_recording(void)
{
    static const struct {
        uint8_t src;
        int     l;
        int     r;
    } srcs[] = { { 0x20, 500, -500 }, { 0x60, 0, 0 }, { 0x80, 700, -700 }, { 0xa0, 0, 0 }, { 0xc0, 2000, 2000 } };

    /* 16-bit stereo; count in words, an interrupt every 4 frames. */
    setup();
    fmt(0x30);
    cx(CX_ADC, 0xc0);
    cx(CX_ADC + 1, 0xc0);
    set_dma(0x0f10, 0x30000, 15, 0x14);
    cx(CX_COUNT_C_LO, 7);
    wr(CM_IRQMASK, 0xff & ~IRQ_DMA_C);
    cx(CX_ENABLE, EN_RECORD);
    CHECK(inputs_open == 1);
    CHECK(timer_is_enabled(&dev.rec_timer));
    feed(1000, 3000, 700, 500, 1);
    rec(3);
    CHECK(irq_line == 0);
    CHECK(get16(0x30000) == 2000 && get16(0x3000a) == 2000);
    CHECK(dma_reg(0x0f10, 4) == 0x3000c);
    CHECK(dma_reg(0x0f14, 3) == 9);
    rec(1);
    CHECK(irq_line == 1);
    CHECK(rd(CM_STATUS) == IRQ_DMA_C);
    CHECK(irq_line == 0);
    rec(4);
    CHECK(dma_reg(0x0f10, 4) == 0x30000);

    /* The sources, and the gain. */
    for (int i = 0; i < 5; i++) {
        cx(CX_ADC, srcs[i].src);
        cx(CX_ADC + 1, srcs[i].src);
        set_dma(0x0f10, 0x30000, 15, 0x14);
        rec(1);
        CHECK(get16(0x30000) == srcs[i].l);
        CHECK(get16(0x30002) == srcs[i].r);
    }
    cx(CX_ADC, 0x84);
    cx(CX_ADC + 1, 0x80);
    set_dma(0x0f10, 0x30000, 15, 0x14);
    rec(1);
    CHECK(get16(0x30000) == lrint(700 * pow(10.0, 6.0 / 20.0)));
    CHECK(get16(0x30002) == -700);
    cx(CX_ADC, 0xd0); /* +20 dB, clipped at full scale */
    set_dma(0x0f10, 0x30000, 15, 0x14);
    rec(1);
    CHECK(get16(0x30000) == 20000);
    feed(20000, 20000, 0, 0, 0);
    rec(1);
    CHECK(get16(0x30004) == 32767);
    /* The host is the line input too while nothing else is. */
    feed(1000, 3000, 0, 0, 0);
    cx(CX_ADC, 0x80);
    cx(CX_ADC + 1, 0x80);
    set_dma(0x0f10, 0x30000, 15, 0x14);
    rec(1);
    CHECK(get16(0x30000) == 1000 && get16(0x30002) == 3000);

    /* 8-bit mono: two samples in a word. */
    cx(CX_ENABLE, 0);
    CHECK(inputs_open == 0);
    fmt(0x00);
    cx(CX_ADC, 0x80);
    set_dma(0x0f10, 0x30000, 15, 0x14);
    cx(CX_ENABLE, EN_RECORD);
    feed(0x1234, 0, 0, 0, 0);
    mem[0x30000] = mem[0x30001] = 0;
    rec(1);
    CHECK(dma_reg(0x0f10, 4) == 0x30000);
    rec(1);
    CHECK(mem[0x30000] == 0x92 && mem[0x30001] == 0x92);
    CHECK(dma_reg(0x0f10, 4) == 0x30002);

    /* The DAC and the mixer's output. */
    fmt(0x20);
    cx(CX_PCM, 0x00);
    cx(CX_PCM + 1, 0x00);
    cx(CX_MASTER, 0x04);
    dev.play_l = 10000;
    cx(CX_ADC, 0x40);
    set_dma(0x0f10, 0x30000, 15, 0x14);
    rec(1);
    CHECK(get16(0x30000) == 10000);
    cx(CX_ADC, 0xe0);
    rec(1);
    CHECK(get16(0x30002) == lrint(10000 * pow(10.0, -6.0 / 20.0)));

    /* Rates: the PLL's reset value is 22.05 kHz, the other source 48/n kHz. */
    setup();
    CHECK(fabs(sv_rec_rate(&dev) - 22050.0) < 400.0);
    cx(CX_ADC_CLOCK, 0x10);
    CHECK(near_to(sv_rec_rate(&dev), 9600.0));
    cx(CX_ADC_ALT, 0x00);
    CHECK(near_to(sv_rec_rate(&dev), 48000.0));

    /* The ADC runs for the loopback alone, and not without power. */
    cx(CX_LOOPBACK, 0x01);
    CHECK(inputs_open == 1);
    cx(CX_POWER_ANALOG, 0x08);
    CHECK(inputs_open == 0);
}

static void
test_levels(void)
{
    int32_t out[8] = { 0 };

    setup();
    CHECK(sv_pcm_gain(&dev, 0) == 0.0);
    cx(CX_PCM, 0x02);
    CHECK(near_to(sv_pcm_gain(&dev, 0), pow(10.0, -3.0 / 20.0)));
    CHECK(near_to(sv_master_gain(&dev, 0), pow(10.0, -10.5 / 20.0)));
    cx(CX_MASTER, 0x80);
    CHECK(sv_master_gain(&dev, 0) == 0.0);
    cx(CX_CD, 0x08);
    CHECK(near_to(sv_input_gain(&dev, CX_CD), 1.0));
    cx(CX_CD, 0x00);
    CHECK(near_to(sv_input_gain(&dev, CX_CD), pow(10.0, 12.0 / 20.0)));
    wr(CM_INDEX, INDEX_MCE);
    CHECK(sv_pcm_gain(&dev, 0) == 0.0);
    wr(CM_INDEX, 0);

    /* Into the source: left and right apart, held to the block's end. */
    setup();
    cx(CX_PCM, 0x00);
    cx(CX_PCM + 1, 0x04);
    cx(CX_MASTER, 0x00);
    cx(CX_MASTER + 1, 0x00);
    dev.play_l       = 1000;
    dev.play_r       = 1000;
    sound_pos_global = 4;
    sv_get_pcm_buffer(out, 4, &dev);
    CHECK(out[0] == 1000 && out[6] == 1000);
    CHECK(out[1] == 501 && out[7] == 501);
    CHECK(dev.pcm_pos == 0);
    sound_pos_global = 0;

    /* FM is heard until the MIDI port is written, and again after FM is. */
    CHECK(sv_fm_gain(&dev, 0) > 0.0);
    sv_midi_write(0x330, 0x90, &dev);
    CHECK(sv_fm_gain(&dev, 0) == 0.0);
    CHECK(rd(CM_CONTROL) & CTRL_WAVETABLE);
}

static void
sbmix(uint8_t i, uint8_t v)
{
    sv_sb_mixer_write(0x224, i, &dev);
    sv_sb_mixer_write(0x225, v, &dev);
}

static void
test_sb(void)
{
    /* Heard without its mixer being set, in games mode only. */
    setup();
    wr(CM_CONTROL, CTRL_INTA);
    CHECK(sv_pcm_gain(&dev, 0) == 0.0); /* the reset leaves the mode change bit set */
    wr(CM_INDEX, 0);
    CHECK(near_to(sv_pcm_gain(&dev, 0), pow(10.0, -10.5 / 20.0)));

    sbmix(0x22, 0xf1);
    CHECK(dev.regs[CX_MASTER] == 0 && dev.regs[CX_MASTER + 1] == 31);
    sbmix(0x04, 0xff);
    CHECK(near_to(sv_pcm_gain(&dev, 0), 1.0));
    sbmix(0x26, 0x99);
    CHECK(dev.regs[CX_SYNTH] == 0x0f && dev.regs[CX_SYNTH + 1] == 0x0f);
    sbmix(0x28, 0xff);
    CHECK(dev.regs[CX_CD] == 0x08);
    sbmix(0x00, 0x00);
    CHECK(dev.regs[CX_MASTER] == 0x07 && dev.regs[CX_PCM + 1] == 0x07);
    CHECK(dev.regs[CX_CD] == 0x1f);
    sbmix(0x22, 0xee);
    CHECK(sv_sb_mixer_read(0x225, &dev) == 0xff);

    /* The DSP's data: 8237 channel 1 on any board, unless asked for the real
       wiring; the chip's own registers once the guest has used them. */
    CHECK(sv_sb_dma_readb(&dev) == 0x42 && dma_calls == 1);
    dev.sb_dma_path = SV_SB_DMA_WIRED;
    CHECK(sv_sb_dma_readb(&dev) == DMA_NODATA);
    ddma_mapped = 1;
    CHECK(sv_sb_dma_readb(&dev) == 0x42);
    CHECK(sv_dma_read(0x0f00, &dev) == 0x5a && own_reads == 1);
    mem[0x20000] = 0x77;
    set_dma(0x0f00, 0x20000, 0, 0x08);
    CHECK(sv_sb_dma_readb(&dev) == 0x77);
    CHECK(sv_sb_dma_readb(&dev) == DMA_NODATA);
    set_dma(0x0f00, 0x20010, 5, 0x04);
    CHECK(sv_sb_dma_writeb(&dev, 0x33) == 0);
    CHECK(mem[0x20010] == 0x33 && inputs_open == 1);
    wr(CM_CONTROL, CTRL_ENHANCED | CTRL_INTA);
    CHECK(sv_sb_dma_readb(&dev) == DMA_NODATA);

    /* The other two interrupts share the line; reading the status leaves them. */
    setup();
    sv_sb_irq_update(&dev, 1);
    CHECK(irq_line == 1);
    sv_sb_irq_update(&dev, 0);
    CHECK(irq_line == 0);
    sv_midi_irq_update(&dev, 1);
    CHECK(irq_line == 1);
    CHECK(rd(CM_STATUS) == IRQ_MIDI);
    CHECK(irq_line == 1);
    sv_midi_irq_update(&dev, 0);
    CHECK(irq_line == 0);
}

/* A block of the synthesizer's source. */
static void
wt_block(int32_t *out, int len)
{
    memset(out, 0, sizeof(int32_t) * 2 * len);
    wt_pos = len;
    sv_get_wt_buffer(out, len, &dev);
    wt_pos = 0;
}

/* The UART sends a byte: its line takes 320 us, not waited for here. */
static void
midi_byte(uint8_t val)
{
    sv_midi_write(0, val, &dev);
    sv_midi_tx(&dev, val);
    if (dev.wt_count)
        sv_wt_tx(&dev);
}

static void
test_synth(void)
{
    static uint16_t program[SVS_PROGRAM_WORDS];
    static int32_t  out[SOUNDBUFLEN * 2];
    uint8_t         msg[4] = { 0x11, 0x22, 0x33, 0x44 };
    double          wt[2];

    /* Left is the last MIDI byte, right the next sample byte. */
    program[0x00] = 0xc010; /* jump to 80h */
    program[0x01] = 0x0100;
    program[0x10] = 0x8050; /* a MIDI byte is there */
    program[0x11] = 0x9070;
    program[0x12] = 0x4070;
    program[0x18] = 0x8070; /* a sample is due */
    program[0x19] = 0x9048;
    program[0x1a] = 0x8065;
    program[0x1b] = 0x9049;
    program[0x1c] = 0x4070;
    program[0x80] = 0x0000; /* wait */

    setup();
    memset(&mpu, 0, sizeof(mpu));
    memset(&worker, 0, sizeof(worker));
    mpu.tx_limit  = 258;
    dev.mpu       = &mpu;
    dev.wt.synth  = svs_init(program, sv_wt_read, &dev.wt);
    dev.wt_clock  = &wt_pos;
    dev.wt_worker = &worker;
    wt_src_rate   = SV_WT_FREQ;
    txd_bytes     = 0;
    sv_chip_reset(&dev);
    wr(CM_CONTROL, CTRL_ENHANCED | CTRL_INTA);
    CHECK(dev.wt.rate == 32000);
    CHECK(dev.wt.base == WT_NO_SAMPLES);
    CHECK(dev.wt.synth->clock == SVS_CLOCK);
    cx(CX_SYN_PLL_M, 0x02);
    CHECK(dev.wt.synth->clock == 16384000);
    cx(CX_SYN_PLL_M, 0x0a);
    CHECK(dev.wt.synth->clock == SVS_CLOCK);

    /* Without samples the bytes also go to the MIDI output. */
    midi_byte(0x55);
    CHECK(rd(CM_CONTROL) & CTRL_WAVETABLE);
    CHECK(txd_bytes == 1);

    for (int i = 0; i < 4096; i++)
        mem[0x34000 + i] = i & 0x7f;
    dev.pci_regs[0x60] = 0x34;
    wt_block(out, 640);
    CHECK(dev.wt.synth->startup == 0);
    cx(CX_WAVE_SOURCE, 0x01); /* restarts the program, which then finds them */
    CHECK((dev.wt.base == 0x34) && (dev.wt.synth->startup == SVS_STARTUP));
    cx(CX_SYNTH, 0x08);
    cx(CX_SYNTH + 1, 0x08);
    cx(CX_MASTER, 0x00);
    cx(CX_MASTER + 1, 0x00);
    wt_block(out, 640); /* the program starts */
    midi_byte(0x40);
    CHECK(txd_bytes == 1);
    wt_block(out, 640);
    CHECK(!svs_error(dev.wt.synth, NULL));
    CHECK(out[2 * 639] == 0x40);
    CHECK((out[2 * 639 + 1] - out[2 * 638 + 1] + 0x80) % 0x80 == 1);

    /* The ADC gets it too: 1 ms blocks in, at its own rate out. */
    dev.rec_input = 1;
    wt_pos        = 0;
    worker.wpos   = 0;
    sv_wt_ring_flush(&dev);
    sv_wt_frame(&dev, 48000.0, wt);
    CHECK((wt[0] == 0.0) && (wt[1] == 0.0));
    for (int i = 1; i <= 10; i++) {
        wt_pos = i * 32;
        sv_wt_advance(&dev);
    }
    CHECK(dev.wt_ring_wr == 320);
    sv_wt_frame(&dev, 48000.0, wt);
    CHECK((wt[0] == 0x40) && (dev.wt_ring_rd == (320 - 98)));
    for (int i = 0; i < 48; i++) /* 1 ms: 32 frames */
        sv_wt_frame(&dev, 48000.0, wt);
    CHECK((dev.wt_ring_rd == (320 - 98 + 32)) && (wt[0] == 0x40));
    CHECK(near_to(sv_dac_out(&dev, wt, 0), 0x40));
    for (int i = 0; i < 480; i++) /* it ran dry: silence, then again */
        sv_wt_frame(&dev, 48000.0, wt);
    CHECK((wt[0] == 0.0) && !dev.wt_ring_primed);
    dev.rec_input = 0;
    wt_pos        = 0;
    worker.wpos   = 0;

    /* The level is the synthesizer input's; FM stops it, MIDI goes on. */
    cx(CX_SYNTH, 0x88);
    wt_block(out, 640);
    CHECK((out[2 * 639] == 0) && (dev.wt.buffer[2 * 639] == 0x40));
    cx(CX_SYNTH, 0x08);
    dev.sb->opl.write = opl_write;
    sv_fm_write(0, 0, &dev);
    CHECK(!(rd(CM_CONTROL) & CTRL_WAVETABLE) && !(dev.wt.state & 0x01));
    wt_block(out, 640);
    CHECK((out[2 * 639] == 0) && (dev.wt.buffer[2 * 639] == 0));
    midi_byte(0x41); /* the switch restarts the program, the next byte doesn't */
    CHECK(dev.wt.synth->startup == SVS_STARTUP);
    wt_block(out, 640);
    CHECK(out[2 * 639] == 0x41);
    midi_byte(0x41);
    CHECK(dev.wt.synth->startup == 0);
    wt_block(out, 640);

    /* The switches: off to the synthesizer, on to the output, the input. */
    cx(CX_UART, UART_TO_TXD);
    midi_byte(0x42);
    wt_block(out, 640);
    CHECK((out[2 * 639] == 0x41) && (txd_bytes == 2));
    cx(CX_UART, UART_TO_SYNTH);
    midi_byte(0x43);
    wt_block(out, 640);
    CHECK((out[2 * 639] == 0x43) && (txd_bytes == 2));
    sv_midi_in(&dev, msg, 4);
    CHECK(dev.wt_count == 0);
    cx(CX_UART, UART_TO_SYNTH | UART_RXD_SYNTH | UART_TO_TXD);
    sv_midi_in(&dev, msg, 4);
    CHECK(dev.wt_count == 4);
    while (dev.wt_count)
        sv_wt_tx(&dev);
    wt_block(out, 640);
    CHECK(out[2 * 639] == 0x44);
    dev.midi_out = SV_MIDI_ALWAYS;
    midi_byte(0x45);
    CHECK(txd_bytes == 3);

    /* The UART is busy with 16 bytes waiting, and the reset drops them. */
    for (int i = 0; i < WT_FIFO; i++)
        CHECK(sv_midi_tx_ready(&dev) && sv_wt_queue(&dev, i));
    CHECK(!sv_midi_tx_ready(&dev) && !sv_wt_queue(&dev, 0));

    /* Reads outside the memory; the rate; the reverb's line. */
    dev.pci_regs[0x61] = 0x10;
    sv_wt_update(&dev);
    CHECK(sv_wt_read(0, &dev.wt) == 0xff);
    cx(CX_SYN_RATE_HI, 0x55);
    CHECK(near_to(src_rate, 16062.0) && (dev.wt.rate == 16062));
    CHECK(svs_in(dev.wt.synth, 0x95) == 0x10);
    wr(CM_CONTROL, CTRL_ENHANCED | CTRL_REVERB | CTRL_WAVETABLE);
    CHECK(svs_in(dev.wt.synth, 0x95) == 0x10); /* no memory there */
    dev.reverb_ram = 1;
    wr(CM_CONTROL, CTRL_ENHANCED | CTRL_REVERB | CTRL_WAVETABLE);
    CHECK(svs_in(dev.wt.synth, 0x95) == 0x12);
    wr(CM_CONTROL, 0x80);
    CHECK((rd(CM_CONTROL) & CTRL_REVERB) && (svs_in(dev.wt.synth, 0x95) == 0x12));
    dev.reverb_ram = 0;

    wr(CM_CONTROL, 0x80);
    CHECK((dev.wt_count == 0) && (dev.wt.rate == 32000) && (dev.wt.base == WT_NO_SAMPLES));
    CHECK(svs_in(dev.wt.synth, 0x95) == 0x10);
    svs_close(dev.wt.synth);

    /* The dump. */
    rom_file = NULL;
    CHECK(sv_wt_load(&dev.wt) == NULL);
    rom_file = getenv("BEIGE_SONICVIBES_ROM");
    if (rom_file != NULL) {
        int    failed;
        svs_t *s = sv_wt_load(&dev.wt);

        CHECK(s != NULL);
        if (s != NULL) {
            CHECK((svs_selftest(s, &failed) == 165) && !failed);
            svs_close(s);
        }
    } else
        printf("BEIGE_SONICVIBES_ROM not set: the chip's self-test was not run\n");
}

int
main(void)
{
    test_registers();
    test_playback();
    test_recording();
    test_levels();
    test_sb();
    test_synth();

    printf("%u checks, %u failures\n", checks, failures);
    return failures != 0;
}
