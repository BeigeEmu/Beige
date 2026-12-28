/*
 * Beige: tests of the NVIDIA NV1 / SGS-Thomson STG2000 (src/video/nv/nv1) on the new VGA core.
 *
 * nv1_core.c is included as C and built on the VGA core with the real vid_svga.c; the engine,
 * audio, game port and PCI are stubbed. The card's native display (PFB: widths, porches, start,
 * CONFIG_0's depth; the VPLL; the DAC cursor) must reach the core as a frame buffer: 8 bpp
 * through the palette, X1R5G5B5 and D1X1R10G10B10 straight. PRM's VGA emulation (CONFIG_0 bit 0,
 * TRACE bit 0) or a PFB without a display leaves the core's own VGA path. The DOS and Windows 95
 * runs compare the old code with the core.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/nv/nv1/nv1_core.c"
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
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
int device_get_instance(void) { return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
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
int  rom_present(const char *fn) { (void) fn; return 1; }
int  device_get_config_int(const char *name) { (void) name; return 0; }
void rom_free(rom_t *rom) { free(rom->rom); }
int  rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{ (void) rom; (void) fn; (void) address; (void) size; (void) mask; (void) file_offset; (void) flags; return 0; }
const device_t gameport_201_device = { .name = "gameport" };
void   *gameport_add(const device_t *d) { (void) d; return NULL; }
static int     stick_axes;    /* the axes there, */
static uint8_t stick_pressed; /* and the buttons pressed (bits 7:4) */
uint8_t
gameport_snapshot(int us[4])
{
    for (int i = 0; i < 4; i++)
        us[i] = (i < stick_axes) ? 578 + i : -1;
    return (0xff << stick_axes & 0x0f) | (~stick_pressed & 0xf0);
}
uint8_t inb(uint16_t p) { (void) p; return 0xff; }
void    outb(uint16_t p, uint8_t v) { (void) p; (void) v; }
void    pci_add_card(uint8_t add_type, uint8_t (*read)(int func, int addr, int len, void *priv), void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv, uint8_t *slot)
{ (void) add_type; (void) read; (void) write; (void) priv; *slot = 0; }
void    pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state) { (void) slot; (void) pci_int; (void) level; (void) set; (void) irq_state; }
void    debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }
void nv1_engine_reset(nv1_t *n) { (void) n; }
void nv1_engine_dump(nv1_t *n) { (void) n; }
uint32_t nv1_user_read(nv1_t *n, uint32_t a) { (void) n; (void) a; return 0; }
void nv1_user_write(nv1_t *n, uint32_t a, uint32_t v) { (void) n; (void) a; (void) v; }
int  nv1_pfifo_read(nv1_t *n, uint32_t a, uint32_t *v) { (void) n; (void) a; (void) v; return 0; }
int  nv1_pfifo_write(nv1_t *n, uint32_t a, uint32_t v) { (void) n; (void) a; (void) v; return 0; }
int  nv1_pgraph_read(nv1_t *n, uint32_t a, uint32_t *v) { (void) n; (void) a; (void) v; return 0; }
int  nv1_pgraph_write(nv1_t *n, uint32_t a, uint32_t v) { (void) n; (void) a; (void) v; return 0; }
void nv1_pgraph_direct(nv1_t *n, uint32_t a, uint32_t v) { (void) n; (void) a; (void) v; }
void nv1_batch_init(nv1_t *n) { (void) n; }
void nv1_batch_close(nv1_t *n) { (void) n; }
static int flushes;
void nv1_batch_flush(nv1_t *n) { (void) n; flushes++; }
void nv1_batch_touch_slow(nv1_t *n, uint32_t a, uint32_t l) { (void) n; (void) a; (void) l; }
void nv1_saturn_init(nv1_t *n) { (void) n; }
uint8_t nv1_saturn_read(nv1_t *n, int p) { (void) n; (void) p; return 0xff; }
void nv1_saturn_write(nv1_t *n, int p, uint8_t v) { (void) n; (void) p; (void) v; }
void nv1_audio_init(nv1_t *n) { (void) n; }
void nv1_audio_close(nv1_t *n) { (void) n; }
void nv1_audio_debug(nv1_t *n, const char *a) { (void) n; (void) a; }
void nv1_prm_isa_init(nv1_t *n) { (void) n; }
void nv1_prm_isa_debug(nv1_t *n, const char *a) { (void) n; (void) a; }
uint8_t nv1_prm_isa_prmio_read(nv1_t *n, uint16_t p) { (void) n; (void) p; return 0xff; }
void nv1_prm_isa_prmio_write(nv1_t *n, uint16_t p, uint8_t v) { (void) n; (void) p; (void) v; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char *name;
    int         chip;
    int         mb;
} card_t;

static const card_t cards[] = {
    { "NV1 (4 MB)", NV1_CHIP_NV1, 4 },
    { "STG2000 (2 MB)", NV1_CHIP_STG2000, 2 },
};

static const device_t test_device = { .name = "nv1 test", .internal_name = "nv1test", .flags = DEVICE_PCI };

static const card_t *card;
static nv1_t        *nv;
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

static uint8_t in(uint16_t p) { return nv1_vga_in(p, nv); }
static void    out(uint16_t p, uint8_t v) { nv1_vga_out(p, v, nv); }
static vgacore_t *core(void) { return (vgacore_t *) sv->vgacore; }
static void    pfb(uint32_t off, uint32_t v) { nv1_reg_write(nv, NV1_PFB + off, v); }
static void    dac(int idx, uint8_t v) { nv->dac_ext[idx] = v; }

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
    nv         = calloc(1, sizeof(nv1_t));
    vram_size  = (uint32_t) d->mb << 20;
    nv->chip      = d->chip;
    nv->vram_size = vram_size;
    svga_init(&test_device, &nv->svga, nv, vram_size, nv1_recalctimings, nv1_vga_in, nv1_vga_out, NULL, NULL);
    sv              = &nv->svga;
    sv->decode_mask = vram_size - 1;
    nv->core        = 1;
    vgacore_init(sv, VGACORE_NO_IRQ | VGACORE_PACKED_C4);
    core()->timing_hook = nv1_core_timing;
    core()->pointer     = nv1_core_pointer;
    core()->card        = nv;
    sv->vsync_callback  = nv1_vsync;
    nv1_reset(nv);
    out(0x3c2, 0x23);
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

/* ---- native modes ------------------------------------------------------ */

static int      mode_bpp;
static int      mode_pitch;
static int      mode_bytes;
static uint32_t mode_start;
static double   mode_mhz;

/* The VPLL nearest <mhz>: 12.096 MHz x N / (M * P). */
static double
set_vclk(double mhz)
{
    int    bm = 1, bn = 1, bp = 1;
    double best = 1e9, f = 0.0;

    for (int p = 1; p <= 8; p <<= 1)
        for (int m = 1; m < 16; m++) {
            int    n = (int) floor(mhz * m * p / 12.096 + 0.5);
            double g = 12.096 * n / m / p;

            if ((n > 0) && (n < 256) && (fabs(g - mhz) < best)) {
                best = fabs(g - mhz);
                bm = m, bn = n, bp = p, f = g;
            }
        }
    dac(DAC_VPLL_M, bm);
    dac(DAC_VPLL_N, bn);
    dac(DAC_VPLL_P, bp);
    return f;
}

/* A native mode: PRM's VGA emulation off, PFB's widths and porches (in
   pixels, as XFree86's nv1 driver writes them: the back porch takes the
   last 3 back), CONFIG_0's depth. */
static void
mode_native(int w, int h, int bpp, double mhz, uint32_t start)
{
    mode_bpp   = bpp;
    mode_bytes = (bpp + 7) / 8;
    mode_pitch = w * mode_bytes;
    mode_start = start;
    nv->r_prm[PRM_CONFIG_0 >> 2] &= ~1u;
    nv->r_prm[PRM_TRACE >> 2] = 0;
    mode_mhz = set_vclk(mhz);
    pfb(PFB_CONFIG_0, ((bpp == 8) ? 1u : (bpp == 15) ? 2u : 3u) << 8);
    pfb(PFB_START, start);
    pfb(PFB_HOR_FRONT_PORCH, 16);
    pfb(PFB_HOR_SYNC_WIDTH, 96);
    pfb(PFB_HOR_BACK_PORCH, 48);
    pfb(PFB_VER_FRONT_PORCH, 10);
    pfb(PFB_VER_SYNC_WIDTH, 2);
    pfb(PFB_VER_BACK_PORCH, 33 + 3);
    pfb(PFB_VER_DISP_WIDTH, h);
    pfb(PFB_HOR_DISP_WIDTH, w);
    svga_recalctimings(sv);
}

static uint32_t
expect_rgb(uint32_t a)
{
    const uint8_t *b = &sv->vram[a & (vram_size - 1)];
    uint32_t       v = b[0] | (b[1] << 8) | ((uint32_t) b[2] << 16) | ((uint32_t) b[3] << 24);

    if (mode_bpp == 8)
        return sv->pallook[b[0]] & 0xffffff;
    if (mode_bpp == 32)
        return (((v >> 22) & 0xff) << 16) | (((v >> 12) & 0xff) << 8) | ((v >> 2) & 0xff);
    return (((v >> 10) & 0x1f) << 19) | (((v >> 5) & 0x1f) << 11) | ((v & 0x1f) << 3);
}

static void
check_picture(const char *what, int w, int h)
{
    int bad = 0;

    for (int i = 0; i < 400; i++) {
        int      x = (int) ((i * 7919u) % (unsigned) w);
        int      y = (int) ((i * 104729u) % (unsigned) h);
        uint32_t e = expect_rgb(mode_start + (uint32_t) y * mode_pitch + (uint32_t) x * mode_bytes);
        uint32_t p = pixel(x, y);

        if ((p != e) && (bad++ < 4))
            CHECK(0, "%s: (%d,%d) %06x, the frame buffer %06x", what, x, y, p, e);
    }
    CHECK(!bad, "%s: %d of 400 points wrong", what, bad);
}

static void
check_geometry(const char *what, int w, int h)
{
    vgacore_t   *c     = core();
    const double line  = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const int    htot  = w + 16 + 96 + 48 - 3; /* the porches less 3, as nv1driver.c writes them */
    const double want  = (double) (htot & ~7) / (mode_mhz * 1e6) * cpuclock * 4294967296.0;

    CHECK(nv->native, "%s: not native", what);
    CHECK((c->act_w == w) && (c->act_h == h), "%s: %dx%d, expected %dx%d", what, c->act_w, c->act_h, w, h);
    CHECK(fabs(line - want) <= want * 0.002 + 2.0, "%s: line period %.0f, expected %.0f", what, line, want);
    CHECK(c->vtotal == h + 10 + 2 + 33, "%s: %d lines, expected %d", what, c->vtotal, h + 45);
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
        { 640, 480, 8, 25.175 }, { 640, 480, 15, 25.175 },  { 640, 480, 32, 25.175 }, { 800, 600, 8, 40.0 },
        { 800, 600, 15, 40.0 },  { 800, 600, 32, 40.0 },    { 1024, 768, 8, 65.0 },   { 1024, 768, 15, 65.0 },
        { 1152, 864, 8, 80.0 },  { 1280, 1024, 8, 108.0 },  { 1280, 1024, 15, 108.0 },
    };
    char what[64];

    for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        if ((uint32_t) m[i].w * m[i].h * ((m[i].bpp + 7) / 8) > vram_size)
            continue;
        snprintf(what, sizeof(what), "%dx%dx%d", m[i].w, m[i].h, m[i].bpp);
        mode_native(m[i].w, m[i].h, m[i].bpp, m[i].mhz, 0);
        fill_vram();
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        check_geometry(what, m[i].w, m[i].h);
        check_picture(what, m[i].w, m[i].h);
    }
}

/* PFB_START moves the picture, latched for the next frame. */
static void
test_start(void)
{
    mode_native(640, 480, 8, 25.175, 0x40000);
    run_frames(2);
    check_picture("start 40000h", 640, 480);
    mode_start = 0x10008;
    pfb(PFB_START, mode_start);
    run_frames(2);
    check_picture("start 10008h", 640, 480);
}

/* A write into the frame buffer shows at the next frame (changedvram, as the
   engine marks it). */
static void
test_changed(void)
{
    mode_native(640, 480, 15, 25.175, 0);
    run_frames(2);
    for (int x = 0; x < 64; x++) {
        uint32_t a = 100 * mode_pitch + (uint32_t) (200 + x) * 2;

        sv->vram[a]     = 0x00;
        sv->vram[a + 1] = 0x7c; /* red */
        sv->changedvram[a >> 12] = 2;
    }
    run_frames(2);
    CHECK(pixel(210, 100) == 0xf80000, "red written into VRAM: %06x", pixel(210, 100));
    check_picture("after a VRAM write", 640, 480);
}

/* The DAC's 32x32 two-plane cursor over the native picture. */
static void
test_cursor(void)
{
    mode_native(640, 480, 32, 25.175, 0);
    run_frames(1);
    for (int r = 0; r < 32; r++) {
        /* plane 0 all set, plane 1 the left half: value 3 (colour 3) left,
           1 right */
        for (int b = 0; b < 4; b++) {
            nv->dac_ext[0x100 + r * 4 + b] = 0xff;
            nv->dac_ext[0x180 + r * 4 + b] = (b < 2) ? 0xff : 0x00;
        }
    }
    dac(0x50, 0x00), dac(0x51, 0x00), dac(0x52, 0xff); /* colour 1 */
    dac(0x58, 0x00), dac(0x59, 0xff), dac(0x5a, 0x00); /* colour 3 */
    dac(DAC_CURSOR_X_LO, 200), dac(DAC_CURSOR_X_HI, 0);
    dac(DAC_CURSOR_Y_LO, 100), dac(DAC_CURSOR_Y_HI, 0);
    dac(DAC_CURSOR_CTRL_A, 1);
    vgacore_invalidate(sv);
    run_frames(2);
    uint32_t l = pixel(205, 110), r = pixel(225, 110);
    CHECK(l != expect_rgb(110 * mode_pitch + 205 * 4), "cursor left half not drawn: %06x", l);
    CHECK(r != expect_rgb(110 * mode_pitch + 225 * 4), "cursor right half not drawn: %06x", r);
    CHECK(l != r, "cursor halves the same: %06x", l);
    CHECK(pixel(199, 110) == expect_rgb(110 * mode_pitch + 199 * 4), "left of the cursor: %06x", pixel(199, 110));
    CHECK(pixel(205, 132) == expect_rgb(132 * mode_pitch + 205 * 4), "under the cursor: %06x", pixel(205, 132));
    /* moved: where it was is the picture again */
    dac(DAC_CURSOR_Y_LO, 200);
    run_frames(2);
    CHECK(pixel(205, 110) == expect_rgb(110 * mode_pitch + 205 * 4), "cursor moved away: %06x", pixel(205, 110));
    CHECK(pixel(205, 210) != expect_rgb(210 * mode_pitch + 205 * 4), "cursor moved here: %06x", pixel(205, 210));
    dac(DAC_CURSOR_Y_LO, 100);
    run_frames(2);
    dac(DAC_CURSOR_CTRL_A, 0);
    run_frames(2);
    CHECK(pixel(205, 110) == expect_rgb(110 * mode_pitch + 205 * 4), "cursor off: %06x", pixel(205, 110));
}

/* PRM's VGA emulation on (CONFIG_0 TEXT, or TRACE): the core's own VGA path,
   not the frame buffer. */
static void
test_vga(void)
{
    mode_native(640, 480, 8, 25.175, 0);
    run_frames(1);
    CHECK(nv->native && core()->ext.fb, "native before");
    nv->r_prm[PRM_TRACE >> 2] = 1;
    svga_recalctimings(sv);
    run_frames(2);
    CHECK(!nv->native && !core()->ext.fb, "TRACE on: native %d, fb %d", nv->native, core()->ext.fb);
    nv->r_prm[PRM_TRACE >> 2] = 0;
    nv->r_prm[PRM_CONFIG_0 >> 2] |= 1;
    svga_recalctimings(sv);
    run_frames(2);
    CHECK(!nv->native && !core()->ext.fb, "TEXT on: native %d", nv->native);
    nv->r_prm[PRM_CONFIG_0 >> 2] &= ~1u;
    pfb(PFB_HOR_DISP_WIDTH, 0);
    svga_recalctimings(sv);
    CHECK(!nv->native, "no PFB display: native %d", nv->native);
    /* back to native: a mode change flushes the engine's batch */
    nv->batch = (void *) 1;
    flushes   = 0;
    mode_native(640, 480, 8, 25.175, 0);
    CHECK(flushes > 0, "a mode change flushes the batch");
    nv->batch = NULL;
    run_frames(2);
    check_picture("native again", 640, 480);
}

/* VESA 101h as the Edge 3D BIOS sets it (the registers read back in a DOS
   guest): chain 4, 640x480 a byte a pixel, eight 64 KB banks through PRM 1E10h
   bits 2:0, shown by PFB from START on (VBE 4F07h) with the access log on. */
static uint8_t
vbe_byte(uint32_t a)
{
    return (uint8_t) ((a * 40503u) >> 13);
}

static void
check_vbe(const char *what, uint32_t start)
{
    int bad = 0;

    run_frames(3);
    CHECK((core()->act_w == 640) && (core()->act_h == 480), "%s: %dx%d", what, core()->act_w, core()->act_h);
    for (int i = 0; i < 2000; i++) {
        uint32_t x = (i * 7919u) % 640, y = (i * 104729u) % 480, a = start + y * 640 + x;
        uint32_t e = sv->pallook[(a < 0x80000) ? vbe_byte(a) : 0] & 0xffffff;

        if ((pixel(x, y) != e) && (bad++ < 3))
            CHECK(0, "%s: (%u,%u) %06x, written %06x", what, x, y, pixel(x, y), e);
    }
    CHECK(!bad, "%s: %d of 2000 points wrong", what, bad);
}

static void
test_vbe(void)
{
    static const uint8_t cr[25] = { 95, 79, 80, 130, 84, 128, 11, 62, 0, 64, 0, 0, 0, 0, 0, 0, 234, 140, 223, 80, 96, 231, 4, 171, 255 };
    static const uint8_t ar[21] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0x01, 0, 15, 0, 0 };
    static const uint8_t sr[5]  = { 3, 1, 15, 0, 14 };
    static const uint8_t gr[9]  = { 0, 0, 0, 0, 0, 64, 5, 15, 255 };

    nv->r_prm[PRM_CONFIG_0 >> 2] &= ~1u;
    nv->r_prm[PRM_TRACE >> 2] = 1;
    set_vclk(25.175);
    pfb(PFB_CONFIG_0, 0x130);
    pfb(PFB_START, 0);
    pfb(PFB_HOR_FRONT_PORCH, 16);
    pfb(PFB_HOR_SYNC_WIDTH, 96);
    pfb(PFB_HOR_BACK_PORCH, 48);
    pfb(PFB_VER_FRONT_PORCH, 11);
    pfb(PFB_VER_SYNC_WIDTH, 2);
    pfb(PFB_VER_BACK_PORCH, 32);
    pfb(PFB_HOR_DISP_WIDTH, 640);
    pfb(PFB_VER_DISP_WIDTH, 480);
    out(0x3c2, 0xe3);
    for (int i = 0; i < 5; i++)
        out(0x3c4, i), out(0x3c5, sr[i]);
    out(0x3d4, 0x11), out(0x3d5, 0);
    for (int i = 0; i < 25; i++)
        out(0x3d4, i), out(0x3d5, cr[i]);
    for (int i = 0; i < 9; i++)
        out(0x3ce, i), out(0x3cf, gr[i]);
    (void) nv1_vga_in(0x3da, nv);
    for (int i = 0; i < 21; i++)
        out(0x3c0, i), out(0x3c0, ar[i]);
    out(0x3c0, 0x20);
    svga_recalctimings(sv);
    memset(sv->vram, 0, vram_size);

    for (uint32_t bank = 0; bank < 8; bank++) {
        nv1_reg_write(nv, NV1_PRM + PRM_BANK, bank);
        CHECK(nv1_reg_read(nv, NV1_PRM + PRM_BANK) == bank, "bank %u reads back %08x", bank, nv1_reg_read(nv, NV1_PRM + PRM_BANK));
        for (uint32_t a = 0; a < 0x10000; a++)
            nv1_vmem_write(nv, 0xa0000 + a, vbe_byte((bank << 16) + a));
    }
    for (uint32_t bank = 0; bank < 8; bank += 3) {
        nv1_reg_write(nv, NV1_PRM + PRM_BANK, bank);
        CHECK(nv1_vmem_read(nv, 0xa1235) == vbe_byte((bank << 16) + 0x1235), "bank %u read", bank);
    }
    check_vbe("101h", 0);
    pfb(PFB_START, 100 * 640 + 64);
    check_vbe("101h, START (64,100)", 100 * 640 + 64);
    CHECK(core()->vtotal == 525, "101h: %d lines", core()->vtotal);
    CHECK(core()->htotal == 100, "101h: %d characters", core()->htotal);
    nv1_reg_write(nv, NV1_PRM + PRM_BANK, 0x1000);
    CHECK(nv1_vmem_read(nv, 0xa1235) == vbe_byte(0x1235), "1000h: bank 0");
    /* 13h (320 doubled) stays with the VGA core */
    pfb(PFB_START, 0);
    pfb(PFB_CONFIG_0, 0x00100130);
    CHECK(!nv->native, "13h: native");
}

/* Channel n of the game port as the Windows driver makes it out of the DAC's registers. */
static int
game_channel(int n)
{
    const uint8_t open = nv1_dgp_read(0x3e);
    const uint8_t low  = nv1_dgp_read(0x3f);

    if (open & (1 << n))
        return (low & (1 << n)) ? 0 : 0xffff;
    return nv1_dgp_read(0x40 + n * 2) | (nv1_dgp_read(0x41 + n * 2) << 8);
}

static void
test_game_port(void)
{
    for (stick_axes = 0; stick_axes <= 4; stick_axes++)
        for (int b = 0; b < 16; b++) {
            stick_pressed = b << 4;
            for (int n = 0; n < 4; n++)
                CHECK(game_channel(n) == ((n < stick_axes) ? 578 + n : 0xffff), "%d axes: axis %d reads %04X",
                      stick_axes, n, game_channel(n));
            for (int n = 0; n < 4; n++)
                CHECK(game_channel(4 + n) == ((b & (1 << n)) ? 0 : 0xffff), "buttons %X: button %d reads %04X", b, n,
                      game_channel(4 + n));
        }
    /* What the driver takes for "no joystick". */
    stick_axes    = 0;
    stick_pressed = 0;
    CHECK(((nv1_dgp_read(0x3e) & 0x0f) == 0x0f) && !nv1_dgp_read(0x3f), "no joystick is not seen as such");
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
        test_modes();
        test_start();
        test_changed();
        test_cursor();
        test_vga();
        test_vbe();
        test_game_port();
    }
    printf("NV1 core: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
