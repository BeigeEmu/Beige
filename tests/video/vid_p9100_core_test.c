/*
 * Beige: tests of the Weitek Power 9100 cards (src/video/vid_p9100.c: the Diamond Viper SE and the DSystems
 * Papilio) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c and the
 * IBM RGB525/528 model; of the drawing engine only the oversized quads' outline is tested. With "legacy" as the first argument the card
 * runs on the old code and only the checks that hold for both run (the ports, the palette). On the core the
 * card also gets a twin on the old code with the same registers: width, height, line period, line count and
 * depth are compared with what the old code works out, and the picture with the memory as Reports\VGA core -
 * Weitek P9100 data-book rules lays it out: the W5286's VGA modes and its 8/16-bit packed modes (GR0C), the
 * interlaced field counts, the native CRTC (CONFIG65 MODESELECT clear) at 1, 2, 3 and 4 bytes a pixel through
 * the RGB528's direct colour formats, the pixel port's word swap (70h/72h), the RGB528 palette read back and
 * its pointer, and the mono ports the core decodes itself.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_p9100.c"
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
/* Which ports each card has installed (counted per port, as io.c's list would hold them). */
#define MAX_IO 16
static void   *io_owner[MAX_IO];
static uint8_t io_count[MAX_IO][0x400];

static int
io_slot(void *p)
{
    for (int i = 0; i < MAX_IO; i++)
        if (io_owner[i] == p)
            return i;
    for (int i = 0; i < MAX_IO; i++)
        if (!io_owner[i]) {
            io_owner[i] = p;
            return i;
        }
    return 0;
}

void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    const int k = io_slot(p);

    (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol;
    for (int i = b; (i < (b + s)) && (i < 0x400); i++)
        io_count[k][i]++;
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    const int k = io_slot(p);

    (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol;
    for (int i = b; (i < (b + s)) && (i < 0x400); i++)
        if (io_count[k][i])
            io_count[k][i]--;
}


/* Bus master and physical memory: nothing behind them. */
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "viper-se", &p9100_viper_se_pci_device, 2 },
    { "papilio", &p9100_papilio_pci_device, 4 },
};

static const card_t *card;
static int           legacy;
static p9100_t      *m;     /* the card the helpers talk to */
static p9100_t      *main3; /* the card under test */
static p9100_t      *twin;  /* the same board on the old code (core runs only) */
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

#define NATIVE 0xe0000000u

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
use(p9100_t *c)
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

static void    out(uint16_t p, uint8_t v) { p9100_out(p, v, m); }
static uint8_t in(uint16_t p) { return p9100_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }

/* A native register (the 16 MB window's register half, no byte swaps). */
static void reg(uint32_t off, uint32_t v) { wr(NATIVE + off, v, 4); }

/* An RGB528 indexed register through the native window (RS 4-6 on data bits 23:16). */
static void
dac_idx(int idx, int v)
{
    reg(0x210, (uint32_t) (idx & 0xff) << 16);
    reg(0x214, (uint32_t) ((idx >> 8) & 0xff) << 16);
    reg(0x218, (uint32_t) (v & 0xff) << 16);
}

static uint8_t pal_rgb[256][3];

static void
load_pal(void)
{
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = i & 63;
        pal_rgb[i][1] = (i >> 2) & 63;
        pal_rgb[i][2] = (i * 5) & 63;
        for (int k = 0; k < 3; k++)
            out(0x3c9, pal_rgb[i][k]);
    }
}

static uint32_t
pal(int i)
{
    return (t6[pal_rgb[i][0] & 63] << 16) | (t6[pal_rgb[i][1] & 63] << 8) | t6[pal_rgb[i][2] & 63];
}

static void
pci_on(void)
{
    p9100_pci_write(0, 0x13, 1, NATIVE >> 24, m);
    p9100_pci_write(0, 0x04, 1, 0x03, m);
}

/* SR11's unlock: two writes ignored, the third taken. */
static void
unlock(void)
{
    out(0x3c4, 0x11);
    for (int i = 0; i < 3; i++)
        out(0x3c5, 0x00);
}

static void
setup_regs(void)
{
    pci_on();
    unlock();
    out(0x3c2, 0xe3);
    seq(0, 3);
    seq(1, 1);
    seq(2, 0x0f);
    seq(4, 0x06);
    gdc(5, 0x00);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x01);
    attr(0x12, 0x0f);
    load_pal();
}

static p9100_t *
make_card(const card_t *d, int old)
{
    p9100_t *c;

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
    if (twin) {
        use(twin);
        fill_vram();
        use(main3);
    }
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
    if (getenv("P9100_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d bpp %d; new htotal %d dots %d div %d vtotal %d w %d h %d bpp %d\n",
               what, o->htotal, o->hdisp, o->dispend, o->vtotal, o->bpp, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w,
               c->act_h, main3->svga.bpp);
    if (getenv("P9100_DBG"))
        printf("  [%s] old clock %.0f hdisp_time %d char_width %d; new tpc %.0f cksel66 %02X/%02X\n", what, o->clock, o->hdisp_time,
               o->char_width, main3->core_tpc, twin->config66, main3->config66);
}

/* ---- the VGA side ----------------------------------------------------- */

/* What the VGA CRTC reaches: 256 KB unless CR08 bit 7 opens the whole memory. */
static uint32_t
disp_mask(void)
{
    return (sv->crtc[0x08] & 0x80) ? m->vram_mask : 0x3ffff;
}

/* 640x480 (mode 12h's CRTC); epfc puts GR0C's packed pixels on it (1 8-bit, 3 16-bit). */
static void
vga_640(int epfc, int frame_lines)
{
    static const uint8_t cr[0x19] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00,
                                      0x00, 0x00, 0x00, 0xea, 0x8c, 0xdf, 0x28, 0x00, 0xe7, 0x04, 0xe3, 0xff };

    crtc(0x11, 0x00);
    for (int i = 0; i < 0x19; i++)
        crtc(i, cr[i]);
    if (epfc) {
        crtc(0x13, (epfc == 3) ? 0xa0 : 0x50);
        crtc(0x14, 0x00);
        crtc(0x17, 0xe3);
        seq(4, 0x0e);
        gdc(5, 0x40);
        attr(0x10, 0x41);
    } else {
        seq(4, 0x06);
        gdc(5, 0x00);
        attr(0x10, 0x01);
    }
    gdc(0x0c, epfc);
    (void) frame_lines;
}

static void
test_ports(void)
{
    const int k = io_slot(m);
    uint8_t   v;

    CHECK(io_count[k][0x3c0] && io_count[k][0x3da], "3C0h/3DAh installed");
    if (m->core)
        CHECK(io_count[k][0x3ba], "the core decodes 3BAh: it is installed");
    /* Mono addressing: 3BAh is the status register (the BIOS's mono probe), 3DAh floats. */
    out(0x3c2, 0xe2);
    v = in(0x3ba);
    CHECK(v != 0xff, "mono status read %02X", v);
    out(0x3c2, 0xe3);

    /* The palette reads back from 3C7h's index. */
    out(0x3c7, 0x41);
    for (int k2 = 0; k2 < 3; k2++) {
        v = in(0x3c9);
        CHECK(v == pal_rgb[0x41][k2], "palette 41h[%d] reads %02X, written %02X", k2, v, pal_rgb[0x41][k2]);
    }
    v = in(0x3c9);
    CHECK(v == pal_rgb[0x42][0], "palette 42h[0] reads %02X, written %02X", v, pal_rgb[0x42][0]);
}

static void
test_vga(void)
{
    BOTH(vga_640(0, 0));
    BOTH(svga_recalctimings(sv));
    run_frames(2);
    compare_old("640x480x16");

    BOTH(vga_640(1, 0));
    BOTH(svga_recalctimings(sv));
    run_frames(2);
    compare_old("640x480 packed 8");
    for (int wrap = 0; wrap < 2; wrap++) {
        /* CR08 bit 7: the serial address wraps at 128K words instead of 64K. */
        BOTH(crtc(0x08, wrap ? 0x80 : 0x00));
        BOTH(svga_recalctimings(sv));
        run_frames(2);
        for (int y = 0; y < 480; y += 47)
            for (int x = 0; x < 640; x += 61) {
                const uint32_t want = pal(sv->vram[(y * 640 + x) & disp_mask()]);

                CHECK(pixel(x, y) == want, "packed 8 (CR08 %02X) at %d,%d: %06X, expected %06X", sv->crtc[8], x, y, pixel(x, y),
                      want);
            }
    }
    BOTH(crtc(0x08, 0x00));
}

/* SR05 bit 3: the CRTC holds the frame's lines, the core counts each field half of them. */
static void
test_interlace(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        frame;

    BOTH(vga_640(1, 0));
    BOTH(seq(5, sv->seqregs[5] | 0x08));
    BOTH(svga_recalctimings(sv));
    run_frames(3);
    frame = twin->svga.vtotal;
    CHECK(c->ext.ilace, "interlaced");
    CHECK(c->vtotal == (frame >> 1), "field of %d lines, the frame %d", c->vtotal, frame);
    CHECK(c->vdispend == 240, "field shows %d lines", c->vdispend);
    CHECK(c->act_h == 480, "picture %d high", c->act_h);
    CHECK((c->vblank_end < c->vtotal) && (c->vblank_end > c->vblank_start), "blank %d..%d of %d", c->vblank_start, c->vblank_end,
          c->vtotal);
    CHECK(c->vsync_start < c->vtotal, "sync at %d of %d", c->vsync_start, c->vtotal);
    /* Blanking that ends past the frame's total (the BIOS's 1024x768i): it ends with the field. */
    BOTH(crtc(0x16, 0x23));
    BOTH(svga_recalctimings(sv));
    run_frames(2);
    CHECK((c->vblank_end < c->vtotal) && (c->vblank_end > c->vblank_start), "blank past the total: %d..%d of %d",
          c->vblank_start, c->vblank_end, c->vtotal);
    BOTH(crtc(0x16, 0x04));
    BOTH(svga_recalctimings(sv));
    run_frames(2);
    for (int y = 0; y < 480; y += 53) {
        const uint32_t want = pal(sv->vram[(y * 640 + 77) & disp_mask()]);

        CHECK(pixel(77, y) == want, "interlaced row %d: %06X, expected %06X", y, pixel(77, y), want);
    }
    BOTH(seq(5, sv->seqregs[5] & ~0x08));
    BOTH(svga_recalctimings(sv));
}

/* ---- the native CRTC -------------------------------------------------- */

static int nat_bytes;
static int nat_pitch;
static int nat_swap;

/* Sysconfig's pitch: up to three shifted powers (22:20, 19:17, 16:14) and 512 << (30:29). */
static uint32_t
pitch_bits(int pitch)
{
    uint32_t s = 0;
    int      f = 0;

    for (int top = 3; top >= 1; top--)
        if (pitch >= (512 << top) && (pitch & (512 << top))) {
            s |= (uint32_t) top << 29;
            pitch -= 512 << top;
            break;
        }
    for (int b = 11; (b >= 5) && pitch && (f < 3); b--)
        if (pitch & (1 << b)) {
            s |= (uint32_t) (b - 4) << (20 - (f * 3));
            pitch -= 1 << b;
            f++;
        }
    return s;
}

static void
native(int bytes, int port, int swap)
{
    static const uint8_t pf[5]  = { 0, 3, 4, 5, 6 };
    static const uint8_t dep[5] = { 0, 2, 3, 7, 5 };
    const int            w      = 640;
    const int            wd     = (w * bytes) / 8; /* 64-bit words a line */

    nat_bytes = bytes;
    nat_pitch = (bytes == 3) ? 1920 : (w * bytes);
    nat_swap  = port && swap;
    p9100_pci_write(0, 0x41, 1, 0x00, m);
    reg(0x004, ((uint32_t) dep[bytes] << 26) | pitch_bits(nat_pitch));
    /* Blanking well over a microsecond: the old code clamps a shorter one. */
    reg(0x108, (uint32_t) (wd + 64 * bytes - 1));
    reg(0x10c, (uint32_t) (12 * bytes));
    reg(0x110, (uint32_t) (40 * bytes));
    reg(0x114, (uint32_t) (40 * bytes + wd));
    reg(0x120, 525);
    reg(0x124, 2);
    reg(0x128, 35);
    reg(0x12c, 515);
    reg(0x138, 0x20);
    dac_idx(0x0a, pf[bytes]);
    dac_idx(0x0b, 0x00);
    dac_idx(0x0c, 0xc2); /* direct 5-6-5 */
    dac_idx(0x0d, 0x01); /* direct 24 */
    dac_idx(0x0e, 0x03); /* direct 32 */
    dac_idx(0x70, port);
    dac_idx(0x72, swap ? 0x10 : 0x00);
}

static uint32_t
nat_want(int x, int y)
{
    uint32_t       a = (uint32_t) (y * nat_pitch + x * nat_bytes);
    const uint8_t *b;

    if (nat_swap)
        a ^= 4;
    b = &sv->vram[a & m->vram_mask];
    switch (nat_bytes) {
        default:
            return pal(b[0]);
        case 2:
            return t16[b[0] | (b[1] << 8)] & 0xffffff;
        case 3:
        case 4:
            return (b[2] << 16) | (b[1] << 8) | b[0];
    }
}

static void
test_native(void)
{
    static const struct {
        int         bytes;
        int         port;
        int         swap;
        const char *what;
    } t[] = {
        { 1, 0, 0, "native 8 bpp" },
        { 1, 1, 1, "native 8 bpp, 64-bit port, words swapped" },
        { 2, 0, 0, "native 16 bpp" },
        { 2, 1, 1, "native 16 bpp, words swapped" },
        { 3, 0, 0, "native 24 bpp" },
        { 4, 0, 0, "native 32 bpp" },
        { 4, 1, 1, "native 32 bpp, words swapped" },
    };
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        int bad = 0;

        if ((t[i].bytes * 640 * 480) > (int) m->vram_size)
            continue;
        BOTH(native(t[i].bytes, t[i].port, t[i].swap));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        CHECK(c->ext.fb, "%s: on the frame buffer", t[i].what);
        compare_old(t[i].what);
        CHECK(c->act_w == 640 && c->act_h == 480, "%s: %dx%d", t[i].what, c->act_w, c->act_h);
        for (int y = 0; y < 480; y += 37)
            for (int x = 0; x < 640; x += 13) {
                const uint32_t want = nat_want(x, y);

                if ((pixel(x, y) != want) && (bad++ < 4))
                    CHECK(0, "%s at %d,%d: %06X, expected %06X", t[i].what, x, y, pixel(x, y), want);
            }
        CHECK(!bad, "%s: %d pixels wrong", t[i].what, bad);
    }
    /* The display enable (srtctl bit 5) blanks the picture. */
    BOTH(native(1, 0, 0));
    BOTH(reg(0x138, 0x00));
    run_frames(2);
    CHECK(c->ext.blank, "display enable clear: blanked");
    CHECK(pixel(100, 100) == 0, "blanked: %06X", pixel(100, 100));
    BOTH(reg(0x138, 0x20));
    BOTH(p9100_pci_write(0, 0x41, 1, CFG65_MODESELECT, m));
}

/* The RGB528's 64x64 pointer (index 30h-36h, data from 100h) over the native picture. */
static void
test_cursor(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    const int  cx = 200, cy = 150;

    native(1, 0, 0);
    /* Cursor RAM: two bits a pixel, row of 16 bytes; 01 = colour 1 everywhere. */
    dac_idx(0x30, 0x00);
    for (int i = 0; i < 1024; i++)
        dac_idx(0x100 + i, 0x55);
    dac_idx(0x40, 0xff); /* colour 1 red */
    dac_idx(0x41, 0x00);
    dac_idx(0x42, 0x00);
    dac_idx(0x35, 0);
    dac_idx(0x36, 0);
    dac_idx(0x30, 0x0e); /* 64x64, X Windows mode... updt */
    dac_idx(0x31, cx & 0xff);
    dac_idx(0x32, cx >> 8);
    dac_idx(0x33, cy & 0xff);
    dac_idx(0x34, cy >> 8);
    dac_idx(0x30, 0x05); /* three colours, 64x64 */
    run_frames(2);
    CHECK(sv->dac_hwcursor.ena, "pointer on");
    CHECK(pixel(cx + 10, cy + 10) != nat_want(cx + 10, cy + 10), "pointer drawn at %d,%d: %06X", cx + 10, cy + 10,
          pixel(cx + 10, cy + 10));
    CHECK(pixel(cx - 5, cy - 5) == nat_want(cx - 5, cy - 5), "outside the pointer: %06X", pixel(cx - 5, cy - 5));
    dac_idx(0x30, 0x00);
    run_frames(2);
    CHECK(pixel(cx + 10, cy + 10) == nat_want(cx + 10, cy + 10), "pointer off: %06X", pixel(cx + 10, cy + 10));
    p9100_pci_write(0, 0x41, 1, CFG65_MODESELECT, m);
    (void) c;
}

/* A line is a quad of two points in oversized mode (NT 4's driver draws them so). It covers one pixel for every
   step along its longer axis, the nearest to the true line; the slopes here have no ties. */
static void
test_lines(void)
{
    p9100_t *p = main3;
    int      n = 0;

    p->sysconfig  = 6 << 20; /* 1024 bytes a line, 8 bpp */
    p->p_w_min    = 0;
    p->p_w_max    = 0x03ff01ff;
    p->draw_mode  = 0;
    p->pmask      = 0xffffffff;
    p->color[0]   = 0;
    p->color[1]   = 0x01010101;
    p->raster     = RASTER_OVERSIZED | 0xcc;
    p->prim       = PRIM_LINE;
    for (int a = 0; a < 128; a++) {
        const int k    = ((a & 31) - 16) & ~1;
        const int far  = (a & 64) ? -100 : 100;
        const int dx   = (a & 32) ? far : k * 6;
        const int dy   = (a & 32) ? k * 6 : far;
        int       bad  = 0;

        for (int swap = 0; swap < 2; swap++) {
            memset(p->fb, 0, 1024 * 256);
            p->x[swap]     = 120;
            p->y[swap]     = 120;
            p->x[swap ^ 1] = 120 + dx;
            p->y[swap ^ 1] = 120 + dy;
            p9100_cmd_quad(p);
            for (int y = 0; y < 256; y++) {
                for (int x = 0; x < 256; x++) {
                    const int major = (a & 32) ? (x - 120) : (y - 120);
                    const int minor = (a & 32) ? (y - 120) : (x - 120);
                    const int along = (far < 0) ? -major : major;
                    const int want  = (along >= 0) && (along <= 100) && (abs((minor * 100) - (along * k * 6)) < 50);

                    bad += p->fb[(y * 1024) + x] != want;
                }
            }
        }
        n += bad;
    }
    CHECK(!n, "oversized lines: %d pixels wrong", n);
}

/* Beige: a quad is clipped to the byte window as well as to the pixel window. */
static void
test_byte_window(void)
{
    p9100_t *p   = main3;
    int      bad = 0;

    p->sysconfig = (3 << 26) | (6 << 20); /* 1024 bytes a line, 16 bpp */
    p->p_w_min   = 0;
    p->p_w_max   = 0x01ff01ff;
    p->b_w_min   = 0x00140003; /* pixels 10 to 19, lines 3 to 8 */
    p->b_w_max   = 0x00270008;
    p->draw_mode = 0;
    p->pmask     = 0xffffffff;
    p->color[0]  = 0xffffffff;
    p->raster    = RASTER_OVERSIZED | 0xf0;
    p->prim      = PRIM_RECT;
    p->x[0] = p->y[0] = 0;
    p->x[1] = p->y[1] = 30;
    memset(p->fb, 0, 1024 * 40);
    p9100_cmd_quad(p);
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 40; x++) {
            const int want = (x >= 10) && (x <= 19) && (y >= 3) && (y <= 8);

            bad += (p->fb[(y * 1024) + (x * 2)] != (want ? 0xff : 0)) || (p->fb[(y * 1024) + (x * 2) + 1] != (want ? 0xff : 0));
        }
    CHECK(!bad, "quad in the byte window: %d pixels wrong", bad);
    p->b_w_min = 0;
    p->b_w_max = 0x1fff1fff;
}

/* Beige: a two-colour pattern's origin is added to the pixel's place: NT 4's driver loads the brush origin negated. */
static void
test_pattern_origin(void)
{
    p9100_t *p   = main3;
    int      bad = 0;

    p->pat_originx = (uint32_t) -9;
    p->pat_originy = (uint32_t) -3;
    p->raster      = RASTER_PAT_ENABLE | 0xf0;
    p->color[0]    = 0;
    p->color[1]    = 1;
    for (int i = 0; i < 4; i++)
        p->pattern[i] = i ? 0 : 0x00800000; /* only the pixel at 0, 0 */
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            uint32_t col = 0;

            p9100_pattern(p, x, y, &col);
            bad += col != (uint32_t) (((x & 7) == (9 & 7)) && ((y & 7) == 3));
        }
    CHECK(!bad, "pattern origin 9, 3: %d pixels wrong", bad);
    p->pat_originx = p->pat_originy = 0;
}

/* Beige: mem_config bits 15-13 divide the Viper SE's CRTC clock; the Papilio's is the RAMDAC's SCLK. The straps say
   which chip makes the clocks. */
static void
test_crtc_clock(void)
{
    p9100_t       *p       = main3;
    const uint32_t cfg     = p->vram_regs[1];
    const int      papilio = p->type == P9100_PAPILIO;
    double         tpc;

    CHECK(((p9100_reg_read(p, 0x198) >> 5) & 7) == (papilio ? 0u : 1u), "clock strap: %08X", p9100_reg_read(p, 0x198));
    BOTH(native(1, 0, 0));
    p9100_reg_write(p, 0x184, cfg & ~0xe000, 0xffffffff);
    tpc = p->core_tpc;
    for (int f = 1; f <= 4; f++) {
        const double want = papilio ? tpc : (tpc * (1 << f));

        p9100_reg_write(p, 0x184, (cfg & ~0xe000) | (f << 13), 0xffffffff);
        CHECK(fabs(p->core_tpc - want) < (want * 0.001), "mem_config clock divider %d: %.0f, expected %.0f", f,
              p->core_tpc, want);
    }
    p9100_reg_write(p, 0x184, cfg, 0xffffffff);
    BOTH(p9100_pci_write(0, 0x41, 1, CFG65_MODESELECT, m));
}

/* The VGA's 3C7h is the DAC state, whatever the RGB5xx's own choice (Miscellaneous Control 1 bit 5) between that and
   its palette address, which its registers in the memory aperture follow. */
static void
test_dac_ports(void)
{
    const uint8_t misc1 = ibm_rgb528_ramdac_get_indexed(sv->ramdac, 0x70);

    for (int state = 0; state < 2; state++) {
        ibm_rgb528_ramdac_out(0x3c9, 1, 0x00, sv->ramdac, sv);
        ibm_rgb528_ramdac_out(0x3c8, 1, 0x70, sv->ramdac, sv);
        ibm_rgb528_ramdac_out(0x3c6, 1, (misc1 & ~0x20) | (state ? 0x20 : 0x00), sv->ramdac, sv);
        DAC_PORTS_TEST(out, in, CHECK, 0);
        out(0x3c7, 0x54);
        CHECK(ibm_rgb528_ramdac_in(0x3c7, 0, sv->ramdac, sv) == (state ? 0x03 : 0x55), "the RAMDAC's own read index, format %d", state);
    }
    ibm_rgb528_ramdac_out(0x3c9, 1, 0x00, sv->ramdac, sv);
    ibm_rgb528_ramdac_out(0x3c8, 1, 0x70, sv->ramdac, sv);
    ibm_rgb528_ramdac_out(0x3c6, 1, misc1, sv->ramdac, sv);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("P9100_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("P9100_SHOW"))
        max_shown = atoi(getenv("P9100_SHOW"));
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
        BOTH(test_dac_ports());
        test_ports();
        test_lines();
        test_byte_window();
        test_pattern_origin();
        if (!legacy) {
            test_vga();
            test_interlace();
            test_native();
            test_crtc_clock();
            test_cursor();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
