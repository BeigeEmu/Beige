/*
 * Beige: tests of the Intel 810/815 graphics (src/video/vid_intel_i81x.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c; its 3D
 * engine is stubbed and guest memory is a buffer of the test's. With "legacy" as the first argument the
 * card runs on the old code and only the checks that hold for both run (the registers, the A0000h window,
 * the display cache's window, the aperture). On the core, the card also gets a twin on the old code with
 * the same registers: width, height, line period, line count and depth are compared with what the old
 * code works out, and the picture with memory as Reports\VGA core - Intel 810 and 815 data-book rules
 * lays it out: VGA mode 13h from the stolen block (and after GMS moves it), the GUI mode (PIXCONF bit 0)
 * at 8/15/16/24/32 bpp from pages the GTT scatters, through X- and Y-major fences and the 82810-DC100's
 * display cache, the start the VSYNC takes (CR0C/0D/40/42) and a FRONT_BUFFER_INFO flip, the extended
 * CRTC (CR80 bit 0: CR30-33, 35, 39, 41, 70), the PLL, the 8-bit DAC, the cursor (64x64 AND/XOR and four
 * colours, 32x32, negative positions), the overlay with its destination key, and the beam reads.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_intel_i81x.c"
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

/* The i81x's own outside world: guest memory, the 3D engine (stubbed). */
uint8_t  *ram;
uint32_t  mem_size;
cpu_state_t cpu_states[1];
void *i81x_3d_init(void *gfx, int threads, int gpu) { (void) gfx; (void) threads; (void) gpu; return NULL; }
void  i81x_3d_close(void *p) { (void) p; }
void  i81x_3d_reset(void *p) { (void) p; }
void  i81x_3d_cmd(void *p, const uint32_t *c, int n) { (void) p; (void) c; (void) n; }
void  i81x_3d_context(void *p, uint32_t h) { (void) p; (void) h; }
void  i81x_3d_buffers(void *p, uint32_t d, uint32_t z) { (void) p; (void) d; (void) z; }
int   i81x_3d_trace_window(void *p) { (void) p; return 0; }
void  i81x_3d_trace_next(void *p) { (void) p; }
double i81x_3d_take_clocks(void *p) { (void) p; return 0.0; }
void  i81x_3d_sync(void *p) { (void) p; }
void  i81x_3d_touch(void *p, uint32_t ga, uint32_t len) { (void) p; (void) ga; (void) len; }
static uint32_t vblank_lo, vblank_hi;
void  i81x_3d_vblank(void *p, uint32_t lo, uint32_t hi) { (void) p; vblank_lo = lo; vblank_hi = hi; }
void  i81x_3d_dirty(void *p, uint32_t lo, uint32_t hi) { (void) p; (void) lo; (void) hi; }
void  i81x_3d_flip(void *p) { (void) p; }
uint32_t mem_readl_phys(uint32_t addr) { uint32_t v; memcpy(&v, &ram[addr & ((mem_size << 10) - 1)], 4); return v; }
void timer_stop(pc_timer_t *timer) { timer_disable(timer); }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             dc; /* the 82810-DC100's display cache */
} card_t;

static const card_t cards[] = {
    { "810", &i810_gfx_device, 0 },
    { "810DC", &i810dc_gfx_device, 1 },
    { "815", &i815_gfx_device, 0 },
};

#define RAM_MB    24
#define GTT_BASE  0x00100000u /* the GTT in guest memory */
#define PIX_BASE  0x00400000u /* the pages the GTT maps, 12 MB of them */
#define PIX_PAGES 3072
#define STOLEN    0x01000000u /* the stolen VGA buffer, 1 MB */
#define STOLEN2   0x01200000u /* where it moves to, 512 KB */
#define CURSOR    0x01300000u
#define OVL_REGS  0x01310000u
#define APERTURE  0xe0000000u
#define MMIO      0xf0000000u

static const card_t *card;
static int           legacy;
static i81x_t       *m;     /* the card the helpers talk to */
static i81x_t       *main3; /* the card under test */
static i81x_t       *twin;  /* the same board on the old code (core runs only) */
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
use(i81x_t *c)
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

static void     out(uint16_t p, uint8_t v) { i81x_out(p, v, m); }
static uint8_t  in(uint16_t p) { return i81x_in(p, m); }
static void     crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t  crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void     gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static uint8_t  gdc_in(int i) { out(0x3ce, i); return in(0x3cf); }
static void     seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void     attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
static void     mmio(uint32_t r, uint32_t v) { wr(MMIO + r, v, 4); }
static uint32_t mmio_in(uint32_t r) { return rd(MMIO + r, 4); }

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
    if (m->pixconf & 0x8000)
        return pal_rgb[i][k];
    return t6[pal_rgb[i][k] & 63];
}

static uint32_t
pal(int i)
{
    return (uint32_t) ((pal_part(i, 0) << 16) | (pal_part(i, 1) << 8) | pal_part(i, 2));
}

/* GA page p's physical page: scrambled inside groups of 8. */
static uint32_t
page_phys(uint32_t p)
{
    return PIX_BASE + ((p ^ 5) << 12);
}

static void
pci_on(void)
{
    i81x_pci_write(0, 0x13, 1, APERTURE >> 24, m);
    i81x_pci_write(0, 0x17, 1, MMIO >> 24, m);
    i81x_pci_write(0, 0x16, 1, 0x00, m);
    i81x_pci_write(0, 0x04, 1, 0x03, m);
}

static void
setup_regs(void)
{
    pci_on();
    /* The GTT, then on. */
    mmio(0x02020, GTT_BASE | 1);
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

static i81x_t *
make_card(const card_t *d, int old)
{
    i81x_t *c;

    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    i81x_gmch_update(1, STOLEN, 0x100000, 0);
    use(c);
    setup_regs();
    return c;
}

static void
fill_mem(void)
{
    for (uint32_t i = PIX_BASE; i < (PIX_BASE + (PIX_PAGES << 12)); i++)
        ram[i] = (i * 2654435761u) >> 24;
    for (uint32_t i = STOLEN; i < (STOLEN2 + 0x80000); i++)
        ram[i] = (i * 2246822519u) >> 24;
    if (m->lm)
        for (uint32_t i = 0; i < I81X_LM_SIZE; i++)
            m->lm[i] = (i * 3266489917u) >> 24;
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
    memset(ram, 0, mem_size << 10);
    for (uint32_t p = 0; p < (I81X_GA_SIZE >> 12); p++) {
        const uint32_t pte = (p < PIX_PAGES) ? (page_phys(p) | 1) : 0;

        memcpy(&ram[GTT_BASE + (p << 2)], &pte, 4);
    }
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(d, 1);
    main3      = make_card(d, legacy);
    use(main3);
    fill_mem();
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
    if (getenv("I8_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d; new htotal %d dots %d div %d vtotal %d w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w, c->act_h);
}

/* ---- modes ------------------------------------------------------------- */

static int      mode_pitch; /* bytes a line */
static int      mode_bytes; /* bytes a pixel */
static uint32_t mode_flags; /* PIXCONF bits beyond the GUI mode and depth */

/* The start the next VSYNC takes, in bytes (CR0D/0C, CR40 bits 5:0, CR42; CR40 bit 7 asks for it). */
static void
start_at(uint32_t s)
{
    crtc(0x0d, (s >> 2) & 0xff);
    crtc(0x0c, (s >> 10) & 0xff);
    crtc(0x42, (s >> 24) & 0xff);
    crtc(0x40, ((s >> 18) & 0x3f) | 0x80);
}

/* A GUI mode of w x h at bpp as Intel's drivers program one: CR80 bit 0 (the extended CRTC),
   PIXCONF bit 0 and the depth; ht characters a line (0: w / 8 + 24), vt lines (0: h + 45). */
static void
mode_ht(int w, int h, int bpp, int vt, int ht0)
{
    const int hd    = w / 8;
    const int ht    = ht0 ? ht0 : (hd + 24);
    const int lines = vt ? vt : (h + 45);
    const int depth = (bpp == 8) ? 2 : (bpp == 15) ? 4 : (bpp == 16) ? 5 : (bpp == 24) ? 6 : 7;

    mode_bytes = (bpp + 7) / 8;
    mode_pitch = w * mode_bytes;
    crtc(0x80, 0x01);
    mmio(0x70008, 0x01 | (depth << 16) | mode_flags);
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

/* A byte of the graphics address space as the test laid it out: the GTT's scrambled pages, a
   fence's tiles (through the card's own translation, which the port leaves as it was) and the
   display cache. */
static uint32_t
ga_byte(uint32_t ga)
{
    uint32_t       run;
    const uint32_t t   = i81x_tile(m, ga & (I81X_GA_SIZE - 1), &run);
    const uint32_t pte = i81x_pte(m, t >> 12);

    if (!(pte & 1))
        return 0;
    if (((pte >> 1) & 3) == 1)
        return m->lm[(pte & (I81X_LM_SIZE - 0x1000)) | (t & 0xfff)];
    return ram[(pte & 0x3ffff000) | (t & 0xfff)];
}

/* The pixel memory gives at x, y for a picture at base. */
static uint32_t
expect(int x, int y, uint32_t base, int bpp)
{
    const uint32_t a  = base + (uint32_t) y * mode_pitch + (uint32_t) x * mode_bytes;
    const uint32_t b0 = ga_byte(a);
    const uint32_t b1 = ga_byte(a + 1);
    const uint32_t b2 = ga_byte(a + 2);
    const uint16_t v  = b0 | (b1 << 8);

    if (bpp == 8)
        return pal(b0);
    uint32_t        c;

    if (bpp >= 24)
        c = (b2 << 16) | (b1 << 8) | b0;
    else
        c = ((bpp == 15) ? t15[v] : t16[v]) & 0xffffff;
    /* PIXCONF bit 27, display gamma: each component (widened by its top
       bits) through the palette. */
    if (m->pixconf & 0x08000000) {
        int r = (c >> 16) & 0xff;
        int g = (c >> 8) & 0xff;
        int b = c & 0xff;

        if (bpp == 15) {
            r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
            r = (r << 3) | (r >> 2), g = (g << 3) | (g >> 2), b = (b << 3) | (b >> 2);
        } else if (bpp == 16) {
            r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
            r = (r << 3) | (r >> 2), g = (g << 2) | (g >> 4), b = (b << 3) | (b >> 2);
        }
        c = (uint32_t) ((pal_part(r, 0) << 16) | (pal_part(g, 1) << 8) | pal_part(b, 2));
    }
    return c;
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

/* Every pixel of row y against memory. */
static void
check_row(const char *what, int y, int w, uint32_t base, int bpp)
{
    int bad = 0;

    for (int x = 0; x < w; x++) {
        const uint32_t want = expect(x, y, base, bpp);
        const uint32_t got  = pixel(x, y);

        if ((got != want) && (bad++ < 3))
            CHECK(0, "%s: row %d pixel %d is %06X, memory gives %06X", what, y, x, got, want);
    }
    checks++;
}

/* VGA mode 13h: 320x200, 256 colours, chain 4 (CR80 off, PIXCONF 0). */
static void
mode13(void)
{
    static const uint8_t crt[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00,
                                     0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };

    mmio(0x70008, 0);
    crtc(0x80, 0x00);
    out(0x3c2, 0x63);
    seq(1, 0x01);
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    attr(0x10, 0x41);
    crtc(0x11, 0x00);
    for (int i = 0; i < 25; i++)
        crtc(i, crt[i]);
}

/* ---- tests ------------------------------------------------------------- */

/* The CRTC and graphics indexes keep all eight bits; the extended registers keep their bits. */
static void
test_regs(void)
{
    static const struct {
        uint8_t idx;
        uint8_t mask;
    } ext[] = { { 0x30, 0x0f }, { 0x31, 0x0f }, { 0x32, 0x0f }, { 0x33, 0x0f }, { 0x35, 0x01 }, { 0x39, 0x01 },
                { 0x40, 0xbf }, { 0x41, 0x0f }, { 0x42, 0xff }, { 0x70, 0xff }, { 0x82, 0xff } };

    for (unsigned i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
        crtc(ext[i].idx, 0xff);
        CHECK(crtc_in(ext[i].idx) == ext[i].mask, "CR%02X reads %02X, want %02X", ext[i].idx, crtc_in(ext[i].idx), ext[i].mask);
        crtc(ext[i].idx, 0x00);
    }
    crtc(0x80, 0xff);
    CHECK(crtc_in(0x80) == 0x03, "CR80 reads %02X", crtc_in(0x80));
    crtc(0x80, 0x00);
    crtc(0x50, 0x5a);
    CHECK(crtc_in(0x50) == 0x00, "CR50 (not there) reads %02X", crtc_in(0x50));
    out(0x3d4, 0x82);
    CHECK(in(0x3d4) == 0x82, "the CRTC index reads %02X", in(0x3d4));
    /* Mono: 3B4/3B5 with Misc bit 0 clear. */
    out(0x3c2, 0x22);
    out(0x3b4, 0x42);
    out(0x3b5, 0x77);
    CHECK(in(0x3b5) == 0x77, "CR42 at 3B5 reads %02X", in(0x3b5));
    out(0x3c2, 0x23);
    CHECK(crtc_in(0x42) == 0x77, "CR42 at 3D5 reads %02X", crtc_in(0x42));
    crtc(0x42, 0);

    out(0x3ce, 0x14);
    CHECK(in(0x3ce) == 0x14, "the GR index reads %02X", in(0x3ce));
    gdc(0x14, 0xa5);
    CHECK(gdc_in(0x14) == 0xa5, "GR14 reads %02X", gdc_in(0x14));
    gdc(0x12, 0xa5);
    CHECK(gdc_in(0x12) == 0x00, "GR12 reads %02X", gdc_in(0x12));
    gdc(0x10, 0xff);
    CHECK(gdc_in(0x10) == 0x1f, "GR10 reads %02X", gdc_in(0x10));
    gdc(0x10, 0x00);
    gdc(0x11, 0x5a);
    CHECK(gdc_in(0x11) == 0x5a, "GR11 reads %02X", gdc_in(0x11));
    gdc(0x11, 0x00);
    CHECK(gdc_in(0x05) == 0x40, "GR05 reads %02X", gdc_in(0x05));

    /* CR80 bit 1: attribute data at 3C1h. */
    crtc(0x80, 0x02);
    in(0x3da);
    out(0x3c0, 0x05);
    out(0x3c1, 0x2a);
    out(0x3c0, 0x20);
    in(0x3da);
    out(0x3c0, 0x05);
    CHECK(in(0x3c1) == 0x2a, "AR05 written at 3C1 reads %02X", in(0x3c1));
    out(0x3c0, 0x05);
    out(0x3c0, 0x20);
    if (!legacy) {
        /* With it 3C0h is always the index (no flip-flop): two index writes, then the data. */
        out(0x3c0, 0x06);
        out(0x3c0, 0x05);
        out(0x3c1, 0x2b);
        out(0x3c0, 0x05);
        CHECK(in(0x3c1) == 0x2b, "CR80 bit 1: AR05 after two index writes reads %02X", in(0x3c1));
        out(0x3c0, 0x06);
        CHECK(in(0x3c1) == 0x06, "CR80 bit 1: AR06 reads %02X", in(0x3c1));
        out(0x3c0, 0x20);
        /* Clear: a strict VGA, 3C1h read only (the old code writes it). */
        crtc(0x80, 0x00);
        in(0x3da);
        out(0x3c0, 0x05);
        out(0x3c1, 0x3c);
        in(0x3da);
        out(0x3c0, 0x05);
        CHECK(in(0x3c1) == 0x2b, "CR80 bit 1 clear: 3C1h wrote AR05 (%02X)", in(0x3c1));
        out(0x3c0, 0x20);
        in(0x3da);
    }
    crtc(0x80, 0x00);
    attr(5, 5);

    /* PIXCONF bit 8: the 8 extended palette locations at 3C8/3C9. */
    mmio(0x70008, 0x100);
    out(0x3c8, 5);
    out(0x3c9, 0x11);
    out(0x3c9, 0x22);
    out(0x3c9, 0x33);
    out(0x3c8, 5);
    CHECK((in(0x3c9) == 0x11) && (in(0x3c9) == 0x22) && (in(0x3c9) == 0x33), "extended palette 5 does not read back");
    CHECK(m->ext_pal[5][1] == 0x22, "extended palette 5 green %02X", m->ext_pal[5][1]);
    mmio(0x70008, 0);
    out(0x3c7, 5);
    CHECK(in(0x3c9) == pal_rgb[5][0], "palette 5 red reads %02X with PIXCONF bit 8 clear", in(0x3c9));
    mmio(0x70008, 0x12345);
    CHECK(mmio_in(0x70008) == 0x12345, "PIXCONF reads %08X", mmio_in(0x70008));
    mmio(0x70008, 0);

    /* CR22 the latch of GR04's plane, CR24 the attribute flip-flop. */
    seq(4, 0x06);
    gdc(5, 0x00);
    gdc(6, 0x05);
    ram[STOLEN + 0x40] = 0x11;
    ram[STOLEN + 0x41] = 0x22;
    ram[STOLEN + 0x42] = 0x33;
    ram[STOLEN + 0x43] = 0x44;
    (void) rd(0xa0010, 1);
    gdc(4, 2);
    CHECK(crtc_in(0x22) == 0x33, "CR22 (plane 2's latch) reads %02X", crtc_in(0x22));
    gdc(4, 0);
    in(0x3da);
    CHECK(crtc_in(0x24) == 0x00, "CR24 reads %02X after 3DA", crtc_in(0x24));
    out(0x3c0, 0x20);
    CHECK(crtc_in(0x24) == 0x80, "CR24 reads %02X after an index", crtc_in(0x24));
    in(0x3da);
    seq(4, 0x0e);
    gdc(5, 0x40);
}

/* The A0000h window: GR10 bit 0 pages it by GR11 (64 KB) through the stolen block, bit 2 chain 4
   by itself; GR10 = 17h with DRT bit 0 opens the display cache (82810-DC100; FFh elsewhere). */
static void
test_banks(void)
{
    gdc(6, 0x05);
    seq(4, 0x0e);
    gdc(0x10, 0x05);
    for (int pg = 0; pg < 16; pg++) {
        gdc(0x11, pg);
        wr(0xa0000 + 0x123 + pg, 0xc0 + pg, 1);
    }
    for (int pg = 0; pg < 16; pg++)
        CHECK(ram[STOLEN + (pg << 16) + 0x123 + pg] == (uint8_t) (0xc0 + pg), "page %d: the byte went elsewhere", pg);
    gdc(0x11, 3);
    CHECK(rd(0xa0000 + 0x126, 1) == 0xc3, "page 3 reads %02X", rd(0xa0000 + 0x126, 1));
    /* Page 16 of a 1 MB block wraps to 0. */
    gdc(0x11, 16);
    CHECK(rd(0xa0000 + 0x123, 1) == 0xc0, "page 16 reads %02X (the wrap)", rd(0xa0000 + 0x123, 1));
    gdc(0x10, 0x00);
    gdc(0x11, 0x00);

    /* GR10 bit 2 alone: chain 4 with SR04 bit 3 clear (packed). */
    seq(4, 0x06);
    gdc(5, 0x00);
    gdc(0x10, 0x04);
    wr(0xa0000 + 0x2001, 0x5e, 1);
    CHECK(ram[STOLEN + 0x2001] == 0x5e, "GR10 bit 2: byte 2001h not packed (%02X)", ram[STOLEN + 0x2001]);
    gdc(0x10, 0x00);
    wr(0xa0000 + 0x3000, 0x6f, 1);
    CHECK(ram[STOLEN + 0x3000] != 0x6f, "GR10 bit 2 clear: still packed");
    seq(4, 0x0e);
    gdc(5, 0x40);

    /* The registers' window (GR10 = 09h, GR11 the 64 KB page), as Intel's Windows 95 retail driver uses it. */
    {
        const uint32_t keep = mmio_in(0x70080);

        gdc(0x11, 0x07);
        gdc(0x10, 0x09);
        wr(0xa0080, 0x00001010, 4);
        CHECK(rd(0xa0080, 4) == 0x1010, "the registers' window reads %08X", rd(0xa0080, 4));
        CHECK(mmio_in(0x70080) == 0x1010, "register 70080h is %08X after a write through A0000h", mmio_in(0x70080));
        wr(0xa0014, 0x44332211, 4);
        wr(0xa0018, 0x88776655, 4);
        CHECK(rd(0xa0015, 4) == 0x55443322, "a doubleword at 70015h reads %08X", rd(0xa0015, 4));
        wr(0xa0015, 0xddccbbaa, 4);
        CHECK((mmio_in(0x70014) == 0xccbbaa11) && (mmio_in(0x70018) == 0x887766dd),
              "a doubleword written at 70015h gives %08X %08X", mmio_in(0x70014), mmio_in(0x70018));
        gdc(0x11, 0x00);
        CHECK(rd(0xa2020, 4) == (GTT_BASE | 1), "page 0 reads PGTBL_CTL as %08X", rd(0xa2020, 4));
        gdc(0x10, 0x00);
        mmio(0x70080, keep);
        wr(0xa0010, 0x3b, 1);
        CHECK(ram[STOLEN + 0x10] == 0x3b, "the window back from the registers: %02X", ram[STOLEN + 0x10]);
    }

    /* The display cache's window. */
    mmio(0x03000, 0x01);
    gdc(0x11, 0x02);
    gdc(0x10, 0x17);
    wr(0xa0000 + 0x10, 0x9d, 1);
    if (m->lm) {
        CHECK(m->lm[0x20010] == 0x9d, "the display cache's byte 20010h is %02X", m->lm[0x20010]);
        CHECK(rd(0xa0010, 1) == 0x9d, "the display cache reads %02X", rd(0xa0010, 1));
    } else
        CHECK(rd(0xa0010, 1) == 0xff, "no display cache: reads %02X", rd(0xa0010, 1));
    CHECK(ram[STOLEN + 0x20010] != 0x9d, "the cache's write reached the VGA buffer");
    gdc(0x10, 0x00);
    gdc(0x11, 0x00);
    mmio(0x03000, 0x00);
    wr(0xa0010, 0x8c, 1);
    CHECK(ram[STOLEN + 0x10] == 0x8c, "the window back on the VGA buffer: %02X", ram[STOLEN + 0x10]);
}

/* The aperture reaches the graphics space through the GTT. */
static void
test_aperture(void)
{
    wr(APERTURE + 0x12344, 0xdeadbeef, 4);
    CHECK(memcmp(&ram[page_phys(0x12) + 0x344], "\xef\xbe\xad\xde", 4) == 0, "an aperture write missed GA page 12h");
    CHECK(rd(APERTURE + 0x12344, 4) == 0xdeadbeef, "the aperture reads %08X", rd(APERTURE + 0x12344, 4));

    /* An entry written straight into the table in memory, not through the alias at MMIO 10000h: Intel's
       Windows 95 driver maps its pointer's page so. */
    {
        uint32_t *const pte  = (uint32_t *) &ram[GTT_BASE + (0x3fff << 2)];
        const uint32_t  keep = *pte;

        *pte = CURSOR | 1;
        wr(APERTURE + 0x3fff010, 0x12345678, 4);
        CHECK(memcmp(&ram[CURSOR + 0x10], "\x78\x56\x34\x12", 4) == 0, "a write missed the page mapped in memory");
        CHECK(rd(MMIO + 0x1fffc, 4) == (CURSOR | 1), "the alias reads %08X", rd(MMIO + 0x1fffc, 4));
        *pte = keep;
    }
    fill_mem();
}

/* The BLT engine: 24 bpp colour patterns and transparent solid patterns. */
#define BLT_AT   0x100000u
#define BLT_PATT 0x0f0000u
#define BLT_ROW  1024

static void
blt_clear(void)
{
    for (int i = 0; i < (12 * BLT_ROW); i++)
        i81x_ga_writeb(m, BLT_AT + i, 0x5a);
}

static int
blt_diff(const uint8_t *want)
{
    int bad = 0;

    for (int i = 0; i < (12 * BLT_ROW); i++)
        bad += i81x_ga_readb(m, BLT_AT + i) != want[i];
    return bad;
}

static void
test_blt(void)
{
    static uint8_t want[12 * BLT_ROW];

    static const uint8_t mono[8] = { 0x81, 0x42, 0x24, 0x18, 0xf0, 0x0f, 0xcc, 0x01 };

    /* A 24 bpp colour pattern has rows of 24 bytes, as Intel's drivers write
       them. PAT_BLT, then SCANLINE_BLTs. */
    for (int i = 0; i < 256; i++)
        i81x_ga_writeb(m, BLT_PATT + i, (i < 192) ? i : 0xee);
    memset(want, 0x5a, sizeof(want));
    for (int y = 0; y < 12; y++) {
        const uint32_t da = BLT_AT + y * BLT_ROW;

        for (int i = 0; i < 60; i++)
            want[y * BLT_ROW + i] = (uint8_t) (((y + 3) & 7) * 24 + (((da / 3 + i / 3) & 7) * 3) + (i % 3));
    }
    blt_clear();
    i81x_2d(m, (uint32_t[]) { 0x50400003u | (3u << 5), 0x06f00000u | BLT_ROW, (12u << 16) | 60, BLT_AT, BLT_PATT }, 5);
    CHECK(blt_diff(want) == 0, "PAT_BLT, a 24 bpp pattern: %d bytes wrong", blt_diff(want));
    blt_clear();
    i81x_2d(m, (uint32_t[]) { 0x40000006u, 0x06f00000u | BLT_ROW, 0, 0x3ffffff, 0x0fff0000u, 0, 0, BLT_PATT }, 8);
    for (int y = 0; y < 12; y++)
        i81x_2d(m, (uint32_t[]) { 0x48400001u | (((uint32_t) (y + 3) & 7) << 5), 19u << 16, BLT_AT + y * BLT_ROW }, 3);
    CHECK(blt_diff(want) == 0, "SCANLINE_BLT, a 24 bpp pattern: %d bytes wrong", blt_diff(want));

    /* A solid mono pattern is all 0s: the background colour, or nothing
       written with the pattern's transparency on. */
    for (int bpp = 1; bpp <= 3; bpp++) {
        for (int trans = 0; trans < 2; trans++) {
            const uint32_t ctl = 0x84f00000u | (trans ? 0x10000000u : 0) | ((uint32_t) (bpp - 1) << 24) | BLT_ROW;

            memset(want, 0x5a, sizeof(want));
            for (int y = 0; (y < 4) && !trans; y++) {
                for (int i = 0; i < (10 * bpp); i++)
                    want[y * BLT_ROW + i] = (uint8_t) (0x00312213 >> ((i % bpp) * 8));
            }
            blt_clear();
            i81x_2d(m, (uint32_t[]) { 0x44000007u, ctl, 0, 0x3ffffff, 0x0fff0000u, 0x00312213, 0x00c3b2a1, 0xffffffff, 0xffffffff }, 9);
            for (int y = 0; y < 4; y++)
                i81x_2d(m, (uint32_t[]) { 0x48400001u, 9u << 16, BLT_AT + y * BLT_ROW }, 3);
            CHECK(blt_diff(want) == 0, "%d bpp, a solid SCANLINE_BLT, transparency %d: %d bytes wrong", bpp * 8, trans, blt_diff(want));
            blt_clear();
            i81x_2d(m, (uint32_t[]) { 0x51c00009u, ctl, (4u << 16) | (uint32_t) (10 * bpp), BLT_AT, BLT_ROW, BLT_PATT, 0, 0x00312213,
                                      0x00c3b2a1, 0xffffffff, 0xffffffff }, 11);
            CHECK(blt_diff(want) == 0, "%d bpp, a solid FULL_MONO_PATTERN_BLT, transparency %d: %d bytes wrong", bpp * 8, trans,
                  blt_diff(want));
        }
    }

    /* A fill whose control has bit 26 clear takes its depth from BLTCNTL
       (7000Ch bits 5:4), as the clears of OpenGL in Intel's NT 4 driver;
       with it set, from bits 25:24. */
    for (int bpp = 1; bpp <= 3; bpp++) {
        for (int own = 0; own < 2; own++) {
            const uint32_t ctl = 0x80f00000u | (own ? (0x04000000u | ((uint32_t) (bpp - 1) << 24)) : 0) | BLT_ROW;

            i81x_mmio_writel(0x7000c, (uint32_t) (own ? (3 - bpp) : (bpp - 1)) << 4, m);
            memset(want, 0x5a, sizeof(want));
            for (int y = 0; y < 4; y++) {
                for (int i = 0; i < (10 * bpp); i++)
                    want[y * BLT_ROW + i] = (uint8_t) (0x007134c9 >> ((i % bpp) * 8));
            }
            blt_clear();
            i81x_2d(m, (uint32_t[]) { 0x50000003u, ctl, (4u << 16) | (uint32_t) (10 * bpp), BLT_AT, 0x007134c9 }, 5);
            CHECK(blt_diff(want) == 0, "%d bpp, COLOR_BLT with the depth of %s: %d bytes wrong", bpp * 8,
                  own ? "its control" : "BLTCNTL", blt_diff(want));
        }
    }
    i81x_mmio_writel(0x7000c, 0x31, m);
    CHECK(i81x_mmio_readl(0x7000c, m) == 0x30, "BLTCNTL reads %08X", i81x_mmio_readl(0x7000c, m));
    i81x_mmio_writel(0x7000c, 0, m);

    /* SETUP_MONO_PATTERN_SL_BLT is 9 DWords, the pattern right after the
       foreground colour; a SCANLINE_BLT then has its row in bits 7:5. */
    for (int bpp = 1; bpp <= 3; bpp++) {
        for (int trans = 0; trans < 2; trans++) {
            const uint32_t ctl = 0x04f00000u | (trans ? 0x10000000u : 0) | ((uint32_t) (bpp - 1) << 24) | BLT_ROW;

            memset(want, 0x5a, sizeof(want));
            blt_clear();
            i81x_2d(m, (uint32_t[]) { 0x44000007u, ctl, 0, 0x3ffffff, 0x0fff0000u, 0x00312213, 0x00c3b2a1, 0x18244281, 0x01cc0ff0 }, 9);
            for (int y = 0; y < 12; y++) {
                const int      pr = (y + 3) & 7;
                const uint32_t la = BLT_AT + y * BLT_ROW;

                i81x_2d(m, (uint32_t[]) { 0x48400001u | ((uint32_t) pr << 5), 19u << 16, la }, 3);
                for (int i = 0; i < (20 * bpp); i++) {
                    const int on = (mono[pr] >> (7 - ((la / bpp + i / bpp) & 7))) & 1;

                    if (on || !trans)
                        want[y * BLT_ROW + i] = (uint8_t) ((on ? 0x00c3b2a1 : 0x00312213) >> ((i % bpp) * 8));
                }
            }
            CHECK(blt_diff(want) == 0, "%d bpp, SCANLINE_BLT, a mono pattern, transparency %d: %d bytes wrong", bpp * 8, trans, blt_diff(want));
        }
    }

    /* A negative destination pitch draws bottom to top and takes the pattern's rows backwards (PRM 12.3). */
    for (int i = 0; i < 64; i++)
        i81x_ga_writeb(m, BLT_PATT + i, i);
    memset(want, 0x5a, sizeof(want));
    for (int y = 0; y < 12; y++)
        for (int i = 0; i < 20; i++)
            want[(11 - y) * BLT_ROW + i] = (uint8_t) (((5 - y) & 7) * 8 + ((BLT_AT + (11 - y) * BLT_ROW + i) & 7));
    blt_clear();
    i81x_2d(m, (uint32_t[]) { 0x50400003u | (5u << 5), 0x00f00000u | ((uint32_t) -BLT_ROW & 0xffff), (12u << 16) | 20,
                              BLT_AT + 11 * BLT_ROW, BLT_PATT }, 5);
    CHECK(blt_diff(want) == 0, "PAT_BLT, a negative pitch: %d bytes wrong", blt_diff(want));
    fill_mem();
}

/* Every instruction with an 8x8 pattern, at 8, 16 and 24 bpp, from each of the pattern's rows. The row in the header is the one of the
   first line written; the rows then follow the destination: forwards with a positive pitch, backwards with a negative one, which the
   four instructions with a source and a pattern allow (PRM 12.2.8, 12.2.9, 12.3). */
#define BLT_SRC 0x0e0000u

static void
test_blt_pattern_rows(void)
{
    enum { ROWS = 12, X0 = 3, W = 20 };
    static uint8_t       want[ROWS * BLT_ROW];
    static const uint8_t ops[]   = { 0x41, 0x42, 0x45, 0x46, 0x47, 0x48 };
    static const uint8_t mono[8] = { 0x81, 0x42, 0x2c, 0x18, 0xf0, 0x0f, 0xcd, 0x01 };
    const uint32_t       m0      = mono[0] | (mono[1] << 8) | (mono[2] << 16) | ((uint32_t) mono[3] << 24);
    const uint32_t       m1      = mono[4] | (mono[5] << 8) | (mono[6] << 16) | ((uint32_t) mono[7] << 24);
    const uint32_t       pbg = 0x00312213, pfg = 0x00c3b2a1, sbg = 0x00172639, sfg = 0x00e4d58b;

    for (int i = 0; i < 256; i++)
        i81x_ga_writeb(m, BLT_PATT + i, (uint8_t) (i * 7 + (i >> 3)));
    for (int i = 0; i < (ROWS * BLT_ROW); i++)
        i81x_ga_writeb(m, BLT_SRC + i, (uint8_t) (i * 13 + (i >> 5)));

    for (int k = 0; k < (int) sizeof(ops); k++) {
        const int op       = ops[k];
        const int src      = (op == 0x45 || op == 0x47) ? 1 : ((op == 0x46 || op == 0x48) ? 2 : 0);
        const int mono_pat = (op == 0x42 || op == 0x47 || op == 0x48);

        for (int bpp = 1; bpp <= 3; bpp++) {
            /* The variants: bit 0 a negative pitch, bit 1 right to left, bit 2 a transparent mono pattern. */
            for (int v = 0; v < 8; v++) {
                const int up    = v & 1;
                const int left  = !!(v & 2);
                const int trans = !!(v & 4);
                int       bad   = 0;

                if ((up && !src) || (left && (src != 1)) || (trans && !mono_pat))
                    continue;
                for (int row = 0; row < 8; row++) {
                    const int      first = up ? (ROWS - 1) : 0;
                    const uint32_t pitch = (uint32_t) (up ? -BLT_ROW : BLT_ROW) & 0xffff;
                    const uint32_t ctl   = 0x04000000u | ((uint32_t) (bpp - 1) << 24) | ((src ? 0x96u : 0x5au) << 16) | pitch |
                        (left ? 0x40000000u : 0) | (trans ? 0x10000000u : 0);
                    const uint32_t off   = (uint32_t) (first * BLT_ROW + (left ? ((X0 + W) * bpp - 1) : (X0 * bpp)));
                    uint32_t       c[12] = { 0, ctl, (ROWS << 16) | (W * bpp), BLT_AT + off };
                    int            n     = 4;

                    if (src) {
                        c[n++] = pitch;
                        c[n++] = BLT_SRC + ((src == 1) ? off : 0);
                        c[n++] = (src == 1) ? 0 : sbg;
                        if (src == 2)
                            c[n++] = sfg;
                    }
                    if (mono_pat) {
                        c[n++] = pbg;
                        c[n++] = pfg;
                        c[n++] = m0;
                        c[n++] = m1;
                    } else
                        c[n++] = BLT_PATT;
                    c[0] = 0x40000000u | ((uint32_t) op << 22) | ((uint32_t) row << 5) | (uint32_t) (n - 2);

                    memset(want, 0x5a, sizeof(want));
                    for (int y = 0; y < ROWS; y++) { /* the lines as they lie on the screen */
                        const int pr   = (row + y - first) & 7;
                        const int line = up ? (first - y) : y;

                        for (int x = X0; x < (X0 + W); x++) {
                            const int      at  = y * BLT_ROW + x * bpp;
                            const int      px  = (int) (((BLT_AT + (uint32_t) at) / bpp) & 7);
                            const int      on  = (mono[pr] >> (7 - px)) & 1;
                            const int      bit = x - X0;
                            const uint32_t s   = ((i81x_ga_readb(m, BLT_SRC + line * 4 + (bit >> 3)) >> (7 - (bit & 7))) & 1) ? sfg : sbg;

                            if (mono_pat && trans && !on)
                                continue;
                            for (int i = 0; i < bpp; i++) {
                                uint8_t b = mono_pat ? (uint8_t) ((on ? pfg : pbg) >> (i * 8)) :
                                                       i81x_ga_readb(m, BLT_PATT + (pr * 8 + px) * bpp + i);

                                if (src == 1)
                                    b ^= i81x_ga_readb(m, BLT_SRC + at + i);
                                else if (src == 2)
                                    b ^= (uint8_t) (s >> (i * 8));
                                want[at + i] = b ^ 0x5a;
                            }
                        }
                    }
                    blt_clear();
                    i81x_2d(m, c, n);
                    bad += blt_diff(want);
                }
                CHECK(bad == 0, "instruction %02X, %d bpp, pitch %s, %s%s: %d bytes wrong over the 8 first rows", op, bpp * 8,
                      up ? "negative" : "positive", left ? "right to left" : "left to right", trans ? ", transparent" : "", bad);
            }
        }
    }
    fill_mem();
}

/* VGA mode 13h from the stolen block; the block moves (GMS) and the picture follows. */
static void
test_vga(void)
{
    const vgacore_t *c = (const vgacore_t *) sv->vgacore;
    int              bad = 0;

    BOTH(mode13());
    run_frames(2);
    compare_old("13h");
    for (int y = 0; y < c->act_h; y += 37)
        for (int x = 0; x < c->act_w; x += 7) {
            const int sx = x * 320 / c->act_w;
            const int sy = y * 200 / c->act_h;

            if ((pixel(x, y) != pal(ram[STOLEN + sy * 320 + sx])) && (bad++ < 3))
                CHECK(0, "13h: pixel %d,%d is %06X, the stolen block gives %06X", x, y, pixel(x, y), pal(ram[STOLEN + sy * 320 + sx]));
        }
    checks++;

    /* GMS: 512 KB somewhere else. */
    i81x_gmch_update(1, STOLEN2, 0x80000, 0);
    run_frames(2);
    bad = 0;
    for (int y = 0; y < c->act_h; y += 37)
        for (int x = 0; x < c->act_w; x += 7) {
            const int sx = x * 320 / c->act_w;
            const int sy = y * 200 / c->act_h;

            if ((pixel(x, y) != pal(ram[STOLEN2 + sy * 320 + sx])) && (bad++ < 3))
                CHECK(0, "13h moved: pixel %d,%d is %06X, the new block gives %06X", x, y, pixel(x, y), pal(ram[STOLEN2 + sy * 320 + sx]));
        }
    checks++;
    wr(0xa0000 + 0x5, 0x77, 1);
    CHECK(ram[STOLEN2 + 0x5] == 0x77, "a CPU write after the move went to %02X", ram[STOLEN2 + 0x5]);
    CHECK(sv->vram_max == 0x80000, "vram_max %X after the move", sv->vram_max);
    gdc(0x10, 0x05);
    gdc(0x11, 0x08);
    wr(0xa0000 + 0x6, 0x78, 1);
    CHECK(ram[STOLEN2 + 0x6] == 0x78, "page 8 of 512 KB did not wrap to 0 (%02X)", ram[STOLEN2 + 0x6]);
    gdc(0x10, 0x00);
    gdc(0x11, 0x00);
    i81x_gmch_update(1, STOLEN, 0x100000, 0);
    fill_mem();
}

/* The GUI mode at every depth, from the GTT's scattered pages. */
static void
test_depths(void)
{
    static const int depths[] = { 8, 15, 16, 24, 32 };
    char             what[64];

    for (unsigned i = 0; i < sizeof(depths) / sizeof(depths[0]); i++) {
        const int bpp = depths[i];

        BOTH(mode(640, 480, bpp, 0));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        sprintf(what, "640x480x%d", bpp);
        compare_old(what);
        check_picture(what, 640, 480, 0, bpp);
        check_row(what, 333, 640, 0, bpp);
    }
    BOTH(mode(1024, 768, 16, 0));
    run_frames(2);
    compare_old("1024x768x16");
    check_picture("1024x768x16", 1024, 768, 0, 16);
    check_row("1024x768x16", 767, 1024, 0, 16);

    /* PIXCONF bit 15: the 8-bit DAC. */
    mode_flags = 0x8000;
    BOTH(mode(800, 600, 8, 0));
    load_pal(1);
    run_frames(2);
    compare_old("800x600x8, 8-bit DAC");
    check_picture("800x600x8, 8-bit DAC", 800, 600, 0, 8);
    mode_flags = 0;
    BOTH(mode(800, 600, 8, 0));
    run_frames(1);
    check_picture("800x600x8, 6-bit DAC", 800, 600, 0, 8);
    load_pal(0);
    run_frames(1);
    check_picture("800x600x8, another palette", 800, 600, 0, 8);

    /* PIXCONF bit 27: display gamma, 15/16/24/32 bpp through the palette
       (the old code has none: no comparison). */
    mode_flags = 0x08000000;
    for (unsigned i = 1; i < sizeof(depths) / sizeof(depths[0]); i++) {
        const int bpp = depths[i];

        BOTH(mode(640, 480, bpp, 0));
        load_pal(0);
        run_frames(2);
        sprintf(what, "640x480x%d, display gamma", bpp);
        check_picture(what, 640, 480, 0, bpp);
        check_row(what, 101, 640, 0, bpp);
    }
    mode_flags = 0x08008000; /* and the 8-bit DAC */
    BOTH(mode(640, 480, 16, 0));
    load_pal(0);
    run_frames(2);
    check_picture("640x480x16, display gamma, 8-bit DAC", 640, 480, 0, 16);
    mode_flags = 0;
    BOTH(mode(800, 600, 8, 0));
    load_pal(0);
    run_frames(1);

    /* A depth without the GUI mode (PIXCONF bit 0 clear), as the video BIOS's banked modes: the VGA buffer, CR13
       in 16 bytes. */
    for (unsigned i = 0; i < 3; i++) {
        const int bpp   = depths[i];
        const int bytes = (bpp + 7) >> 3;
        int       bad   = 0;

        BOTH(mode(640, 480, bpp, 0));
        BOTH(mmio(0x70008, (mmio_in(0x70008) & ~1u) | 2));
        BOTH(crtc(0x13, 40 * bytes));
        load_pal(0);
        run_frames(2);
        sprintf(what, "640x480x%d in the VGA buffer", bpp);
        compare_old(what);
        for (int y = 0; y < 480; y += 53)
            for (int x = 0; x < 640; x += 3) {
                const uint8_t *q    = &ram[STOLEN + (uint32_t) (y * 640 + x) * bytes];
                const uint16_t v    = q[0] | (q[bytes - 1] << 8);
                const uint32_t want = (bpp == 8) ? pal(q[0]) : (((bpp == 15) ? t15[v] : t16[v]) & 0xffffff);

                bad += pixel(x, y) != want;
            }
        CHECK(!bad, "%s: %d pixels wrong", what, bad);

        /* The start counts 8 bytes too: line 16. */
        BOTH(crtc(0x0c, (80 * bytes * 16) >> 8));
        BOTH(crtc(0x0d, (80 * bytes * 16) & 0xff));
        BOTH(crtc(0x40, 0x80));
        run_frames(2);
        strcat(what, ", from line 16");
        compare_old(what);
        for (int x = bad = 0; x < 640; x++) {
            const uint8_t *q    = &ram[STOLEN + (uint32_t) (16 * 640 + x) * bytes];
            const uint16_t v    = q[0] | (q[bytes - 1] << 8);
            const uint32_t want = (bpp == 8) ? pal(q[0]) : (((bpp == 15) ? t15[v] : t16[v]) & 0xffffff);

            bad += pixel(x, 0) != want;
        }
        CHECK(!bad, "%s: %d pixels wrong", what, bad);
        BOTH(crtc(0x0c, 0));
        BOTH(crtc(0x0d, 0));
        BOTH(crtc(0x40, 0x80));
        run_frames(1);
    }
    BOTH(mode(800, 600, 8, 0));
    load_pal(0);
    run_frames(1);

    /* Memory written behind the core's back (the engines, the aperture: guest RAM) shows on the next frame. */
    for (int k = 0; k < 4096; k++)
        ram[page_phys(0) + k] ^= 0xff;
    run_frames(1);
    check_row("800x600x8 after the memory changed", 0, 800, 0, 8);
    for (int k = 0; k < 4096; k++)
        ram[page_phys(0) + k] ^= 0xff;

    /* An entry not valid: black (the old code's zeros). */
    {
        uint32_t keep = m->gtt[1];

        mmio(0x10000 + 4, 0);
        run_frames(1);
        CHECK(pixel(4096 - 800 * 5, 5) == pal(0), "an invalid GTT page shows %06X", pixel(4096 - 800 * 5, 5));
        mmio(0x10000 + 4, keep);
    }

    /* A fence: X-major tiles over the frame (128-byte by 16-line tiles, pitch 1024). */
    BOTH(mode(512, 384, 16, 0));
    BOTH(mmio(0x02000, 0x00000000 | (3 << 4) | (2 << 8) | 1)); /* start 0, pitch 128 << 3 = 1024, 2 MB, valid */
    run_frames(2);
    check_picture("512x384x16 tiled (X)", 512, 384, 0, 16);
    check_row("512x384x16 tiled (X)", 21, 512, 0, 16);
    BOTH(mmio(0x02000, 0x00001000 | (3 << 4) | (2 << 8) | 1)); /* Y-major */
    run_frames(2);
    check_picture("512x384x16 tiled (Y)", 512, 384, 0, 16);
    check_row("512x384x16 tiled (Y)", 21, 512, 0, 16);
    BOTH(mmio(0x02000, 0));

    /* The display cache (GTT type 01): page 2 of the frame from the cache's page 5. */
    if (m->lm) {
        const uint32_t keep = m->gtt[2];

        mmio(0x03000, 0x01);
        mmio(0x10000 + 8, (5 << 12) | 0x03);
        BOTH(mode(640, 480, 8, 0));
        run_frames(2);
        check_row("640x480x8, a page in the display cache", 13, 640, 0, 8);
        check_row("640x480x8, a page in the display cache", 12, 640, 0, 8);
        CHECK(pixel(8192 - 640 * 12 + 3, 12) == pal(m->lm[(5 << 12) + 3]), "the cache's byte 3 of page 5 not shown");
        mmio(0x10000 + 8, keep);
        mmio(0x03000, 0x00);
    }
}

/* A register written as the Biostar M6TSL's video BIOS does it: read and changed through A0000h (GR06 = 05h, GR11
   the page, GR10 = 09h), then GR06, GR10 and GR11 put back. */
static void
bios_reg(uint32_t r, uint32_t v, uint32_t mask)
{
    const uint8_t  gr6  = gdc_in(0x06);
    const uint8_t  gr10 = gdc_in(0x10);
    const uint8_t  gr11 = gdc_in(0x11);
    const uint32_t a    = 0xa0000 | (r & 0xffff);

    gdc(0x06, 0x05);
    gdc(0x11, r >> 16);
    gdc(0x10, 0x09);
    wr(a, (rd(a, 4) & ~mask) | v, 4);
    gdc(0x06, gr6);
    gdc(0x10, gr10);
    gdc(0x11, gr11);
}

/* VESA mode 103h (800x600, 256 colours) as that BIOS leaves it: a VGA 16-colour mode by GR05 and AR10, the depth
   in PIXCONF 19:16 alone, 50 x 16 bytes a line, GR10 = 05h and GR11 the 64 KB bank the program draws through.
   Tiny Core Linux's X server showed stripes here while the A0000h window did not reach the registers. */
static void
test_bios_103(void)
{
    char what[80];
    int  bad = 0;

    BOTH(mode(800, 600, 8, 0));
    BOTH(mmio(0x70008, 0));
    BOTH(gdc(0x05, 0x00));
    BOTH(attr(0x10, 0x01));
    BOTH(crtc(0x13, 50));
    BOTH(gdc(0x10, 0x05));
    BOTH(bios_reg(0x70008, 0x00020000, 0x000f0000));
    CHECK(mmio_in(0x70008) == 0x00020000, "PIXCONF is %08X", mmio_in(0x70008));
    CHECK(gdc_in(0x10) == 0x05, "GR10 is %02X", gdc_in(0x10));
    load_pal(0);
    for (uint32_t i = 0; i < (800 * 600); i++) {
        if (!(i & 0xffff))
            BOTH(gdc(0x11, i >> 16));
        wr(0xa0000 + (i & 0xffff), (uint8_t) ((i % 800) + (i / 800) * 7), 1);
    }
    run_frames(2);
    strcpy(what, "VESA mode 103h as the BIOS sets it");
    compare_old(what);
    for (int y = 0; y < 600; y++)
        for (int x = 0; x < 800; x++)
            bad += pixel(x, y) != pal((uint8_t) (x + y * 7));
    CHECK(!bad, "%s: %d pixels wrong", what, bad);
    BOTH(gdc(0x10, 0x00));
    BOTH(gdc(0x11, 0x00));
    BOTH(gdc(0x05, 0x40));
    BOTH(attr(0x10, 0x41));
    BOTH(mode(800, 600, 8, 0));
    run_frames(1);
}

/* The start and the timing. */
static void
test_timing(void)
{
    const vgacore_t *c = (const vgacore_t *) sv->vgacore;

    /* The start is taken at VSYNC only (CR40 bit 7), and kept through a recalc. */
    BOTH(mode(640, 480, 16, 0));
    run_frames(2);
    BOTH(start_at(0x100000));
    check_picture("start before VSYNC", 640, 480, 0, 16);
    run_frames(1);
    check_picture("start 100000h", 640, 480, 0x100000, 16);
    CHECK(!(crtc_in(0x40) & 0x80), "CR40 bit 7 still set after the VSYNC");
    CHECK(vblank_lo == 0x100000, "the 3D engine was told the frame starts at %X", vblank_lo);
    CHECK(vblank_hi == (0x100000 + 640 * 2 * 480), "the 3D engine was told the frame ends at %X", vblank_hi);
    BOTH(crtc(0x13, 0xa0));
    BOTH(crtc(0x13, (640 * 2) >> 3));
    run_frames(1);
    check_picture("start kept through a recalc", 640, 480, 0x100000, 16);
    /* CR13 alone changes the pitch at once. */
    BOTH(crtc(0x13, (640 * 2 + 256) >> 3));
    mode_pitch = 640 * 2 + 256;
    run_frames(1);
    check_picture("pitch 1536 by CR13", 640, 480, 0x100000, 16);

    /* A flip (FRONT_BUFFER_INFO): the base and the pitch at the next VSYNC. */
    BOTH(m->flip_base = 0x200000; m->flip_pitch = 1024 * 2 / 8; m->flip_pending = 1);
    run_frames(1);
    mode_pitch = 2048;
    run_frames(1);
    CHECK(!m->flip_pending, "the flip still pending");
    check_picture("flip to 200000h, pitch 2048", 640, 480, 0x200000, 16);

    BOTH(mode(1280, 1024, 16, 0));
    run_frames(2);
    compare_old("1280x1024x16");
    check_picture("1280x1024x16", 1280, 1024, 0, 16);
    BOTH(mode(1600, 1200, 8, 1250));
    run_frames(2);
    compare_old("1600x1200x8");
    CHECK(c->vsync_start == 1210, "1600x1200: vsync at %d", c->vsync_start);
    CHECK(c->vblank_start == 1200, "1600x1200: vblank at %d (CR33)", c->vblank_start);
    CHECK(c->ext.spare_disp, "CR80 bit 0: blanking may cover the display");
    check_picture("1600x1200x8", 1600, 1200, 0, 8);
    BOTH(mode_ht(640, 480, 8, 0, 300));
    run_frames(1);
    compare_old("ht 300 (CR35)");
    CHECK(c->htotal == 300, "CR35: htotal %d", c->htotal);
    /* CR39 bit 0: the blanking end's bit 6 (ht 330: 329 = 149h). */
    BOTH(mode_ht(640, 480, 8, 0, 330));
    run_frames(1);
    compare_old("ht 330 (CR39)");
    CHECK(c->hblank_end == 0x49, "CR39: hblank end %02X", c->hblank_end);
    /* A GUI mode is 8 dots a character whatever SR01 bit 0 says. */
    BOTH(seq(1, 0x00));
    BOTH(mode(640, 480, 8, 0));
    run_frames(1);
    /* (The old code's line takes 9 dots a character here; the PRM is silent and every driver
       sets SR01 bit 0 in its GUI modes, so only the picture's width is compared.) */
    CHECK(c->act_w == 640, "9-dot SR01 in a GUI mode: %d wide", c->act_w);
    CHECK(c->dots == 8, "SR01 bit 0 clear: %d dots a character in a GUI mode", c->dots);
    BOTH(seq(1, 0x01));

    /* Interlace (CR70 bit 7): the registers count the frame's lines. */
    BOTH(mode(1024, 768, 8, 800));
    BOTH(crtc(0x70, 0x80));
    run_frames(2);
    compare_old("1024x768 interlaced");
    CHECK(c->ext.ilace, "CR70 bit 7: not interlaced");
    /* The field's blanking end: (CR15/CR33 300h | CR16 1Fh) / 2. */
    CHECK(c->vblank_end == 0x8f, "interlaced: vblank end %02X", c->vblank_end);
    BOTH(crtc(0x70, 0x00));

    /* The PLL: DCLK_2D through Misc bits 3:2 = 2. */
    BOTH(mode(800, 600, 16, 0));
    BOTH(mmio(0x06008, (4 << 16) | 0x30));
    BOTH(mmio(0x06010, 0x40404040)); /* DCLK_2D: loop 4, P 16 */
    BOTH(out(0x3c2, 0x2b));
    run_frames(1);
    compare_old("DCLK_2D");
    {
        const double want = 24000000.0 * 4.0 * (0x30 + 2) / (4 + 2) / 16.0;

        CHECK(fabs(c->dot_clock - want) < 1000.0, "DCLK_2D: %.0f Hz, want %.0f", c->dot_clock, want);
    }
    BOTH(out(0x3c2, 0x23));

    /* GUI mode off again: VGA 13h with CR80 off. The old code keeps the GUI mode's depth in
       svga->bpp (only its GUI branch sets it), so it draws 13h as 16 bpp: no comparison of the
       depth here, the picture against the stolen block instead. */
    BOTH(mode13());
    run_frames(2);
    CHECK(!c->ext.fb, "13h still a frame buffer");
    CHECK(sv->bpp == 8, "13h after the GUI: bpp %d", sv->bpp);
    CHECK(twin->svga.bpp == 16, "the old code's 13h after the GUI: bpp %d (it kept 16 until now)", twin->svga.bpp);
    for (int y = 0; y < c->act_h; y += 41)
        for (int x = 0; x < c->act_w; x += 13)
            CHECK(pixel(x, y) == pal(ram[STOLEN + (y * 200 / c->act_h) * 320 + x * 320 / c->act_w]), "13h after the GUI: %d,%d", x, y);
}

/* The cursor: CURCNTR modes, CURBASE (physical), CURPOS's signs, PIXCONF bit 12. */
static void
cursor_mem(int size)
{
    for (int r = 0; r < size; r++)
        for (int b = 0; b < 16; b++)
            ram[CURSOR + ((size == 32) ? (((r >> 1) << 4) + ((r & 1) << 2) + ((b < 8) ? (b & 3) : (8 + (b & 3)))) : (r << 4) + b)] =
                (uint8_t) ((r * 37 + b * 11) ^ (b < 8 ? 0x5a : 0xc3));
}

static int
cursor_bit(int size, int r, int x, int plane)
{
    const uint32_t offs = (size == 32) ? (((r >> 1) << 4) + ((r & 1) << 2)) : (r << 4);

    return (ram[CURSOR + offs + (x >> 3) + (plane ? 8 : 0)] >> (7 - (x & 7))) & 1;
}

static uint32_t
cursor_col(int i)
{
    uint32_t c = (m->ext_pal[4 + i][0] << 16) | (m->ext_pal[4 + i][1] << 8) | m->ext_pal[4 + i][2];

    if (!(m->pixconf & 0x8000))
        c = ((c & 0x3f3f3f) << 2) | ((c >> 4) & 0x030303);
    return c;
}

static void
check_cursor(const char *what, int mode_, int size, int cx, int cy)
{
    int bad = 0;

    for (int r = 0; r < size; r++)
        for (int x = 0; x < size; x++) {
            const int px = cx + x;
            const int py = cy + r;
            uint32_t  under;
            uint32_t  want;
            int       a;
            int       b;

            if ((px < 0) || (py < 0) || (px >= 640) || (py >= 480))
                continue;
            under = expect(px, py, 0, 16);
            a     = cursor_bit(size, r, x, 0);
            b     = cursor_bit(size, r, x, 1);
            if (mode_ == 6)
                want = cursor_col((a << 1) | b);
            else if (!a)
                want = b ? cursor_col(1) : cursor_col(0);
            else
                want = b ? (under ^ 0xffffff) : under;
            if ((pixel(px, py) != want) && (bad++ < 3))
                CHECK(0, "%s: %d,%d is %06X, want %06X", what, px, py, pixel(px, py), want);
        }
    checks++;
}

static void
test_cursor(void)
{
    mode_flags = 0x1100; /* the cursor on, the extended palette */
    BOTH(mode(640, 480, 16, 0));
    for (int i = 0; i < 8; i++) {
        out(0x3c8, i);
        out(0x3c9, 0x3f & (i * 9 + 1));
        out(0x3c9, 0x3f & (i * 23 + 2));
        out(0x3c9, 0x3f & (i * 41 + 3));
    }
    if (twin)
        memcpy(twin->ext_pal, main3->ext_pal, sizeof(main3->ext_pal));
    cursor_mem(64);
    mmio(0x70084, CURSOR);
    mmio(0x70088, (200 << 16) | 300);
    mmio(0x70080, 5); /* 64x64 AND/XOR */
    run_frames(2);
    check_cursor("64x64 AND/XOR", 5, 64, 300, 200);
    check_picture("64x64 AND/XOR, away from the cursor", 160, 120, 0, 16);
    mmio(0x70080, 6);
    run_frames(2);
    check_cursor("64x64, four colours", 6, 64, 300, 200);
    /* Negative x and y (sign bits 15 and 31). */
    mmio(0x70088, 0x80000000 | (10 << 16) | 0x8000 | 20);
    run_frames(2);
    check_cursor("64x64 at -20,-10", 6, 64, -20, -10);
    cursor_mem(32);
    mmio(0x70088, (450 << 16) | 620);
    mmio(0x70080, 1); /* 32x32 AND/XOR */
    run_frames(2);
    check_cursor("32x32 at 620,450", 1, 32, 620, 450);
    /* Staged until VSYNC. */
    mmio(0x70088, (100 << 16) | 100);
    check_cursor("32x32 before the VSYNC", 1, 32, 620, 450);
    run_frames(2);
    check_cursor("32x32 at 100,100", 1, 32, 100, 100);
    /* PIXCONF bit 12 clear: no cursor. */
    mode_flags = 0x0100;
    BOTH(mode(640, 480, 16, 0));
    run_frames(2);
    check_picture("PIXCONF bit 12 clear", 640, 480, 0, 16);
    check_row("PIXCONF bit 12 clear, the cursor's row", 110, 640, 0, 16);
    mmio(0x70080, 0);
    mode_flags = 0;
}

/* The overlay: RGB 5:6:5 at 1:1 over the GUI mode, its window, the destination key. */
static void
ovl_reg(uint32_t o, uint32_t v)
{
    memcpy(&ram[OVL_REGS + o], &v, 4);
}

static uint32_t
ovl_px(int sx, int sy)
{
    const uint32_t ga = 0x900000 + (uint32_t) sy * 1024 + (uint32_t) sx * 2;
    const uint16_t v  = ga_byte(ga) | (ga_byte(ga + 1) << 8);
    int            r  = ((v >> 11) & 0x1f) << 3;
    int            g  = ((v >> 5) & 0x3f) << 2;
    int            b  = (v & 0x1f) << 3;

    r |= r >> 5;
    g |= g >> 6;
    b |= b >> 5;
    return (m->ovl_gamma[0][r] << 16) | (m->ovl_gamma[1][g] << 8) | m->ovl_gamma[2][b];
}

/* The graphics' pixel at 5:6:5, not through the palette. */
static uint32_t
expect16_raw(int x, int y)
{
    const uint32_t ga = (uint32_t) (y * mode_pitch + x * 2);

    return t16[ga_byte(ga) | (ga_byte(ga + 1) << 8)] & 0xffffff;
}

static void
test_overlay(void)
{
    const int wx = 100, wy = 50, ww = 200, wh = 120;
    int       bad = 0;

    BOTH(mode(640, 480, 16, 0));
    memset(&ram[OVL_REGS], 0, 0x80);
    ovl_reg(0x00, 0x900000);              /* buffer 0 */
    ovl_reg(0x18, 1024);                  /* stride */
    ovl_reg(0x2c, (wy << 16) | wx);       /* window */
    ovl_reg(0x30, (wh << 16) | ww);
    ovl_reg(0x34, ww * 2);                /* source width in bytes */
    ovl_reg(0x3c, wh);
    ovl_reg(0x68, (3 << 10) | 1);         /* RGB 5:6:5, on */
    mmio(0x30000, OVL_REGS);
    run_frames(2);
    for (int y = wy - 2; y < (wy + wh + 2); y += 3)
        for (int x = wx - 2; x < (wx + ww + 2); x += 5) {
            const int      in_w = (x >= wx) && (x < (wx + ww)) && (y >= wy) && (y < (wy + wh));
            const uint32_t want = in_w ? ovl_px(x - wx, y - wy) : expect(x, y, 0, 16);

            if ((pixel(x, y) != want) && (bad++ < 3))
                CHECK(0, "overlay: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    checks++;

    /* The destination key: a mask of every bit always matches; none never does (key FFFFFFh). */
    ovl_reg(0x50, 0xffffff);
    ovl_reg(0x54, 0x80ffffff);
    mmio(0x30000, OVL_REGS);
    run_frames(2);
    CHECK(pixel(wx + 7, wy + 9) == ovl_px(7, 9), "key, all bits masked: %06X", pixel(wx + 7, wy + 9));
    ovl_reg(0x54, 0x80000000);
    mmio(0x30000, OVL_REGS);
    run_frames(2);
    CHECK(pixel(wx + 7, wy + 9) == expect(wx + 7, wy + 9, 0, 16), "key FFFFFFh, no bits masked: %06X, the graphics %06X",
          pixel(wx + 7, wy + 9), expect(wx + 7, wy + 9, 0, 16));

    /* PIXCONF bit 26: the overlay through the palette, the graphics not. A constant blend is made first; with
       bit 27 its graphics side is taken from before the palette. */
    ovl_reg(0x54, 0x80ffffff);
    for (int blend = 0; blend < 2; blend++)
        for (int gfx = 0; gfx < 2; gfx++) {
            ovl_reg(0x54, blend ? 0xa0ffffff : 0x80ffffff);
            ovl_reg(0x60, 0x808080);
            ovl_reg(0x70, (wy << 16) | wx);
            ovl_reg(0x74, (wh << 16) | ww);
            mode_flags = 0x04008000 | (gfx ? 0x08000000 : 0);
            BOTH(mode(640, 480, 16, 0));
            load_pal(1);
            mmio(0x30000, OVL_REGS);
            run_frames(2);
            bad = 0;
            for (int y = 1; y < wh; y += 11)
                for (int x = 1; x < ww; x += 13) {
                    const uint32_t o = ovl_px(x, y);
                    const uint32_t g = expect16_raw(wx + x, wy + y);
                    uint32_t       v = 0;
                    uint32_t       want;

                    for (int sh = 0; sh < 24; sh += 8)
                        v |= (blend ? ((8 * ((g >> sh) & 0xff) + 8 * ((o >> sh) & 0xff)) >> 4) : ((o >> sh) & 0xff)) << sh;
                    want = (pal((v >> 16) & 0xff) & 0xff0000) | (pal((v >> 8) & 0xff) & 0x00ff00) | (pal(v & 0xff) & 0x0000ff);
                    if ((pixel(wx + x, wy + y) != want) && (bad++ < 3))
                        CHECK(0, "overlay through the palette, blend %d, graphics %d: %d,%d is %06X, want %06X", blend, gfx, x, y,
                              pixel(wx + x, wy + y), want);
                }
            checks++;
            if (!gfx)
                CHECK(pixel(10, 10) == expect16_raw(10, 10), "bit 26 took the graphics through the palette: %06X", pixel(10, 10));
        }
    mode_flags = 0;
    BOTH(mode(640, 480, 16, 0));
    load_pal(0);

    /* Off. */
    ovl_reg(0x68, 3 << 10);
    mmio(0x30000, OVL_REGS);
    run_frames(2);
    check_row("overlay off", wy + 9, 640, 0, 16);
    CHECK(!(m->ovl[0x40 + (0x68 >> 2)] & 1), "the overlay still on");
}

/* The beam: 70000h the line, DOV0STA's line and VBLANK bit; no VGA retrace interrupt. */
static void
test_status(void)
{
    const vgacore_t *c    = (const vgacore_t *) sv->vgacore;
    int              seen = 0;

    BOTH(mode(640, 480, 8, 0));
    run_frames(1);
    run_lines(100);
    CHECK((int) mmio_in(0x70000) == c->vc, "70000h reads %d, the beam is on %d", mmio_in(0x70000), c->vc);
    CHECK((mmio_in(0x30008) & 0x7ff) == (uint32_t) c->vc, "DOV0STA's line %d, the beam %d", mmio_in(0x30008) & 0x7ff, c->vc);
    CHECK(!(mmio_in(0x30008) & 0x1000), "DOV0STA: VBLANK in the display");
    run_lines(400);
    CHECK(mmio_in(0x30008) & 0x1000, "DOV0STA: no VBLANK at line %d", c->vc);

    crtc(0x11, 0x2c);
    crtc(0x11, 0x1c);
    pci_irq_level = 0;
    for (int i = 0; i < 2 * c->vtotal; i++) {
        run_lines(1);
        seen |= pci_irq_level;
    }
    CHECK(!seen, "a VGA retrace interrupt reached INTA");
    crtc(0x11, 0x0c);
}

/* CR82: the cursor's and the characters' blink; PIXCONF bit 11: the palette's holding registers. */
static void
test_blink(void)
{
    static const struct {
        uint8_t cr82;
        int     half;
        int     chr;
        int     on;
    } rates[] = { { 0x83, 4, 16, 8 }, { 0x88, 9, 36, 18 }, { 0x48, 9, 36, 9 }, { 0xc8, 9, 36, 27 }, { 0x08, 9, 18, 9 }, { 0x87, 8, 32, 16 } };
    const vgacore_t *c = (const vgacore_t *) sv->vgacore;

    BOTH(mode13());
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
        for (int gfx = 0; gfx < 2; gfx++) {
            int cur = 0;
            int chr = 0;
            int turns = 0;
            int last;
            const int span = 2 * 32 * 36;

            crtc(0x82, rates[i].cr82);
            gdc(6, gfx ? 0x05 : 0x0e);
            run_lines(c->vtotal);
            last = c->cursor_blink_on;
            for (int f = 0; f < span; f++) {
                run_lines(c->vtotal);
                cur += c->cursor_blink_on;
                chr += c->attr_blink_on;
                turns += (c->cursor_blink_on != last);
                last = c->cursor_blink_on;
            }
            CHECK(turns == (span / rates[i].half), "CR82 %02X: the cursor turned %d times in %d frames, want %d", rates[i].cr82,
                  turns, span, span / rates[i].half);
            CHECK(cur == (span / 2), "CR82 %02X: the cursor on in %d frames of %d", rates[i].cr82, cur, span);
            CHECK(chr == (gfx ? (span / 2) : (span / rates[i].chr * rates[i].on)), "CR82 %02X, graphics %d: characters on in %d frames of %d",
                  rates[i].cr82, gfx, chr, span);
        }
    crtc(0x82, 0x83);

    out(0x3c6, 0xff);
    out(0x3c8, 0x21);
    out(0x3c9, 0x15);
    out(0x3c9, 0x2a);
    mmio(0x70008, 0x800);
    CHECK((in(0x3c6) == 0x15) && (in(0x3c8) == 0x2a), "PIXCONF bit 11: 3C6 %02X, 3C8 %02X", in(0x3c6), in(0x3c8));
    mmio(0x70008, 0);
    CHECK((in(0x3c6) == 0xff) && (in(0x3c8) == 0x21), "PIXCONF bit 11 clear: 3C6 %02X, 3C8 %02X", in(0x3c6), in(0x3c8));
    out(0x3c9, 0x00);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("I8_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("I8_SHOW"))
        max_shown = atoi(getenv("I8_SHOW"));
    mem_size = RAM_MB << 10;
    ram      = calloc(1, mem_size << 10);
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
        test_aperture();
        test_blt();
        test_blt_pattern_rows();
        if (!legacy) {
            test_vga();
            test_depths();
            test_bios_103();
            test_timing();
            test_cursor();
            test_overlay();
            test_status();
            test_blink();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
