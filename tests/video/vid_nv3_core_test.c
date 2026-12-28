/*
 * Beige: tests of the NVIDIA RIVA 128 / 128 ZX (src/video/nv/nv3) on the new VGA core.
 *
 * nv3_vga_core.c and nv3_pramdac.c are included as C and built on the VGA core with the real
 * vid_svga.c; the rest of the card is stubbed and the card is put together as nv3_init() does
 * for the core. The old path (nv3_recalc_timings() in nv3_core.c) needs the whole card, so these
 * tests check the core path against what Reports\VGA core - NVIDIA data-book rules lays out: the
 * extended formats of CR28 at 8/15/16/32 bpp from the CRTC start (CR19 4:0 its bits 20:16), the
 * offset's bits 10:8 (CR19) and 11 (CR25 bit 5), CR25's vertical and CR2D's horizontal extension
 * bits, the "no split" 3FFh on screens over 1024 lines, CR1A bit 2 (HBE bit 6 from CR25 bit 4),
 * the VPLL dot clock, the palette as a gamma ramp, the 32x32 A1R5G5B5 cursor, CR34/CR35 (the
 * line the beam is on), the read/write banks (CR1D/CR1E) and 320-wide modes shown doubled. The
 * DOS sweep of every BIOS mode compares the old code with the core.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/nv/nv3/nv3_vga_core.c"
#include "../../src/video/nv/nv3/subsystems/nv3_pramdac.c"
#include "cpu.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"

static int blits;

static monitor_t test_monitor;
monitor_t       *video_monitor_pending = &test_monitor;
monitor_t       *video_primary_monitor = &test_monitor;
int       disable_doubling;
uint64_t  tsc;
double    cpuclock = 33333333.0;
uint64_t  TIMER_USEC;
int       frames;
int       machine;
int       ibm8514_active;
int       vga_legacy_core;
uint64_t  VGACONST1;
uint64_t  VGACONST2;
cpu_state_t cpu_states[1];
uint8_t   edatlookup[4][4];
int       enable_overscan;
int       suppress_overscan;
double    isa_timing;
dbcs_font_t *fontdatksc5601;
dbcs_font_t *fontdatksc5601_user;
int       xga_active;
int       vid_cga_contrast;
int       video_grayscale;
int       video_graytype;
uint32_t *video_6to8;
uint32_t *video_8togs;
uint32_t *video_8to32;
uint32_t *video_15to32;
uint32_t *video_16to32;
const machine_t machines[] = { { .bus_flags = MACHINE_AT | MACHINE_PCI | MACHINE_AGP } };
static int dummy_handle;
void *i2c_gpio_init(char *bus_name) { (void) bus_name; return &dummy_handle; }
void i2c_gpio_close(void *dev_handle) { (void) dev_handle; }
void *i2c_gpio_get_bus(void *dev_handle) { (void) dev_handle; return NULL; }
void *ddc_init(void *i2c) { (void) i2c; return NULL; }
void ddc_close(void *eeprom) { (void) eeprom; }
void always_log(const char *fmt, ...) { (void) fmt; }
void timer_on_auto(pc_timer_t *timer, double period) { (void) timer; (void) period; }
void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

int       timer_cb_active = 0;
uint128_t timer_cb_ts     = 0;
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }

#define MAX_TIMERS 64

static pc_timer_t *live_timers[MAX_TIMERS];

static void
timer_list_set(pc_timer_t *timer, int on)
{
    int slot = -1;

    for (int i = 0; i < MAX_TIMERS; i++) {
        if (live_timers[i] == timer) {
            if (!on)
                live_timers[i] = NULL;
            return;
        }
        if (!live_timers[i] && (slot < 0))
            slot = i;
    }
    if (on && (slot >= 0))
        live_timers[slot] = timer;
}

void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; timer_list_set(timer, 1); }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; timer_list_set(timer, 0); }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = 0;
    if (start_timer)
        timer_enable(timer);
}

uint32_t video_timing_generation = 1;
void video_timing_update(video_timing_t *timing) { timing->generation = video_timing_generation; }
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    if (timing) {
        timing->desc       = desc;
        timing->generation = video_timing_generation;
    }
    (void) type;
    (void) monitor;
}
void video_wait_for_buffer_monitor(monitor_t *monitor) { (void) monitor; }
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor) { (void) x; (void) y; (void) w; (void) h; (void) monitor; blits++; }
uint8_t video_force_resize_get_monitor(monitor_t *monitor) { (void) monitor; return 0; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *monitor) { (void) res; (void) monitor; }
int machine_has_bus(int m, uintptr_t bus_flags) { (void) m; return !!(machines[0].bus_flags & bus_flags); }

void ibm8514_set_poll(svga_t *svga) { (void) svga; abort(); }
void ibm8514_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_output_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_redraw(svga_t *svga) { (void) svga; abort(); }
void xga_write_test(uint32_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
uint8_t xga_read_test(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
void xga_set_poll(svga_t *svga) { (void) svga; abort(); }
void xga_recalctimings(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }

const char *machine_get_internal_name(void) { return "test"; }
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
int device_get_instance(void) { return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
int device_get_config_int(const char *name) { (void) name; return 0; }
uint8_t log2i(uint32_t i) { uint8_t r = 0; while (i >>= 1) r++; return r; }
uint64_t timer_freq = 1000000;
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}

#define MAX_MAPPINGS 512

static mem_mapping_t *mappings[MAX_MAPPINGS];
static int            n_mappings;

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    map->base    = base;
    map->size    = size;
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
    map->exec    = exec;
    map->flags   = flags;
    map->priv    = priv;
    map->enable  = 1;
    if (n_mappings < MAX_MAPPINGS)
        mappings[n_mappings++] = map;
}

void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_handler(mem_mapping_t *map,
                             uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                             void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv))
{
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
}
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_base_ignore(mem_mapping_t *map, uint32_t mask) { map->base_ignore = mask; }
void mem_mapping_set_p(mem_mapping_t *map, void *priv) { map->priv = priv; }
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* The rest of the card. */
nv3_t *nv3;
int    nv_do_log;
#undef nv_log
#undef nv_log_verbose_only
void nv_log(const char *fmt, ...) { (void) fmt; }
void nv_log_verbose_only(const char *fmt, ...) { (void) fmt; }
static rivatimer_t *dummy_timer;
rivatimer_t *rivatimer_create(double period, void (*callback)(double real_time)) { (void) period; (void) callback; return (rivatimer_t *) &dummy_timer; }
void rivatimer_start(rivatimer_t *t) { (void) t; }
void rivatimer_set_period(rivatimer_t *t, double period) { (void) t; (void) period; }
double nv3_pstraps_crystal_hz(void) { return 13500000.0; }
void nv3_ptimer_tick(double real_time) { (void) real_time; }
void nv3_pfifo_cache0_pull(void) { }
void nv3_pfifo_cache1_pull(void) { }
static int flushes;
void nv3_d3d_flush(void) { flushes++; }
void nv3_pvideo_line(const nv3_ovl_line_t *l) { (void) l; }
uint16_t nv3_ramin_read16(uint32_t addr, void *priv)
{
    (void) priv;
    addr &= nv3->nvbase.svga.vram_max - 1;
    return ((uint16_t *) nv3->nvbase.svga.vram)[(addr ^ (nv3->nvbase.svga.vram_max - 0x10)) >> 1];
}
static uint8_t sda = 1, scl = 1;
void i2c_gpio_set(void *h, uint8_t c, uint8_t d) { (void) h; scl = c; sda = d; }
uint8_t i2c_gpio_get_sda(void *h) { (void) h; return sda; }
uint8_t i2c_gpio_get_scl(void *h) { (void) h; return scl; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char *name;
    int         mb;
} card_t;

static const card_t cards[] = {
    { "RIVA 128 (4 MB)", 4 },
    { "RIVA 128 ZX (8 MB)", 8 },
};

static const device_t test_device = { .name = "nv3 test", .internal_name = "nv3test", .flags = DEVICE_AGP };

static const card_t *card;
static svga_t       *sv;
static bitmap_t      bmp;
static int           failures;
static int           checks;
static int           max_shown = 80;
static uint32_t      vram_size;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        checks++;                                                          \
        if (!(cond)) {                                                     \
            if (failures++ < max_shown) {                                  \
                printf("FAIL %s %s:%d: ", card->name, __func__, __LINE__); \
                printf(__VA_ARGS__);                                       \
                printf("\n");                                              \
            }                                                              \
        }                                                                  \
    } while (0)

static void    out(uint16_t p, uint8_t v) { nv3_core_out(p, v); }
static uint8_t in(uint16_t p) { return nv3_core_in(p); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
static vgacore_t *core(void) { return (vgacore_t *) sv->vgacore; }

static void
load_pal(void)
{
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, (i * 7 + 3) & 0x3f);
        out(0x3c9, (i * 13 + 5) & 0x3f);
        out(0x3c9, (255 - i) & 0x3f);
    }
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < vram_size; i++)
        sv->vram[i] = (i * 2654435761u) >> 24;
    vgacore_invalidate(sv);
    sv->fullchange = 3;
}

/* The card as nv3_init() puts it together for the core, but for the engines. */
static void
start_card(const card_t *d)
{
    card = d;
    if (!bmp.dat) {
        bmp.w = bmp.h = 2048;
        bmp.dat = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    n_mappings = 0;
    nv3        = calloc(1, sizeof(nv3_t));
    vram_size  = (uint32_t) d->mb << 20;
    nv3->nvbase.vram_amount = vram_size;
    svga_init(&test_device, &nv3->nvbase.svga, nv3, vram_size, NULL, NULL, NULL, NULL, NULL);
    sv = &nv3->nvbase.svga;
    nv3_pramdac_init();
    nv3->core = 1;
    nv3_core_init();
    out(0x3c2, 0x23);
    seq(0, 3);
    load_pal();
    fill_vram();
}

static void
run_lines(int n)
{
    vgacore_t *c = core();

    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal + (uint128_t) (int128_t) c->line_extra;
        vgacore_poll(sv);
        timer_cb_active = 0;
        tsc             = (uint64_t) (c->line_start_full >> 32);
    }
}

static void
run_frames(int n)
{
    vgacore_t *c     = core();
    int        guard = 0;

    do
        run_lines(1);
    while ((c->vc != 0) && (guard++ < 10000));
    run_lines(c->vtotal * n);
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = core();

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 2047] & 0xffffff;
}

/* ---- modes ------------------------------------------------------------- */

static int      mode_bpp;
static int      mode_pitch;
static int      mode_bytes;
static uint32_t mode_start;
static double   mode_mhz;

/* The VPLL nearest <mhz>: 13.5 MHz x N / (M << P). */
static double
set_vclk(double mhz)
{
    int    bm = 7, bn = 1, bp = 0;
    double best = 1e9, f = 0.0;

    for (int p = 0; p < 4; p++)
        for (int mm = 7; mm < 14; mm++) {
            int    n = (int) floor(mhz * mm * (1 << p) / 13.5 + 0.5);
            double g = 13.5 * n / mm / (1 << p);

            if ((n > 0) && (n < 256) && (fabs(g - mhz) < best)) {
                best = fabs(g - mhz);
                bm = mm, bn = n, bp = p, f = g;
            }
        }
    nv3_pramdac_set_pixel_clock_register((uint32_t) (bp << 16) | (uint32_t) (bn << 8) | (uint32_t) bm);
    return f;
}

static void
start_at(uint32_t s)
{
    mode_start = s;
    crtc(0x0c, (s >> 10) & 0xff);
    crtc(0x0d, (s >> 2) & 0xff);
    crtc(NV3_CRTC_REGISTER_RPC0, (crtc_in(NV3_CRTC_REGISTER_RPC0) & 0xe0) | ((s >> 18) & 0x1f));
}

/* An extended mode of w x h at bpp (8, 15, 16, 32), the extended bits in CR19/CR25/CR2D,
   blanking from the last displayed character as the BIOS's (or past it), CR1A bit 2 set,
   line compare at <lc>. */
static void
mode_x(int w, int h, int bpp, int spare, int lc, double mhz)
{
    const int hd  = w / 8;
    const int ht  = hd + 40;
    const int hbs = spare ? (hd - 1) : hd;
    const int hbe = ht - 2;
    const int hss = hd + 8;
    const int hse = hss + 12;
    const int vt  = h + 40;
    const int vbs = h;
    const int vbe = vt - 2;
    const int vss = h + 10;
    const int vse = vss + 3;
    int       off;

    mode_bpp   = bpp;
    mode_bytes = (bpp + 7) / 8;
    mode_pitch = w * mode_bytes;
    off        = mode_pitch / 8;
    crtc(0x11, 0x00);
    out(0x3c2, 0xef);
    seq(0, 1);
    seq(1, 0x01);
    seq(2, 0x0f);
    seq(4, 0x0e);
    seq(0, 3);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(1, 0x00);
    gdc(3, 0x00);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    attr(0x13, 0x00);
    mode_mhz = set_vclk(mhz);
    nv3_pramdac_write(NV3_PRAMDAC_GENERAL_CONTROL, (bpp == 16) ? (1u << NV3_PRAMDAC_GENERAL_CONTROL_565_MODE) : 0);
    crtc(0x00, (ht - 5) & 0xff);
    crtc(0x01, (hd - 1) & 0xff);
    crtc(0x02, hbs & 0xff);
    crtc(0x03, 0x80 | (hbe & 0x1f));
    crtc(0x04, hss & 0xff);
    crtc(0x05, (hse & 0x1f) | ((hbe & 0x20) << 2));
    crtc(0x06, (vt - 2) & 0xff);
    crtc(0x07, (((vt - 2) >> 8) & 1) | ((((h - 1) >> 8) & 1) << 1) | (((vss >> 8) & 1) << 2) | (((vbs >> 8) & 1) << 3)
                   | (((lc >> 8) & 1) << 4) | ((((vt - 2) >> 9) & 1) << 5) | ((((h - 1) >> 9) & 1) << 6) | (((vss >> 9) & 1) << 7));
    crtc(0x08, 0x00);
    crtc(0x09, (((vbs >> 9) & 1) << 5) | (((lc >> 9) & 1) << 6));
    crtc(0x10, vss & 0xff);
    crtc(0x12, (h - 1) & 0xff);
    crtc(0x13, off & 0xff);
    crtc(0x14, 0x00);
    crtc(0x15, vbs & 0xff);
    crtc(0x16, vbe & 0xff);
    crtc(0x17, 0xe3);
    crtc(0x18, lc & 0xff);
    crtc(NV3_CRTC_REGISTER_RPC0, (off >> 3) & 0xe0);
    crtc(NV3_CRTC_REGISTER_RPC1, 0x3c);
    crtc(NV3_CRTC_REGISTER_FORMAT, (((vt - 2) >> 10) & 1) | ((((h - 1) >> 10) & 1) << 1) | (((vss >> 10) & 1) << 2)
                                       | (((vbs >> 10) & 1) << 3) | (((off >> 11) & 1) << 5));
    crtc(NV3_CRTC_REGISTER_HEB, (((ht - 5) >> 8) & 1) | ((((hd - 1) >> 8) & 1) << 1) | (((hbs >> 8) & 1) << 2) | (((hss >> 8) & 1) << 3));
    crtc(NV3_CRTC_REGISTER_PIXELMODE, (bpp == 8) ? 1 : (bpp == 32) ? 3 : 2);
    crtc(0x11, vse & 0x0f);
    start_at(0);
}

static uint32_t
expect_rgb(uint32_t a)
{
    const uint8_t *b = &sv->vram[a & (vram_size - 1)];
    uint16_t       v = b[0] | (b[1] << 8);
    uint8_t        r, g, bl;

    if (mode_bpp == 8)
        return sv->pallook[b[0]] & 0xffffff;
    if (mode_bpp == 32) {
        r = b[2], g = b[1], bl = b[0];
    } else if (mode_bpp == 16) {
        r = (v >> 8) & 0xf8, g = (v >> 3) & 0xfc, bl = (v << 3) & 0xf8;
    } else {
        r = (v >> 7) & 0xf8, g = (v >> 2) & 0xf8, bl = (v << 3) & 0xf8;
    }
    /* each field indexes the gamma ramp widened by repeating its top bits */
    if (mode_bpp != 32) {
        r |= r >> 5;
        g |= (mode_bpp == 16) ? (g >> 6) : (g >> 5);
        bl |= bl >> 5;
    }
    return (sv->pallook[r] & 0xff0000) | (sv->pallook[g] & 0x00ff00) | (sv->pallook[bl] & 0x0000ff);
}

static void
check_picture(const char *what, int w, int h, int split)
{
    int bad = 0;

    for (int i = 0; i < 400; i++) {
        int      x = (int) ((i * 7919u) % (unsigned) w);
        int      y = (int) ((i * 104729u) % (unsigned) h);
        uint32_t a = (split >= 0) && (y > split) ? (uint32_t) (y - split - 1) * mode_pitch
                                                 : mode_start + (uint32_t) y * mode_pitch;
        uint32_t e = expect_rgb(a + (uint32_t) x * mode_bytes);
        uint32_t p = pixel(x, y);

        if ((p != e) && (bad++ < 4))
            CHECK(0, "%s: (%d,%d) %06x, the frame buffer %06x", what, x, y, p, e);
    }
    CHECK(!bad, "%s: %d of 400 points wrong", what, bad);
}

static void
check_geometry(const char *what, int w, int h)
{
    vgacore_t   *c    = core();
    const double line = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    /* (w/8 + 40) characters of 8 dots at the VPLL */
    const double want = (double) ((w / 8 + 40) * 8) / (mode_mhz * 1e6) * cpuclock * 4294967296.0;

    CHECK((c->act_w == w) && (c->act_h == h), "%s: %dx%d, expected %dx%d", what, c->act_w, c->act_h, w, h);
    CHECK(fabs(line - want) <= want * 0.002 + 2.0, "%s: line period %.0f, expected %.0f", what, line, want);
    CHECK(c->vtotal == h + 40, "%s: %d lines, expected %d", what, c->vtotal, h + 40);
    CHECK(sv->bpp == mode_bpp, "%s: bpp %d", what, sv->bpp);
}

/* ---- tests ------------------------------------------------------------- */

static void
test_modes(void)
{
    static const struct {
        int    w, h, bpp;
        double mhz;
    } m[] = {
        { 640, 480, 8, 25.175 },  { 640, 480, 15, 25.175 },  { 640, 480, 16, 25.175 },  { 640, 480, 32, 25.175 },
        { 800, 600, 16, 40.0 },   { 1024, 768, 8, 65.0 },    { 1024, 768, 32, 65.0 },   { 1152, 864, 16, 80.0 },
        { 1280, 1024, 8, 108.0 }, { 1280, 1024, 16, 108.0 }, { 1600, 1200, 8, 162.0 },  { 1600, 1200, 16, 162.0 },
    };
    char what[64];

    for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        if ((uint32_t) m[i].w * m[i].h * ((m[i].bpp + 7) / 8) > vram_size)
            continue;
        snprintf(what, sizeof(what), "%dx%dx%d", m[i].w, m[i].h, m[i].bpp);
        mode_x(m[i].w, m[i].h, m[i].bpp, 1, 0x3ff, m[i].mhz);
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        check_geometry(what, m[i].w, m[i].h);
        check_picture(what, m[i].w, m[i].h, -1);
    }
}

/* Blanking past the display (spare 0) gives the same picture as from its last character. */
static void
test_blank(void)
{
    mode_x(800, 600, 8, 0, 0x3ff, 40.0);
    run_frames(2);
    check_geometry("blank past the display", 800, 600);
    check_picture("blank past the display", 800, 600, -1);
}

/* Line compare: a split at 200 on a 640x480 screen starts again from 0; 3FFh on a 1200-line
   screen (no bit 10) does not cut it. */
static void
test_line_compare(void)
{
    mode_x(640, 480, 16, 1, 200, 25.175);
    start_at(0x100000);
    run_frames(2);
    check_picture("split at 200", 640, 480, 200);
    if (vram_size >= 4u << 20) {
        mode_x(1600, 1200, 16, 1, 0x3ff, 162.0);
        run_frames(2);
        check_picture("1600x1200, line compare 3FFh", 1600, 1200, -1);
    }
}

/* The start: CR0C/CR0D and CR19 4:0, a dword address; a change of CR0C/CR0D flushes the 3D
   engine's batch (a page flip). */
static void
test_start(void)
{
    int f0;

    mode_x(640, 480, 32, 1, 0x3ff, 25.175);
    f0 = flushes;
    start_at(0x2a4f00);
    CHECK(flushes > f0, "a start change does not flush the 3D engine");
    run_frames(2);
    check_picture("start 2A4F00h", 640, 480, -1);
    CHECK(core()->ext.fb_start == 0x2a4f00, "fb_start %06x", core()->ext.fb_start);
    /* the offset's bit 11 (CR25 bit 5) and 10:8 (CR19 7:5) */
    crtc(0x13, 0x40);
    crtc(NV3_CRTC_REGISTER_RPC0, (crtc_in(NV3_CRTC_REGISTER_RPC0) & 0x1f) | 0xa0);
    crtc(NV3_CRTC_REGISTER_FORMAT, crtc_in(NV3_CRTC_REGISTER_FORMAT) | 0x20);
    CHECK(core()->ext.fb_step == ((0x40u | 0x500u | 0x800u) << 3), "offset with CR19/CR25 bits: step %u", core()->ext.fb_step);
}

/* Each extension bit moves its value by its weight: CR2D bits 0-3 bit 8 of the horizontal
   total, display end, blank start, sync start; CR25 bits 0-3 bit 10 of the vertical ones. */
static void
test_ext_bits(void)
{
    static const char *hn[] = { "htotal", "hdispend", "hblank_start", "hsync_start" };
    static const char *vn[] = { "vtotal", "vdispend", "vsync_start", "vblank_start" };

    for (int b = 0; b < 4; b++) {
        vgacore_t *c;
        int        h0[4], h1[4];

        mode_x(640, 480, 8, 1, 0x3ff, 25.175);
        c = core();
        h0[0] = c->htotal, h0[1] = c->hdispend, h0[2] = c->hblank_start, h0[3] = c->hsync_start;
        crtc(NV3_CRTC_REGISTER_HEB, 1 << b);
        h1[0] = c->htotal, h1[1] = c->hdispend, h1[2] = c->hblank_start, h1[3] = c->hsync_start;
        CHECK(h1[b] == h0[b] + 0x100, "CR2D bit %d: %s %d -> %d", b, hn[b], h0[b], h1[b]);
        for (int o = 0; o < 4; o++)
            if (o != b)
                CHECK(h1[o] == h0[o], "CR2D bit %d moved %s", b, hn[o]);
        crtc(NV3_CRTC_REGISTER_HEB, 0);
        h0[0] = c->vtotal, h0[1] = c->vdispend, h0[2] = c->vsync_start, h0[3] = c->vblank_start;
        crtc(NV3_CRTC_REGISTER_FORMAT, crtc_in(NV3_CRTC_REGISTER_FORMAT) | (1 << b));
        h1[0] = c->vtotal, h1[1] = c->vdispend, h1[2] = c->vsync_start, h1[3] = c->vblank_start;
        CHECK(h1[b] == h0[b] + 0x400, "CR25 bit %d: %s %d -> %d", b, vn[b], h0[b], h1[b]);
        for (int o = 0; o < 4; o++)
            if (o != b)
                CHECK(h1[o] == h0[o], "CR25 bit %d moved %s", b, vn[o]);
    }
}

/* CR1A bit 2 clear: CR25 bit 4 is bit 6 of the horizontal blank end. */
static void
test_hbe(void)
{
    mode_x(640, 480, 8, 1, 0x3ff, 25.175);
    crtc(NV3_CRTC_REGISTER_RPC1, 0x38);
    crtc(0x03, 0x80 | 0x05);
    crtc(0x05, crtc_in(0x05) & 0x7f);
    crtc(NV3_CRTC_REGISTER_FORMAT, crtc_in(NV3_CRTC_REGISTER_FORMAT) | 0x10);
    CHECK(core()->hblank_end == 0x45, "HBE %02x, expected 45h", core()->hblank_end);
    CHECK(core()->hblank_end_mask == 0x7f, "HBE mask %02x", core()->hblank_end_mask);
    crtc(NV3_CRTC_REGISTER_RPC1, 0x3c);
    CHECK(core()->hblank_end == 0x05, "CR1A bit 2 set: HBE %02x, expected 05h", core()->hblank_end);
}

/* The 32x32 A1R5G5B5 cursor at CR30/CR31 (bit 0 on), placed by PRAMDAC CURSOR_START. */
static void
test_cursor(void)
{
    const uint32_t ca = 0x100000;
    uint32_t       before, after;

    mode_x(640, 480, 32, 1, 0x3ff, 25.175);
    start_at(0x200000);
    for (int r = 0; r < 32; r++)
        for (int x = 0; x < 32; x++) {
            uint16_t v = (x < 8) ? 0xfc00 : (x < 16) ? 0x03e0 : 0x0000;
            uint32_t a = ((ca + (uint32_t) (r * 32 + x) * 2) ^ (vram_size - 0x10));

            sv->vram[a]     = v & 0xff;
            sv->vram[a + 1] = v >> 8;
        }
    crtc(NV3_CRTC_REGISTER_CURSOR_ADDR0, (ca >> 16) & 0x7f);
    crtc(NV3_CRTC_REGISTER_CURSOR_ADDR1, ((ca >> 8) & 0xf8) | 0x01);
    nv3_pramdac_write(NV3_PRAMDAC_CURSOR_START, (100u << 16) | 200u);
    vgacore_invalidate(sv);
    run_frames(2);
    CHECK(pixel(202, 110) == 0xff0000, "opaque red (FC00h): %06x", pixel(202, 110));
    before = expect_rgb(mode_start + 110 * mode_pitch + 210 * 4);
    after  = pixel(210, 110);
    CHECK(after == (before ^ 0x00ff00), "XOR 03E0h: %06x over %06x", after, before);
    CHECK(pixel(220, 110) == expect_rgb(mode_start + 110 * mode_pitch + 220 * 4), "transparent: %06x", pixel(220, 110));
    CHECK(pixel(199, 110) == expect_rgb(mode_start + 110 * mode_pitch + 199 * 4), "left of the cursor: %06x", pixel(199, 110));
    CHECK(pixel(202, 132) == expect_rgb(mode_start + 132 * mode_pitch + 202 * 4), "under the cursor: %06x", pixel(202, 132));
    /* hanging off the top left */
    nv3_pramdac_write(NV3_PRAMDAC_CURSOR_START, ((0x1000u - 4) << 16) | (0x1000u - 4));
    run_frames(2);
    CHECK(pixel(2, 2) == 0xff0000, "cursor at (-4,-4): (2,2) %06x", pixel(2, 2));
    crtc(NV3_CRTC_REGISTER_CURSOR_ADDR1, (ca >> 8) & 0xf8);
    run_frames(2);
    CHECK(pixel(2, 2) == expect_rgb(mode_start + 2 * mode_pitch + 2 * 4), "cursor off: %06x", pixel(2, 2));
}

/* CR34/CR35: the line the beam is on. */
static void
test_raster(void)
{
    int bad = 0;

    mode_x(640, 480, 8, 1, 0x3ff, 25.175);
    run_frames(1);
    for (int i = 0; i < 600; i++) {
        int want = core()->vc;
        int got  = crtc_in(NV3_CRTC_REGISTER_RL0) | (crtc_in(NV3_CRTC_REGISTER_RL1) << 8);

        if ((got != want) && (bad++ < 4))
            CHECK(0, "CR34/35 %d, the beam on %d", got, want);
        run_lines(1);
    }
    CHECK(!bad, "%d raster reads wrong", bad);
}

/* CR1D/CR1E: 32 KB read and write banks of the A0000h window. */
static void
test_banks(void)
{
    mode_x(640, 480, 8, 1, 0x3ff, 25.175);
    crtc(NV3_CRTC_REGISTER_WRITE_BANK, 5);
    crtc(NV3_CRTC_REGISTER_READ_BANK, 9);
    vgacore_write(0xa0123, 0x5a, sv);
    CHECK(sv->vram[5 * 0x8000 + 0x123] == 0x5a, "write bank 5: %02x", sv->vram[5 * 0x8000 + 0x123]);
    sv->vram[9 * 0x8000 + 0x456] = 0xc3;
    CHECK(vgacore_read(0xa0456, sv) == 0xc3, "read bank 9: %02x", vgacore_read(0xa0456, sv));
    crtc(NV3_CRTC_REGISTER_WRITE_BANK, 0);
    crtc(NV3_CRTC_REGISTER_READ_BANK, 0);
}

/* The extended registers keep all eight index bits; the I2C pins read back on CR3E. */
static void
test_regs(void)
{
    out(0x3d4, NV3_CRTC_REGISTER_PIXELMODE);
    CHECK(in(0x3d4) == NV3_CRTC_REGISTER_PIXELMODE, "CRTC index reads %02x", in(0x3d4));
    crtc(NV3_CRTC_REGISTER_HEB, 0x0f);
    CHECK(crtc_in(NV3_CRTC_REGISTER_HEB) == 0x0f, "CR2D reads %02x", crtc_in(NV3_CRTC_REGISTER_HEB));
    crtc(NV3_CRTC_REGISTER_HEB, 0x00);
    crtc(NV3_CRTC_REGISTER_I2C_GPIO, 0x10);
    CHECK((crtc_in(NV3_CRTC_REGISTER_I2C) & 0x0c) == 0x08, "I2C SCL low, SDA high: %02x", crtc_in(NV3_CRTC_REGISTER_I2C));
    crtc(NV3_CRTC_REGISTER_I2C_GPIO, 0x30);
    CHECK((crtc_in(NV3_CRTC_REGISTER_I2C) & 0x0c) == 0x0c, "I2C both high: %02x", crtc_in(NV3_CRTC_REGISTER_I2C));
    /* CR11 bit 7 protects CR00-07 but CR07 bit 4 */
    crtc(0x11, 0x80);
    crtc(0x01, 0x12);
    CHECK(crtc_in(0x01) != 0x12, "CR01 written with CR11 bit 7 set");
    crtc(0x11, 0x00);
}

/* 320x400 at 16 bpp (40 characters): shown 640 wide, each pixel twice. */
static void
test_320(void)
{
    vgacore_t *c;
    int        pairs = 0, differ = 0;

    mode_x(320, 400, 16, 1, 0x3ff, 12.5875);
    crtc(0x09, crtc_in(0x09) | 0x80);
    run_frames(2);
    c = core();
    CHECK((c->act_w == 640) && (c->act_h == 400), "320x400: %dx%d, expected 640x400", c->act_w, c->act_h);
    for (int x = 0; x < 320; x++) {
        pairs += pixel(2 * x, 0) == pixel(2 * x + 1, 0);
        differ += (x > 0) && (pixel(2 * x, 0) != pixel(2 * x - 2, 0));
    }
    CHECK((pairs == 320) && (differ > 100), "320 wide: %d of 320 pixels shown twice (%d changes)", pairs, differ);
}

/* VGA mode (CR28 0): the core's own planar/text path at 25/28 MHz; CR1A bit 0 wraps the
   CRTC at 256 KB. */
static void
test_vga(void)
{
    mode_x(640, 480, 8, 1, 0x3ff, 25.175);
    crtc(NV3_CRTC_REGISTER_PIXELMODE, 0);
    out(0x3c2, 0xe3);
    run_frames(1);
    CHECK(!core()->ext.fb, "VGA mode still on the frame buffer");
    CHECK(fabs(core()->dot_clock - 25175000.0) < 1.0, "VGA clock 0: %.0f", core()->dot_clock);
    crtc(NV3_CRTC_REGISTER_RPC1, 0x3d);
    CHECK(core()->ext.ma_mask == 0xffff, "CR1A bit 0: ma_mask %x", core()->ext.ma_mask);
}

int
main(int argc, char **argv)
{
    static uint32_t t6[256], t8[256], t15[65536], t16[65536];

    (void) argc;
    (void) argv;
    for (int i = 0; i < 256; i++) {
        t6[i] = (uint32_t) ((i & 63) * 255 / 63);
        t8[i] = (uint32_t) ((i << 16) | (i << 8) | i);
    }
    for (int i = 0; i < 65536; i++) {
        t15[i] = ((i & 0x7c00) << 9) | ((i & 0x03e0) << 6) | ((i & 0x001f) << 3);
        t16[i] = ((i & 0xf800) << 8) | ((i & 0x07e0) << 5) | ((i & 0x001f) << 3);
    }
    video_6to8   = t6;
    video_8togs  = t8;
    video_8to32  = t8;
    video_15to32 = t15;
    video_16to32 = t16;
    TIMER_USEC   = 1ull << 32;

    for (size_t i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        start_card(&cards[i]);
        DAC_PORTS_TEST(out, in, CHECK, 0);
        test_regs();
        test_modes();
        test_blank();
        test_line_compare();
        test_start();
        test_hbe();
        test_ext_bits();
        test_cursor();
        test_raster();
        test_banks();
        test_320();
        test_vga();
    }
    printf("NV3 core: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
