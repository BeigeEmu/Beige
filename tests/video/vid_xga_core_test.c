/*
 * Beige: tests of the IBM XGA (src/video/vid_xga.c) with the new VGA core.
 *
 * The INMOS XGA (an ISA card with a VGA of its own, svga_xga_init()) is included as C and built on the
 * VGA core (vid_vga_core.c) with the real vid_svga.c. With "legacy" as the first argument the card runs
 * on the old code and only the checks that hold for both run. On the core, the card also gets a twin on
 * the old code with the same registers, and the VGA modes' width, height, line period and line count
 * are compared with what the old code works out. What is checked, as Reports\VGA core - IBM XGA has it:
 * the card's port filter (CRTC 20h-3Fh absent, the mono/colour decode), the XGA taking the monitor
 * (its poll owns the timer, the VGA's line stops) and giving it back (the core's poll, the core's
 * memory handlers), 3C3h and GR06's 64 KB A0000h window turning the XGA off, the VGA memory cycles the
 * XGA watches (xga_write_test()/xga_read_test()), the extended mode's apertures and the XGA's own
 * picture at 4 and 8 bpp.
 */
#include <math.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_xga.c"
#include "cpu.h"
#include "vid_dac_ports.h"

int xga_standalone_enabled;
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
int       vid_cga_contrast;
int       video_grayscale;
int       video_graytype;
uint32_t *video_6to8;
uint32_t *video_8togs;
uint32_t *video_8to32;
uint32_t *video_15to32;
uint32_t *video_16to32;
const machine_t machines[] = { { .bus_flags = MACHINE_AT } };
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
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }

const char *machine_get_internal_name(void) { return "test"; }
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { (void) dev; (void) inst; (void) params; return NULL; }
int device_get_instance(void) { return 0; }
static int pci_irq_level;
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; pci_irq_level = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? config_memory : 0; }
/* No video input in these tests. */
int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}
const char *device_get_bios_file(const device_t *dev, const char *name, unsigned int n) { (void) dev; (void) name; (void) n; return ""; }
int device_get_config_hex16(const char *name) { (void) name; return 0; }

int cpu_pci_speed = 33333333;
void debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }
void dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int t) { (void) a; (void) t; memset(d, 0, n); }
void dma_bm_write(uint32_t a, const uint8_t *d, uint32_t n, int t) { (void) a; (void) d; (void) n; (void) t; }
void i2c_sethandler(void *bus_handle, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
                    uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
                    void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{ (void) bus_handle; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv; }
void i2c_removehandler(void *bus_handle, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
                       uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
                       void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{ (void) bus_handle; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv; }
uint8_t i2c_start(void *bus_handle, uint8_t addr, uint8_t read) { (void) bus_handle; (void) addr; (void) read; return 0; }
uint8_t i2c_read(void *bus_handle, uint8_t addr) { (void) bus_handle; (void) addr; return 0xff; }
uint8_t i2c_write(void *bus_handle, uint8_t addr, uint8_t data) { (void) bus_handle; (void) addr; (void) data; return 0; }
void i2c_stop(void *bus_handle, uint8_t addr) { (void) bus_handle; (void) addr; }
uint8_t log2i(uint32_t i) { uint8_t r = 0; while (i >>= 1) r++; return r; }
FILE *nvr_fopen(const char *str, const char *mode) { (void) str; (void) mode; return NULL; }
uint8_t rom_read(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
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


uint8_t  *_mem_exec[MEM_MAPPINGS_NO];
uint8_t mca_add(uint8_t (*read)(uint16_t addr, void *priv), void (*write)(uint16_t addr, uint8_t val, void *priv),
             uint8_t (*feedb)(void *priv), void (*reset)(void *priv), void *priv)
{ (void) read; (void) write; (void) feedb; (void) reset; (void) priv; return 0; }
int dma_channel_read(int channel) { (void) channel; return DMA_NODATA; }
int dma_channel_write(int channel, uint16_t val) { (void) channel; (void) val; return 0; }
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint16_t mem_readw_phys(uint32_t addr) { (void) addr; return 0xffff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writew_phys(uint32_t addr, uint16_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }

/* ---- harness ---------------------------------------------------------- */

static int      legacy;
static svga_t  *sv;    /* the card the helpers talk to */
static svga_t  *main3; /* the card under test */
static svga_t  *twin;  /* the same card on the old code (core runs only) */
static bitmap_t bmp;
static int      failures;
static int      checks;
static int      max_shown = 80;
static uint32_t t6[256];
static uint32_t t8[256];
static uint32_t t15[65536];
static uint32_t t16[65536];
static const char *phase = "";

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            if (failures++ < max_shown) {                                   \
                printf("FAIL %s %s %s:%d: ", legacy ? "old" : "core", phase, __func__, __LINE__); \
                printf(__VA_ARGS__);                                        \
                printf("\n");                                               \
            }                                                               \
        }                                                                   \
    } while (0)

static xga_t *X(void) { return (xga_t *) sv->xga; }

static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) && (mappings[i]->priv == sv))
            return mappings[i];
    return NULL;
}

static int
wrb(uint32_t a, uint8_t v)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0;
    mp->write_b(a, v, mp->priv);
    return 1;
}

static uint8_t
rdb(uint32_t a)
{
    mem_mapping_t *mp = find(a);

    return mp ? mp->read_b(a, mp->priv) : 0xff;
}

static void    out(uint16_t p, uint8_t v) { svga_xga_out(p, v, sv); }
static uint8_t in(uint16_t p) { return svga_xga_in(p, sv); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
static void    ext(int r, uint8_t v) { xga_ext_outb(0x2110 + r, v, sv); }
static void    xreg(int i, uint8_t v) { ext(0x0a, i); ext(0x0b, v); }
static void    xreg16(int i, int v) { xreg(i, v & 0xff); xreg(i + 1, v >> 8); }

/* IBM's VGA register sets for modes 3 and 13h. */
static const uint8_t m3_crtc[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0x00, 0x4f, 0x0d, 0x0e, 0x00,
                                     0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x1f, 0x96, 0xb9, 0xa3, 0xff };
static const uint8_t m13_crtc[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00,
                                      0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };

static void
set_mode(int m13)
{
    const uint8_t *c = m13 ? m13_crtc : m3_crtc;

    out(0x3c2, 0x67 | (m13 ? 0x00 : 0x00));
    seq(0, 1);
    seq(1, m13 ? 0x01 : 0x00);
    seq(2, m13 ? 0x0f : 0x03);
    seq(3, 0x00);
    seq(4, m13 ? 0x0e : 0x02);
    seq(0, 3);
    crtc(0x11, 0x00);
    for (int i = 0; i < 25; i++)
        crtc(i, c[i]);
    gdc(0, 0);
    gdc(1, 0);
    gdc(2, 0);
    gdc(3, 0);
    gdc(4, 0);
    gdc(5, m13 ? 0x40 : 0x10);
    gdc(6, m13 ? 0x05 : 0x0e);
    gdc(7, m13 ? 0x0f : 0x00);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, m13 ? 0x41 : 0x0c);
    attr(0x11, 0);
    attr(0x12, 0x0f);
    attr(0x13, m13 ? 0 : 8);
    attr(0x14, 0);
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, (i * 7) & 0x3f);
        out(0x3c9, (i * 13) & 0x3f);
        out(0x3c9, (i * 29) & 0x3f);
    }
}

static svga_t *
make_card(int old)
{
    svga_t *s;

    vga_legacy_core = old;
    s               = device_add(&inmos_isa_device);
    sv              = s;
    xga_pos_out(0x102, 0x01, s); /* POS enable: instance 1, ext registers at 2110h */
    return s;
}

static void
start(void)
{
    if (!bmp.dat) {
        bmp.w = bmp.h = 2048;
        bmp.dat = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(1);
    main3      = make_card(legacy);
    sv         = main3;
}

#define BOTH(stmt)          \
    do {                    \
        if (twin) {         \
            sv = twin;      \
            stmt;           \
        }                   \
        sv = main3;         \
        stmt;               \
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
    vgacore_t   *c       = (vgacore_t *) main3->vgacore;
    svga_t      *o       = twin;
    const double newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double oldline = (double) o->dispontime + (double) o->dispofftime;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f", what, newline, oldline);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
}

/* The handlers the VGA's window has when the VGA owns it. */
static int
vga_handlers(void)
{
    if (sv->vgacore)
        return (sv->mapping.write_b == vgacore_write) && (sv->mapping.read_b == vgacore_read) && (sv->mapping.priv == sv);
    return (sv->mapping.write_b == sv->write) && (sv->mapping.read_b == sv->read);
}

/* ---- tests ------------------------------------------------------------- */

static void
test_ports(void)
{
    phase = "ports";
    CHECK(!!main3->vgacore == !legacy, "which core");
    if (twin)
        CHECK(!twin->vgacore, "the twin is on the old code");
    BOTH({
        out(0x3c2, 0x67);
        crtc(0x11, 0x00);
        crtc(0x13, 0x28);
        CHECK(crtc_in(0x13) == 0x28, "CR13 reads %02x", crtc_in(0x13));
        crtc(0x20, 0x55);
        CHECK(crtc_in(0x20) == 0xff, "CR20 (not on the card) reads %02x", crtc_in(0x20));
        crtc(0x33, 0x12);
        CHECK(crtc_in(0x33) == 0xff, "CR33 reads %02x", crtc_in(0x33));
        CHECK(sv->crtc[0x20] != 0x55, "CR20 was stored");
        crtc(0x0c, 0x12);
        CHECK(crtc_in(0x0c) == 0x12, "CR0C reads %02x", crtc_in(0x0c));
        /* Monochrome: the CRTC answers at 3B4h/3B5h. */
        out(0x3c2, 0x66);
        out(0x3b4, 0x13);
        out(0x3b5, 0x30);
        CHECK(sv->crtc[0x13] == 0x30, "CR13 through 3B5h: %02x", sv->crtc[0x13]);
        out(0x3b4, 0x13);
        CHECK(in(0x3b5) == 0x30, "3B5h reads %02x", in(0x3b5));
        out(0x3b4, 0x21);
        out(0x3b5, 0x44);
        CHECK(in(0x3b5) == 0xff, "CR21 through 3B5h reads %02x", in(0x3b5));
        CHECK(sv->crtc[0x21] != 0x44, "CR21 was stored through 3B5h");
        out(0x3c2, 0x67);
        crtc(0x13, 0x28);
    });
}

static void
test_vga_modes(void)
{
    phase = "vga";
    for (int m = 0; m < 2; m++) {
        BOTH(set_mode(m));
        if (twin) {
            sv = main3;
            run_frames(2);
            compare_old(m ? "mode 13h" : "mode 3");
            if (m) {
                /* Mode 13h's pixels through the core's window. */
                for (int i = 0; i < 320 * 8; i++)
                    wrb(0xa0000 + i, (uint8_t) (i * 37 + 11));
                run_frames(2);
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 320; x += 7) {
                        uint8_t  v = (uint8_t) ((y * 320 + x) * 37 + 11);
                        uint32_t p = pixel(x * 2, y * 2);
                        CHECK(p == (sv->pallook[v] & 0xffffff), "13h pixel %d,%d: %06x, palette %02x %06x", x, y, p, v,
                              sv->pallook[v] & 0xffffff);
                    }
                CHECK(rdb(0xa0000 + 5) == (uint8_t) (5 * 37 + 11), "13h read back %02x", rdb(0xa0000 + 5));
            }
        }
    }
}

/* The memory cycles the XGA watches: in VGA mode any VGA cycle turns it off. */
static void
test_cycles(void)
{
    phase = "cycles";
    BOTH({
        set_mode(1);
        ext(0, 0x01);
        CHECK(vga_handlers(), "VGA mode: the VGA's handlers");
        X()->on = 1;
        wrb(0xa0010, 0x5a);
        CHECK(!X()->on, "a VGA write leaves the XGA on");
        X()->on = 1;
        (void) rdb(0xa0010);
        CHECK(!X()->on, "a VGA read leaves the XGA on");
        X()->on = 1;
        mem_mapping_t *mp = find(0xa0010);
        if (mp && mp->write_w) {
            mp->write_w(0xa0010, 0x1234, mp->priv);
            CHECK(!X()->on, "a VGA word write leaves the XGA on");
        }
        X()->on = 1;
        if (mp && mp->write_l) {
            mp->write_l(0xa0010, 0x12345678, mp->priv);
            CHECK(!X()->on, "a VGA dword write leaves the XGA on");
        }
        X()->on = 1;
        if (mp && mp->read_l) {
            (void) mp->read_l(0xa0010, mp->priv);
            CHECK(!X()->on, "a VGA dword read leaves the XGA on");
        }
        X()->on = 0;
        /* Extended mode, aperture 1: the 64 KB window at A0000h is the XGA's
           memory, banked by register 8. */
        ext(1, 1);
        ext(0, 0x04);
        ext(8, 0x02);
        CHECK(sv->mapping.write_b == xga_write, "aperture 1: the XGA's handlers");
        CHECK(sv->mapping.base == 0xa0000 && sv->mapping.size == 0x10000, "aperture 1 at %05x+%x", sv->mapping.base,
              sv->mapping.size);
        wrb(0xa0100, 0x77);
        CHECK(X()->vram[0x20100] == 0x77, "aperture 1 write lands at %02x", X()->vram[0x20100]);
        CHECK(rdb(0xa0100) == 0x77, "aperture 1 reads %02x", rdb(0xa0100));
        /* No aperture: the VGA window closes. */
        ext(1, 0);
        CHECK(!find(0xa0100), "aperture 0: the window is still decoded");
        /* Back to VGA mode: the VGA's window and handlers. */
        ext(8, 0);
        ext(0, 0x01);
        CHECK(vga_handlers(), "back in VGA mode: the VGA's handlers");
        CHECK(sv->mapping.base == 0xa0000 && sv->mapping.size == 0x10000, "back at %05x+%x", sv->mapping.base,
              sv->mapping.size);
        wrb(0xa0003, 0x42);
        CHECK(rdb(0xa0003) == 0x42, "VGA memory reads %02x", rdb(0xa0003));
    });
}

static void
test_3c3_gr06(void)
{
    phase = "3c3/gr06";
    BOTH({
        set_mode(1);
        out(0x3c3, 0x00);
        CHECK(X()->on, "3C3h 0: the XGA stays off");
        CHECK(in(0x3c3) == 0x00, "3C3h reads %02x with the XGA on", in(0x3c3));
        out(0x3c3, 0x01);
        CHECK(!X()->on, "3C3h 1: the XGA stays on");
        CHECK(in(0x3c3) == 0x01, "3C3h reads %02x", in(0x3c3));
        /* GR06 to the 64 KB window at A0000h takes the window from the XGA. */
        ext(1, 1);
        ext(0, 0x04);
        X()->on = 1;
        gdc(6, 0x01);
        gdc(6, 0x05);
        CHECK(!X()->on, "GR06 64 KB at A0000h leaves the XGA on");
        CHECK(vga_handlers(), "GR06 64 KB at A0000h: the VGA's handlers");
        ext(1, 0);
        ext(0, 0x01);
    });
}

/* XGA 640x480 timings, as IBM's BIOS has them. */
static void
xga_mode(int bpp8)
{
    ext(0, 0x04);
    xreg(0x50, 0x01); /* sync */
    xreg16(0x10, 0x63);
    xreg16(0x12, 0x4f);
    xreg16(0x20, 0x20c);
    xreg16(0x22, 0x1df);
    xreg16(0x24, 0x1df);
    xreg16(0x28, 0x1e9);
    xreg16(0x2c, 0x7ff);
    xreg(0x40, 0);
    xreg(0x41, 0);
    xreg(0x42, 0);
    xreg16(0x43, bpp8 ? 0x50 : 0x28);
    xreg(0x54, 0x00);
    xreg(0x51, bpp8 ? 0x03 : 0x02);
}

static void
xga_frames(int n)
{
    xga_t *x = X();

    for (int f = 0; f < n; f++) {
        int guard = 0;
        int start = x->oddeven;

        /* One frame ends at the vertical sync (the blit); the second half-frame start. */
        do {
            timer_cb_active = 1;
            xga_poll(sv);
            timer_cb_active = 0;
        } while ((x->oddeven == start) && (guard++ < 4000));
    }
}

static void
test_xga_takes_monitor(void)
{
    phase = "xga";
    for (int b8 = 0; b8 < 2; b8++) {
        BOTH({
            set_mode(1);
            if (sv->vgacore)
                run_frames(1);
            xga_mode(b8);
            CHECK(X()->on, "register 51h: the XGA is not on");
            CHECK(sv->timer.callback == xga_poll, "the XGA's poll does not have the timer");
            if (sv->vgacore)
                CHECK(!((vgacore_t *) sv->vgacore)->line_running, "the VGA's line still runs under the XGA");
            CHECK(X()->h_disp == 640, "XGA %d wide", X()->h_disp);
            CHECK(X()->dispend == 480, "XGA %d high", X()->dispend);
            CHECK(sv->render_xga == (b8 ? xga_render_8bpp : xga_render_4bpp), "XGA renderer");
            for (int i = 0; i < 256; i++)
                X()->pallook[i] = makecol32(i, 255 - i, (i * 7) & 0xff);
            for (int i = 0; i < 640 * 16; i++)
                X()->vram[i] = (uint8_t) (i * 13 + 5);
            sv->fullchange = 3;
            int before = blits;
            xga_frames(3);
            CHECK(blits > before, "no frame was shown");
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 640; x += 9) {
                    int      off = b8 ? (y * 640 + x) : (y * 320 + (x >> 1));
                    uint8_t  v   = X()->vram[off];
                    uint8_t  idx = b8 ? v : ((x & 1) ? (v >> 4) : (v & 0x0f));
                    uint32_t p   = bmp.line[(y + sv->y_add) & 2047][(x + sv->x_add) & 2047] & 0xffffff;
                    CHECK(p == (X()->pallook[idx] & 0xffffff), "XGA %d bpp pixel %d,%d: %06x, wanted %06x", b8 ? 8 : 4, x,
                          y, p, X()->pallook[idx] & 0xffffff);
                }
            /* A VGA register change under the XGA: the XGA keeps the monitor. */
            crtc(0x13, 0x30);
            CHECK(sv->timer.callback == xga_poll, "a CRTC write took the timer from the XGA");
            /* And back: the VGA's poll and window. */
            xreg(0x51, 0x00);
            ext(0, 0x01);
            CHECK(!X()->on, "register 51h 0: the XGA is still on");
            CHECK(sv->timer.callback == (sv->vgacore ? vgacore_poll : svga_poll), "the VGA's poll does not have the timer back");
            CHECK(timer_is_enabled(&sv->timer), "the timer is off after the XGA");
            CHECK(vga_handlers(), "back in VGA mode: the VGA's handlers");
        });
        if (twin) {
            sv = main3;
            crtc(0x13, 0x28);
            sv = twin;
            crtc(0x13, 0x28);
            sv = main3;
            run_frames(2);
            CHECK(((vgacore_t *) sv->vgacore)->line_running, "the VGA's line does not run again");
            compare_old("mode 13h after the XGA");
            for (int i = 0; i < 64; i++)
                wrb(0xa0000 + i, (uint8_t) i);
            run_frames(2);
            for (int x = 0; x < 64; x++)
                CHECK(pixel(x * 2, 0) == (sv->pallook[x] & 0xffffff), "13h pixel %d after the XGA: %06x", x, pixel(x * 2, 0));
        }
    }
}

static uint8_t
ext_in(int r)
{
    return xga_ext_inb(0x2110 + r, sv);
}

/* The XGA's poll (two half lines a line) until the line counter comes to line l. */
static void
to_line(int l)
{
    int guard = 0;

    do {
        timer_cb_active = 1;
        xga_poll(sv);
        timer_cb_active = 0;
    } while (((X()->vc != l) || X()->linepos) && (guard++ < 4000));
}

/* The Interrupt Status register, 21x5 (XGA Function, 3-40): the events, whatever 21x4 enables; a 1 written clears
   its bit, a 0 does nothing. */
static void
test_int_status(void)
{
    phase = "int";
    BOTH({
        set_mode(1);
        xga_mode(1);
        ext(4, 0x00);
        to_line(10);
        ext(5, 0xff);
        CHECK(ext_in(5) == 0x00, "cleared: %02x", ext_in(5));
        to_line(479);
        CHECK(ext_in(5) == 0x00, "in the picture: %02x", ext_in(5));
        to_line(480);
        CHECK(ext_in(5) == 0x01, "start of blanking: %02x", ext_in(5));
        ext(5, 0x00);
        CHECK(ext_in(5) == 0x01, "a 0 clears: %02x", ext_in(5));
        to_line(0);
        CHECK(ext_in(5) == 0x03, "start of picture: %02x", ext_in(5));
        ext(5, 0x01);
        CHECK(ext_in(5) == 0x02, "bit 0 alone cleared: %02x", ext_in(5));
        ext(5, 0x02);
        CHECK(ext_in(5) == 0x00, "both cleared: %02x", ext_in(5));
        /* A sprite of 64 lines at line 100, then one the bottom edge cuts off. */
        xreg16(0x33, 100);
        xreg(0x35, 0);
        xreg(0x36, 0x01);
        to_line(0);
        ext(5, 0xff);
        to_line(163);
        CHECK(ext_in(5) == 0x00, "inside the sprite: %02x", ext_in(5));
        to_line(164);
        CHECK(ext_in(5) == 0x04, "past the sprite's last line: %02x", ext_in(5));
        xreg16(0x33, 460);
        to_line(0);
        ext(5, 0xff);
        to_line(479);
        CHECK(ext_in(5) == 0x00, "inside the cut sprite: %02x", ext_in(5));
        to_line(480);
        CHECK(ext_in(5) == 0x05, "past the cut sprite: %02x", ext_in(5));
        xreg(0x36, 0x00);
        to_line(0);
        /* A coprocessor operation (short stroke vectors, no pixels) by its last byte, and a terminated one. */
        ext(5, 0xff);
        xga_mem_write(0x7c7c + (X()->instance << 7), 0, X(), sv, 1);
        CHECK(ext_in(5) == 0x00, "the operation's first byte: %02x", ext_in(5));
        xga_mem_write(0x7c7f + (X()->instance << 7), 0x04, X(), sv, 1);
        CHECK(ext_in(5) == 0x80, "operation complete: %02x", ext_in(5));
        ext(5, 0x80);
        xga_mem_write(0x7c11 + (X()->instance << 7), 0x20, X(), sv, 1);
        CHECK(ext_in(5) == 0x80, "operation terminated: %02x", ext_in(5));
        CHECK(!(xga_mem_read(0x7c11 + (X()->instance << 7), X(), sv) & 0x20), "Terminate Operation stays set");
        xreg(0x51, 0x00);
        ext(0, 0x01);
    });
}

/* The core's 3DAh: the XGA's MCA delay only on an MCA XGA (none here); the
   retrace bits come from the core. */
static void
test_status(void)
{
    phase = "status";
    if (legacy)
        return;
    sv = main3;
    set_mode(1);
    run_frames(1);
    int seen_v = 0;
    int seen_d = 0;
    for (int i = 0; i < 600; i++) {
        run_lines(1);
        uint8_t s = in(0x3da);
        seen_v |= s & 8;
        seen_d |= !(s & 1);
    }
    CHECK(seen_v && seen_d, "3DAh never showed retrace (%d) or display (%d)", seen_v, seen_d);
}

int
main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("XGA_SHOW"))
        max_shown = atoi(getenv("XGA_SHOW"));
    TIMER_USEC = (uint64_t) (cpuclock / 1000000.0 * 4294967296.0);
    VGACONST1  = (uint64_t) (cpuclock / 25175000.0 * (double) (1ULL << 32));
    VGACONST2  = (uint64_t) (cpuclock / 28322000.0 * (double) (1ULL << 32));
    for (int i = 0; i < 64; i++)
        t6[i] = (i * 255) / 63;
    for (int i = 0; i < 256; i++)
        t8[i] = makecol32(i, i, i);
    for (int i = 0; i < 65536; i++) {
        t15[i] = makecol32((((i >> 10) & 31) * 255) / 31, (((i >> 5) & 31) * 255) / 31, ((i & 31) * 255) / 31);
        t16[i] = makecol32((((i >> 11) & 31) * 255) / 31, (((i >> 5) & 63) * 255) / 63, ((i & 31) * 255) / 31);
    }
    video_6to8   = t6;
    video_8togs  = t8;
    video_8to32  = t8;
    video_15to32 = t15;
    video_16to32 = t16;
    start();
    BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
    test_ports();
    test_vga_modes();
    test_cycles();
    test_3c3_gr06();
    test_xga_takes_monitor();
    test_int_status();
    test_status();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
