/*
 * Beige: tests of the 3Dlabs Permedia 2 (src/video/vid_permedia2.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c; the GPU
 * lane is not built in (no P2_GPU_HAVE_VULKAN). With "legacy" as the first argument the card runs on the old
 * code and only the checks that hold for both run (the registers, the memory paths). On the core, the card
 * also gets a twin on the old code with the same registers: width, height, line period, line count and depth
 * are compared with what the old code works out, and the picture with the memory as the chip's registers lay it
 * out: the VGA's modes, mode 640 (GR09 bit 7), GR09's banks A and B, SR05 (VGA display, interrupt enable, the
 * RAMDAC's other registers on 3C6h-3C9h), the video timing generator at 8/15/16/24/32 bpp with ScreenBase taken
 * at the vertical retrace, line doubling and DPMS, the 6/8-bit DAC, the TVP4020's cursor (32x32 and 64x64,
 * modes 1-3), the VGA retrace interrupt on INTA and IntFlags bit 31, and the mono CRTC ports.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HAVE_STDARG_H
#include <stdarg.h>
#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_permedia2.c"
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

/* The Permedia 2's own outside world. */
uint32_t device_get_bios_file_size(const device_t *dev, const char *internal_name) { (void) dev; (void) internal_name; return 0x10000; }
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }
uint16_t rom_readw(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xffff; }
uint32_t rom_readl(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xffffffff; }
/* The video streams' parts: no "vivo" option here. */
void saa7114_close(void *priv) { (void) priv; }
void saa7114_output_size(void *priv, int *w, int *h) { (void) priv; *w = *h = 0; }
void saa7114_output_line(void *priv, int line, int w, int h, uint8_t *dst) { (void) priv; (void) line; (void) w; (void) h; (void) dst; }
void bt868_close(void *priv) { (void) priv; }
void vinput_close(vinput_t *vin) { (void) vin; }
int vinput_field_lines(const vinput_t *vin) { (void) vin; return 240; }
void vinput_next_field(vinput_t *vin) { (void) vin; }
int vinput_field(const vinput_t *vin) { (void) vin; return 0; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "PCI-4M", &permedia2_stb_glyder_max2_pci_device, 4 },
    { "AGP-8M", &permedia2_stb_glyder_max2_agp_device, 8 },
};

static const card_t *card;
static int           legacy;
static p2_t         *m;     /* the card the helpers talk to */
static p2_t         *main3; /* the card under test */
static p2_t         *twin;  /* the same board on the old code (core runs only) */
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

#define CTRL 0xe0000000u /* the 128 KB control registers */
#define AP0  0xe8000000u /* the 8 MB aperture 0 */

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
use(p2_t *c)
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

static void    out(uint16_t p, uint8_t v) { p2_out(p, v, m); }
static uint8_t in(uint16_t p) { return p2_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static uint8_t gdc_in(int i) { out(0x3ce, i); return in(0x3cf); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static uint8_t seq_in(int i) { out(0x3c4, i); return in(0x3c5); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
/* A TVP4020 indexed register, through the control registers (4000h + 8 x register). */
static void    ctrl(uint32_t a, uint32_t v) { wr(CTRL + a, v, 4); }
static uint32_t ctrl_rd(uint32_t a) { return rd(CTRL + a, 4); }
static void    dac(int r, int v) { ctrl(0x4000 + r * 8, v); }
static void    tvp(int i, int v) { dac(0x00, i); dac(0x0a, v); }
static void    vtg(int i, uint32_t v) { ctrl(0x3000 + i * 8, v); }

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

static uint32_t
pal(int i)
{
    const int b8 = !!(m->dac_regs[TVP_MISC_CONTROL] & 0x02);
    int       p[3];

    for (int k = 0; k < 3; k++)
        p[k] = b8 ? pal_rgb[i][k] : t6[pal_rgb[i][k] & 63];
    return (uint32_t) ((p[0] << 16) | (p[1] << 8) | p[2]);
}

static void
pci_on(void)
{
    p2_pci_write(0, 0x13, 1, CTRL >> 24, m);
    p2_pci_write(0, 0x17, 1, AP0 >> 24, m);
    p2_pci_write(0, 0x04, 1, 0x03, m);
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
    seq(5, 0x08); /* The VGA's picture. */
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

static p2_t *
make_card(const card_t *d, int old)
{
    p2_t *c;

    config_memory   = d->memory;
    vga_legacy_core = old;
    c               = device_add(d->dev);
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
        sv->vram[i] = (i * 2654435761u) >> 24;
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
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what,
          newline, oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
    if (getenv("P2_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d; new htotal %d dots %d div %d vtotal %d w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w, c->act_h);
}

/* ---- the VTG ----------------------------------------------------------- */

static int      mode_pitch; /* bytes a line */
static int      mode_bytes; /* bytes a pixel */
static int      mode_bpp;
static uint32_t mode_base; /* bytes */

static int
depth_code(int bpp)
{
    switch (bpp) {
        case 15:
            return 0x14;
        case 16:
            return 0x16;
        case 24:
            return 0x19;
        case 32:
            return 0x18;
        default:
            return 0x10;
    }
}

/* A VTG mode of w x h at bpp as the drivers program one: 64-bit units, HbEnd and VbEnd the blank's
   length, the syncs counted from the blank's start; ht0 units a line (0: the display + 20%). */
static void
vtg_mode(int w, int h, int bpp, int vt, uint32_t base, uint32_t extra_vc)
{
    const int bits  = (bpp == 15) ? 16 : bpp;
    const int ppu   = 64 / bits; /* pixels a unit */
    const int hd    = w / ppu;
    const int hb    = hd / 4;
    const int lines = vt ? vt : (h + 45);

    mode_bpp   = bpp;
    mode_bytes = bits / 8;
    mode_pitch = w * mode_bytes;
    mode_base  = base;
    tvp(TVP_COLOR_MODE, depth_code(bpp));
    vtg(VTG_SCREEN_STRIDE, mode_pitch / 8);
    vtg(VTG_H_TOTAL, hd + hb - 1);
    vtg(VTG_HG_END, hb);
    vtg(VTG_HB_END, hb);
    vtg(VTG_HS_START, hb / 8);
    vtg(VTG_HS_END, hb / 2);
    vtg(VTG_V_TOTAL, lines - 1);
    vtg(VTG_VB_END, lines - h);
    vtg(VTG_VS_START, 9);
    vtg(VTG_VS_END, 11);
    vtg(VTG_SCREEN_BASE, base / 8);
    vtg(VTG_VIDEO_CONTROL, VC_ENABLE | VC_DATA64 | extra_vc);
}

static void
vtg_off(void)
{
    vtg(VTG_VIDEO_CONTROL, 0);
    tvp(TVP_COLOR_MODE, 0x00);
}

static uint32_t
vram_at(uint32_t a)
{
    return m->svga.vram[a & m->vram_mask];
}

/* The pixel memory gives at x, y for a picture at base. */
static uint32_t
expect(int x, int y, uint32_t base, int bpp)
{
    const uint32_t a  = base + (uint32_t) y * mode_pitch + (uint32_t) x * mode_bytes;
    const uint32_t b0 = vram_at(a);
    const uint32_t b1 = vram_at(a + 1);
    const uint32_t b2 = vram_at(a + 2);
    const uint16_t v  = b0 | (b1 << 8);

    switch (bpp) {
        case 8:
            return pal(b0);
        case 15:
            return t15[v & 0x7fff] & 0xffffff;
        case 16:
            return t16[v] & 0xffffff;
        default:
            return (b2 << 16) | (b1 << 8) | b0;
    }
}

static int
check_picture(const char *what, int w, int h, uint32_t base, int bpp)
{
    int bad = 0;

    for (int y = 0; y < h; y += 7)
        for (int x = 0; x < w; x += 5) {
            const uint32_t want = expect(x, y, base, bpp);
            const uint32_t got  = pixel(x, y);

            checks++;
            if (got != want) {
                if (bad++ < 4)
                    CHECK(0, "%s: %d,%d is %06X, want %06X", what, x, y, got, want);
                else
                    failures++;
            }
        }
    return bad;
}

/* ---- tests ------------------------------------------------------------- */

/* SR05, GR09 and the index filters, both cores. */
static void
test_regs(void)
{
    seq(5, 0x7f);
    CHECK(seq_in(5) == 0x7f, "SR05 reads %02X", seq_in(5));
    seq(5, 0xff);
    if (!legacy) /* the old code keeps bit 7 as written */
        CHECK(seq_in(5) == 0x7f, "SR05 bit 7 reads back: %02X", seq_in(5));
    seq(5, 0x08);
    CHECK(seq_in(5) == 0x08, "SR05 reads %02X, want 08", seq_in(5));
    CHECK(seq_in(6) == 0xff, "SR06 reads %02X", seq_in(6));
    gdc(9, 0x5a);
    CHECK(gdc_in(9) == 0x5a, "GR09 reads %02X", gdc_in(9));
    gdc(9, 0x00);
    CHECK(gdc_in(0x0a) == 0xff, "GR0A reads %02X", gdc_in(0x0a));
    crtc(0x13, 0x28);
    CHECK(crtc_in(0x13) == 0x28, "CR13 reads %02X", crtc_in(0x13));
    crtc(0x19, 0x55);
    CHECK(crtc_in(0x19) == 0xff, "CR19 reads %02X", crtc_in(0x19));
    crtc(0x18, 0x5a);
    CHECK(crtc_in(0x18) == 0x5a, "CR18 reads %02X", crtc_in(0x18));
    crtc(0x18, 0xff);

    /* SR05 = 10h: 3C8h is register 4 (the cursor colour address), 3C9h register 5. */
    seq(5, 0x18);
    out(0x3c8, 0x02);
    out(0x3c9, 0x11);
    out(0x3c9, 0x22);
    out(0x3c9, 0x33);
    out(0x3c8, 0x02);
    CHECK(in(0x3c8) == 0x02, "SR05 = 10h: register 4 reads %02X", in(0x3c8));
    {
        const uint8_t r = in(0x3c9), g = in(0x3c9), bl = in(0x3c9);

        CHECK(r == 0x11 && g == 0x22 && bl == 0x33, "SR05 = 10h: cursor colour 2 reads %02X %02X %02X", r, g, bl);
    }
    seq(5, 0x08);

    /* SR05 bits 5:4 put the RAMDAC's other registers on 3C6h-3C9h: register = (SR05 bits 5:4) << 2 | the
       port's (3C8h 0, 3C9h 1, 3C6h 2, 3C7h 3). With SR05 = 28h, 3C6h is register 0Ah, the indexed data. */
    {
        dac(0x00, TVP_PALETTE_PAGE);
        seq(5, 0x28);
        out(0x3c6, 0x40);
        seq(5, 0x08);
        CHECK(m->dac_regs[TVP_PALETTE_PAGE] == 0x40, "SR05 redirect: TVP 1Ch is %02X", m->dac_regs[TVP_PALETTE_PAGE]);
        seq(5, 0x28);
        CHECK(in(0x3c6) == 0x40, "SR05 redirect read: %02X", in(0x3c6));
        seq(5, 0x08);
        tvp(TVP_PALETTE_PAGE, 0x00);
    }
    /* SR05 bits 4/5 clear: the VGA DAC is the VGA's. */
    out(0x3c8, 0x10);
    out(0x3c9, 0x01);
    out(0x3c9, 0x02);
    out(0x3c9, 0x03);
    out(0x3c7, 0x10);
    CHECK(in(0x3c9) == 0x01 && in(0x3c9) == 0x02 && in(0x3c9) == 0x03, "VGA DAC entry 10h not read back");
    load_pal(0);
}

/* GR09's banks in mode 640 (bit 7): BankA for A0000h-AFFFFh, on both cores. */
static void
test_banks(void)
{
    gdc(6, 0x05); /* A0000h, 64 KB */
    seq(4, 0x0e);
    for (int b = 0; b < 8; b++) {
        const uint32_t want = (uint32_t) b << 16;

        if (want + 0x100 > m->vram_size)
            break;
        gdc(9, 0x80 | b);
        wr(0xa0000 + 0x123, 0xa0 + b, 1);
        CHECK(sv->vram[want + 0x123] == (uint8_t) (0xa0 + b), "bank %d: A0123h went elsewhere (%02X at %06X)", b,
              sv->vram[want + 0x123], want + 0x123);
        CHECK(rd(0xa0000 + 0x123, 1) == (uint8_t) (0xa0 + b), "bank %d: A0123h reads %02X", b, rd(0xa0000 + 0x123, 1));
    }
    gdc(9, 0x00);
    wr(0xa0000 + 0x77, 0x5e, 1);
    CHECK(sv->vram[0x77] == 0x5e, "GR09 bit 7 clear: A0077h went elsewhere");
    fill_vram();
}

/* The new core: BankB for B0000h-BFFFFh with a 128 KB map (GR06 0), BankA below. */
static void
test_bank_b(void)
{
    gdc(6, 0x01); /* A0000h-BFFFFh */
    gdc(9, 0x80 | (2 << 3) | 1);
    wr(0xa0010, 0x11, 1);
    wr(0xb0010, 0x22, 1);
    CHECK(sv->vram[0x10010] == 0x11, "BankA: %02X at 10010h", sv->vram[0x10010]);
    CHECK(sv->vram[0x20010] == 0x22, "BankB: %02X at 20010h", sv->vram[0x20010]);
    CHECK(rd(0xb0010, 1) == 0x22, "BankB read %02X", rd(0xb0010, 1));
    gdc(6, 0x09); /* B0000h-B7FFFh */
    wr(0xb0020, 0x33, 1);
    CHECK(sv->vram[0x20020] == 0x33, "B0000h map, BankB: %02X at 20020h", sv->vram[0x20020]);
    gdc(9, 0x00);
    gdc(6, 0x05);
    fill_vram();
}

/* The VGA picture: mode 13h and mode 640's 8-bit colour, against the old code. */
static int
vga_shown(void)
{
    int lit = 0;

    for (int y = 0; y < 200; y += 9)
        for (int x = 0; x < 320; x += 7)
            lit += pixel(x, y) != 0;
    return lit > 20;
}

/* Mode 640 at 8 bpp: a byte a pixel, rows of 640 from base. */
static void
probe_640(uint32_t base, const char *what)
{
    int bad = 0;

    for (int y = 0; y < 480; y += 23)
        for (int x = 0; x < 640; x += 13) {
            const uint32_t want = pal(vram_at(base + y * 640 + x));

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 3))
                CHECK(0, "%s: %d,%d is %06X, want %06X", what, x, y, pixel(x, y), want);
            else if (pixel(x, y) != want)
                failures++;
        }
}

static void
test_vga(void)
{
    /* Mode 13h. */
    BOTH(do {
        out(0x3c2, 0x63);
        seq(1, 0x01);
        seq(4, 0x0e);
        seq(5, 0x08);
        gdc(5, 0x40);
        gdc(6, 0x05);
        attr(0x10, 0x41);
        crtc(0x11, 0x0e);
        crtc(0x00, 0x5f);
        crtc(0x01, 0x4f);
        crtc(0x02, 0x50);
        crtc(0x03, 0x82);
        crtc(0x04, 0x54);
        crtc(0x05, 0x80);
        crtc(0x06, 0xbf);
        crtc(0x07, 0x1f);
        crtc(0x08, 0x00);
        crtc(0x09, 0x41);
        crtc(0x10, 0x9c);
        crtc(0x11, 0x8e);
        crtc(0x12, 0x8f);
        crtc(0x13, 0x28);
        crtc(0x14, 0x40);
        crtc(0x15, 0x96);
        crtc(0x16, 0xb9);
        crtc(0x17, 0xa3);
        crtc(0x18, 0xff);
        crtc(0x0c, 0);
        crtc(0x0d, 0);
    } while (0));
    run_frames(2);
    compare_old("mode 13h");

    /* SR01 bit 3 at a clock above 40 MHz (PLL A2: 14.318 x 7 / 2 = 50 MHz). */
    BOTH(do {
        tvp(TVP_PIXCLK_A1 + 6, 7);
        tvp(TVP_PIXCLK_A1 + 7, 2);
        tvp(TVP_PIXCLK_A1 + 8, 0x08);
        out(0x3c2, 0x6b);
        seq(1, 0x09);
    } while (0));
    run_frames(2);
    compare_old("mode 13h, SR01 bit 3 at 50 MHz");
    BOTH(do {
        out(0x3c2, 0x63);
        seq(1, 0x01);
    } while (0));

    /* SR05 bit 3 clear: no VGA picture (bit 2 is the interrupt's). */
    seq(5, 0x04);
    run_frames(2);
    CHECK(pixel(10, 10) == 0 && pixel(200, 100) == 0, "SR05 bit 3 clear: %06X %06X", pixel(10, 10), pixel(200, 100));
    seq(5, 0x08);
    run_frames(2);
    CHECK(vga_shown(), "SR05 bit 3 set: no picture");

    /* Mode 640 (GR09 bit 7) with chain 4: a byte a pixel, two dots each; start bit 16 from GR09 bit 6. */
    BOTH(do {
        crtc(0x11, 0x0e);
        crtc(0x00, 0xc3);
        crtc(0x01, 0x9f);
        crtc(0x02, 0xa0);
        crtc(0x03, 0x82);
        crtc(0x04, 0xa8);
        crtc(0x05, 0x80);
        crtc(0x06, 0x0b);
        crtc(0x07, 0x3e);
        crtc(0x09, 0x40);
        crtc(0x10, 0xea);
        crtc(0x11, 0x8c);
        crtc(0x12, 0xdf);
        crtc(0x13, 0x50);
        crtc(0x14, 0x40);
        crtc(0x15, 0xe7);
        crtc(0x16, 0x04);
        out(0x3c2, 0xe3);
        gdc(9, 0x80);
    } while (0));
    run_frames(2);
    compare_old("mode 640 x 480 x 8");
    probe_640(0, "mode 640");
    BOTH(gdc(9, 0xc0));
    run_frames(2);
    compare_old("mode 640, start bit 16");
    probe_640(0x40000, "mode 640, start bit 16");

    /* VESA 101h as the BIOS sets it: mode 640 at PLL A2's 50 MHz with SR01 bit 3. */
    BOTH(do {
        gdc(9, 0x80);
        out(0x3c2, 0xeb);
        seq(1, 0x09);
    } while (0));
    run_frames(2);
    compare_old("mode 640, SR01 bit 3 at 50 MHz");
    probe_640(0, "mode 640, SR01 bit 3 at 50 MHz");
    BOTH(do {
        out(0x3c2, 0xe3);
        seq(1, 0x01);
    } while (0));
    BOTH(gdc(9, 0x00));
    seq(5, 0x08);
}

/* The VTG at every depth, the picture from ScreenBase, against the old code's timings. */
static void
test_vtg(void)
{
    static const int depths[] = { 8, 15, 16, 24, 32 };
    char             what[64];

    for (unsigned d = 0; d < sizeof(depths) / sizeof(depths[0]); d++) {
        const int bpp = depths[d];
        int       w   = 640;
        int       h   = 480;

        if (bpp == 24)
            w = 640; /* 24 bits: 8/3 pixels a unit; the drivers' 24 bpp widths divide. */
        if ((uint32_t) (w * h * ((bpp == 15) ? 2 : (bpp + 7) / 8)) > m->vram_size)
            continue;
        if (bpp == 24)
            continue; /* No 64-bit unit holds whole 24-bit pixels: checked below with 32-bit units. */
        BOTH(vtg_mode(w, h, bpp, 0, 0x2000, 0));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        snprintf(what, sizeof(what), "VTG %dx%dx%d", w, h, bpp);
        compare_old(what);
        check_picture(what, w, h, 0x2000, bpp);
    }

    /* 24 bpp with 32-bit units (VC_DATA64 clear): 4/3 pixels a unit; 3 units = 4 pixels. */
    BOTH(do {
        vtg_mode(640, 480, 24, 0, 0, 0);
        vtg(VTG_H_TOTAL, 640 * 3 / 4 + 120 - 1);
        vtg(VTG_HB_END, 120);
        vtg(VTG_HS_START, 10);
        vtg(VTG_HS_END, 60);
        vtg(VTG_VIDEO_CONTROL, VC_ENABLE);
    } while (0));
    run_frames(2);
    compare_old("VTG 640x480x24");
    check_picture("VTG 640x480x24", 640, 480, 0, 24);

    /* ScreenBase is latched at the vertical retrace: a write mid-frame shows at the next frame. */
    vtg_mode(640, 480, 8, 0, 0, 0);
    run_frames(2);
    {
        vgacore_t *c = (vgacore_t *) sv->vgacore;

        run_lines(100);
        vtg(VTG_SCREEN_BASE, 0x10000 / 8);
        run_lines(c->vtotal - 100 - c->vc + 10);
        CHECK(pixel(5, 3) == expect(5, 3, 0, 8), "the base moved before the retrace: %06X, want %06X", pixel(5, 3),
              expect(5, 3, 0, 8));
        run_frames(1);
        check_picture("VTG after a ScreenBase write", 640, 480, 0x10000, 8);
    }

    /* Line doubling. */
    BOTH(vtg_mode(640, 480, 8, 525, 0, VC_LINE_DOUBLE));
    run_frames(2);
    {
        vgacore_t *c = (vgacore_t *) sv->vgacore;

        CHECK(c->act_h == 480, "line doubled: %d high", c->act_h);
        for (int y = 0; y < 240; y += 13)
            CHECK(pixel(17, 2 * y) == expect(17, y, 0, 8) && pixel(17, 2 * y + 1) == expect(17, y, 0, 8),
                  "line doubled: row %d is %06X/%06X, want %06X", y, pixel(17, 2 * y), pixel(17, 2 * y + 1), expect(17, y, 0, 8));
    }

    /* The vertical blank from the first line past the display; vsync VsStart + 1 lines after it (VsStart is the line
       before), to VsEnd + 1 (3DAh bits 0 and 3 at each line's start). */
    if (!legacy) {
        vgacore_t *c      = (vgacore_t *) sv->vgacore;
        int        vb     = -1;
        int        vs     = -1;
        int        vs_end = -1;

        vtg_mode(640, 480, 8, 0, 0, 0);
        run_frames(1);
        for (int i = 0; i < c->vtotal; i++) {
            const int     vc = c->vc;
            const uint8_t st = in(0x3da);

            if ((vc >= 400) && (st & 0x01) && (vb < 0) && (vc < 520))
                vb = vc;
            if ((st & 0x08) && (vs < 0))
                vs = vc;
            if (!(st & 0x08) && (vs >= 0) && (vs_end < 0))
                vs_end = vc;
            run_lines(1);
        }
        CHECK(vb == 480, "VTG: the vertical blank from line %d, want 480", vb);
        CHECK(vs == 490 && vs_end == 492, "VTG: vsync lines %d-%d, want 490-492", vs, vs_end);
    }

    /* DPMS: syncs forced low blank the picture, either sync; active low or high (1, 3) does not. */
    vtg_mode(640, 480, 8, 0, 0, 2 << 3);
    run_frames(2);
    CHECK(pixel(100, 100) == 0 && pixel(300, 200) == 0, "DPMS: %06X %06X", pixel(100, 100), pixel(300, 200));
    vtg_mode(640, 480, 8, 0, 0, 2 << 5);
    run_frames(2);
    CHECK(pixel(100, 100) == 0 && pixel(300, 200) == 0, "DPMS vsync: %06X %06X", pixel(100, 100), pixel(300, 200));
    vtg_mode(640, 480, 8, 0, 0, (3 << 3) | (3 << 5));
    run_frames(2);
    check_picture("syncs active high", 640, 480, 0, 8);
    vtg_mode(640, 480, 8, 0, 0, (1 << 3) | (1 << 5));
    run_frames(2);
    check_picture("syncs active low", 640, 480, 0, 8);

    /* A write through the aperture shows at the next frame (the core redraws the line). */
    vtg_mode(640, 480, 8, 0, 0, 0);
    run_frames(2);
    wr(AP0 + 77 * 640 + 33, vram_at(77 * 640 + 33) ^ 0x5a, 1);
    run_frames(1);
    CHECK(pixel(33, 77) == expect(33, 77, 0, 8), "an aperture write: %06X, want %06X", pixel(33, 77), expect(33, 77, 0, 8));

    /* The VTG off, or the RAMDAC on VGA pixels: the VGA's picture again. */
    BOTH(vtg_mode(640, 480, 8, 0, 0, 0));
    BOTH(tvp(TVP_COLOR_MODE, 0x00));
    run_frames(2);
    CHECK(!((vgacore_t *) sv->vgacore)->ext.fb, "colour mode bit 4 clear: still the VTG");
    BOTH(vtg_off());
    run_frames(1);
    load_pal(0);
}

/* The 8-bit DAC (TVP 1Eh bit 1). */
static void
test_dac8(void)
{
    tvp(TVP_MISC_CONTROL, 0x02);
    load_pal(1);
    vtg_mode(640, 480, 8, 0, 0, 0);
    run_frames(2);
    check_picture("8-bit DAC", 640, 480, 0, 8);
    tvp(TVP_MISC_CONTROL, 0x00);
    load_pal(0);
    run_frames(2);
    check_picture("6-bit DAC", 640, 480, 0, 8);
    vtg_off();
}

static uint8_t cur_plane[2][64][8];

static void
load_cursor(int size, int sel)
{
    /* 64x64: two planes of 512 bytes; the RAM address bits 9:8 in TVP 06h bits 3:2. */
    tvp(TVP_CURSOR_CONTROL, (size == 64 ? 0x40 : 0x00) | (sel << 4));
    for (int p = 0; p < 2; p++)
        for (int r = 0; r < 64; r++)
            for (int b = 0; b < 8; b++)
                cur_plane[p][r][b] = (uint8_t) ((r * 37 + b * 11 + p * 101) * 2654435761u >> 24);
    m->dac_regs[TVP_CURSOR_CONTROL] &= ~0x0c;
    dac(0x00, 0x00);
    for (int p = 0; p < 2; p++)
        for (int r = 0; r < 64; r++)
            for (int b = 0; b < 8; b++)
                dac(0x0b, cur_plane[p][r][b]);
}

static void
cursor_colours(void)
{
    static const uint8_t col[3][3] = { { 0xff, 0x00, 0x00 }, { 0x00, 0xff, 0x00 }, { 0x00, 0x00, 0xff } };

    dac(0x04, 1);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++)
            dac(0x05, col[i][k]);
}

static void
cursor_at(int x, int y)
{
    /* The registers hold the bottom right corner. */
    dac(0x0c, x & 0xff);
    dac(0x0d, x >> 8);
    dac(0x0e, y & 0xff);
    dac(0x0f, y >> 8);
}

static void
test_cursor(void)
{
    static const int sizes[] = { 64, 32 };

    vtg_mode(640, 480, 8, 0, 0, 0);
    cursor_colours();
    for (unsigned s = 0; s < 2; s++)
        for (int mode = 1; mode <= 3; mode++) {
            const int size = sizes[s];
            const int sel  = (size == 32) ? 3 : 0;
            const int x0   = 100;
            const int y0   = 50;
            int       bad  = 0;
            uint32_t  base;

            load_cursor(size, sel);
            tvp(TVP_CURSOR_CONTROL, (size == 64 ? 0x40 : 0x00) | (sel << 4) | mode);
            cursor_at(x0 + size, y0 + size);
            run_frames(2);
            base = (size == 32) ? ((sel & 1) * 4 + (sel >> 1) * 256) : 0;
            for (int r = 0; r < size; r++)
                for (int x = 0; x < size; x++) {
                    const uint32_t a    = base + r * 8 + (x >> 3);
                    const int      b0   = (((uint8_t *) cur_plane)[a & 0x3ff] >> (7 - (x & 7))) & 1;
                    const int      b1   = (((uint8_t *) cur_plane)[(a + 0x200) & 0x3ff] >> (7 - (x & 7))) & 1;
                    const int      comb = b0 | (b1 << 1);
                    const uint32_t bg   = expect(x0 + x, y0 + r, 0, 8);
                    uint32_t       want = bg;

                    switch (mode) {
                        case 1:
                            if (comb)
                                want = m->cursor_pal[comb - 1];
                            break;
                        case 2:
                            if (comb == 0)
                                want = m->cursor_pal[0];
                            else if (comb == 1)
                                want = m->cursor_pal[1];
                            else if (comb == 3)
                                want = bg ^ 0xffffff;
                            break;
                        default:
                            if (comb == 2)
                                want = m->cursor_pal[0];
                            else if (comb == 3)
                                want = m->cursor_pal[1];
                            break;
                    }
                    want &= 0xffffff;
                    checks++;
                    if ((pixel(x0 + x, y0 + r) != want) && (bad++ < 3))
                        CHECK(0, "cursor %d mode %d: %d,%d is %06X, want %06X (comb %d)", size, mode, x, r,
                              pixel(x0 + x, y0 + r), want, comb);
                }
            /* Just outside it: the picture. */
            CHECK(pixel(x0 - 1, y0 + 3) == expect(x0 - 1, y0 + 3, 0, 8), "cursor %d mode %d: left of it %06X", size,
                  mode, pixel(x0 - 1, y0 + 3));
            CHECK(pixel(x0 + 3, y0 + size) == expect(x0 + 3, y0 + size, 0, 8), "cursor %d mode %d: under it %06X",
                  size, mode, pixel(x0 + 3, y0 + size));
        }
    /* Partly off the top left. */
    load_cursor(64, 0);
    tvp(TVP_CURSOR_CONTROL, 0x41);
    cursor_at(20, 30);
    run_frames(2);
    {
        const int r = 40, x = 50; /* cursor row 40, column 50 at screen 6, 6 */
        const uint32_t a    = r * 8 + (x >> 3);
        const int      comb = ((((uint8_t *) cur_plane)[a] >> (7 - (x & 7))) & 1) |
                         (((((uint8_t *) cur_plane)[a + 0x200] >> (7 - (x & 7))) & 1) << 1);
        const uint32_t want = comb ? (m->cursor_pal[comb - 1] & 0xffffff) : expect(6, 6, 0, 8);

        CHECK(pixel(6, 6) == want, "cursor off the top left: %06X, want %06X", pixel(6, 6), want);
    }
    tvp(TVP_CURSOR_CONTROL, 0x00);
    run_frames(1);
    check_picture("cursor off", 640, 480, 0, 8);
    vtg_off();
}

/* The VGA's retrace interrupt (CR11) through SR05 bit 2: INTA and IntFlags bit 31. */
static void
test_irq(void)
{
    vgacore_t *c    = (vgacore_t *) sv->vgacore;
    int        seen = 0;

    ctrl(P2_INT_ENABLE, 0);
    seq(5, 0x08);
    crtc(0x11, 0x0c);
    crtc(0x11, 0x2c); /* Not enabled: bit 5 set disables. */
    crtc(0x11, 0x0c); /* Clear, enabled. */
    crtc(0x11, 0x1c);
    for (int i = 0; i < c->vtotal + 2; i++) {
        run_lines(1);
        seen |= pci_irq_level;
    }
    CHECK(!seen, "SR05 bit 2 clear: the retrace interrupt reached INTA");
    CHECK(in(0x3c2) & 0x80, "3C2 bit 7 not set");
    seq(5, 0x0c);
    CHECK(pci_irq_level, "SR05 bit 2: no INTA for the pending retrace interrupt");
    CHECK(ctrl_rd(P2_INT_FLAGS) & 0x80000000u, "IntFlags bit 31 clear: %08X", ctrl_rd(P2_INT_FLAGS));
    crtc(0x11, 0x0c);
    CHECK(!pci_irq_level, "CR11 bit 4 clear: INTA still on");
    CHECK(!(ctrl_rd(P2_INT_FLAGS) & 0x80000000u), "IntFlags bit 31 still set");
    seq(5, 0x08);
}

/* The mono ports: with Misc bit 0 clear the CRTC is at 3B4h/3B5h. */
static void
test_mono(void)
{
    out(0x3c2, 0x22);
    out(0x3b4, 0x13);
    out(0x3b5, 0x33);
    out(0x3b4, 0x13);
    CHECK(in(0x3b5) == 0x33, "CR13 at 3B5h reads %02X", in(0x3b5));
    out(0x3c2, 0x23);
    CHECK(crtc_in(0x13) == 0x33, "CR13 at 3D5h reads %02X", crtc_in(0x13));
    crtc(0x13, 0x28);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("P2_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("P2_SHOW"))
        max_shown = atoi(getenv("P2_SHOW"));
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
        if (!legacy) {
            test_mono();
            test_bank_b();
            test_vga();
            test_vtg();
            test_dac8();
            test_cursor();
            test_irq();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
