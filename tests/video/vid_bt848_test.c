/*
 * The Bt848 family's field timing (vid_bt848.c): VRO/VRE come with FIELD's edge, a blanking interval after the
 * field's last line, so that a program that loops back at the end of a frame (Linux's bttv) still waits at its SYNC
 * while the driver takes the last line's interrupt (from upstream 86Box, by richardg867).
 */
#include <stdarg.h>
#include <stdio.h>
#include "../../src/video/vid_bt848.c"

/* ---- Stubs ---- */
uint64_t TIMER_USEC = 1000;
uint64_t tsc        = 0;

#ifndef pclog
void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
#endif
int         device_get_config_int(const char *name) { (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }

void mem_mapping_add(mem_mapping_t *m, uint32_t b, uint32_t s, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                     uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                     void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t fl, void *priv)
{
    (void) b; (void) s; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) exec; (void) fl; (void) priv;
    memset(m, 0, sizeof(*m));
}
void mem_mapping_set_addr(mem_mapping_t *m, uint32_t b, uint32_t s) { (void) m; (void) b; (void) s; }
void mem_mapping_disable(mem_mapping_t *m) { (void) m; }

void
pci_add_card(uint8_t t, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *p, uint8_t *slot)
{
    (void) t; (void) r; (void) w; (void) p;
    *slot = 1;
}
void
pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state)
{
    (void) slot; (void) pci_int; (void) level;
    if (irq_state)
        *irq_state = (uint8_t) set;
}

void timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start) { (void) start; memset(t, 0, sizeof(*t)); t->callback = cb; t->priv = p; }
void timer_on_auto(pc_timer_t *t, double us) { (void) t; (void) us; }
void timer_disable(pc_timer_t *t) { (void) t; }

/* host memory for the RISC programs and their data */
static uint8_t g_ram[0x10000];
uint32_t mem_readl_phys(uint32_t a) { uint32_t v; memcpy(&v, &g_ram[a & 0xfffc], 4); return v; }
void     dma_bm_write(uint32_t pa, const uint8_t *src, uint32_t ts, int tsz) { (void) tsz; memcpy(&g_ram[pa & 0xffff], src, ts); }

/* a bare chip: no tuner, no I2C devices, no sound */
void   *i2c_gpio_init(char *name) { (void) name; return NULL; }
void    i2c_gpio_close(void *d) { (void) d; }
void    i2c_gpio_set(void *d, uint8_t scl, uint8_t sda) { (void) d; (void) scl; (void) sda; }
uint8_t i2c_gpio_get_scl(void *d) { (void) d; return 1; }
uint8_t i2c_gpio_get_sda(void *d) { (void) d; return 1; }
void   *i2c_gpio_get_bus(void *d) { (void) d; return NULL; }
void   *i2c_eeprom_init(void *i2c, uint8_t addr, uint8_t *data, uint32_t size, uint8_t wr) { (void) i2c; (void) addr; (void) data; (void) size; (void) wr; return NULL; }
void    i2c_eeprom_close(void *d) { (void) d; }
uint8_t i2c_start(void *b, uint8_t a, uint8_t r) { (void) b; (void) a; (void) r; return 0; }
uint8_t i2c_read(void *b, uint8_t a) { (void) b; (void) a; return 0xff; }
uint8_t i2c_write(void *b, uint8_t a, uint8_t d) { (void) b; (void) a; (void) d; return 0; }
void    i2c_stop(void *b, uint8_t a) { (void) b; (void) a; }
void
i2c_sethandler(void *bus, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
               uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
               void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{
    (void) bus; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv;
}
void
i2c_removehandler(void *bus, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
                  uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
                  void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{
    (void) bus; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv;
}

void *sound_source_add_stream(uint8_t stream, void (*get)(int32_t *, uint16_t, void *), void *priv) { (void) stream; (void) get; (void) priv; return NULL; }
void  sound_source_remove(void *src) { (void) src; }
int   sound_source_get_rate(void *src) { (void) src; return 48000; }
void *sound_ain_add(void *owner, int rate) { (void) owner; (void) rate; return NULL; }
void  sound_ain_remove(void *ain, void *owner) { (void) ain; (void) owner; }
void  sound_ain_write(void *ain, int input, double l, double r) { (void) ain; (void) input; (void) l; (void) r; }
void  sound_ain_commit(void *ain) { (void) ain; }
int   sound_cd_audio_filter_apply(int channel, double *sample) { (void) channel; (void) sample; return 0; }
int   sound_line_in_filter_apply(int channel, double *sample) { (void) channel; (void) sample; return 0; }

tvtuner_t *tvtuner_init(void *i2c, uint8_t addr, int type) { (void) i2c; (void) addr; (void) type; return NULL; }
void tvtuner_close(tvtuner_t *t) { (void) t; }
void tvtuner_reset(tvtuner_t *t) { (void) t; }
int  tvtuner_band(const tvtuner_t *t) { (void) t; return TV_BAND_TV; }
int  tvtuner_freq(const tvtuner_t *t) { (void) t; return 0; }
void tvtuner_set_afc(tvtuner_t *t, int off, int locked) { (void) t; (void) off; (void) locked; }
void tvtuner_set_afc_idle(tvtuner_t *t, int code) { (void) t; (void) code; }
void tvtuner_set_stereo(tvtuner_t *t, int stereo) { (void) t; (void) stereo; }
void tvtuner_set_retune_hook(tvtuner_t *t, void (*fn)(void *priv), void *priv) { (void) t; (void) fn; (void) priv; }
int  tvtuner_has_fm(int type) { (void) type; return 0; }
int  tvtuner_fm_mono(const tvtuner_t *t) { (void) t; return 0; }
int  tvtuner_fm_stereo_out(const tvtuner_t *t) { (void) t; return 0; }
msp34xx_t *msp34xx_init(void *i2c, uint8_t addr, int type) { (void) i2c; (void) addr; (void) type; return NULL; }
void   msp34xx_close(msp34xx_t *m) { (void) m; }
void   msp34xx_reset(msp34xx_t *m) { (void) m; }
void   msp34xx_set_signal(msp34xx_t *m, int c, int s, int b, int std) { (void) m; (void) c; (void) s; (void) b; (void) std; }
double msp34xx_output(const msp34xx_t *m, int *src, int *matrix) { (void) m; (void) src; (void) matrix; return 0.0; }
tv_chanlist_t *tv_chanlist_load(const char *fn, int plan, int pal) { (void) fn; (void) plan; (void) pal; return NULL; }
void       tv_chanlist_close(tv_chanlist_t *cl) { (void) cl; }
tv_chan_t *tv_chanlist_find(tv_chanlist_t *cl, int band, int freq, int *off) { (void) cl; (void) band; (void) freq; (void) off; return NULL; }
tv_chan_t *tv_chanlist_input(tv_chanlist_t *cl, int input) { (void) cl; (void) input; return NULL; }
struct vinput_src_t *tv_chan_source(tv_chanlist_t *cl, tv_chan_t *ch) { (void) cl; (void) ch; return NULL; }

/* the source: a gray NTSC picture; its field is the test's */
static int     g_field;
static uint8_t g_line[2048];
vinput_t *vinput_init(void) { return (vinput_t *) g_line; }
vinput_t *vinput_init_port(int pal) { (void) pal; return vinput_init(); }
void      vinput_close(vinput_t *v) { (void) v; }
int       vinput_is_pal(const vinput_t *v) { (void) v; return 0; }
int       vinput_field_lines(const vinput_t *v) { (void) v; return 240; }
double    vinput_field_period(const vinput_t *v) { (void) v; return 16683.0; }
void      vinput_next_field(vinput_t *v) { (void) v; g_field = !g_field; }
int       vinput_field(const vinput_t *v) { (void) v; return g_field; }
const uint8_t *vinput_line(const vinput_t *v, int line) { (void) v; (void) line; return g_line; }
vinput_src_t *vinput_src_open(const char *url, int pal) { (void) url; (void) pal; return NULL; }
void      vinput_src_close(vinput_src_t *s) { (void) s; }
void      vinput_src_activate(vinput_src_t *s, int on) { (void) s; (void) on; }
void      vinput_src_audio_info(const vinput_src_t *s, int *st, int *bi) { (void) s; (void) st; (void) bi; }
int       vinput_src_audio(vinput_src_t *s, int16_t *buf, int frames, uint64_t t) { (void) s; (void) buf; (void) frames; (void) t; return 0; }
void      vinput_set_source(vinput_t *v, vinput_src_t *s) { (void) v; (void) s; }
int       vinput_has_signal(const vinput_t *v) { (void) v; return 1; }
uint64_t  vinput_time_us(const vinput_t *v) { (void) v; return 0; }
int
vinput_vbi_raw(const vinput_t *v, int prev, int line, uint8_t *out, int n, double rate, double t0, int blank, int white)
{
    (void) v; (void) prev; (void) line; (void) rate; (void) t0; (void) white;
    memset(out, blank, n);
    return 0;
}

/* ---- The test ---- */
#define PROG 0x1000u

static int failures;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s, field %d: %s\n", info->name, odd, what); failures++; } } while (0)

static void
put32(uint32_t a, uint32_t v)
{
    memcpy(&g_ram[a], &v, 4);
}

static void
bt_w(bt848_t *dev, uint32_t addr, uint32_t val)
{
    bt_mmio_write_f(dev, 0, addr, val, 0xffffffffu);
}

static void
test_vreset_timing(const device_t *info)
{
    bt848_t *dev = bt_init(info);
    int      odd;

    dev->pci[0][0x04] = 0x06; /* memory, bus master */
    bt_w(dev, 0x00c, 0x12);   /* 720x480 YUY2, both fields */
    bt_w(dev, 0x08c, 0x12);
    bt_w(dev, 0x01c, 0xd0);
    bt_w(dev, 0x09c, 0xd0);
    bt_w(dev, 0x014, 0x04); /* VACTIVE 104h: 130 lines a field */
    bt_w(dev, 0x094, 0x04);
    bt_w(dev, 0x0d4, 0x44);
    bt_w(dev, 0x0dc, 0x03);

    /* SYNC FM1, the lines (dropped), JUMP (RISCI), SYNC VRO/VRE, JUMP back */
    for (odd = 1; odd >= 0; odd--) {
        uint32_t p = PROG;
        uint32_t sync;

        put32(p, ((uint32_t) OP_SYNC << 28) | (1u << 15) | ST_FM1);
        put32(p + 4, 0);
        p += 8;
        for (int i = 0; i < 130; i++, p += 4)
            put32(p, ((uint32_t) OP_SKIP << 28) | (1u << 27) | (1u << 26) | (720 * 2));
        sync = p + 8;
        put32(p, ((uint32_t) OP_JUMP << 28) | (1u << 24));
        put32(p + 4, sync);
        put32(sync, ((uint32_t) OP_SYNC << 28) | (odd ? ST_VRO : ST_VRE));
        put32(sync + 4, 0);
        put32(sync + 8, (uint32_t) OP_JUMP << 28);
        put32(sync + 12, PROG);

        g_field = dev->field = !odd;
        dev->blanking        = 0;
        bt_w(dev, 0x10c, 0);
        bt_w(dev, 0x114, PROG);
        bt_w(dev, 0x10c, DMA_FIFO_ENABLE | DMA_RISC_ENABLE);
        bt_w(dev, 0x100, 0xffffffff);

        /* the field's lines are out: interrupt, same FIELD, waiting at the SYNC */
        bt_field_timer(dev);
        CHECK(dev->video.int_stat & INT_RISCI, "the last line's interrupt");
        CHECK(!(dev->video.int_stat & INT_FDSR), "no FDSR after the lines");
        CHECK(!!(bt_video_read(dev, 0x100) & INT_FIELD) == !odd, "FIELD as before");
        CHECK(bt_video_read(dev, 0x120) == sync, "the program waits at the SYNC");

        /* FIELD's edge: past it, waiting for the next field's data */
        bt_field_timer(dev);
        CHECK(!!(bt_video_read(dev, 0x100) & INT_FIELD) == odd, "FIELD's edge");
        CHECK(bt_video_read(dev, 0x120) == PROG, "the program goes on at FIELD's edge");
        CHECK(!(dev->video.int_stat & INT_FDSR), "no FDSR at FIELD's edge");
    }

    /* a FIFO turned off in the blanking interval gets no stray VRO/VRE */
    bt_field_timer(dev);
    bt_w(dev, 0x10c, 0);
    bt_field_timer(dev);
    CHECK(!dev->video.qcount, "a FIFO that is off stays empty");

    bt_close(dev);
}

int
main(void)
{
    memset(g_line, 0x80, sizeof(g_line));
    test_vreset_timing(&bt848_device);
    test_vreset_timing(&cx878a_device);
    printf("bt848: %d failed\n", failures);
    return failures ? 1 : 0;
}
