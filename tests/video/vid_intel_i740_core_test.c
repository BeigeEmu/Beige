/*
 * Beige: tests of the Intel i740 (src/video/vid_intel_i740.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c; its 3D
 * engine is stubbed. With "legacy" as the first argument the card runs on the old code and only the checks
 * that hold for both run (the registers, the memory paths). On the core, the card also gets a twin on the
 * old code with the same registers: width, height, line period, line count and depth are compared with
 * what the old code works out, and the picture with the memory as Reports\VGA core - Intel i740 data-book
 * rules lays it out: the GUI mode (XR40 bit 0) at 8/15/16/24/32 bpp from the start the VSYNC takes
 * (CR0C/0D/40/42), XR09's extended CRTC registers (CR30-33, 35, 39, 41, 70), XR82's palette for high
 * colour and the overlay, the 8-bit DAC, the hardware cursor (32x32 AND/XOR, 64x64 four colours), the
 * overlay with and without its colour key, MR1C/1D, the A0000h pages (XR0A/XR0E), the DRAM rows (XR50)
 * and the LFB.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_intel_i740.c"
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
const machine_t machines[] = { { .bus_flags = MACHINE_AT | MACHINE_PCI | MACHINE_VLB } };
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

/* The i740's own outside world. */
int i740_tile_col = 8;
i740_3d_eng_t *i740_3d_eng_init(uint8_t *vram, uint32_t vram_size, i740_3d_mark_t mark, void *priv, int gpu)
{ (void) vram; (void) vram_size; (void) mark; (void) priv; (void) gpu; return NULL; }
void i740_3d_eng_close(i740_3d_eng_t *e) { (void) e; }
void i740_3d_vertex(const uint32_t *p, i740_vtx_t *v) { (void) p; memset(v, 0, sizeof(*v)); }
uint32_t i740_3d_draw(i740_3d_eng_t *e, i740_3d_t *s, const i740_vtx_t *v0, const i740_vtx_t *v1, const i740_vtx_t *v2)
{ (void) e; (void) s; (void) v0; (void) v1; (void) v2; return 0; }
void i740_3d_touch_slow(i740_3d_eng_t *e, uint32_t lo, uint32_t hi) { (void) e; (void) lo; (void) hi; }
void i740_3d_sync(i740_3d_eng_t *e) { (void) e; }
void i740_3d_idle(i740_3d_eng_t *e) { (void) e; }
void i740_3d_mem_written(i740_3d_eng_t *e) { (void) e; }
void i740_3d_stats(i740_3d_eng_t *e) { (void) e; }
int i740_3d_gpu_on(const i740_3d_eng_t *e) { (void) e; return 0; }
void i740_3d_texel_live(i740_3d_eng_t *e, const i740_3d_t *s, int lvl, int x, int y, uint8_t *out, uint32_t *raw)
{ (void) e; (void) s; (void) lvl; (void) x; (void) y; (void) out; (void) raw; }
uint8_t i740_3d_rb_live(i740_3d_eng_t *e, uint32_t a) { (void) e; (void) a; return 0; }
int agpgart_resolve(uint32_t addr, uint32_t *ram_addr) { (void) addr; (void) ram_addr; return 0; }
uint32_t device_get_bios_file_size(const device_t *dev, const char *internal_name) { (void) dev; (void) internal_name; return 0x8000; }
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char *name;
    int         memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "2M", 2 },
    { "4M", 4 },
    { "8M", 8 },
};

static const card_t *card;
static int           legacy;
static i740_t       *m;     /* the card the helpers talk to */
static i740_t       *main3; /* the card under test */
static i740_t       *twin;  /* the same board on the old code (core runs only) */
static svga_t       *sv;
static bitmap_t      bmp;
static int           failures;
static int           checks;
static int           max_shown = 80;
static uint32_t      t6[256];
static uint32_t      t8[256];
static uint32_t      t332[256];
static uint32_t      t15[65536];
static uint32_t      t16[65536];

#define LFB 0xe0000000u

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
use(i740_t *c)
{
    m  = c;
    sv = &c->svga;
}

static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) && ((mappings[i]->priv == m) || (mappings[i]->priv == sv)))
            return mappings[i];
    return NULL;
}

static int
wr(uint32_t a, uint32_t v, int n)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0;
    if (n == 4)
        mp->write_l(a, v, mp->priv);
    else if (n == 2)
        mp->write_w(a, v, mp->priv);
    else
        mp->write_b(a, v, mp->priv);
    return 1;
}

static uint32_t
rd(uint32_t a, int n)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0xffffffffu >> ((4 - n) * 8);
    if (n == 4)
        return mp->read_l(a, mp->priv);
    return (n == 2) ? mp->read_w(a, mp->priv) : mp->read_b(a, mp->priv);
}

static void    out(uint16_t p, uint8_t v) { i740_out(p, v, m); }
static uint8_t in(uint16_t p) { return i740_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
static void    xr(int i, int v) { out(0x3d6, i); out(0x3d7, v); }
static uint8_t xr_in(int i) { out(0x3d6, i); return in(0x3d7); }
static void    mr(int i, int v) { out(0x3d2, i); out(0x3d3, v); }
static uint8_t mr_in(int i) { out(0x3d2, i); return in(0x3d3); }

static uint8_t pal_rgb[256][3];

/* A scrambled palette (kind 0) or the identity (kind 1). */
static void
load_pal(int kind)
{
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = kind ? i : (i & 63);
        pal_rgb[i][1] = kind ? i : ((i >> 2) & 63);
        pal_rgb[i][2] = kind ? i : ((i * 5) & 63);
        for (int k = 0; k < 3; k++)
            out(0x3c9, pal_rgb[i][k]);
    }
}

static int
pal_part(int i, int k)
{
    if (m->xr[XR_PIXPIPE_0] & 0x80)
        return pal_rgb[i][k];
    return t6[pal_rgb[i][k] & 63];
}

static uint32_t
pal(int i)
{
    return (uint32_t) ((pal_part(i, 0) << 16) | (pal_part(i, 1) << 8) | pal_part(i, 2));
}

static void
pci_on(void)
{
    i740_pci_write(0, 0x13, 1, LFB >> 24, m);
    i740_pci_write(0, 0x04, 1, 0x03, m);
}

static void
setup_regs(void)
{
    pci_on();
    out(0x3c2, 0x23);
    seq(0, 3);
    seq(1, 1);
    seq(2, 0x0f);
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    load_pal(0);
}

static i740_t *
make_card(const card_t *d, int old)
{
    i740_t *c;

    config_memory   = d->memory;
    vga_legacy_core = old;
    c               = device_add(&intel_i740_agp_device);
    if (!c)
        return NULL;
    use(c);
    setup_regs();
    return c;
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < m->vram_size; i++)
        m->vram_base[i] = (i * 2654435761u) >> 24;
    if (sv->vgacore)
        vgacore_invalidate(sv);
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
    main3      = make_card(d, legacy);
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
    if (getenv("I7_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d; new htotal %d dots %d div %d vtotal %d w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w, c->act_h);
}

/* ---- modes ------------------------------------------------------------- */

static int mode_pitch; /* bytes a line */
static int mode_bytes; /* bytes a pixel */

/* The start the next VSYNC takes, in bytes (CR0D/0C, CR40 bits 5:0, CR42; CR40 bit 7 asks for it). */
static void
start_at(uint32_t s)
{
    crtc(0x0d, (s >> 2) & 0xff);
    crtc(0x0c, (s >> 10) & 0xff);
    crtc(0x42, (s >> 24) & 0xff);
    crtc(0x40, ((s >> 18) & 0x3f) | 0x80);
}

/* A GUI mode of w x h at bpp as Intel's driver and XFree86 program one: XR09 bit 0 (the CHIPS
   registers), XR40 bit 0, XR81 the depth; ht characters a line (0: w / 8 + 24), vt lines (0: h + 45). */
static void
mode_ht(int w, int h, int bpp, int vt, int ht0)
{
    const int hd    = w / 8;
    const int ht    = ht0 ? ht0 : (hd + 24);
    const int lines = vt ? vt : (h + 45);
    const int depth = (bpp == 8) ? 2 : (bpp == 15) ? 4 : (bpp == 16) ? 5 : (bpp == 24) ? 6 : 7;

    mode_bytes = (bpp + 7) / 8;
    mode_pitch = w * mode_bytes;
    xr(XR_IO_CTNL, 0x01);
    xr(XR_DISPLAY_CNTL, 0x01);
    xr(XR_PIXPIPE_1, depth);
    crtc(0x11, 0x00);
    crtc(0x00, (ht - 5) & 0xff);
    crtc(0x35, (ht - 5) >> 8);
    crtc(0x01, hd - 1);
    crtc(0x02, hd);
    crtc(0x03, 0x80 | ((ht - 1) & 0x1f));
    crtc(0x04, hd + 4);
    crtc(0x05, (((ht - 1) & 0x20) << 2) | ((hd + 8) & 0x1f));
    crtc(0x39, ((ht - 1) >> 6) & 1);
    crtc(0x07, 0x00);
    crtc(0x08, 0x00);
    crtc(0x09, 0x00);
    crtc(0x06, (lines - 2) & 0xff);
    crtc(0x30, (lines - 2) >> 8);
    crtc(0x12, (h - 1) & 0xff);
    crtc(0x31, (h - 1) >> 8);
    crtc(0x10, (h + 10) & 0xff);
    crtc(0x32, (h + 10) >> 8);
    crtc(0x15, h & 0xff);
    crtc(0x33, h >> 8);
    crtc(0x18, 0xff);
    crtc(0x11, 0x0c);
    crtc(0x16, (lines - 1) & 0xff);
    crtc(0x13, (mode_pitch >> 3) & 0xff);
    crtc(0x41, (mode_pitch >> 11) & 0x0f);
    crtc(0x14, 0x00);
    crtc(0x17, 0xe3);
    crtc(0x70, 0x00);
    start_at(0);
}

static void
mode(int w, int h, int bpp, int vt)
{
    mode_ht(w, h, bpp, vt, 0);
}

static uint32_t
vram_at(uint32_t a)
{
    return m->vram_base[a & (m->vram_size - 1)];
}

/* The pixel memory gives at x, y for a picture at base. */
static uint32_t
expect(int x, int y, uint32_t base, int bpp)
{
    const uint32_t a   = base + (uint32_t) y * mode_pitch + (uint32_t) x * mode_bytes;
    const uint32_t b0  = vram_at(a);
    const uint32_t b1  = vram_at(a + 1);
    const uint32_t b2  = vram_at(a + 2);
    const uint16_t v   = b0 | (b1 << 8);
    const int      lut = !!(m->xr[XR_PIXPIPE_2] & 0x08);
    int            ri;
    int            gi;
    int            bi;

    if (bpp == 8)
        return pal(b0);
    if (!lut) {
        if (bpp >= 24)
            return (b2 << 16) | (b1 << 8) | b0;
        return ((bpp == 15) ? t15[v] : t16[v]) & 0xffffff;
    }
    if (bpp >= 24) {
        ri = b2;
        gi = b1;
        bi = b0;
    } else if (bpp == 16) {
        /* A field indexes the palette widened by repeating its top bits. */
        ri = (((v >> 11) & 0x1f) << 3) | (((v >> 11) & 0x1f) >> 2);
        gi = (((v >> 5) & 0x3f) << 2) | (((v >> 5) & 0x3f) >> 4);
        bi = ((v & 0x1f) << 3) | ((v & 0x1f) >> 2);
    } else {
        ri = (((v >> 10) & 0x1f) << 3) | (((v >> 10) & 0x1f) >> 2);
        gi = (((v >> 5) & 0x1f) << 3) | (((v >> 5) & 0x1f) >> 2);
        bi = ((v & 0x1f) << 3) | ((v & 0x1f) >> 2);
    }
    return (pal(ri) & 0xff0000) | (pal(gi) & 0x00ff00) | (pal(bi) & 0x0000ff);
}

static void
check_picture(const char *what, int w, int h, uint32_t base, int bpp)
{
    static const int xs[] = { 0, 1, 2, 3, 7, 8, 9, 63, 100, 255, 256, 319 };
    static const int ys[] = { 0, 1, 2, 17, 100, 199 };
    int              bad  = 0;

    for (unsigned j = 0; j < sizeof(ys) / sizeof(ys[0]); j++)
        for (unsigned i = 0; i < sizeof(xs) / sizeof(xs[0]); i++) {
            const int      x    = xs[i] * w / 320;
            const int      y    = ys[j] * h / 200;
            const uint32_t want = expect(x, y, base, bpp);
            const uint32_t got  = pixel(x, y);

            if ((got != want) && (bad++ < 4))
                CHECK(0, "%s: pixel %d,%d is %06X, memory gives %06X", what, x, y, got, want);
            checks++;
        }
}

/* ---- tests ------------------------------------------------------------- */

/* The CRTC and graphics indexes keep all eight bits; the extended registers keep their bits. */
static void
test_regs(void)
{
    crtc(0x01, 0x4f);
    crtc(0x41, 0x0a);
    CHECK(crtc_in(0x41) == 0x0a, "CR41 reads %02X", crtc_in(0x41));
    CHECK(crtc_in(0x01) == 0x4f, "CR01 reads %02X after CR41", crtc_in(0x01));
    out(0x3d4, 0x41);
    CHECK(in(0x3d4) == 0x41, "3D4 reads %02X", in(0x3d4));
    crtc(0x40, 0xff);
    CHECK(crtc_in(0x40) == 0xbf, "CR40 reads %02X", crtc_in(0x40));
    crtc(0x30, 0xff);
    CHECK(crtc_in(0x30) == 0x0f, "CR30 reads %02X", crtc_in(0x30));
    crtc(0x35, 0xff);
    CHECK(crtc_in(0x35) == 0x01, "CR35 reads %02X", crtc_in(0x35));
    crtc(0x3c, 0xff);
    CHECK(crtc_in(0x3c) == 0xc0, "CR3C reads %02X", crtc_in(0x3c));
    crtc(0x70, 0x85);
    CHECK(crtc_in(0x70) == 0x85, "CR70 reads %02X", crtc_in(0x70));
    crtc(0x2a, 0x5a);
    CHECK(crtc_in(0x2a) == 0x5a, "CR2A reads %02X", crtc_in(0x2a));
    CHECK(crtc_in(0x90) == 0x00, "CR90 reads %02X", crtc_in(0x90));
    crtc(0x30, 0);
    crtc(0x35, 0);
    crtc(0x3c, 0);
    crtc(0x40, 0);
    crtc(0x41, 0);
    crtc(0x70, 0);
    /* Mono: the CRTC at 3B4/3B5, the XR and MR ports stay at 3D6/3D7 and 3D2/3D3. */
    out(0x3c2, 0x22);
    out(0x3b4, 0x41);
    out(0x3b5, 0x03);
    out(0x3b4, 0x41);
    CHECK(in(0x3b5) == 0x03, "mono CR41 reads %02X", in(0x3b5));
    xr(0x0e, 0x12);
    CHECK(xr_in(0x0e) == 0x12, "mono XR0E reads %02X", xr_in(0x0e));
    xr(0x0e, 0);
    out(0x3c2, 0x23);
    CHECK(crtc_in(0x41) == 0x03, "colour CR41 reads %02X", crtc_in(0x41));
    crtc(0x41, 0);
    out(0x3ce, 0x15);
    CHECK(in(0x3ce) == 0x15, "3CE reads %02X", in(0x3ce));
    gdc(0x15, 0xa5);
    out(0x3ce, 0x15);
    CHECK(in(0x3cf) == 0xa5, "GR15 reads %02X", in(0x3cf));
    gdc(8, 0x3c);
    CHECK(sv->gdcreg[8] == 0x3c, "GR08 not the VGA's: %02X", sv->gdcreg[8]);
    gdc(8, 0xff);
    mr(0x3d, 0x77);
    CHECK(mr_in(0x3d) == 0x77, "MR3D reads %02X", mr_in(0x3d));
    mr(0x3d, 0);
    CHECK(xr_in(0x00) == 0x86, "XR00 reads %02X", xr_in(0x00));
    /* The extended palette (XR80 bit 0) through 3C8/3C9, not the DAC's. */
    out(0x3c8, 5);
    out(0x3c9, 0x11);
    out(0x3c9, 0x22);
    out(0x3c9, 0x33);
    xr(XR_PIXPIPE_0, 0x01);
    out(0x3c8, 5);
    out(0x3c9, 0x3a);
    out(0x3c9, 0x3b);
    out(0x3c9, 0x3c);
    out(0x3c7, 5);
    CHECK(in(0x3c9) == 0x3a, "extended palette 5 red");
    xr(XR_PIXPIPE_0, 0x00);
    out(0x3c7, 5);
    CHECK(in(0x3c9) == 0x11, "DAC entry 5 red %02X", in(0x3c9));
    CHECK(m->ext_pal[5][1] == 0x3b, "extended palette 5 green %02X", m->ext_pal[5][1]);
    /* DPMS: XR61 bits 3 and 1. */
    xr(XR_DPMS, 0x0a);
    CHECK(sv->dpms, "XR61 0Ah: syncs on");
    xr(XR_DPMS, 0x00);
    CHECK(!sv->dpms, "XR61 0: syncs off");
    load_pal(0);
}

/* The A0000h window: XR0E's pages (64 KB with XR0A bit 2, packed chain 4), the wrap at the memory's
   size, and nothing at all while only DRAM row 1 is on. */
static void
test_banks(void)
{
    const uint32_t size = m->vram_size;

    seq(4, 0x0e);
    gdc(6, 0x05);
    xr(XR_ADDR_MAPPING, 0x05);
    for (int pg = 0; pg < 4; pg++) {
        xr(XR_PAGE, pg);
        wr(0xa0000 + 0x123 + pg, 0x40 + pg, 1);
    }
    for (int pg = 0; pg < 4; pg++)
        CHECK(m->vram_base[pg * 0x10000 + 0x123 + pg] == 0x40 + pg, "page %d: memory %02X", pg,
              m->vram_base[pg * 0x10000 + 0x123 + pg]);
    xr(XR_PAGE, 2);
    CHECK(rd(0xa0000 + 0x125, 1) == 0x42, "page 2 reads %02X", rd(0xa0000 + 0x125, 1));
    wr(0xa0000 + 0x10, 0x12345678, 4);
    CHECK(*(uint32_t *) &m->vram_base[0x20010] == 0x12345678, "dword at page 2 %08X", *(uint32_t *) &m->vram_base[0x20010]);
    /* The page past the memory wraps (the BIOS sizes the memory so). */
    xr(XR_PAGE, (size >> 16) + 1);
    wr(0xa0000 + 0x77, 0x9c, 1);
    CHECK(m->vram_base[0x10077] == 0x9c, "page past the memory: %02X at 10077h", m->vram_base[0x10077]);
    /* Row 0 off, row 1 (the card has none) on: writes lost, reads FFh. */
    xr(XR_PAGE, 0);
    xr(XR_DRAM_ROW_TYPE, 0x07);
    m->vram_base[0x55] = 0x21;
    wr(0xa0055, 0x99, 1);
    CHECK(m->vram_base[0x55] == 0x21, "row 1 only: a write landed (%02X)", m->vram_base[0x55]);
    CHECK(rd(0xa0055, 1) == 0xff, "row 1 only: reads %02X", rd(0xa0055, 1));
    xr(XR_DRAM_ROW_TYPE, 0x00);
    CHECK(rd(0xa0055, 1) == 0x21, "both rows: reads %02X", rd(0xa0055, 1));
    /* XR0A bit 2 is chain 4 by itself (SR04 bit 3 off), at once. */
    xr(XR_PAGE, 1);
    xr(XR_ADDR_MAPPING, 0x01);
    seq(4, 0x06);
    xr(XR_PIXPIPE_2, 0x08); /* a recalculation with XR0A bit 2 clear */
    xr(XR_PIXPIPE_2, 0x00);
    xr(XR_ADDR_MAPPING, 0x05);
    for (int i = 0; i < 4; i++)
        wr(0xa0200 + i, 0x31 + i, 1);
    for (int i = 0; i < 4; i++)
        CHECK(m->vram_base[0x10200 + i] == 0x31 + i, "XR0A bit 2, SR04 06h: byte %d at %02X", i, m->vram_base[0x10200 + i]);
    CHECK(rd(0xa0202, 1) == 0x33, "XR0A bit 2, SR04 06h: reads %02X", rd(0xa0202, 1));
    /* Without bit 2: 16 KB pages. */
    xr(XR_ADDR_MAPPING, 0x01);
    seq(4, 0x0e);
    xr(XR_PAGE, 4);
    wr(0xa0001, 0x6d, 1);
    CHECK(m->vram_base[0x10001] == 0x6d, "16 KB page 4: %02X", m->vram_base[0x10001]);
    xr(XR_PAGE, 0);
    xr(XR_ADDR_MAPPING, 0x00);
    fill_vram();
}

/* The LFB is the memory; on the core what it writes shows at the next frame. */
static void
test_lfb(void)
{
    wr(LFB + 0x3456, 0xab, 1);
    CHECK(m->vram_base[0x3456] == 0xab, "LFB byte: %02X", m->vram_base[0x3456]);
    wr(LFB + 0x3458, 0xbeef, 2);
    CHECK(rd(LFB + 0x3458, 2) == 0xbeef, "LFB word reads %04X", rd(LFB + 0x3458, 2));
    CHECK(rd(LFB + m->vram_size, 1) == 0xff, "LFB past the memory reads %02X", rd(LFB + m->vram_size, 1));
    if (legacy)
        return;
    BOTH(mode(640, 480, 8, 0));
    run_frames(2);
    check_picture("before", 640, 480, 0, 8);
    for (int x = 0; x < 64; x++)
        wr(LFB + 100 * 640 + 200 + x, x * 3, 1);
    run_frames(1);
    for (int x = 0; x < 64; x += 7)
        CHECK(pixel(200 + x, 100) == pal(x * 3), "LFB write not shown at %d: %06X", 200 + x, pixel(200 + x, 100));
    fill_vram();
}

/* The BLT engine through the 2D instructions Intel's drivers send. */
#define BLT_AT   0x100000u
#define BLT_PATT 0x0f0000u
#define BLT_ROW  1024

static void
cmd2d(int op, int n, const uint32_t *v)
{
    uint32_t c[12];

    c[0] = 0x60000000u | (uint32_t) (op << 16) | (uint32_t) (n - 1);
    for (int i = 0; i < n; i++)
        c[i + 1] = v[i];
    i740_cmd_exec(m, c, n + 1, 0);
}

/* The bytes at BLT_AT that are not those of want (all lines, and the gaps between them). */
static int
blt_diff(const uint8_t *want, int len)
{
    int bad = 0;

    for (int i = 0; i < len; i++)
        bad += m->vram_base[BLT_AT + i] != want[i];
    return bad;
}

static void
blt_clear(void)
{
    memset(&m->vram_base[BLT_AT], 0x5a, 12 * BLT_ROW);
}

static void
test_blt(void)
{
    static uint8_t       want[12 * BLT_ROW];
    static const uint8_t mono[8] = { 0x81, 0x42, 0x24, 0x18, 0xf0, 0x0f, 0xcc, 0x01 };

    /* 6003h (setup), then a 6004h for each line of a round shape: BR04 with
       that line's row of the pattern, BR07 and BR08, for the three depths and
       a colour and a mono pattern. */
    for (int bpp = 1; bpp <= 3; bpp++) {
        for (int kind = 0; kind < 2; kind++) {
            const int      row = (bpp == 3) ? 32 : (8 * bpp);
            const uint32_t ctl = 0x00800000u | ((uint32_t) (bpp - 1) << 24) | (kind ? 0x00040000u : 0) | 0xf0;
            const uint32_t fg  = 0x00c3b2a1;
            const uint32_t bg  = 0x00312213;

            for (int i = 0; i < 256; i++)
                m->vram_base[BLT_PATT + i] = kind ? mono[i & 7] : (uint8_t) (i * 7 + 3);
            blt_clear();
            memset(want, 0x5a, sizeof(want));
            m->br[BR06] = 0x00123456;
            cmd2d(3, 5, (uint32_t[]) { BLT_ROW << 16, bg, fg, ctl, BLT_PATT });
            for (int y = 0; y < 12; y++) {
                const int x0 = (y * 5) % 11;
                const int w  = 9 + y;
                const int pr = (y + 3) & 7;

                cmd2d(4, 3, (uint32_t[]) { ctl | ((uint32_t) pr << 20), BLT_AT + y * BLT_ROW + x0 * bpp, 0x10000u | (uint32_t) (w * bpp) });
                for (int x = x0; x < (x0 + w); x++) {
                    for (int k = 0; k < bpp; k++) {
                        const uint32_t col = ((mono[pr] >> (7 - (x & 7))) & 1) ? fg : bg;

                        want[y * BLT_ROW + x * bpp + k] = kind ? (uint8_t) (col >> (k * 8))
                                                               : (uint8_t) ((pr * row + (x & 7) * bpp + k) * 7 + 3);
                    }
                }
            }
            CHECK(blt_diff(want, sizeof(want)) == 0, "%d bpp, 6004h lines of a %s pattern: %d bytes wrong", bpp * 8,
                  kind ? "mono" : "colour", blt_diff(want, sizeof(want)));
            CHECK(m->br[BR06] == 0x00123456, "6004h changed BR06: %08X", m->br[BR06]);
        }
    }

    /* 6000h, all the registers: a 24 bpp colour pattern has 32-byte rows,
       8 sets of 3 bytes and 8 bytes that are not pixels. */
    memset(&m->vram_base[BLT_PATT], 0xee, 256);
    memset(want, 0x5a, sizeof(want));
    for (int y = 0; y < 8; y++) {
        for (int i = 0; i < 24; i++)
            m->vram_base[BLT_PATT + y * 32 + i] = (uint8_t) (y * 24 + i);
    }
    blt_clear();
    cmd2d(0, 11, (uint32_t[]) { BLT_ROW << 16, 0, 0, 0, 0x028000f0u | (3u << 20), BLT_PATT, 0, BLT_AT, 0, 0, (12u << 16) | (20 * 3) });
    for (int y = 0; y < 12; y++) {
        for (int i = 0; i < 60; i++)
            want[y * BLT_ROW + i] = (uint8_t) (((y + 3) & 7) * 24 + (i % 24));
    }
    CHECK(blt_diff(want, sizeof(want)) == 0, "a 24 bpp colour pattern: %d bytes wrong", blt_diff(want, sizeof(want)));

    /* A solid mono pattern is all 0s: BR01's colour, or nothing at all with
       the pattern's write-masking on, whatever the ROP. */
    for (int bpp = 1; bpp <= 3; bpp++) {
        static const uint8_t rops[3] = { 0xf0, 0x5a, 0xcc };
        const uint32_t       ctl     = 0x00800000u | ((uint32_t) (bpp - 1) << 24);

        for (int r = 0; r < 3; r++) {
            memset(want, 0x5a, sizeof(want));
            blt_clear();
            cmd2d(0, 11, (uint32_t[]) { BLT_ROW << 16, 0x00312213, 0x00c3b2a1, 0, ctl | 0x000e0000u | rops[r], BLT_PATT, 0, BLT_AT, 0, 0,
                                        (4u << 16) | (uint32_t) (10 * bpp) });
            CHECK(blt_diff(want, sizeof(want)) == 0, "%d bpp, solid + mono + write-masking, ROP %02X: %d bytes written", bpp * 8, rops[r],
                  blt_diff(want, sizeof(want)));
        }
        cmd2d(0, 11, (uint32_t[]) { BLT_ROW << 16, 0x00312213, 0x00c3b2a1, 0, ctl | 0x000c00f0u, BLT_PATT, 0, BLT_AT, 0, 0,
                                    (4u << 16) | (uint32_t) (10 * bpp) });
        for (int y = 0; y < 4; y++) {
            for (int i = 0; i < (10 * bpp); i++)
                want[y * BLT_ROW + i] = (uint8_t) (0x00312213 >> ((i % bpp) * 8));
        }
        CHECK(blt_diff(want, sizeof(want)) == 0, "%d bpp, a solid fill: %d bytes wrong", bpp * 8, blt_diff(want, sizeof(want)));
    }
    fill_vram();
}

/* The GUI mode at every depth, against the old code and the memory. */
static void
test_depths(void)
{
    static const int bpps[] = { 8, 15, 16, 24, 32 };
    char             what[64];

    for (unsigned i = 0; i < sizeof(bpps) / sizeof(bpps[0]); i++) {
        BOTH(mode(640, 480, bpps[i], 0));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        snprintf(what, sizeof(what), "640x480x%d", bpps[i]);
        compare_old(what);
        check_picture(what, 640, 480, 0, bpps[i]);
    }
    BOTH(mode(1024, 768, 16, 806));
    run_frames(2);
    compare_old("1024x768x16");
    check_picture("1024x768x16", 1024, 768, 0, 16);
    /* The 8-bit DAC. */
    xr(XR_PIXPIPE_0, 0x80);
    BOTH(mode(800, 600, 8, 0));
    run_frames(2);
    check_picture("800x600x8 8-bit DAC", 800, 600, 0, 8);
    /* XR82 bit 3: high colour through the palette (gamma). */
    for (int b = 15; b <= 32; b += (b == 16) ? 8 : ((b == 24) ? 8 : 1)) {
        BOTH(mode(640, 480, b, 0));
        xr(XR_PIXPIPE_2, 0x08);
        run_frames(2);
        snprintf(what, sizeof(what), "640x480x%d gamma", b);
        check_picture(what, 640, 480, 0, b);
        xr(XR_PIXPIPE_2, 0x00);
        run_frames(2);
        snprintf(what, sizeof(what), "640x480x%d no gamma", b);
        check_picture(what, 640, 480, 0, b);
    }
    /* An identity ramp (Intel's Win98 driver's): white stays white at 15, 16 and 32 bpp, and every 16 bpp
       field shows widened by repeating its top bits. */
    load_pal(1);
    for (int b = 15; b <= 32; b += (b == 16) ? 16 : 1) {
        const uint32_t white = (b == 15) ? 0x7fff : (b == 16) ? 0xffff : 0xffffff;

        BOTH(mode(640, 480, b, 0));
        xr(XR_PIXPIPE_2, 0x08);
        for (int k = 0; k < mode_bytes; k++)
            m->vram_base[k] = (white >> (k << 3)) & 0xff;
        vgacore_invalidate(sv);
        run_frames(2);
        CHECK(pixel(0, 0) == 0xffffff, "%d bpp, identity ramp: white is %06X", b, pixel(0, 0));
        if (b == 16) {
            int bad = 0;

            for (uint32_t v = 0; v < 65536; v += 97) {
                m->vram_base[0] = v & 0xff;
                m->vram_base[1] = v >> 8;
                vgacore_invalidate(sv);
                run_frames(1);
                const uint32_t r = (v >> 11) & 0x1f, g = (v >> 5) & 0x3f, bl = v & 0x1f;
                const uint32_t want = (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((bl << 3) | (bl >> 2));

                if ((pixel(0, 0) != want) && (bad++ < 3))
                    CHECK(0, "16 bpp, identity ramp: %04X shows %06X, want %06X", v, pixel(0, 0), want);
            }
            checks++;
        }
        xr(XR_PIXPIPE_2, 0x00);
    }
    load_pal(0);
    fill_vram();
    xr(XR_PIXPIPE_0, 0x00);
    /* SR01 bit 3: each pixel twice. */
    BOTH(mode(320, 240, 16, 0); crtc(0x13, (640 >> 3)); seq(1, 0x09));
    mode_pitch = 640;
    run_frames(2);
    compare_old("320x240x16 half clock");
    {
        const uint32_t w0 = expect(10, 20, 0, 16);

        CHECK(pixel(20, 20) == w0 && pixel(21, 20) == w0, "half clock: %06X %06X, want %06X", pixel(20, 20), pixel(21, 20), w0);
    }
    BOTH(seq(1, 0x01));
}

/* The start the VSYNC takes (CR0C/0D/40/42 in DWords), the extended counts, interlace, the clocks. */
static void
test_timing(void)
{
    const uint32_t s = 0x48d24;

    BOTH(mode(640, 480, 8, 0));
    run_frames(2);
    BOTH(start_at(s));
    run_lines(10);
    check_picture("start not yet taken", 640, 480, 0, 8);
    run_frames(1);
    check_picture("start taken", 640, 480, s, 8);
    BOTH(xr(XR_PIXPIPE_2, 0x08); xr(XR_PIXPIPE_2, 0x00));
    run_frames(2);
    check_picture("start kept through a recalculation", 640, 480, s, 8);
    CHECK(!(crtc_in(0x40) & 0x80), "CR40 bit 7 not cleared at VSYNC");
    BOTH(start_at(0));

    BOTH(mode(1280, 1024, 8, 1066));
    run_frames(2);
    compare_old("1280x1024 (CR30-33)");
    check_picture("1280x1024", 1280, 1024, 0, 8);
    BOTH(mode(1600, 1200, 8, 1250));
    run_frames(2);
    compare_old("1600x1200 (CR31-32 bit 10)");
    CHECK(((vgacore_t *) sv->vgacore)->vsync_start == 1210, "1600x1200: sync at line %d", ((vgacore_t *) sv->vgacore)->vsync_start);
    check_picture("1600x1200", 1600, 1200, 0, 8);
    /* 9-dot characters (SR01 bit 0 clear): the GUI mode's pixels are 8 a character still. */
    BOTH(mode(640, 480, 8, 0); seq(1, 0x00));
    run_frames(2);
    /* (The old code times this line at 9 dots a character and draws 8; SR01 bit 0 is the
       text modes' 8/9 dots in the book: the core keeps 8, as drawn.) */
    {
        const vgacore_t *c = (const vgacore_t *) sv->vgacore;

        CHECK((c->dots == 8) && (c->act_w == twin->svga.hdisp), "SR01 0: %d dots, %d wide (the old code %d)", c->dots, c->act_w,
              twin->svga.hdisp);
    }
    check_picture("640x480 SR01 0", 640, 480, 0, 8);
    BOTH(seq(1, 0x01));
    /* The BIOS's 101h: blanking from the last character (CR02 = CR01), its end 23h on six bits
       and CR39 clear: the whole display still shows. */
    BOTH(mode_ht(640, 480, 8, 0, 100); crtc(0x02, 0x4f); crtc(0x03, 0x83); crtc(0x05, 0x80); crtc(0x39, 0x00));
    run_frames(2);
    compare_old("the BIOS's 101h blanking");
    check_picture("the BIOS's 101h blanking", 640, 480, 0, 8);
    /* CR35: a line of 300 characters. */
    BOTH(mode_ht(1600, 600, 8, 0, 300));
    run_frames(2);
    compare_old("1600x600 ht 300 (CR35)");
    /* Interlaced: CR70 bit 7, the registers in the frame's lines. */
    BOTH(mode(1024, 768, 8, 806); crtc(0x70, 0x80));
    run_frames(3);
    compare_old("1024x768 interlaced");
    {
        const vgacore_t *c = (const vgacore_t *) sv->vgacore;

        CHECK(c->ext.ilace && (c->act_h == 768), "interlaced: %d high", c->act_h);
        check_picture("1024x768 interlaced", 1024, 768, 0, 8);
    }
    BOTH(crtc(0x70, 0x00));
    /* VCLK2 programmed (Misc Output bits 3:2 = 2). */
    BOTH(mode(800, 600, 8, 628); xr(0xc8, 0x1b); xr(0xc9, 0x0d); xr(0xca, 0x00); xr(0xcb, 0x20); out(0x3c2, 0x2b));
    run_frames(1);
    compare_old("800x600 VCLK2");
    {
        const vgacore_t *c   = (const vgacore_t *) sv->vgacore;
        const double     ref = 66666666.667 / 4.0 * 4.0 * (0x1b + 2) / (0x0d + 2) / 4.0;

        CHECK(fabs(c->dot_clock - ref) < 1000.0, "VCLK2 %.0f Hz, want %.0f", c->dot_clock, ref);
    }
    BOTH(out(0x3c2, 0x23));
    /* Not the GUI mode, XR09 bit 0: CR40 gives the VGA start's bits 21:16. */
    BOTH(mode(640, 480, 8, 0); xr(XR_DISPLAY_CNTL, 0x00); crtc(0x40, 0x01));
    run_frames(2);
    CHECK(((vgacore_t *) sv->vgacore)->start_latch == 0x10000, "VGA start with CR40 1: %X",
          ((vgacore_t *) sv->vgacore)->start_latch);
    BOTH(crtc(0x40, 0x01); xr(XR_IO_CTNL, 0x00));
    /* (CR07's overflow bits are 0 here: without XR09 the frame is too short to reach its sync.) */
    CHECK(((vgacore_t *) sv->vgacore)->ext.start_hi == 0, "VGA start bits past 15 without XR09: %X",
          ((vgacore_t *) sv->vgacore)->ext.start_hi);
}

/* The cursor's colour i (extended palette 4-7) as the DAC shows it. */
static uint32_t
cur_col(int i)
{
    uint32_t c = (m->ext_pal[4 + i][0] << 16) | (m->ext_pal[4 + i][1] << 8) | m->ext_pal[4 + i][2];

    if (!(m->xr[XR_PIXPIPE_0] & 0x80))
        c = ((c & 0x3f3f3f) << 2) | ((c >> 4) & 0x030303);
    return c;
}

/* The bits of cursor pixel (x, y) of a cursor at base: AND (a) and XOR (b) planes. */
static void
cur_bits(uint32_t base, int size, int x, int y, int *a, int *b)
{
    uint32_t addr;

    if (size == 32)
        addr = base + (y >> 1) * 16 + (y & 1) * 4;
    else
        addr = base + y * 16;
    *a = (vram_at(addr + (x >> 3)) >> (7 - (x & 7))) & 1;
    *b = (vram_at(addr + 8 + (x >> 3)) >> (7 - (x & 7))) & 1;
}

static void
set_cursor(int mode_, uint32_t base, int x, int y)
{
    xr(XR_CURSOR_CNTL, mode_);
    xr(XR_CURSOR_BASE_LO, (base >> 8) & 0xff);
    xr(XR_CURSOR_BASE_HI, (base >> 16) & 0x3f);
    xr(XR_CURSOR_X_LO, abs(x) & 0xff);
    xr(XR_CURSOR_X_HI, ((abs(x) >> 8) & 7) | ((x < 0) ? 0x80 : 0));
    xr(XR_CURSOR_Y_LO, abs(y) & 0xff);
    xr(XR_CURSOR_Y_HI, ((abs(y) >> 8) & 7) | ((y < 0) ? 0x80 : 0));
}

static void
check_cursor(const char *what, int mode_, uint32_t base, int cx, int cy)
{
    const int size = (mode_ == 1) ? 32 : 64;
    int       bad  = 0;

    for (int y = cy - 2; y < cy + size + 2; y += 3)
        for (int x = cx - 2; x < cx + size + 2; x++) {
            uint32_t want;
            int      a;
            int      b;

            if ((x < 0) || (y < 0))
                continue;
            want = expect(x, y, 0, 8);
            if ((x >= cx) && (x < cx + size) && (y >= cy) && (y < cy + size)) {
                cur_bits(base, size, x - cx, y - cy, &a, &b);
                if (mode_ == 6)
                    want = cur_col((a << 1) | b);
                else if (!a)
                    want = cur_col(b);
                else if (b)
                    want ^= 0xffffff;
            }
            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "%s: %d,%d is %06X, want %06X", what, x, y, pixel(x, y), want);
        }
}

static void
test_cursor(void)
{
    const uint32_t base = 0x100000;

    BOTH(mode(640, 480, 8, 0));
    xr(XR_PIXPIPE_0, 0x01);
    out(0x3c8, 4);
    for (int i = 0; i < 12; i++)
        out(0x3c9, (i * 13 + 5) & 63);
    xr(XR_PIXPIPE_0, 0x10);
    set_cursor(5, base, 100, 50);
    run_frames(2);
    check_cursor("64x64 AND/XOR", 5, base, 100, 50);
    set_cursor(6, base, 300, 200);
    run_frames(2);
    check_cursor("64x64 four colours", 6, base, 300, 200);
    CHECK(pixel(130, 60) == expect(130, 60, 0, 8), "the cursor's old place not drawn again");
    set_cursor(1, base, -10, -5);
    run_frames(2);
    {
        int bad = 0;

        for (int y = 0; y < 30; y++)
            for (int x = 0; x < 24; x++) {
                uint32_t want = expect(x, y, 0, 8);
                int      a;
                int      b;

                cur_bits(base, 32, x + 10, y + 5, &a, &b);
                if ((x + 10 >= 32) || (y + 5 >= 32))
                    ;
                else if (!a)
                    want = cur_col(b);
                else if (b)
                    want ^= 0xffffff;
                checks++;
                if ((pixel(x, y) != want) && (bad++ < 4))
                    CHECK(0, "32x32 at -10,-5: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
            }
    }
    /* XR80 bit 4 off: no cursor. */
    xr(XR_PIXPIPE_0, 0x00);
    set_cursor(5, base, 100, 50);
    run_frames(2);
    check_picture("cursor off", 640, 480, 0, 8);
    xr(XR_CURSOR_CNTL, 0);
}

/* The overlay: RGB 565 from MR22-24 at MR28's pitch in the window MR2A-31 (counted from the end of
   blanking and sync, as the old code), with and without the colour key, and through the palette. */
static void
test_overlay(void)
{
    const uint32_t ovl   = 0x300000;
    const int      xs    = 120;
    const int      ys    = 80;
    const int      ow    = 128;
    const int      oh    = 64;
    const int      opit  = ow * 2;
    const int      ht    = 640 / 8 + 24;
    const int      skx   = (ht - (640 / 8) - 1) * 8 - 9;
    const int      vss   = 480 + 10;
    const int      vlen  = ((0x0a & 0xf) - vss) & 0xf;
    const int      vse   = vss + (vlen ? vlen : 16);
    const int      sky   = (480 + 45) - vse - 2;
    int            bad   = 0;

    BOTH(mode(640, 480, 8, 0); crtc(0x11, 0x0a));
    for (int y = ys; y < ys + oh; y++)
        for (int x = xs; x < xs + ow; x++)
            m->vram_base[y * 640 + x] = (x & 1) ? 0x66 : 0x55;
    mr(0x1e, 0x00);
    mr(0x1f, 0x08);
    mr(0x20, 0x00);
    mr(0x22, ovl & 0xff);
    mr(0x23, (ovl >> 8) & 0xff);
    mr(0x24, (ovl >> 16) & 0x7f);
    mr(0x28, (opit >> 3) - 1);
    mr(0x2a, (xs + skx) & 0xff);
    mr(0x2b, (xs + skx) >> 8);
    mr(0x2c, (xs + ow - 1 + skx) & 0xff);
    mr(0x2d, (xs + ow - 1 + skx) >> 8);
    mr(0x2e, (ys + sky) & 0xff);
    mr(0x2f, (ys + sky) >> 8);
    mr(0x30, (ys + oh - 1 + sky) & 0xff);
    mr(0x31, (ys + oh - 1 + sky) >> 8);
    mr(0x3c, 0x01);
    vgacore_invalidate(sv);
    run_frames(2);
    for (int y = ys - 2; y < ys + oh + 2; y += 3)
        for (int x = xs - 2; x < xs + ow + 2; x++) {
            const int in_win = (x >= xs) && (x < xs + ow) && (y >= ys) && (y < ys + oh);
            const uint32_t a = ovl + (y - ys) * opit + (x - xs) * 2;
            const uint32_t want = in_win ? (t16[vram_at(a) | (vram_at(a + 1) << 8)] & 0xffffff) : expect(x, y, 0, 8);

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "overlay: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    /* The colour key: 55h shows the video, 66h the graphics. */
    mr(0x3d, 0x00);
    mr(0x3e, 0x00);
    mr(0x3f, 0x55);
    mr(0x40, 0xff);
    mr(0x41, 0xff);
    mr(0x42, 0x00);
    mr(0x3c, 0x03);
    run_frames(2);
    bad = 0;
    for (int y = ys; y < ys + oh; y += 5)
        for (int x = xs; x < xs + ow; x++) {
            const uint32_t a    = ovl + (y - ys) * opit + (x - xs) * 2;
            const uint32_t want = (x & 1) ? pal(0x66) : (t16[vram_at(a) | (vram_at(a + 1) << 8)] & 0xffffff);

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "keyed overlay: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    /* XR82 bit 2: the video through the palette. */
    mr(0x3c, 0x01);
    xr(XR_PIXPIPE_0, 0x80);
    xr(XR_PIXPIPE_2, 0x04);
    run_frames(2);
    bad = 0;
    for (int y = ys; y < ys + oh; y += 7)
        for (int x = xs; x < xs + ow; x += 3) {
            const uint32_t a = ovl + (y - ys) * opit + (x - xs) * 2;
            const uint32_t v = t16[vram_at(a) | (vram_at(a + 1) << 8)];
            const uint32_t want = (pal((v >> 16) & 0xff) & 0xff0000) | (pal((v >> 8) & 0xff) & 0xff00) | (pal(v & 0xff) & 0xff);

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "overlay gamma: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    xr(XR_PIXPIPE_2, 0x00);
    xr(XR_PIXPIPE_0, 0x00);
    mr(0x3c, 0x00);
    run_frames(2);
    check_picture("overlay off", 640, 480, 0, 8);
    bad = 0;
    for (int y = ys; y < ys + oh; y += 5)
        for (int x = xs; x < xs + ow; x += 3) {
            checks++;
            if ((pixel(x, y) != expect(x, y, 0, 8)) && (bad++ < 4))
                CHECK(0, "overlay off: %d,%d is %06X, want %06X", x, y, pixel(x, y), expect(x, y, 0, 8));
        }
    fill_vram();
}

/* MR1C/MR1D: the beam's line and vertical blank. No VGA interrupt reaches INTA. */
static void
test_status(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        seen = 0;
    int        ok   = 1;
    int        cnt  = 1;

    BOTH(mode(640, 480, 8, 0));
    run_frames(1);
    for (int i = 0; i < c->vtotal; i += 7) {
        const int line = ((mr_in(0x1c) >> 1) & 0x7f) | ((mr_in(0x1d) & 7) << 7);
        const int vbl  = mr_in(0x1c) & 1;
        int       hc;
        int       vc;

        vgacore_beam(sv, &hc, &vc);
        if ((line != (vc & 0x3ff)) || (vbl != (vc >= 480)))
            ok = 0;
        /* The line counter, read-only: written values don't stick. */
        mr(0x43, 0xa5);
        mr(0x44, 0xa5);
        if ((mr_in(0x43) | (mr_in(0x44) << 8)) != vc)
            cnt = 0;
        run_lines(7);
    }
    CHECK(ok, "MR1C/1D do not follow the beam");
    CHECK(cnt, "MR43/44 do not follow the beam");
    crtc(0x11, 0x0c);
    crtc(0x11, 0x1c);
    for (int i = 0; i < c->vtotal + 2; i++) {
        run_lines(1);
        seen |= pci_irq_level;
    }
    CHECK(!seen, "a VGA retrace interrupt reached INTA");
    CHECK(in(0x3c2) & 0x80, "3C2 bit 7 (the phantom interrupt) not set");
    crtc(0x11, 0x0c);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("I7_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("I7_SHOW"))
        max_shown = atoi(getenv("I7_SHOW"));
    TIMER_USEC = (uint64_t) (cpuclock / 1000000.0 * 4294967296.0);
    VGACONST1  = (uint64_t) (cpuclock / 25175000.0 * (double) (1ULL << 32));
    VGACONST2  = (uint64_t) (cpuclock / 28322000.0 * (double) (1ULL << 32));
    for (int i = 0; i < 64; i++)
        t6[i] = (i * 255) / 63;
    for (int i = 0; i < 256; i++) {
        t8[i]   = makecol32(i, i, i);
        t332[i] = makecol32(((i >> 5) * 255) / 7, (((i >> 2) & 7) * 255) / 7, ((i & 3) * 255) / 3);
    }
    for (int i = 0; i < 65536; i++) {
        t15[i] = makecol32((((i >> 10) & 31) * 255) / 31, (((i >> 5) & 31) * 255) / 31, ((i & 31) * 255) / 31);
        t16[i] = makecol32((((i >> 11) & 31) * 255) / 31, (((i >> 5) & 63) * 255) / 63, ((i & 31) * 255) / 31);
    }
    video_6to8   = t6;
    video_8togs  = t8;
    video_8to32  = t332;
    video_15to32 = t15;
    video_16to32 = t16;
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        const int before = failures;

        if (only && strcmp(only, cards[i].name))
            continue;
        start_card(&cards[i]);
        CHECK(main3->core == !legacy, "which core");
        if (twin)
            CHECK(!twin->core, "the twin is on the old code");
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_regs();
        test_banks();
        test_lfb();
        test_blt();
        if (!legacy) {
            test_depths();
            test_timing();
            test_cursor();
            test_overlay();
            test_status();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
