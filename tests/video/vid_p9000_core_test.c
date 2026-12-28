/*
 * Beige: tests of the Weitek Power 9000 cards (the Diamond Viper VLB and PCI: an Oak OTI-087 VGA beside a Power 9000
 * and a Bt485, src/video/vid_oak_oti.c with the Power 9000 core of src/video/vid_p9100.c) on the new VGA core.
 *
 * The Oak's code is included as C; the Power 9000 is linked. With "legacy" as the first argument the card
 * runs on the old code and only the checks that hold for both run (the ports, the palette). On the core the
 * card also gets a twin on the old code with the same registers: width, height, line period, line count and
 * depth are compared with what the old code works out, and the picture with the Power 9000's frame buffer:
 * the Oak's VGA picture, the switch to the Power 9000 (sequencer 12h bit 4) and back, the native raster at
 * 8, 15, 16 and 32 bits a pixel through the Bt485, display enable (srtctl bit 5), the Bt485's pointer,
 * writes through the native space and the 64 KB window at A0000h (3CDh) seen on the next frame, and the
 * picture's pitch from sysconfig. The Viper PCI is driven through its own PCI space, its ports at 3A0h-3DFh and
 * its I/O block, and has tests of those (test_pci()).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_oak_oti.c"
#include "cpu.h"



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
uint32_t  mem_size = 8192;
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
#include "vid_io_count.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"
#define MAX_IO 16
static void   *io_owner[MAX_IO];
static uint8_t io_installed[MAX_IO][0x400];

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

    io_count(b, s, p, 1);
    (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol;
    for (int i = b; (i < (b + s)) && (i < 0x400); i++)
        io_installed[k][i]++;
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    const int k = io_slot(p);

    io_count(b, s, p, -1);
    (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol;
    for (int i = b; (i < (b + s)) && (i < 0x400); i++)
        if (io_installed[k][i])
            io_installed[k][i]--;
}


/* Bus master and physical memory: nothing behind them. */
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }


/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char *name;
    int         memory; /* MB of Power 9000 memory */
    int         pci;
} card_t;

static const card_t cards[] = {
    { "viper-1mb", 1 },
    { "viper-2mb", 2 },
    { "viper-pci-1mb", 1, 1 },
    { "viper-pci-2mb", 2, 1 },
};

static const card_t *card;
static int           legacy;
static oti_t        *m;     /* the card the helpers talk to */
static oti_t        *main3; /* the card under test */
static oti_t        *twin;  /* the same board on the old code (core runs only) */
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
static uint8_t      *shadow; /* what the test wrote to the Power 9000's frame buffer */
static uint32_t      fb_size;

#define NATIVE 0xa0000000u /* sequencer 12h bits 1:0 = 1, PCI base address 0 */
#define PCI_IO 0xe000      /* PCI base address 1 */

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
use(oti_t *c)
{
    m  = c;
    sv = &c->svga;
}

static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) &&
            ((mappings[i]->priv == m) || (mappings[i]->priv == sv) || (mappings[i]->priv == m->p9000)))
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
rd(uint32_t a)
{
    mem_mapping_t *mp = find(a);

    return mp ? mp->read_l(a, mp->priv) : 0xdeadbeef;
}

static void
out(uint16_t p, uint8_t v)
{
    if (m->viper_pci) {
        if (p & 0xc000) /* 43C6h is the I/O block's +4C6h, and so on */
            viper_pci_io_out(PCI_IO | ((p >> 4) & 0xc00) | (p & 0xff), v, m);
        else
            viper_pci_out(p, v, m);
    } else if (p & 0xc000)
        viper_dac_out(p, v, m);
    else
        OTI087_OUT(m)(p, v, m);
}

static uint8_t
in(uint16_t p)
{
    if (m->viper_pci)
        return (p & 0xc000) ? viper_pci_io_in(PCI_IO | ((p >> 4) & 0xc00) | (p & 0xff), m) : viper_pci_in(p, m);
    if (p & 0xc000)
        return viper_dac_in(p, m);
    return OTI087_IN(m)(p, m);
}

static void crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }

/* The Power 9000's page at A0000h, and whether that window is open. */
static void
window(int page, int open)
{
    if (m->viper_pci) {
        viper_pci_io_out(PCI_IO, page << 1, m);
        viper_pci_io_out(PCI_IO + 0x200, open, m);
    } else {
        out(0x3cd, page);
        seq(0x12, open ? 0x15 : 0x11);
    }
}

/* A Power 9000 register (the register half of its space, no byte swaps). */
static void reg(uint32_t off, uint32_t v) { wr(NATIVE + 0x100000 + off, v, 4); }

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
setup_regs(void)
{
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
    seq(0x12, 0x01); /* the Power 9000 at A0000000h, the VGA shown */
}

static oti_t *
make_card(const card_t *d, int old)
{
    oti_t *c;

    config_memory   = d->memory;
    vga_legacy_core = old;
    c               = device_add(d->pci ? &p9000_viper_pci_device : &p9000_viper_vlb_device);
    if (!c)
        return NULL;
    use(c);
    if (d->pci) {
        viper_pci_write(0, 0x13, 1, NATIVE >> 24, c);
        viper_pci_write(0, 0x15, 1, PCI_IO >> 8, c);
        viper_pci_write(0, 0x04, 1, 0x03, c);
    }
    setup_regs();
    return c;
}

/* The Power 9000's memory, through its space (its frame buffer is not the VGA's). */
static void
fill_fb(void)
{
    for (uint32_t i = 0; i < fb_size; i += 4) {
        uint32_t v = 0;

        /* The Power 9000 keeps a doubleword's bytes the other way round
           (sysconfig's swaps clear): written so, memory holds the shadow. */
        for (int k = 0; k < 4; k++)
            v |= (uint32_t) shadow[i + k] << ((3 - k) * 8);
        wr(NATIVE + 0x200000 + i, v, 4);
    }
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < (m->vram_size << 10); i++)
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
    fb_size = (uint32_t) d->memory << 20;
    free(shadow);
    shadow = malloc(fb_size);
    for (uint32_t i = 0; i < fb_size; i++)
        shadow[i] = (uint8_t) (((i * 2246822519u) >> 23) ^ (i >> 9));
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(d, 1);
    main3      = make_card(d, legacy);
    if (twin) {
        use(twin);
        fill_vram();
    }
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
    if (getenv("P9000_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d bpp %d; new htotal %d dots %d div %d vtotal %d w %d h %d bpp %d\n",
               what, o->htotal, o->hdisp, o->dispend, o->vtotal, o->bpp, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w,
               c->act_h, main3->svga.bpp);
}

/* ---- the Oak's VGA ---------------------------------------------------- */

static void
vga_640(void)
{
    static const uint8_t cr[0x19] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00,
                                      0x00, 0x00, 0x00, 0xea, 0x8c, 0xdf, 0x28, 0x00, 0xe7, 0x04, 0xe3, 0xff };

    crtc(0x11, 0x00);
    for (int i = 0; i < 0x19; i++)
        crtc(i, cr[i]);
    seq(4, 0x06);
    gdc(5, 0x00);
    attr(0x10, 0x01);
}

/* 3C7h reads the VGA's DAC state; the Bt485's address register stays at 43C7h (RS 0111). */
static void
test_dac_state(void)
{
    for (int idx = 0; idx < 256; idx += 85) { /* even and odd */
        BOTH(out(0x3c8, idx));
        CHECK(in(0x3c7) == 0, "3C7h is %02x after the write index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == idx, "3C8h is %02x after the write index %02x", in(0x3c8), idx);
        BOTH(out(0x3c7, idx));
        CHECK(in(0x3c7) == 3, "3C7h is %02x after the read index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == ((idx + 1) & 0xff), "3C8h is %02x after the read index %02x", in(0x3c8), idx);
    }
}

static void
test_ports(void)
{
    uint8_t v;

    /* The palette reads back from 3C7h's index, through the Bt485. */
    out(0x3c7, 0x41);
    for (int k = 0; k < 3; k++) {
        v = in(0x3c9);
        CHECK(v == pal_rgb[0x41][k], "palette 41h[%d] reads %02X, written %02X", k, v, pal_rgb[0x41][k]);
    }
    /* Sequencer 12h reads back what was written. */
    seq(0x12, 0x01);
    out(0x3c4, 0x12);
    v = in(0x3c5);
    CHECK(v == 0x01, "sequencer 12h reads %02X", v);
    /* The Power 9000's space is there: its frame buffer reads back. */
    fill_fb();
    CHECK(rd(NATIVE + 0x200000 + 0x100) == ((shadow[0x103]) | (shadow[0x102] << 8) | (shadow[0x101] << 16) | ((uint32_t) shadow[0x100] << 24)),
          "frame buffer word 100h reads %08X", rd(NATIVE + 0x200000 + 0x100));
}

static uint32_t
vga_want(int x, int y)
{
    /* Mode 12h's planes: bit 7 - x % 8 of each plane at offset y * 80 + x / 8. */
    const uint32_t a = (uint32_t) (y * 80 + x / 8);
    int            v = 0;

    for (int p = 0; p < 4; p++)
        v |= ((sv->vram[(a << 2) | p] >> (7 - (x & 7))) & 1) << p;
    return pal(v);
}

static void
test_vga(void)
{
    vgacore_t *c   = (vgacore_t *) sv->vgacore;
    int        bad = 0;

    BOTH(vga_640());
    BOTH(svga_recalctimings(sv));
    run_frames(2);
    compare_old("Oak 640x480x16");
    CHECK(!c->ext.fb, "the Oak's picture: not the frame buffer");
    for (int y = 0; y < 480; y += 41)
        for (int x = 0; x < 640; x += 17)
            if ((pixel(x, y) != vga_want(x, y)) && (bad++ < 4))
                CHECK(0, "Oak 640x480 at %d,%d: %06X, expected %06X", x, y, pixel(x, y), vga_want(x, y));
    CHECK(!bad, "Oak 640x480: %d pixels wrong", bad);
}

/* ---- the Power 9000 --------------------------------------------------- */

static int nat_bytes;
static int nat_bpp;
static int nat_pitch;

/* Sysconfig's pitch: up to three shifted powers (22:20, 19:17, 16:14). */
static uint32_t
pitch_bits(int pitch)
{
    uint32_t s = 0;
    int      f = 0;

    for (int b = 11; (b >= 5) && pitch && (f < 3); b--)
        if (pitch & (1 << b)) {
            s |= (uint32_t) (b - 4) << (20 - (f * 3));
            pitch -= 1 << b;
            f++;
        }
    return s;
}

/* The Power 9000's raster, w x 480, at bpp through the Bt485; pitch in bytes. */
static void
native(int bpp, int w, int pitch)
{
    const int bytes = (bpp + 7) / 8;
    const int cl    = (w * bytes) / 4; /* CRTC clocks (32 bits) a line */

    nat_bytes = (bpp == 15) ? 2 : bytes;
    nat_bpp   = bpp;
    nat_pitch = pitch;
    reg(0x004, pitch_bits(pitch));
    /* Blanking well over a microsecond: the old code clamps a shorter one. */
    reg(0x108, (uint32_t) (cl + 64 * bytes - 1));
    reg(0x10c, (uint32_t) (12 * bytes));
    reg(0x110, (uint32_t) (40 * bytes));
    reg(0x114, (uint32_t) (40 * bytes + cl));
    reg(0x120, 525);
    reg(0x124, 2);
    reg(0x128, 35);
    reg(0x12c, 515);
    reg(0x138, 0x20);
    switch (bpp) {
        case 8:
            out(0x83c8, 0x40);
            break;
        case 15:
            out(0x83c8, 0x20);
            break;
        case 16:
            out(0x83c8, 0x28);
            break;
        default:
            out(0x83c8, 0x00);
            break;
    }
    out(0x83c9, 0x20); /* the pixel port */
    seq(0x12, 0x11);   /* show the Power 9000 */
    fill_fb();         /* its space is mapped now */
}

static uint32_t
nat_want(int x, int y)
{
    const uint32_t a = (uint32_t) (y * nat_pitch + x * ((nat_bpp == 32) ? 4 : nat_bytes)) & (fb_size - 1);
    const uint8_t *b = &shadow[a];

    switch (nat_bpp) {
        default:
            return pal(b[0]);
        case 15:
            return t15[b[0] | (b[1] << 8)] & 0xffffff;
        case 16:
            return t16[b[0] | (b[1] << 8)] & 0xffffff;
        case 32:
            return (b[2] << 16) | (b[1] << 8) | b[0];
    }
}

static int
check_picture(const char *what, int w)
{
    int bad = 0;

    for (int y = 0; y < 480; y += 37)
        for (int x = 0; x < w; x += 13) {
            const uint32_t want = nat_want(x, y);

            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "%s at %d,%d: %06X, expected %06X", what, x, y, pixel(x, y), want);
        }
    CHECK(!bad, "%s: %d pixels wrong", what, bad);
    return bad;
}

static void
test_native(void)
{
    static const struct {
        int         bpp;
        int         w;
        int         pitch;
        const char *what;
    } t[] = {
        { 8, 640, 640, "native 640x480x8" },
        { 8, 640, 1024, "native 640x480x8, pitch 1024" },
        { 8, 800, 1024, "native 800x480x8, pitch 1024" },
        { 15, 640, 1280, "native 640x480x15" },
        { 16, 640, 1280, "native 640x480x16" },
        { 16, 640, 2048, "native 640x480x16, pitch 2048" },
        { 32, 640, 2560, "native 640x480x32" },
    };
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        if ((uint32_t) (t[i].pitch * 480) > fb_size)
            continue;
        BOTH(native(t[i].bpp, t[i].w, t[i].pitch));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        CHECK(c->ext.fb, "%s: on the frame buffer", t[i].what);
        compare_old(t[i].what);
        CHECK(c->act_w == t[i].w && c->act_h == 480, "%s: %dx%d", t[i].what, c->act_w, c->act_h);
        check_picture(t[i].what, t[i].w);
    }

    /* The display enable (srtctl bit 5) blanks the picture. */
    BOTH(native(8, 640, 640));
    BOTH(reg(0x138, 0x00));
    run_frames(2);
    CHECK(c->ext.blank, "display enable clear: blanked");
    CHECK(pixel(100, 100) == 0, "blanked: %06X", pixel(100, 100));
    BOTH(reg(0x138, 0x20));
    run_frames(2);
    CHECK(!c->ext.blank, "display enable set again: shown");

    /* The Oak's screen off (SR01 bit 5), which the Windows drivers set, blanks nothing here. */
    BOTH(seq(0x01, 0x21));
    run_frames(2);
    check_picture("Oak screen off under the Power 9000", 640);
    CHECK(!twin->svga.scrblank, "Oak screen off under the Power 9000: the old code blanks nothing either (%02X)", twin->svga.scrblank);
    BOTH(seq(0x01, 0x01));

    /* Under the Oak's own picture screen off blanks again, on both. */
    BOTH(seq(0x12, 0x01));
    BOTH(seq(0x01, 0x21));
    run_frames(2);
    CHECK(twin->svga.scrblank & 0x20, "Oak screen off under the Oak: the old code blanks");
    CHECK(pixel(100, 100) == 0, "Oak screen off under the Oak: blanked (%06X)", pixel(100, 100));
    BOTH(seq(0x01, 0x01));
    BOTH(seq(0x12, 0x11));
    run_frames(2);

    /* Back to the Oak, and to the Power 9000 again. */
    BOTH(seq(0x12, 0x01));
    run_frames(2);
    CHECK(!c->ext.fb, "sequencer 12h bit 4 clear: the Oak's picture");
    compare_old("back to the Oak");
    CHECK(pixel(100, 100) == vga_want(100, 100), "the Oak's picture again: %06X, expected %06X", pixel(100, 100),
          vga_want(100, 100));
    BOTH(seq(0x12, 0x11));
    run_frames(2);
    CHECK(c->ext.fb, "sequencer 12h bit 4 set: the Power 9000 again");
    check_picture("the Power 9000 again", 640);
}

/* Writes to the frame buffer show on the next frame, by the native space and by the window at A0000h. */
static void
test_writes(void)
{
    native(8, 640, 640);
    run_frames(1);
    /* A line through the native space. */
    for (int x = 0; x < 640; x += 4) {
        const uint32_t a = 200 * 640 + x;

        for (int k = 0; k < 4; k++)
            shadow[a + k] = (uint8_t) (0x83 - k); /* the dword's bytes the other way round */
        wr(NATIVE + 0x200000 + a, 0x83828180, 4);
    }
    run_frames(1);
    check_picture("after a native write", 640);
    CHECK(pixel(9, 200) == pal(0x82), "native write at 9,200: %06X, expected %06X", pixel(9, 200), pal(0x82));

    /* A page set but the window's enable clear, as the BIOS leaves them (VLB 3CDh bits 5:4 and sequencer 12h bit 2,
       PCI +000h bits 6:5 and +200h bit 0): the window is shut and a write
       to A0000h is the VGA's, not the frame buffer's. */
    window(0x20, 0);
    for (int x = 0; x < 640; x++)
        wr(0xa0000 + 60 * 640 + x, 0xee, 1);

    /* The enable set opens it: the page's 64 KB at A0000h; 20h is the frame buffer's first 64 KB. */
    window(0x20, 1);
    for (int x = 0; x < 640; x++) {
        const uint32_t a = 50 * 640 + x;

        shadow[a ^ 3] = (uint8_t) (x ^ 0x5a); /* a byte lands at its address ^ 3 */
        wr(0xa0000 + a, (uint8_t) (x ^ 0x5a), 1);
    }
    window(0x00, 0);
    run_frames(1);
    check_picture("after a window write", 640);
    CHECK(pixel(3, 50) == pal(0 ^ 0x5a), "window write at 3,50: %06X, expected %06X", pixel(3, 50), pal(0 ^ 0x5a));
    for (int x = 0; x < 640; x += 7)
        if (pixel(x, 60) != nat_want(x, 60)) {
            CHECK(0, "write with the window shut reached the frame buffer at %d,60: %06X", x, pixel(x, 60));
            break;
        }
}

/* How the Vipers' BIOS sizes the memory: with the two bank layout it writes doublewords through the drawing
   engine and reads them back in the frame buffer. The even ones must be there, or it tries again for ever; the
   odd ones tell 2 MB from 1 MB. */
static void
test_memory_size(int mb)
{
    static const uint32_t set[][2] = {
        { 0x0004, 0x00603000 }, { 0x0138, 0x000001e5 }, { 0x0184, 0x00000002 }, { 0x0188, 0x00000186 }, { 0x0190, 0x000000fa },
        { 0x0108, 0x0000014b }, { 0x010c, 0x00000021 }, { 0x0110, 0x00000041 }, { 0x0114, 0x00000141 }, { 0x0118, 0x00000000 },
        { 0x0120, 0x00000326 }, { 0x0124, 0x00000006 }, { 0x0128, 0x00000021 }, { 0x012c, 0x00000321 }, { 0x0130, 0x00000000 },
        { 0x80208, 0x000000ff }, { 0x8020c, 0x0000000a }, { 0x8020c, 0x00000000 }, { 0x80190, 0x00000000 },
        { 0x8018c, 0x00000000 }, { 0x80220, 0x00000000 }, { 0x80224, 0x0fff0fff }
    };
    const int n = 0x400;
    int       missing = 0;

    seq(0x12, 0x11);
    for (unsigned i = 0; i < sizeof(set) / sizeof(set[0]); i++)
        reg(set[i][0], set[i][1]);
    for (int pass = 0; pass < 2; pass++) {
        reg(0x80218, 0x0001cccc);
        reg(0x81098, 0);
        reg(0x810d8, 1);
        reg(0x80014, 0x00000400);
        for (int i = 0; i < (n - pass) * 2; i++)
            reg(0x8000c, pass ? 0xaaaaaaaa : 0x55555555);
    }
    for (int i = 0; i < 4; i++) {
        const uint32_t v    = rd(NATIVE + 0x200000 + (n - 2) * 8 + i * 4);
        const uint32_t want = (i < 2) ? 0xaaaaaaaa : 0x55555555;

        if (!(i & 1))
            CHECK(v == want, "memory size: even doubleword %d reads %08x, expected %08x", i, v, want);
        else
            missing += (v != want);
    }
    CHECK((missing != 0) == (mb == 1), "memory size: %d of 2 odd doublewords missing with %d MB", missing, mb);
    seq(0x12, 0x01);
}

/* The pixel the Power 9000 drew at x, y of a 640 bytes wide screen. */
static int
drawn(int x, int y)
{
    return (rd(NATIVE + 0x200000 + ((y * 640 + x) & ~3)) >> (24 - 8 * (x & 3))) & 0xff;
}

/* Quads: pixel centres lie at whole coordinates; one exactly on an edge is
   drawn when the inside is to its right (or below, on a level edge). */
static void
test_quad_edges(void)
{
    static const int shape[3][4][2] = {
        { { 100, 1 }, { 180, 151 }, { 1, 131 }, { 1, 131 } },   /* triangle */
        { { 210, 11 }, { 309, 31 }, { 290, 140 }, { 200, 101 } }, /* quad */
        { { 20, 200 }, { 90, 200 }, { 90, 240 }, { 20, 240 } }  /* rectangle */
    };

    native(8, 640, 640);
    reg(0x80190, 0);
    reg(0x80208, 0xff);
    reg(0x80220, 0);
    reg(0x80224, 0x1fff1fff);
    for (int s = 0; s < 3; s++) {
        int bad = 0;

        reg(0x80218, 0x0ff00);
        reg(0x80200, 0x11);
        reg(0x81318, 0);
        reg(0x81318, (320 << 16) | 256);
        rd(NATIVE + 0x100000 + 0x80008);
        reg(0x80200, 0x22);
        for (int i = 0; i < 4; i++)
            reg(0x812d8, ((uint32_t) shape[s][i][0] << 16) | shape[s][i][1]);
        rd(NATIVE + 0x100000 + 0x80008);
        for (int y = 0; y < 256; y++) {
            for (int x = 0; x < 320; x++) {
                int left = 0; /* edges at or to the left of the pixel */

                for (int i = 0; i < 4; i++) {
                    const int *a = shape[s][i];
                    const int *b = shape[s][(i + 1) & 3];

                    if ((y >= a[1]) == (y >= b[1]))
                        continue;
                    if (a[1] > b[1]) {
                        const int *c = a;
                        a            = b;
                        b            = c;
                    }
                    left += ((x - a[0]) * (b[1] - a[1])) >= ((y - a[1]) * (b[0] - a[0]));
                }
                bad += drawn(x, y) != ((left & 1) ? 0x22 : 0x11);
            }
        }
        CHECK(bad == 0, "quad %d: %d of 81920 pixels wrong", s, bad);
    }
}

/* The quad pattern: bit 15 is the leftmost pixel, and a set bit is a source of
   1. XFree86 fills 16 bpp rectangles with it (the low byte in the background
   register, at even addresses); NT 4's driver takes the same sense. */
static void
test_quad_pattern(void)
{
    int bad = 0;

    native(8, 640, 640);
    reg(0x80190, 0);
    reg(0x80208, 0xff);
    reg(0x80220, 0);
    reg(0x80224, 0x1fff1fff);
    reg(0x80210, 0);
    reg(0x80214, 0);
    reg(0x80200, 0x12); /* foreground: the high byte */
    reg(0x80204, 0x34); /* background: the low byte */
    reg(0x80218, 0x2f3c0);
    for (int i = 0; i < 32; i += 4)
        reg(0x80280 + i, 0xaaaaaaaa);
    reg(0x81318, (16 << 16) | 8);
    reg(0x81318, (48 << 16) | 24);
    rd(NATIVE + 0x100000 + 0x80008);
    for (int y = 8; y < 24; y++) {
        for (int x = 16; x < 48; x++)
            bad += drawn(x, y) != ((x & 1) ? 0x12 : 0x34);
    }
    CHECK(bad == 0, "quad pattern: %d of 512 pixels wrong", bad);
}

/* The Bt485's 32x32 pointer over the native picture. */
static void
test_cursor(void)
{
    const int cx = 200, cy = 150;

    native(8, 640, 640);
    out(0x43c8, 1); /* cursor colour 1: red */
    out(0x43c9, 63);
    out(0x43c9, 0);
    out(0x43c9, 0);
    out(0x3c8, 0); /* cursor RAM: plane 0 all ones, plane 1 all zeros: colour 1 */
    for (int i = 0; i < 128; i++)
        out(0x83c7, 0xff);
    for (int i = 0; i < 128; i++)
        out(0x83c7, 0x00);
    out(0xc3c8, (cx + 32) & 0xff);
    out(0xc3c9, (cx + 32) >> 8);
    out(0xc3c6, (cy + 32) & 0xff);
    out(0xc3c7, (cy + 32) >> 8);
    out(0x83c9, 0x21); /* three-colour pointer */
    run_frames(2);
    CHECK(sv->dac_hwcursor.ena, "pointer on");
    CHECK(pixel(cx + 10, cy + 10) == 0xff0000, "pointer at %d,%d: %06X", cx + 10, cy + 10, pixel(cx + 10, cy + 10));
    CHECK(pixel(cx - 5, cy - 5) == nat_want(cx - 5, cy - 5), "outside the pointer: %06X", pixel(cx - 5, cy - 5));
    CHECK(pixel(cx + 40, cy + 10) == nat_want(cx + 40, cy + 10), "right of the pointer: %06X", pixel(cx + 40, cy + 10));
    /* Its edges, to the pixel: 32x32 from (cx, cy). */
    CHECK(pixel(cx, cy) == 0xff0000, "pointer's top left %d,%d: %06X", cx, cy, pixel(cx, cy));
    CHECK(pixel(cx + 31, cy + 31) == 0xff0000, "pointer's bottom right: %06X", pixel(cx + 31, cy + 31));
    CHECK(pixel(cx - 1, cy + 5) == nat_want(cx - 1, cy + 5), "left of the pointer: %06X", pixel(cx - 1, cy + 5));
    CHECK(pixel(cx + 32, cy + 5) == nat_want(cx + 32, cy + 5), "just right of the pointer: %06X", pixel(cx + 32, cy + 5));
    CHECK(pixel(cx + 5, cy - 1) == nat_want(cx + 5, cy - 1), "above the pointer: %06X", pixel(cx + 5, cy - 1));
    CHECK(pixel(cx + 5, cy + 32) == nat_want(cx + 5, cy + 32), "below the pointer: %06X", pixel(cx + 5, cy + 32));
    out(0x83c9, 0x20);
    run_frames(2);
    CHECK(pixel(cx + 10, cy + 10) == nat_want(cx + 10, cy + 10), "pointer off: %06X", pixel(cx + 10, cy + 10));
}

/* The Viper PCI's own logic, on either core: its PCI space, what sequencer 12h bits 1:0 move, and memory and
   ports switched by the command register. */
static void
test_pci(void)
{
    static const uint8_t id[4] = { 0x0e, 0x10, 0x01, 0x90 };
    uint8_t              v;

    for (int i = 0; i < 4; i++)
        CHECK(viper_pci_read(0, i, 1, m) == id[i], "PCI %02x reads %02x", i, viper_pci_read(0, i, 1, m));

    /* How the BIOS tells this board from the VLB one: 45h and 22h don't both read back. */
    seq(0x12, 0x45);
    v = in(0x3c5);
    CHECK(v == 0x01, "sequencer 12h reads %02x after 45h", v);
    seq(0x12, 0x22);
    v = in(0x3c5);
    CHECK(v == 0x22, "sequencer 12h reads %02x after 22h", v);
    /* A VGA sequencer index is not 12h, whatever 3 bits it shares with it. */
    seq(0x02, 0x0f);
    seq(0x12, 0x03);
    out(0x3c4, 0x02);
    v = in(0x3c5);
    CHECK(v == 0x0f, "sequencer 2 reads %02x", v);

    /* 2: the Oak's index and data ports are at 3CEh and 3CFh; at 3DEh and 3DFh nothing answers. */
    seq(0x12, 0x02);
    out(0x3ce, 0x04);
    v = in(0x3cf);
    CHECK((v == 0x0f) && ((in(0x3ce) & 0x1f) == 0x04), "Oak index 4 through 3CFh reads %02x", v);
    CHECK((in(0x3de) == 0xff) && (in(0x3df) == 0xff) && (in(0x3cd) == 0xff), "3DEh, 3DFh or 3CDh answers");
    seq(0x12, 0x03);
    out(0x3ce, 0x08);
    CHECK(in(0x3cf) == 0xff, "graphics controller 8 reads %02x", in(0x3cf));

    /* 0: 46E8h is at 3C0h. The chip off: no ports but the board's, no memory. Then on again. */
    crtc(0x0f, 0x5a);
    seq(0x12, 0x00);
    out(0x3c0, 0x10); /* setup mode, off */
    seq(0x12, 0x01);  /* 102h is at 3C2h */
    out(0x3c2, 0x01);
    CHECK(in(0x3c2) == 0xff, "102h reads %02x with bit 0 set", in(0x3c2));
    out(0x3c2, 0x00);
    CHECK(in(0x3c2) == 0xfe, "102h reads %02x with bit 0 clear", in(0x3c2));
    out(0x3c2, 0x01);
    CHECK(in(0x3d5) == 0xff, "the chip off: 3D5h reads %02x", in(0x3d5));
    CHECK(!sv->mapping.enable, "the chip off: its memory answers");
    out(0x3c4, 0x12);
    CHECK(in(0x3c5) == 0x01, "the chip off: sequencer 12h reads %02x", in(0x3c5));
    seq(0x12, 0x00);
    out(0x3c0, 0x08);
    seq(0x12, 0x01);
    out(0x3d4, 0x0f);
    CHECK(in(0x3d5) == 0x5a, "the chip on again: 3D5h reads %02x", in(0x3d5));
    CHECK(sv->mapping.enable, "the chip on again: its memory doesn't answer");
    crtc(0x0f, 0x00);

    /* Memory off in the command register: nothing at A0000h or in the Power 9000's space, also once the
       window is moved; on again, it is where it was moved to. */
    viper_pci_write(0, 0x04, 1, 0x01, m);
    CHECK(!find(0xa0000) && !find(NATIVE + 0x200000), "memory off: something answers");
    gdc(6, 0x0e);
    CHECK(!find(0xb8000), "memory off: B8000h answers once graphics controller 6 is written");
    out(0x3c2, 0xe1);
    out(0x3c2, 0xe3);
    CHECK(!find(0xb8000), "memory off: B8000h answers once 3C2h is written");
    viper_pci_write(0, 0x04, 1, 0x03, m);
    CHECK(find(0xb8000) && !find(0xa0000), "memory on again: not at B8000h");
    gdc(6, 0x05);
    CHECK(find(0xa0000) && find(NATIVE + 0x200000), "memory on again: nothing at A0000h or in the Power 9000's space");

    /* The ports follow the command register, in monochrome too (on the old core 3B0h-3BFh stay). */
#define PCI_CMD(v)  viper_pci_write(0, 0x04, 1, (v), m)
#define PCI_MISC(v) out(0x3c2, (v))
    if (m->core)
        IO_COUNT_TEST(m, PCI_CMD, PCI_MISC, 0xe3, 1, CHECK);
#undef PCI_CMD
#undef PCI_MISC
}

/* The VGA ports of the OTI-067 and 077 when port 46E8h turns them off and on again, and the CRTC behind them in monochrome. */
static void
test_io_map(const device_t *dev, const char *name)
{
    oti_t  *c;
    uint8_t misc;
    uint8_t old;
    const card_t id = { .name = name }; /* for the messages */

    card            = &id;
    n_mappings      = 0;
    config_memory   = 512;
    vga_legacy_core = legacy;
    c               = device_add(dev);
    CHECK(c && (!!c->core == !legacy), "%s: which core", name);
    if (!c) {
        card = NULL;
        return;
    }
/* Only a change of bit 3 does anything: off first, so that each one maps the ports anew. */
#define IO_CMD(v)                              \
    do {                                       \
        oti_pos_out(0x46e8, 0, c);             \
        oti_pos_out(0x46e8, (v) ? 8 : 0, c);   \
        oti_pos_out(0x46e8, (v) ? 8 : 0, c);   \
    } while (0)
#define IO_MISC(v) OTI_OUT(c)(0x3c2, (v), c)
    misc = c->svga.miscout | 2; /* the RAM stays on */
    IO_CMD(3);
    IO_COUNT_TEST(c, IO_CMD, IO_MISC, misc, c->core, CHECK);
    IO_MISC(misc | 1);
    IO_CMD(3);
    IO_MISC(misc & ~1);
    OTI_OUT(c)(0x3b4, 0x0f, c);
    old = OTI_IN(c)(0x3b5, c);
    OTI_OUT(c)(0x3b5, 0x5a, c);
    CHECK(OTI_IN(c)(0x3b5, c) == 0x5a, "%s: CR0F through 3B5h: %02x", name, OTI_IN(c)(0x3b5, c));
    OTI_OUT(c)(0x3b5, old, c);
#undef IO_CMD
#undef IO_MISC
#define DAC_OUT(p, v) OTI_OUT(c)((p), (v), c)
#define DAC_IN(p)     OTI_IN(c)((p), c)
    DAC_PORTS_TEST(DAC_OUT, DAC_IN, CHECK, 0);
#undef DAC_OUT
#undef DAC_IN
    card = NULL;
    oti_close(c);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("P9000_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("P9000_SHOW"))
        max_shown = atoi(getenv("P9000_SHOW"));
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
        test_ports();
        test_dac_state();
        if (cards[i].pci)
            BOTH(test_pci());
        if (!legacy) {
            test_vga();
            test_native();
            test_writes();
            test_cursor();
        }
        BOTH(test_quad_edges());
        BOTH(test_quad_pattern());
        BOTH(test_memory_size(cards[i].memory));
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    test_io_map(&oti067_device, "oti067");
    test_io_map(&oti067_ama932j_device, "oti067_ama932j");
    test_io_map(&oti067_m300_device, "oti067_m300");
    test_io_map(&oti077_device, "oti077");
    test_io_map(&oti077_acer100t_device, "oti077_acer100t");
    test_io_map(&oti077_pcs44c_device, "oti077_pcs44c");
    test_io_map(&oti077_pb400_device, "oti077_pb400");
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
