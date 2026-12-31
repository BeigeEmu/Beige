/*
 * Beige: tests of the NVIDIA RIVA TNT / TNT2 / GeForce 256 (src/video/nv/nv4) on the new VGA core.
 *
 * The VGA side of the card (nv4_vga.c, nv4_vga_core.c, nv4_pcrtc.c, nv4_pramdac.c, nv4_pvideo.c) is
 * included as C and built on the VGA core with the real vid_svga.c; the engines are stubbed and the card
 * is put together as nv4_init() does. With "legacy" as the first argument the card runs on the old code
 * and only the checks that hold for both run (the registers, the lock). On the core, the card also gets a
 * twin on the old code with the same registers: width, height, line period, line count and depth are
 * compared with what the old code works out, and the picture with the memory as the chips' registers lay
 * it out: the extended formats of CR28 at 8/15/16/32 bpp from PCRTC_START, the extended bits of
 * CR19/CR25/CR2D, CR1A bit 2 (large screen: line compare off, HBE bit 6), the "no split" 3FFh on screens
 * over 1024 lines, the palette as a gamma ramp, the hardware cursor (A1R5G5B5, the NV10's A8R8G8B8) and a
 * start written in the middle of a frame.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/nv/nv4/nv4_vga.c"
#include "../../src/video/nv/nv4/nv4_vga_core.c"
#include "../../src/video/nv/nv4/subsystems/nv4_pcrtc.c"
#include "../../src/video/nv/nv4/subsystems/nv4_pramdac.c"
#include "../../src/video/nv/nv4/subsystems/nv4_pvideo.c"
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
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { (void) dev_handle; (void) scl; (void) sda; }
uint8_t i2c_gpio_get_scl(void *dev_handle) { (void) dev_handle; return 1; }
uint8_t i2c_gpio_get_sda(void *dev_handle) { (void) dev_handle; return 1; }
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
double nv4_crystal_hz(const nv4_t *nv4) { return nv4->board->crystal_14m ? 14318180.0 : 13500000.0; }
void nv4_3d_sync(nv4_t *nv4, int why) { (void) nv4; (void) why; }
void nv4_3d_access(nv4_t *nv4, uint32_t lo, uint32_t hi, int why) { (void) nv4; (void) lo; (void) hi; (void) why; }
void nv4_pmc_update_irq(nv4_t *nv4) { (void) nv4; }
void nv4_3d_flush(nv4_t *nv4) { (void) nv4; }
void nv4_3d_vblank(nv4_t *nv4, uint32_t lo, uint32_t hi) { (void) nv4; (void) lo; (void) hi; }
void nv4_ramin_write16(nv4_t *nv4, uint32_t off, uint16_t val) { nv4_ramin_write8(nv4, off, val & 0xff); nv4_ramin_write8(nv4, off + 1, val >> 8); }
void nv4_ramin_write32(nv4_t *nv4, uint32_t off, uint32_t val) { nv4_ramin_write16(nv4, off, val & 0xffff); nv4_ramin_write16(nv4, off + 2, val >> 16); }
uint32_t nv4_mmio_read(nv4_t *nv4, uint32_t addr, int len) { (void) nv4; (void) addr; (void) len; return 0; }
void nv4_mmio_write(nv4_t *nv4, uint32_t addr, uint32_t val, int len) { (void) nv4; (void) addr; (void) val; (void) len; }
uint8_t nv4_ramin_read8(nv4_t *nv4, uint32_t off) { return nv4->svga.vram[(off ^ nv4->ramin_flip) & nv4->vram_mask]; }
uint16_t nv4_ramin_read16(nv4_t *nv4, uint32_t off) { return nv4_ramin_read8(nv4, off) | (nv4_ramin_read8(nv4, off + 1) << 8); }
uint32_t nv4_ramin_read32(nv4_t *nv4, uint32_t off) { return nv4_ramin_read16(nv4, off) | ((uint32_t) nv4_ramin_read16(nv4, off + 2) << 16); }
void nv4_ramin_write8(nv4_t *nv4, uint32_t off, uint8_t val) { nv4->svga.vram[(off ^ nv4->ramin_flip) & nv4->vram_mask] = val; }

/* ---- harness ---------------------------------------------------------- */

static const nv4_board_t boards[] = {
    { "tnt", "", 0x0020, NV4_CHIP_TNT, 0x04, 0, 0, 0, 0 },
    { "tnt2", "", 0x0028, NV4_CHIP_TNT2, 0x11, 0, 0, 1, 0 },
    { "nv10", "", 0x0100, NV4_CHIP_NV10, 0x10, 0, 0, 1, 0 },
};

typedef struct {
    const char        *name;
    const nv4_board_t *board;
    int                mb;
} card_t;

static const card_t cards[] = {
    { "TNT", &boards[0], 16 },
    { "TNT2", &boards[1], 32 },
    { "NV10", &boards[2], 32 },
};

static const device_t test_device = { .name = "nv test", .internal_name = "nvtest", .flags = DEVICE_AGP };

static const card_t *card;
static int           legacy;
static nv4_t        *m;     /* the card the helpers talk to */
static nv4_t        *main3; /* the card under test */
static nv4_t        *twin;  /* the same board on the old code (core runs only) */
static svga_t       *sv;
static bitmap_t      bmp;
static int           failures;
static int           checks;
static int           max_shown = 80;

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

static void
use(nv4_t *c)
{
    m  = c;
    sv = &c->svga;
}

static void    out(uint16_t p, uint8_t v) { nv4_vga_out(p, v, m); }
static uint8_t in(uint16_t p) { return nv4_vga_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }

/* A scrambled palette: the components differ, so a swapped or unconverted one shows. */
static void
load_pal(void)
{
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, (i * 7 + 3) & 0xff);
        out(0x3c9, (i * 13 + 5) & 0xff);
        out(0x3c9, 255 - i);
    }
}

/* The card as nv4_init() and nv4_reset() put it together, but for the engines. */
static nv4_t *
make_card(const card_t *d, int old)
{
    nv4_t *nv4 = calloc(1, sizeof(nv4_t));

    vga_legacy_core = old;
    nv4->board      = d->board;
    nv4->chip       = d->board->chip;
    nv4->is_agp     = 1;
    nv4->vram_size  = (uint32_t) d->mb << 20;
    nv4->vram_mask  = nv4->vram_size - 1;
    nv4->ramin_flip = nv4->vram_size - 64;
    nv4->core       = !vgacore_legacy_forced();
    svga_init(&test_device, &nv4->svga, nv4, nv4->vram_size,
              nv4->core ? NULL : nv4_recalctimings, nv4_vga_in, nv4_vga_out,
              nv4->core ? NULL : nv4_hwcursor_draw, nv4->core ? NULL : nv4_pvideo_draw);
    nv4->svga.vblank_start       = nv4_vblank_start;
    nv4->svga.hwcursor.cur_xsize = 32;
    nv4->svga.hwcursor.cur_ysize = 32;
    nv4->i2c                     = i2c_gpio_init("ddc_nv4");
    if (nv4->chip >= NV4_CHIP_TNT2)
        nv4->i2c1 = i2c_gpio_init("i2c_nv5_sp1");
    if (nv4->core)
        nv4_core_init(nv4);
    nv4_vga_init(nv4);
    nv4->pci_regs[0x54]           = 0x01;
    nv4->pci_regs[PCI_REG_COMMAND] = PCI_COMMAND_IO | PCI_COMMAND_MEM;
    nv4_pcrtc_reset(nv4);
    nv4_pramdac_reset(nv4);
    nv4_pvideo_reset(nv4);
    nv4_vga_reset(nv4);
    nv4->svga.fullchange = 3;
    svga_recalctimings(&nv4->svga);
    use(nv4);
    out(0x3c2, 0x23);
    seq(0, 3);
    load_pal();
    return nv4;
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < m->vram_size; i++)
        sv->vram[i] = (i * 2654435761u) >> 24;
    if (sv->vgacore)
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
    twin       = legacy ? NULL : make_card(d, 1);
    if (twin)
        fill_vram();
    main3 = make_card(d, legacy);
    use(main3);
    fill_vram();
}

#define BOTH(stmt)                \
    do {                          \
        if (twin) {               \
            use(twin);            \
            stmt;                 \
        }                         \
        use(main3);               \
        stmt;                     \
    } while (0)

static void
run_lines(int n)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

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
    vgacore_t *c     = (vgacore_t *) sv->vgacore;
    int        guard = 0;

    do
        run_lines(1);
    while ((c->vc != 0) && (guard++ < 10000));
    run_lines(c->vtotal * n);
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 2047] & 0xffffff;
}

static void
compare_old(const char *what)
{
    vgacore_t   *c       = (vgacore_t *) main3->svga.vgacore;
    svga_t      *o       = &twin->svga;
    const double newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double oldline = (double) o->dispontime + (double) o->dispofftime;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == (o->dispend << (c->ext.ilace ? 1 : 0)), "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what,
          newline, oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
    if (getenv("NV_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d; new htotal %d dots %d div %d vtotal %d w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w, c->act_h);
}

/* ---- modes ------------------------------------------------------------- */

static int      mode_bpp;
static int      mode_pitch; /* bytes a line */
static int      mode_bytes; /* bytes a pixel */
static uint32_t mode_start;

/* The VPLL at <mhz> (crystal x N / M / 2^P), as the BIOS programs a mode's clock. */
static void
set_vclk(double mhz)
{
    const double xtal = nv4_crystal_hz(m) / 1e6;
    int          bm = 7, bn = 1, bp = 0;
    double       best = 1e9;

    for (int p = 0; p < 4; p++)
        for (int mm = 7; mm < 14; mm++) {
            int    n = (int) floor(mhz * mm * (1 << p) / xtal + 0.5);
            double f = xtal * n / mm / (1 << p);

            if ((n > 0) && (n < 256) && (fabs(f - mhz) < best)) {
                best = fabs(f - mhz);
                bm   = mm;
                bn   = n;
                bp   = p;
            }
        }
    nv4_pramdac_write(m, NV4_PRAMDAC_VPLL_COEFF, (uint32_t) (bp << 16) | (uint32_t) (bn << 8) | (uint32_t) bm);
    nv4_pramdac_write(m, NV4_PRAMDAC_PLL_COEFF_SELECT, NV4_PLL_SELECT_PROG_VPLL);
}

/* The start of the frame buffer, through PCRTC_START as the drivers set it. */
static void
start_at(uint32_t s)
{
    mode_start = s;
    nv4_pcrtc_write(m, NV4_PCRTC_START_ADDR, s);
}

/* An extended mode of w x h at bpp (8, 15, 16, 32) with its extended bits in CR19/CR25/CR2D,
   blanking from the last displayed character (spare, as the BIOS's) or past it; CR1A bit 2 set
   (line compare on), CR18 at <lc> with its bits 8/9 and 10 (CR25 has none). */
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
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_RW);
    crtc(0x11, 0x00);
    out(0x3c2, 0xef);
    seq(0, 1);
    seq(1, 0x01);
    seq(2, 0x0f);
    seq(4, 0x0e);
    seq(0, 3);
    gdc(5, 0x40);
    gdc(6, 0x05);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    attr(0x13, 0x00);
    set_vclk(mhz);
    nv4_pramdac_write(m, NV4_PRAMDAC_GENERAL_CONTROL, 0x00100001 | ((bpp == 16) ? NV4_PRAMDAC_GC_ALT_MODE : 0));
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
    crtc(NV4_CR_RPC0, (off >> 3) & 0xe0);
    crtc(NV4_CR_RPC1, 0x3c);
    crtc(NV4_CR_LSR, (((vt - 2) >> 10) & 1) | ((((h - 1) >> 10) & 1) << 1) | (((vss >> 10) & 1) << 2) | (((vbs >> 10) & 1) << 3)
                          | (((off >> 11) & 1) << 5));
    crtc(NV4_CR_HEB, (((ht - 5) >> 8) & 1) | ((((hd - 1) >> 8) & 1) << 1) | (((hbs >> 8) & 1) << 2) | (((hss >> 8) & 1) << 3));
    crtc(NV4_CR_ILACE, 0xff);
    crtc(NV4_CR_PIXEL, (bpp == 8) ? 1 : (bpp == 32) ? 3 : 2);
    crtc(0x11, vse & 0x0f);
    start_at(0);
}

/* The colour a pixel of the frame buffer shows: through the palette as a gamma ramp (8 bpp: an index). */
static uint32_t
expect_rgb(uint32_t a)
{
    const uint8_t *b = &sv->vram[a & m->vram_mask];
    uint16_t       v = b[0] | (b[1] << 8);
    uint8_t        r, g, bl;

    if (mode_bpp == 8)
        return sv->pallook[b[0]] & 0xffffff;
    if (mode_bpp == 32) {
        r  = b[2];
        g  = b[1];
        bl = b[0];
    } else if (mode_bpp == 16) {
        r  = (v >> 8) & 0xf8;
        g  = (v >> 3) & 0xfc;
        bl = (v << 3) & 0xf8;
    } else {
        r  = (v >> 7) & 0xf8;
        g  = (v >> 2) & 0xf8;
        bl = (v << 3) & 0xf8;
    }
    /* each field indexes the gamma ramp widened by repeating its top bits */
    if (mode_bpp != 32) {
        r |= r >> 5;
        g |= (mode_bpp == 16) ? (g >> 6) : (g >> 5);
        bl |= bl >> 5;
    }
    return (sv->pallook[r] & 0xff0000) | (sv->pallook[g] & 0x00ff00) | (sv->pallook[bl] & 0x0000ff);
}

/* Each of <n> sample points shows the frame buffer at <start>; rows past <split> (if any) from 0. */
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

/* ---- tests ------------------------------------------------------------- */

/* CR1F: 57h unlocks the extended registers, 99h locks them (they read 0), 75h is read-only. */
static void
test_regs(void)
{
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_RW);
    CHECK(crtc_in(NV4_CR_LOCK) == 3, "CR1F unlocked reads %02x", crtc_in(NV4_CR_LOCK));
    crtc(NV4_CR_PIXEL, 0x02);
    CHECK(crtc_in(NV4_CR_PIXEL) == 0x02, "CR28 reads %02x", crtc_in(NV4_CR_PIXEL));
    crtc(NV4_CR_HEB, 0x0f);
    CHECK(crtc_in(NV4_CR_HEB) == 0x0f, "CR2D reads %02x", crtc_in(NV4_CR_HEB));
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_RO);
    CHECK(crtc_in(NV4_CR_LOCK) == 1, "CR1F read-only reads %02x", crtc_in(NV4_CR_LOCK));
    crtc(NV4_CR_PIXEL, 0x03);
    CHECK(crtc_in(NV4_CR_PIXEL) == 0x02, "CR28 written read-only: %02x", crtc_in(NV4_CR_PIXEL));
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_LOCK);
    CHECK(crtc_in(NV4_CR_LOCK) == 0, "CR1F locked reads %02x", crtc_in(NV4_CR_LOCK));
    CHECK(crtc_in(NV4_CR_PIXEL) == 0, "CR28 locked reads %02x", crtc_in(NV4_CR_PIXEL));
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_RW);
    crtc(NV4_CR_PIXEL, 0x00);
    crtc(NV4_CR_HEB, 0x00);
    /* The standard registers stay reachable whatever the lock. */
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_LOCK);
    crtc(0x13, 0x55);
    CHECK(crtc_in(0x13) == 0x55, "CR13 locked reads %02x", crtc_in(0x13));
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_RW);
}

/* The extended formats against the old code and the frame buffer. */
static void
test_modes(void)
{
    static const struct {
        int    w, h, bpp, spare;
        double mhz;
    } modes[] = {
        { 640, 480, 8, 1, 25.175 },  { 640, 480, 15, 1, 25.175 }, { 640, 480, 16, 1, 25.175 },
        { 640, 480, 32, 1, 25.175 }, { 800, 600, 16, 0, 40.0 },   { 1024, 768, 8, 0, 65.0 },
        { 1024, 768, 32, 0, 65.0 },  { 1280, 1024, 16, 0, 108.0 }, { 1600, 1200, 8, 0, 162.0 },
        { 1920, 1440, 16, 0, 234.0 },
    };
    char what[64];

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        if ((modes[i].w * modes[i].h * ((modes[i].bpp + 7) / 8)) > (int) main3->vram_size)
            continue;
        snprintf(what, sizeof(what), "%dx%dx%d%s", modes[i].w, modes[i].h, modes[i].bpp, modes[i].spare ? " spare" : "");
        BOTH(mode_x(modes[i].w, modes[i].h, modes[i].bpp, modes[i].spare, 0x3ff, modes[i].mhz));
        use(main3);
        if (legacy)
            continue;
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        compare_old(what);
        CHECK(((vgacore_t *) sv->vgacore)->act_w == modes[i].w, "%s: %d wide", what, ((vgacore_t *) sv->vgacore)->act_w);
        CHECK(((vgacore_t *) sv->vgacore)->act_h == modes[i].h, "%s: %d high", what, ((vgacore_t *) sv->vgacore)->act_h);
        check_picture(what, modes[i].w, modes[i].h, -1);
        /* A start elsewhere (dword-aligned), taken at the next frame. */
        start_at(0x123450 & ~3u & m->vram_mask);
        run_frames(2);
        check_picture(what, modes[i].w, modes[i].h, -1);
    }
}

/* Line compare: on with CR1A bit 2 set, off with it clear; 3FFh is no split on a tall screen. */
static void
test_line_compare(void)
{
    if (legacy)
        return;
    mode_x(640, 480, 8, 0, 200, 25.175);
    start_at(0x200000);
    run_frames(2);
    check_picture("split at 200", 640, 480, 200);
    crtc(NV4_CR_RPC1, 0x38);
    run_frames(2);
    check_picture("CR1A bit 2 clear", 640, 480, -1);
    mode_x(1600, 1200, 8, 0, 0x3ff, 162.0);
    start_at(0x100000);
    run_frames(2);
    check_picture("1200 lines, line compare 3FFh", 1600, 1200, -1);
}

/* The hardware cursor in the frame buffer: an opaque A1R5G5B5 pixel replaces, a clear one XORs. */
static void
test_cursor(void)
{
    const uint32_t ca = 0x100000;
    uint32_t       before;
    uint32_t       after;

    if (legacy)
        return;
    mode_x(640, 480, 32, 0, 0x3ff, 25.175);
    start_at(0x400000);
    for (int r = 0; r < 32; r++)
        for (int x = 0; x < 32; x++) {
            uint16_t v = (x < 8) ? 0xfc00 : (x < 16) ? 0x03e0 : 0x0000;

            sv->vram[ca + (r * 32 + x) * 2]     = v & 0xff;
            sv->vram[ca + (r * 32 + x) * 2 + 1] = v >> 8;
        }
    crtc(NV4_CR_HCUR_ADDR2, 0x00);
    crtc(NV4_CR_HCUR_ADDR0, 0x80 | ((ca >> 17) & 0x7f));
    crtc(NV4_CR_HCUR_ADDR1, ((ca >> 9) & 0xfc) | 0x01);
    nv4_pramdac_write(m, NV4_PRAMDAC_CU_START_POS, (100u << 16) | 200u);
    vgacore_invalidate(sv);
    run_frames(2);
    CHECK(pixel(202, 110) == 0xff0000, "opaque red (FC00h): %06x", pixel(202, 110));
    before = expect_rgb(mode_start + 110 * mode_pitch + 210 * 4);
    after  = pixel(210, 110);
    CHECK(after == (before ^ 0x00ff00), "XOR 03E0h: %06x over %06x", after, before);
    CHECK(pixel(220, 110) == expect_rgb(mode_start + 110 * mode_pitch + 220 * 4), "transparent: %06x", pixel(220, 110));
    CHECK(pixel(199, 110) == expect_rgb(mode_start + 110 * mode_pitch + 199 * 4), "left of the cursor: %06x", pixel(199, 110));
    CHECK(pixel(202, 132) == expect_rgb(mode_start + 132 * mode_pitch + 202 * 4), "under the cursor: %06x", pixel(202, 132));
    /* Off again. */
    crtc(NV4_CR_HCUR_ADDR1, (ca >> 9) & 0xfc);
    run_frames(2);
    CHECK(pixel(202, 110) == expect_rgb(mode_start + 110 * mode_pitch + 202 * 4), "cursor off: %06x", pixel(202, 110));
}

/* The NV10's 64x64 A8R8G8B8 cursor (CURSOR_CONFIG), opaque, transparent and blended. */
static void
test_cursor_nv10(void)
{
    const uint32_t ca = 0x200000;
    uint32_t       e;

    if (m->chip != NV4_CHIP_NV10)
        return;
    mode_x(640, 480, 32, 0, 0x3ff, 25.175);
    if (legacy) {
        /* The old core: CONFIG bit 0 alone shows the cursor, CR31 bit 0 still does too. */
        crtc(NV4_CR_HCUR_ADDR1, 0x00);
        nv4_pcrtc_write(m, NV10_PCRTC_CURSOR_CONFIG, (1u << 25) | (1u << 8) | 1u);
        CHECK(sv->hwcursor.ena, "CONFIG bit 0: the old core's cursor is off");
        nv4_pcrtc_write(m, NV10_PCRTC_CURSOR_CONFIG, (1u << 25) | (1u << 8));
        CHECK(!sv->hwcursor.ena, "CONFIG bit 0 clear: the old core's cursor is on");
        crtc(NV4_CR_HCUR_ADDR1, 0x01);
        svga_recalctimings(sv);
        CHECK(sv->hwcursor.ena, "CR31 bit 0: the old core's cursor is off");
        crtc(NV4_CR_HCUR_ADDR1, 0x00);
        nv4_pcrtc_write(m, NV10_PCRTC_CURSOR_CONFIG, 0);
        return;
    }
    start_at(0x400000);
    nv4_pramdac_write(m, NV4_PRAMDAC_GENERAL_CONTROL, 0x00100001 | NV4_PRAMDAC_GC_ALT_MODE);
    for (int r = 0; r < 64; r++)
        for (int x = 0; x < 64; x++) {
            uint32_t v = (x < 16) ? 0xff00ff00 : (x < 32) ? 0x00ffffff : 0x80ff0000;

            memcpy(&sv->vram[ca + (r * 64 + x) * 4], &v, 4);
        }
    m->pcrtc_nv10[(NV10_PCRTC_CURSOR - 0x600800) >> 2]        = ca;
    m->pcrtc_nv10[(NV10_PCRTC_CURSOR_CONFIG - 0x600800) >> 2] = (1u << 8) | (1u << 12) | (1u << 16);
    crtc(NV4_CR_HCUR_ADDR1, 0x01);
    nv4_pramdac_write(m, NV4_PRAMDAC_CU_START_POS, (50u << 16) | 60u);
    vgacore_invalidate(sv);
    run_frames(2);
    CHECK(pixel(65, 60) == 0x00ff00, "opaque green: %06x", pixel(65, 60));
    e = expect_rgb(mode_start + 60 * mode_pitch + 80 * 4);
    CHECK(pixel(80, 60) == (e ^ 0xffffff), "transparent XOR: %06x over %06x", pixel(80, 60), e);
    CHECK(pixel(100, 113) == 0xff0000, "alpha 80h unblended: %06x", pixel(100, 113));
    /* Bit 28: blended by the alpha. */
    m->pcrtc_nv10[(NV10_PCRTC_CURSOR_CONFIG - 0x600800) >> 2] |= 1u << 28;
    vgacore_invalidate(sv);
    run_frames(2);
    e = expect_rgb(mode_start + 113 * mode_pitch + 100 * 4);
    {
        uint32_t want = (((0xffu * 0x80u + ((e >> 16) & 0xff) * 0x7fu) / 255) << 16) | ((((e >> 8) & 0xff) * 0x7fu / 255) << 8)
                      | ((e & 0xff) * 0x7fu / 255);

        CHECK(pixel(100, 113) == want, "blended red over %06x: %06x, expected %06x", e, pixel(100, 113), want);
    }
    CHECK(pixel(65, 60) == 0x00ff00, "opaque green blended: %06x", pixel(65, 60));
    CHECK(pixel(124, 60) == expect_rgb(mode_start + 60 * mode_pitch + 124 * 4), "right of the cursor: %06x", pixel(124, 60));
    /* Neither CR31 bit 0 nor CONFIG bit 0: hidden. CONFIG bit 0 alone shows it (the 71.84 driver). */
    e = expect_rgb(mode_start + 60 * mode_pitch + 65 * 4);
    crtc(NV4_CR_HCUR_ADDR1, 0x00);
    run_frames(2);
    CHECK(pixel(65, 60) == e, "cursor off: %06x, expected %06x", pixel(65, 60), e);
    nv4_pcrtc_write(m, NV10_PCRTC_CURSOR_CONFIG, (1u << 8) | (1u << 12) | (1u << 16) | 1u);
    run_frames(2);
    CHECK(pixel(65, 60) == 0x00ff00, "shown by CONFIG bit 0: %06x", pixel(65, 60));
    nv4_pcrtc_write(m, NV10_PCRTC_CURSOR_CONFIG, (1u << 8) | (1u << 12) | (1u << 16));
    run_frames(2);
    CHECK(pixel(65, 60) == e, "hidden by CONFIG bit 0: %06x, expected %06x", pixel(65, 60), e);
    m->pcrtc_nv10[(NV10_PCRTC_CURSOR_CONFIG - 0x600800) >> 2] = 0;
}

/* A start written in the middle of the frame shows from the next frame. */
static void
test_flip(void)
{
    vgacore_t *c;

    if (legacy)
        return;
    mode_x(640, 480, 16, 0, 0x3ff, 25.175);
    start_at(0);
    run_frames(2);
    c = (vgacore_t *) sv->vgacore;
    run_lines(240);
    start_at(0x300000);
    run_lines(c->vtotal - 240);
    /* That frame's bottom half still came from 0 ... */
    mode_start = 0;
    check_picture("flip, the frame it was written in", 640, 200, -1);
    /* ... the next one is all the new start. */
    run_frames(1);
    mode_start = 0x300000;
    check_picture("flip, the next frame", 640, 480, -1);
}

/* PCRTC_START reaches all of a 64 MB GeForce 256's memory, and as far as before on the others. */
static void
test_start_reach(void)
{
    const int      chip = m->chip;
    const uint32_t mask = m->vram_mask, old = m->pcrtc_start;

    /* (the register alone: the start goes back before a line is drawn) */
    m->chip      = NV4_CHIP_NV10;
    m->vram_mask = 0x03ffffff;
    nv4_pcrtc_write(m, NV4_PCRTC_START_ADDR, 0xff456787);
    CHECK(nv4_pcrtc_read(m, NV4_PCRTC_START_ADDR) == 0x03456784, "64 MB start %08x", m->pcrtc_start);
    m->vram_mask = 0x01ffffff;
    nv4_pcrtc_write(m, NV4_PCRTC_START_ADDR, 0xff456787);
    CHECK(nv4_pcrtc_read(m, NV4_PCRTC_START_ADDR) == 0x01456784, "32 MB start %08x", m->pcrtc_start);
    m->chip      = chip;
    m->vram_mask = mask;
    nv4_pcrtc_write(m, NV4_PCRTC_START_ADDR, old);
}

/* CR19 4:0 and CR2D bit 5: the start's high bits, through the CRTC start registers. */
static void
test_crtc_start(void)
{
    if (legacy)
        return;
    mode_x(640, 480, 8, 0, 0x3ff, 25.175);
    crtc(0x0c, 0x12);
    crtc(0x0d, 0x34);
    crtc(NV4_CR_RPC0, (crtc_in(NV4_CR_RPC0) & 0xe0) | 0x05);
    mode_start = ((0x05u << 16) | 0x1234u) << 2;
    CHECK(m->pcrtc_start == mode_start, "PCRTC_START %08x, expected %08x", m->pcrtc_start, mode_start);
    run_frames(2);
    check_picture("CR0C/0D/19 start", 640, 480, -1);
}

/* Text: mode 3's 9-dot characters, as SR01 bit 0 asks (the old code shows 8). */
static void
test_text(void)
{
    vgacore_t *c;

    if (legacy)
        return;
    crtc(NV4_CR_LOCK, NV4_CR_LOCK_RW);
    crtc(NV4_CR_PIXEL, 0);
    out(0x3c2, 0x67);
    seq(1, 0x00);
    seq(4, 0x02);
    gdc(5, 0x10);
    gdc(6, 0x0e);
    attr(0x10, 0x0c);
    crtc(0x11, 0x00);
    crtc(0x00, 0x5f);
    crtc(0x01, 0x4f);
    crtc(0x02, 0x50);
    crtc(0x03, 0x82);
    crtc(0x04, 0x55);
    crtc(0x05, 0x81);
    crtc(0x06, 0xbf);
    crtc(0x07, 0x1f);
    crtc(0x09, 0x4f);
    crtc(0x10, 0x9c);
    crtc(0x12, 0x8f);
    crtc(0x13, 0x28);
    crtc(0x15, 0x96);
    crtc(0x16, 0xb9);
    crtc(0x17, 0xa3);
    crtc(0x11, 0x8e);
    nv4_pramdac_write(m, NV4_PRAMDAC_PLL_COEFF_SELECT, 0);
    run_frames(2);
    c = (vgacore_t *) sv->vgacore;
    CHECK((c->act_w == 720) && (c->act_h == 400), "mode 3: %dx%d", c->act_w, c->act_h);
}

/* CR1A bit 2 clear: CR25 bit 4 is bit 6 of the horizontal blank end. Blanking from character 80 with
   an end of 2Ah: seven bits end it at 170 (90 characters shown of 180), six at 106 (154). */
static void
test_hbe(void)
{
    vgacore_t *c;

    if (legacy)
        return;
    mode_x(640, 480, 8, 0, 0x3ff, 25.175);
    crtc(0x00, 180 - 5);
    crtc(0x02, 80);
    crtc(0x03, 0x80 | 0x0a);
    crtc(0x04, 120);
    crtc(0x05, 0x80 | 0x04); /* HBE bit 5 */
    crtc(NV4_CR_LSR, crtc_in(NV4_CR_LSR) & ~0x10);
    crtc(NV4_CR_RPC1, 0x38);
    run_frames(2);
    c = (vgacore_t *) sv->vgacore;
    CHECK(c->vis_hchars == 90, "HBE bit 6: %d characters shown, expected 90", c->vis_hchars);
}

/* CR39 not FFh: interlaced, the vertical registers counting a field's lines; the frame shows both
   fields' rows in turn. */
static void
test_ilace(void)
{
    vgacore_t *c;

    if (legacy)
        return;
    mode_x(1024, 384, 8, 0, 0x3ff, 44.9);
    crtc(NV4_CR_ILACE, 0x40);
    start_at(0x80000);
    run_frames(4);
    c = (vgacore_t *) sv->vgacore;
    CHECK(c->act_h == 768, "interlaced: %d lines, expected 768", c->act_h);
    check_picture("interlaced 1024x768", 1024, 768, -1);
}

/* Mode 13h (no extended format): PCRTC_START moves the VGA CRTC's start (start_add), and CR1A bit 0
   wraps its addresses at 256 KB. */
static void
mode_13(void)
{
    static const uint8_t cr[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0, 0, 0, 0, 0, 0,
                                    0x9c, 0x0e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };

    crtc(NV4_CR_LOCK, NV4_CR_LOCK_RW);
    crtc(NV4_CR_PIXEL, 0);
    crtc(NV4_CR_RPC1, 0x3c);
    crtc(NV4_CR_LSR, 0);
    crtc(NV4_CR_HEB, 0);
    crtc(NV4_CR_RPC0, 0);
    crtc(NV4_CR_ILACE, 0xff);
    out(0x3c2, 0x63);
    seq(0, 1);
    seq(1, 0x01);
    seq(2, 0x0f);
    seq(4, 0x0e);
    seq(0, 3);
    gdc(5, 0x40);
    gdc(6, 0x05);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    attr(0x13, 0x00);
    nv4_pramdac_write(m, NV4_PRAMDAC_PLL_COEFF_SELECT, 0);
    crtc(0x11, 0x00);
    for (int i = 0; i < 25; i++)
        if (i != 0x11)
            crtc(i, cr[i]);
    crtc(0x11, 0x8e);
}

static void
grab(uint32_t *buf, int w, int h)
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            buf[y * w + x] = pixel(x, y);
}

static void
test_vga_start(void)
{
    static uint32_t a[320 * 400], b[320 * 400];
    int             same;
    int             k;

    if (legacy)
        return;
    mode_13();
    nv4_pcrtc_write(m, NV4_PCRTC_START_ADDR, 0);
    run_frames(2);
    grab(a, 320, 400);
    /* Ten lines of 320 bytes on: output row 0 shows what row 20 (double scanned) did. */
    nv4_pcrtc_write(m, NV4_PCRTC_START_ADDR, 3200);
    run_frames(2);
    grab(b, 320, 400);
    for (k = 0; k < 100; k++)
        if (!memcmp(b, a + k * 320, 320 * 4 * 20))
            break;
    CHECK(k == 20, "PCRTC_START 3200 in mode 13h: the picture moved %d rows, expected 20", k);

    /* CR1A bit 0: five lines before the end of 256 KB, the sixth line is address 0 again. */
    crtc(NV4_CR_RPC1, 0x3d);
    nv4_pcrtc_write(m, NV4_PCRTC_START_ADDR, 0x40000 - 5 * 320);
    run_frames(2);
    grab(b, 320, 400);
    same = !memcmp(b + 10 * 320, a, 320 * 4 * 20);
    CHECK(same, "CR1A bit 0: the CRTC does not wrap at 256 KB");
    crtc(NV4_CR_RPC1, 0x3c);
}

/* VESA 102h as the BIOS sets it: planar 800x600, blanking from the last displayed character
   (CR02 = CR01); all 100 characters are shown, as the old code shows them. */
static void
test_planar_spare(void)
{
    vgacore_t *c;

    if (legacy)
        return;
    mode_x(800, 600, 8, 1, 0x3ff, 40.0);
    crtc(NV4_CR_PIXEL, 0);
    seq(4, 0x06);
    gdc(5, 0x00);
    attr(0x10, 0x01);
    run_frames(2);
    c = (vgacore_t *) sv->vgacore;
    CHECK((c->act_w == 800) && (c->act_h == 600), "planar 800x600, CR02 = CR01: %dx%d", c->act_w, c->act_h);
}

/* 320x200 at 32 bpp (VESA 10Fh: 40 characters, double scanned): shown 640 wide, each pixel twice,
   with the line keeping its time. */
static void
test_320(void)
{
    vgacore_t *c;

    if (legacy)
        return;
    mode_x(320, 400, 32, 1, 0x3ff, 12.5875);
    crtc(0x09, crtc_in(0x09) | 0x80);
    run_frames(2);
    c = (vgacore_t *) sv->vgacore;
    CHECK((c->act_w == 640) && (c->act_h == 400), "320x400 at 32 bpp: %dx%d, expected 640x400", c->act_w, c->act_h);
    CHECK(c->dot_div == 2, "320 wide: dot_div %d", c->dot_div);
    {
        int pairs = 0, differ = 0;
        for (int x = 0; x < 320; x++) {
            pairs += pixel(2 * x, 0) == pixel(2 * x + 1, 0);
            differ += (x > 0) && (pixel(2 * x, 0) != pixel(2 * x - 2, 0));
        }
        CHECK((pairs == 320) && (differ > 100), "320 wide: %d of 320 pixels shown twice (%d changes)", pairs, differ);
    }
}

int
main(int argc, char **argv)
{
    static uint32_t t6[256], t8[256], t15[65536], t16[65536];

    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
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
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_regs();
        test_modes();
        test_line_compare();
        test_start_reach();
    test_crtc_start();
        test_flip();
        test_cursor();
        test_cursor_nv10();
        test_text();
        test_hbe();
        test_ilace();
        test_vga_start();
        test_planar_spare();
        test_320();
    }
    printf("%s: %d checks, %d failures\n", legacy ? "NV old core" : "NV core", checks, failures);
    return failures ? 1 : 0;
}
