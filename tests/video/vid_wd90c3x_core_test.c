/*
 * Beige: tests of the Western Digital WD90C31A and WD90C33 (src/video/vid_paradise.c, vid_wd90c31.c,
 * vid_wd90c33.c) on the new VGA core.
 *
 * The driver is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c, RAMDAC and
 * clock models. With "legacy" as the first argument the cards run on the old code and only the checks that hold
 * for both run (the ports, the palette, the engines in packed memory, the interrupts). On the core each card has a
 * twin on the old code with the same registers: width, height, line period, line count and depth are compared.
 * The memory organizations, the banks, the pictures at 4 to 24 bits a pixel, the drawing engines and the cursors
 * are checked against the data books' tables, written out here again.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_wd90c31.c"
/* Both engines are static functions of the same kind; only these tables have the same name. */
#define cursor_masks cursor_masks33
#include "../../src/video/vid_wd90c33.c"
#undef cursor_masks
/* What paradise_close() frees: a card freed with its core's state still set is a leak. */
static int  cores_left;
static void card_free(void *p);
#define free(p) card_free(p)
#include "../../src/video/vid_paradise.c"
#undef free
#include "cpu.h"

static int blits;

static void
card_free(void *p)
{
    if (((paradise_t *) p)->svga.vgacore)
        cores_left++;
    free(p);
}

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
const machine_t machines[] = { { .bus_flags = MACHINE_AT | MACHINE_VLB } };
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
static int irq9;
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) level; (void) irq_state; if (num & (1 << 9)) irq9 = set; }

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

uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int      config_memory;
static uint32_t bios_local;
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return bios_local; }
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

/* The paradise's other machines. */
void mca_add_to_slot(uint8_t (*rd)(uint16_t, void *), void (*wrt)(uint16_t, uint8_t, void *), uint8_t (*fb)(void *), void (*rst)(void *), void *priv, uint8_t slot)
{ (void) rd; (void) wrt; (void) fb; (void) rst; (void) priv; (void) slot; }
int rom_init_interleaved(rom_t *rom, const char *lo, const char *hi, uint32_t address, int size, int mask, int off, uint32_t flags)
{ (void) lo; (void) hi; return rom_init(rom, lo, address, size, mask, off, flags); }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* KB */
    int             local;  /* the BIOS option: the SpeedStar's DAC and clock, the AT&T DAC */
    int             c33;
} card_t;

static const card_t cards[] = {
    { "wd90c31-256", &paradise_wd90c31_device, 256, 0, 0 },
    { "wd90c31-512", &paradise_wd90c31_device, 512, 0, 0 },
    { "wd90c31-1m", &paradise_wd90c31_device, 1024, 0, 0 },
    { "speedstar24x", &paradise_wd90c31_device, 1024, 1, 0 },
    { "wd90c33-512", &paradise_wd90c33_device, 512, 0, 1 },
    { "wd90c33-1m", &paradise_wd90c33_device, 1024, 0, 1 },
    { "wd90c33-2m", &paradise_wd90c33_device, 2048, 0, 1 },
    { "wd90c33-vlb", &paradise_wd90c33_vlb_device, 1024, 0, 1 },
    { "wd90c33zz-2m", &paradise_wd90c33_device, 2048, 1, 1 },
};

static const card_t *card;
static int           legacy;
static paradise_t   *m;     /* the card the helpers talk to */
static paradise_t   *main3; /* the card under test */
static paradise_t   *twin;  /* the same board on the old code (core runs only) */
static svga_t       *sv;
static bitmap_t      bmp;
static int           failures;
static int           checks;
static int           max_shown = 60;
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

#define BOTH(stmt)       \
    do {                 \
        if (twin) {      \
            use(twin);   \
            stmt;        \
        }                \
        use(main3);      \
        stmt;            \
    } while (0)

static void
use(paradise_t *c)
{
    m  = c;
    sv = &c->svga;
}

static void    out(uint16_t p, uint8_t v) { PARADISE_OUT(m)(p, v, m); }
static uint8_t in(uint16_t p) { return PARADISE_IN(m)(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static uint8_t seq_in(int i) { out(0x3c4, i); return in(0x3c5); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }

static void
wr(uint32_t a, uint32_t v, int n)
{
    mem_mapping_t *mp = &sv->mapping;

    if ((a < mp->base) || (a >= (mp->base + mp->size)))
        return;
    if ((n == 4) && mp->write_l)
        mp->write_l(a, v, mp->priv);
    else if (n == 4) {
        mp->write_w(a, v, mp->priv);
        mp->write_w(a + 2, v >> 16, mp->priv);
    } else if (n == 2)
        mp->write_w(a, v, mp->priv);
    else
        mp->write_b(a, v, mp->priv);
}

static uint8_t rd(uint32_t a) { return sv->mapping.read_b(a, sv->mapping.priv); }

/* The engines' word ports. */
static void     ew(int port, uint16_t v) { if (card->c33) wd90c33_outw(0x23c0 + port, v, m->accel33); else wd90c31_outw(0x23c0 + port, v, m->accel); }
static uint16_t er(int port) { return card->c33 ? wd90c33_inw(0x23c0 + port, m->accel33) : wd90c31_inw(0x23c0 + port, m->accel); }
static void     ereg(int block, int index, int v) { ew(0, 0x1000 | block); ew(2, (index << 12) | (v & 0xfff)); }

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

/* PR1 bits 7:6 for the memory fitted. */
static int
pr1_mem(void)
{
    return (card->memory >= 1024) ? 0xc0 : ((card->memory == 512) ? 0x80 : 0x40);
}

/* One 256K x 16 memory, on half the data bus: the 512 KB WD90C31. */
static int half_bus(void) { return (card->memory == 512) && !card->c33; }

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
    /* The extensions: PR5, PR10, PR20. */
    gdc(0x0f, 0x05);
    crtc(0x29, 0x85);
    seq(0x06, 0x48);
    if (half_bus())
        seq(0x10, seq_in(0x10) | 0x20); /* PR30 bit 5: one 256K x 16 memory, a 16-bit path */
    gdc(0x0b, pr1_mem() | 0x04);
    gdc(0x0c, 0x02); /* VCLK2 */
    load_pal();
}

static paradise_t *
make_card(const card_t *d, int old)
{
    paradise_t *c;

    config_memory   = d->memory;
    bios_local      = d->local;
    vga_legacy_core = old;
    c               = device_add(d->dev);
    use(c);
    setup_regs();
    return c;
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < sv->vram_max; i++)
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
        bmp.dat       = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    n_mappings = 0;
    memset(io_owner, 0, sizeof(io_owner));
    memset(io_installed, 0, sizeof(io_installed));
    twin  = legacy ? NULL : make_card(d, 1);
    main3 = make_card(d, legacy);
    BOTH(fill_vram());
}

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
    /* The old code picks the SpeedStar's third clock for text and 640x480 (test_clock()). */
    if (!card->local || card->c33)
        CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f", what, newline, oldline);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
}

/* ---- the data books' memory tables ------------------------------------- */

static int ibm_map; /* PR16 bit 1 */

/* Chain 4: CPU address a to the byte of vram[] (WD90C31A tables 7-2 to 7-5, WD90C33 tables 7-2 to 7-6). */
static uint32_t
book_c4(uint32_t a)
{
    uint32_t ma;

    if (ibm_map)
        ma = (a & 0xfffc) | ((a >> 14) & 3);
    else if (card->c33)
        ma = a >> 2;
    else if (card->memory >= 1024)
        ma = (a & 0x3fffc) | ((a >> 18) & 3);
    else
        ma = (a & 0xfffc) | ((a >> 16) & 3) | ((card->memory == 512) ? ((a >> 2) & 0x10000) : 0);
    return ((ma << 2) | (a & 3)) & (sv->vram_max - 1);
}

/* Odd/even: the same, for the plane a's bit 0 picks. */
static uint32_t
book_oe(uint32_t a)
{
    uint32_t ma;

    if (card->memory >= 1024)
        ma = (a & 0x3fffe) | ((a >> 16) & 1);
    else
        ma = (a & 0xfffe) | ((a >> 16) & 1) | ((card->memory == 512) ? ((a >> 1) & 0x10000) : 0);
    return ((ma << 2) | (a & 1)) & (sv->vram_max - 1);
}

static void
set_bank(int ab, uint32_t a)
{
    gdc(ab ? 0x0a : 0x09, (a >> 12) & 0xff);
    if (card->c33) {
        const uint8_t bit = ab ? 0x80 : 0x40;

        seq(0x14, (sv->seqregs[0x14] & ~bit) | ((a & 0x100000) ? bit : 0));
    }
}

static uint32_t
cpu_size(void)
{
    return (uint32_t) card->memory << 10;
}

static void
packed_regs(void)
{
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(0x0e, 0x01);
    crtc(0x14, 0x40);
    crtc(0x17, 0xa3);
    if (card->memory == 2048)
        crtc(0x3e, 0x80);
}

static void
test_memory(void)
{
    static const uint32_t at[] = { 0x00000, 0x00001, 0x04002, 0x0c003, 0x0fffd, 0x10000, 0x18001, 0x24002, 0x3fff3, 0x45678, 0x7fffe,
                                   0x8abcd, 0xc4321, 0xfffff, 0x100000, 0x12abcd, 0x1fffff };

    packed_regs();

    /* The BIOSes' probe: with the 32-bit path (PR30 bit 5 clear) a 512 KB WD90C31 has no maps 2 and 3. A 512 KB
       WD90C33 has them: its BIOS never sets the bit. */
    seq(0x10, seq_in(0x10) & ~0x20);
    set_bank(0, 0);
    wr(0xa0001, 0xaa, 1);
    wr(0xa0002, 0x55, 1);
    CHECK(rd(0xa0001) == 0xaa, "32-bit path, map 1: %02X", rd(0xa0001));
    CHECK((rd(0xa0002) == 0x55) == !half_bus(), "32-bit path, map 2: %02X with %d KB", rd(0xa0002), card->memory);
    if (half_bus())
        seq(0x10, seq_in(0x10) | 0x20);

    for (int k = 0; k < (int) (sizeof(at) / sizeof(at[0])); k++) {
        const uint32_t a = at[k];

        if (a >= cpu_size())
            continue;
        set_bank(0, a & ~0xffffu);
        memset(sv->vram, 0, sv->vram_max);
        wr(0xa0000 | (a & 0xffff), 0x5a, 1);
        CHECK(sv->vram[book_c4(a)] == 0x5a, "chain 4 write at %05X: not at byte %05X", a, book_c4(a));
        CHECK(rd(0xa0000 | (a & 0xffff)) == 0x5a, "chain 4 read at %05X", a);
        /* PR0(B) for writes, PR0(A) for reads (PR31 bit 7). */
        seq(0x11, 0x80);
        set_bank(0, 0);
        set_bank(1, a & ~0xffffu);
        sv->vram[book_c4(a)] = 0;
        wr(0xa0000 | (a & 0xffff), 0xa5, 1);
        CHECK(sv->vram[book_c4(a)] == 0xa5, "PR0(B) write at %05X", a);
        if (a & ~0xffffu)
            CHECK(rd(0xa0000 | (a & 0xffff)) == 0, "PR31: reads go through PR0(A)");
        seq(0x11, 0x00);
        set_bank(1, 0);
        /* PR1 bit 3: PR0(B) is the window's lower half. */
        gdc(0x0b, pr1_mem() | 0x0c);
        set_bank(1, a & ~0x7fffu);
        sv->vram[book_c4(a)] = 0;
        wr(0xa0000 | (a & 0x7fff), 0xc3, 1);
        CHECK(sv->vram[book_c4(a)] == 0xc3, "PR0(B) lower half at %05X", a);
        gdc(0x0b, pr1_mem() | 0x04);
        set_bank(1, 0);
        set_bank(0, 0);
    }
    /* A bank in 4 KB steps. */
    memset(sv->vram, 0, sv->vram_max);
    set_bank(0, 0x13000);
    wr(0xa0123, 0x77, 1);
    CHECK(sv->vram[book_c4(0x13123)] == 0x77, "4 KB bank step");
    set_bank(0, 0);

    /* IBM's mapping whatever the memory (PR16 bit 1). */
    crtc(0x2f, 0x02);
    ibm_map = 1;
    memset(sv->vram, 0, sv->vram_max);
    wr(0xac003, 0x3c, 1);
    CHECK(sv->vram[book_c4(0xc003)] == 0x3c, "PR16 bit 1: IBM's place");
    ibm_map = 0;
    crtc(0x2f, 0x00);

    /* Odd/even. */
    seq(4, 0x02);
    gdc(5, 0x10);
    gdc(6, 0x06);
    crtc(0x14, 0x00);
    for (int k = 0; k < (int) (sizeof(at) / sizeof(at[0])); k++) {
        const uint32_t a = at[k];

        if ((a >= (cpu_size() >> 2)))
            continue;
        set_bank(0, a & ~0xffffu);
        memset(sv->vram, 0, sv->vram_max);
        wr(0xa0000 | (a & 0xffff), 0x5a, 1);
        CHECK(sv->vram[book_oe(a)] == 0x5a, "odd/even write at %05X: not at byte %05X", a, book_oe(a));
    }
    set_bank(0, 0);
    packed_regs();
}

/* ---- pictures ---------------------------------------------------------- */

/* 640x480 of the depth's bytes a pixel, the CRTC counting bytes. */
static void
mode_640(int bpp)
{
    static const uint8_t cr8[0x19] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00,
                                       0x00, 0x00, 0x00, 0xea, 0x0c, 0xdf, 0x50, 0x40, 0xe7, 0x04, 0xa3, 0xff };
    const int            bytes     = (bpp <= 8) ? 1 : ((bpp + 7) >> 3);

    out(0x3c2, 0xe3);
    gdc(0x0d, 0x00);
    crtc(0x11, 0x00);
    for (int i = 0; i < 0x19; i++)
        crtc(i, cr8[i]);
    crtc(0x3e, (card->memory == 2048) ? 0x80 : 0x00);
    crtc(0x2d, 0x00);
    if (bpp == 4) {
        crtc(0x13, 0x28);
        crtc(0x14, 0x00);
        crtc(0x17, 0xe3);
        seq(4, 0x06);
        gdc(5, 0x00);
        gdc(6, 0x05);
        gdc(0x0e, 0x00);
        attr(0x10, 0x01);
    } else {
        packed_regs();
        attr(0x10, 0x41);
        if (bytes > 1) {
            /* A byte a dot: the counts are the bytes'. 24 bits a pixel need a ninth
               bit of total, which only the WD90C33 has (PR18 bit 5). */
            const int total = ((bytes == 3) && !card->c33) ? 260 : (100 * bytes);
            const int show  = 80 * bytes;

            crtc(0x00, (total - 5) & 0xff);
            crtc(0x3e, sv->crtc[0x3e] | (((total - 5) & 0x100) >> 3));
            crtc(0x01, show - 1);
            crtc(0x02, show);
            crtc(0x03, 0x80 | ((total - 2) & 0x1f));
            crtc(0x04, show + 4);
            crtc(0x05, (((total - 2) & 0x20) << 2) | ((show + 12) & 0x1f));
            crtc(0x13, (0x50 * bytes) & 0xff);
        }
    }
    svga_recalctimings(sv);
}

static void
set_depth(int bpp)
{
    sv->bpp = (bpp <= 8) ? 8 : bpp;
}

static uint32_t
want_dot(uint32_t start, int pitch, int bpp, int x, int y)
{
    const int bytes = (bpp <= 8) ? 1 : ((bpp + 7) >> 3);
    uint32_t  v     = 0;

    if (bpp == 4) {
        const uint32_t ca = start + y * pitch + (x >> 3);
        uint8_t        c  = 0;

        for (int p = 0; p < 4; p++)
            c |= ((sv->vram[((ca << 2) | p) & (sv->vram_max - 1)] >> (7 - (x & 7))) & 1) << p;
        return pal(c);
    }
    for (int i = 0; i < bytes; i++)
        v |= (uint32_t) sv->vram[book_c4(start + y * pitch + x * bytes + i)] << (i * 8);
    switch (bpp) {
        case 8:
            return pal(v);
        case 15:
            return t15[v] & 0xffffff;
        case 16:
            return t16[v] & 0xffffff;
        default:
            return v & 0xffffff;
    }
}

static void
picture(const char *what, uint32_t start, int pitch, int bpp, int w, int h)
{
    for (int y = 0; y < h; y += 37)
        for (int x = 0; x < w; x += 43) {
            const uint32_t want = want_dot(start, pitch, bpp, x, y);

            CHECK(pixel(x, y) == want, "%s at %d,%d: %06X, expected %06X", what, x, y, pixel(x, y), want);
        }
}

static void
test_pictures(void)
{
    static const int bpps[] = { 4, 8, 15, 16, 24 };

    BOTH(fill_vram());
    for (int k = 0; k < 5; k++) {
        const int bpp   = bpps[k];
        const int bytes = (bpp <= 8) ? 1 : ((bpp + 7) >> 3);
        char      name[32];

        if ((bpp == 24) && !card->c33 && !card->local)
            continue; /* the SC11487 has no 24 bits a pixel */
        if ((bpp > 4) && ((uint32_t) (640 * 480 * bytes) > cpu_size()))
            continue;
        snprintf(name, sizeof(name), "640x480x%d", bpp);
        BOTH(set_depth(bpp); mode_640(bpp));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        compare_old(name);
        CHECK(((vgacore_t *) sv->vgacore)->act_w == 640, "%s: %d dots wide", name, ((vgacore_t *) sv->vgacore)->act_w);
        picture(name, 0, (bpp == 4) ? 80 : (((640 * bytes) >> 3) & 0xff) * 8, bpp, 640, 480);
    }
    BOTH(set_depth(8); mode_640(8));

    /* The start address: CR0C/0D, PR3 bits 4:3, the C33's PR18 bit 6, PR16 bits 4:3. */
    if (card->memory >= 512) {
        crtc(0x0c, 0x12);
        crtc(0x0d, 0x34);
        run_frames(2);
        picture("start 1234h", 0x1234 * 4, 640, 8, 640, 200);
    }
    if (card->memory >= 1024) {
        gdc(0x0d, 0x08);
        run_frames(2);
        picture("PR3 start", 0x11234 * 4, 640, 8, 640, 480);
        gdc(0x0d, 0x00);
        crtc(0x2f, 0x08);
        run_frames(2);
        picture("PR16 offset", 0x11234 * 4, 640, 8, 640, 480);
        crtc(0x2f, 0x00);
    }
    if (card->memory == 2048) {
        crtc(0x3e, 0xc0);
        run_frames(2);
        picture("the second megabyte", 0x41234 * 4, 640, 8, 640, 480);
        crtc(0x2f, 0x08);
        run_frames(2);
        picture("PR16's offset in the second megabyte", 0x51234 * 4, 640, 8, 640, 480);
        crtc(0x2f, 0x00);
        /* The counter passes from the first into the second. */
        gdc(0x0d, 0x18);
        crtc(0x3e, 0x80);
        crtc(0x0c, 0xf0);
        crtc(0x0d, 0x00);
        run_frames(2);
        picture("across the megabytes", 0x3f000 * 4, 640, 8, 640, 480);
        gdc(0x0d, 0x00);
    }
    crtc(0x0c, 0);
    crtc(0x0d, 0);
}

/* The registers past the VGA's timing: PR18, PR14. */
static void
test_timing(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        vt;
    int        ht;

    BOTH(set_depth(8); mode_640(8));
    vt = c->vtotal;
    ht = c->htotal;
    BOTH(crtc(0x3e, sv->crtc[0x3e] | 0x1f));
    CHECK(c->vtotal == vt + 0x400, "PR18 bit 0: %d lines, %d before", c->vtotal, vt);
    CHECK(c->vdispend == 480 + 0x400, "PR18 bit 1: %d", c->vdispend);
    CHECK(c->vsync_start >= 0x400, "PR18 bit 2: %d", c->vsync_start);
    CHECK(c->vblank_start >= 0x400, "PR18 bit 3: %d", c->vblank_start);
    CHECK(c->line_compare >= 0x400, "PR18 bit 4: %d", c->line_compare);
    CHECK(c->vtotal == twin->svga.vtotal, "PR18: %d lines, the old code %d", c->vtotal, twin->svga.vtotal);
    BOTH(crtc(0x3e, sv->crtc[0x3e] & ~0x1f));
    crtc(0x3e, sv->crtc[0x3e] | 0x20);
    CHECK(c->htotal == ht + (card->c33 ? 0x100 : 0), "PR18 bit 5: %d characters, %d before", c->htotal, ht);
    crtc(0x3e, sv->crtc[0x3e] & ~0x20);

    /* The locks (PR18's notes). */
    crtc(0x11, 0x8c);
    crtc(0x3e, 0x1f);
    CHECK((crtc_in(0x3e) & 0x1f) == 0x10, "PR18 behind CR11 bit 7: %02X", crtc_in(0x3e));
    gdc(0x0d, 0x02);
    crtc(0x3e, 0x1f);
    CHECK((crtc_in(0x3e) & 0x1f) == 0x12, "PR18 bit 1 with PR3 bit 1: %02X", crtc_in(0x3e));
    gdc(0x0d, 0x00);
    crtc(0x11, 0x0c);
    crtc(0x3e, 0x00);
    gdc(0x0d, 0x01);
    crtc(0x3e, 0x1f);
    CHECK((crtc_in(0x3e) & 0x1f) == 0x12, "PR18 behind PR3 bit 0: %02X", crtc_in(0x3e));
    gdc(0x0d, 0x00);
    crtc(0x3e, 0x00);

    /* PR14 bit 5: interlaced. */
    BOTH(mode_640(8); crtc(0x2d, 0x20));
    run_frames(3);
    CHECK(c->ext.ilace && (c->act_h == 960), "PR14 bit 5: %d lines high", c->act_h);
    BOTH(crtc(0x2d, 0x00));

    /* PR20: three of its bits open the sequencer's extensions. */
    seq(0x12, 0x00);
    seq(0x06, 0xef);
    seq(0x12, 0x01);
    CHECK((out(0x3c4, 0x12), in(0x3c4)) == 0x12, "PR20 at EFh is open (X1X01XXXb): a six bit index");
    CHECK(seq_in(0x12) == 0x01, "PR20 at EFh: PR32 written");
    seq(0x06, 0x00);
    CHECK((out(0x3c4, 0x12), in(0x3c4)) == 0x02, "PR20 shut: a three bit index");
    seq(0x06, 0x48);
    seq(0x12, 0x00);
    CHECK((crtc_in(0x36) == '3') && (crtc_in(0x37) == (card->c33 ? '3' : '1')), "the name");
}

static void
test_ports(void)
{
    const int k = io_slot(m);
    uint8_t   v;

    CHECK(io_installed[k][0x3c0] && io_installed[k][0x3da], "3C0h and 3DAh are installed");
    if (main3->core)
        CHECK(io_installed[k][0x3ba], "the core decodes 3BAh: it is installed");
    out(0x3c2, 0xe2);
    v = in(0x3ba);
    CHECK(v != 0xff, "mono status read %02X", v);
    CHECK(io_installed[k][0x3ba] == 1, "3BAh stays installed");
    out(0x3c2, 0xe3);

    out(0x3c7, 0x41);
    for (int j = 0; j < 4; j++) {
        const uint8_t want = pal_rgb[0x41 + (j / 3)][j % 3];

        v = in(0x3c9);
        CHECK(v == want, "palette byte %d from 41h reads %02X, written %02X", j, v, want);
    }
}

/* ---- the RAMDACs ------------------------------------------------------- */

static void
dac_command(uint8_t v)
{
    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    /* The MU9C1880 shows its command register, then its ID, before it takes one. */
    if (card->local && !card->c33) {
        in(0x3c6);
        in(0x3c6);
    }
    out(0x3c6, v);
}

static void
test_dac(void)
{
    static const struct {
        int     c33, local;
        uint8_t v;
        int     bpp;
    } cmd[] = {
        { 0, 0, 0xa0, 15 }, { 0, 0, 0xe0, 16 }, { 0, 1, 0xa0, 15 }, { 0, 1, 0x9e, 24 },
        { 1, 0, 0x80, 15 }, { 1, 0, 0xe0, 16 }, { 1, 0, 0x60, 24 }, { 1, 1, 0x80, 15 }, { 1, 1, 0xc0, 16 }, { 1, 1, 0xe0, 24 },
    };

    for (int i = 0; i < (int) (sizeof(cmd) / sizeof(cmd[0])); i++) {
        if ((cmd[i].c33 != card->c33) || (cmd[i].local != card->local))
            continue;
        BOTH(dac_command(cmd[i].v));
        CHECK(sv->bpp == cmd[i].bpp, "DAC command %02Xh: %d bits a pixel, expected %d", cmd[i].v, sv->bpp, cmd[i].bpp);
        BOTH(dac_command(0x00));
        CHECK(sv->bpp == 8, "DAC command 00h: %d bits a pixel", sv->bpp);
    }
    in(0x3c8); /* the mask again, not the command */
    out(0x3c6, 0xff);
    /* PR16 bit 0 shuts the DAC's writes. */
    if (main3->core) {
        crtc(0x2f, 0x01);
        out(0x3c8, 0x10);
        for (int k = 0; k < 3; k++)
            out(0x3c9, 0x2a);
        crtc(0x2f, 0x00);
        out(0x3c7, 0x10);
        CHECK(in(0x3c9) == pal_rgb[0x10][0], "PR16 bit 0: the palette was written");
    }
    load_pal();
}

/* ---- the drawing engines ----------------------------------------------- */

/* A solid rectangle at pixel x, y (or at a linear address on the C31). */
static void
fill_rect(int packed, uint32_t base, int pitch, int x, int y, int w, int h, uint8_t color)
{
    if (card->c33) {
        ereg(3, 0, 0);
        ereg(3, 1, pitch);
        ereg(3, 2, color);
        ereg(3, 10, 0xff);
        ereg(1, 1, packed ? 0x400 : 0x000);
        ereg(1, 8, 0x300);
        ereg(1, 9, 0);
        ereg(1, 10, 0xfff);
        ereg(1, 11, 0);
        ereg(1, 12, 0xfff);
        ereg(1, 4, x);
        ereg(1, 5, y);
        ereg(1, 6, w - 1);
        ereg(1, 7, h - 1);
        ereg(1, 0, 0x210);
    } else {
        const uint32_t dst = base + y * pitch + x;

        ereg(1, 4, dst);
        ereg(1, 5, dst >> 12);
        ereg(1, 6, w);
        ereg(1, 7, h);
        ereg(1, 8, pitch);
        ereg(1, 9, 0x300);
        ereg(1, 10, color);
        ereg(1, 14, 0xff);
        ereg(1, 1, 0);
        ereg(1, 0, 0x808 | (packed ? 0x100 : 0));
    }
}

static void
test_engine(void)
{
    /* Packed: every byte in the rectangle, and no other. */
    BOTH(set_depth(8); mode_640(8); fill_vram());
    if (main3->core)
        run_frames(3); /* what is unchanged is skipped now */
    fill_rect(1, 0, 640, 101, 53, 37, 11, 0x6b);
    for (int y = 50; y < 70; y++)
        for (int x = 95; x < 145; x++) {
            const int      in_it = (x >= 101) && (x < 138) && (y >= 53) && (y < 64);
            const uint32_t a     = main3->core ? book_c4(y * 640 + x) : (uint32_t) (y * 640 + x);

            CHECK((sv->vram[a] == 0x6b) == (in_it || ((uint8_t) ((a * 2654435761u) >> 24) == 0x6b)), "packed fill at %d,%d", x, y);
        }
    if (main3->core) {
        run_frames(1);
        CHECK(pixel(101, 53) == pal(0x6b), "the filled dot 101,53 shows as %06X", pixel(101, 53));
        CHECK(pixel(137, 63) == pal(0x6b), "the filled dot 137,63 shows as %06X", pixel(137, 63));
        picture("after the fill", 0, 640, 8, 640, 100);
    }

    /* Planar. */
    BOTH(mode_640(4); fill_vram());
    if (main3->core)
        run_frames(3);
    fill_rect(0, 0, 640, 203, 91, 30, 5, 0x0a);
    if (main3->core) {
        run_frames(1);
        for (int x = 195; x < 245; x++)
            CHECK(pixel(x, 93) == want_dot(0, 80, 4, x, 93), "planar at %d", x);
        CHECK(pixel(203, 91) == pal(0x0a), "planar fill's first dot %06X", pixel(203, 91));
        CHECK(pixel(232, 95) == pal(0x0a), "planar fill's last dot %06X", pixel(232, 95));
    }

    /* Text: the engine goes by the CRTC's word mode (tables 7-2 to 7-6, the CRT/BITBLT columns). */
    if (main3->core) {
        crtc(0x14, 0x1f);
        crtc(0x17, 0xa3);
        seq(4, 0x02);
        gdc(6, 0x0e);
        gdc(0x0e, 0x00);
        memset(sv->vram, 0, sv->vram_max);
        fill_rect(1, 0, 320, 4, 0, 1, 1, 0x41); /* map 0 of the second counter address */
        CHECK(sv->vram[2 << 2] == 0x41, "text: the engine's address 1 is the CPU's 2");
        gdc(5, 0x10);
        CHECK(rd(0xb8002) == 0x41, "text: the CPU reads %02X", rd(0xb8002));
        packed_regs();
        gdc(6, 0x05);
    }
    BOTH(mode_640(8));
}

/* Screen to screen, and a host transfer. */
static void
test_transfer(void)
{
    BOTH(set_depth(8); mode_640(8); fill_vram());
#define AT(x, y) sv->vram[main3->core ? book_c4((y) * 640 + (x)) : (uint32_t) ((y) * 640 + (x))]
    if (card->c33) {
        fill_rect(1, 0, 640, 0, 0, 1, 1, 0x11);
        ereg(1, 2, 20);
        ereg(1, 3, 10);
        ereg(1, 4, 300);
        ereg(1, 5, 40);
        ereg(1, 6, 15);
        ereg(1, 7, 7);
        ereg(1, 0, 0x200);
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 16; x++)
                CHECK(AT(300 + x, 40 + y) == AT(20 + x, 10 + y), "copy at %d,%d", x, y);
        /* Host data through display memory (Control Register 2 bit 3), then as memory again. */
        ereg(1, 1, 0x408);
        ereg(1, 2, 0);
        ereg(1, 4, 64);
        ereg(1, 5, 99);
        ereg(1, 6, 7);
        ereg(1, 7, 0);
        ereg(1, 0, 0x220);
        CHECK(er(0x0e) & 0x80, "the engine waits for its data");
        wr(0xa8000, 0x44332211, 4);
        wr(0xa8000, 0x6655, 2);
        wr(0xa8002, 0x77, 1);
        wr(0xa8003, 0x88, 1);
        CHECK(!(er(0x0e) & 0x80), "the engine is done");
        for (int x = 0; x < 8; x++)
            CHECK(AT(64 + x, 99) == 0x11 * (x + 1), "host data %d: %02X", x, AT(64 + x, 99));
        set_bank(0, 0);
        wr(0xa0000, 0x99, 1);
        CHECK(AT(0, 0) == 0x99, "memory again after the transfer");
        ereg(1, 1, 0x400);
        /* The interrupt. */
        ew(0x0e, 0x100);
        fill_rect(1, 0, 640, 0, 0, 1, 1, 0x11);
        CHECK(irq9 == 1, "the engine's interrupt");
        ew(0x0e, 0x000);
        CHECK(irq9 == 0, "the interrupt cleared");
    } else {
        const uint32_t src = 10 * 640 + 20;
        const uint32_t dst = 40 * 640 + 300;

        fill_rect(1, 0, 640, 0, 0, 1, 1, 0x11);
        ereg(1, 2, src);
        ereg(1, 3, src >> 12);
        ereg(1, 4, dst);
        ereg(1, 5, dst >> 12);
        ereg(1, 6, 16);
        ereg(1, 7, 8);
        ereg(1, 0, 0x900);
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 16; x++)
                CHECK(AT(300 + x, 40 + y) == AT(20 + x, 10 + y), "copy at %d,%d", x, y);
        ereg(1, 2, 0);
        ereg(1, 3, 0);
        ereg(1, 4, 99 * 640 + 64);
        ereg(1, 5, (99 * 640 + 64) >> 12);
        ereg(1, 6, 8);
        ereg(1, 7, 1);
        ereg(1, 0, 0x902);
        ew(4, 0x2211);
        ew(4, 0x4433);
        ew(4, 0x6655);
        ew(4, 0x8877);
        for (int x = 0; x < 8; x++)
            CHECK(AT(64 + x, 99) == 0x11 * (x + 1), "host data %d: %02X", x, AT(64 + x, 99));
        /* A pattern from the host: a doubleword a line, whatever the width. */
        for (int back = 0; back < 2; back++) {
            uint32_t at = back ? (111 * 640 + 73) : (110 * 640 + 64);

            ereg(1, 1, 0x010);
            ereg(1, 4, at);
            ereg(1, 5, at >> 12);
            ereg(1, 6, 10);
            ereg(1, 7, 2);
            ereg(1, 0, back ? 0xd02 : 0x902);
            for (int y = 0; y < 2; y++) {
                ew(0, 0x1001);
                CHECK(er(2) & 0x800, "the engine waits for line %d", y);
                ew(4, 0x2211 + 0x4444 * y);
                ew(4, 0x4433 + 0x4444 * y);
            }
            CHECK(!(er(2) & 0x800), "the pattern is done");
            for (int y = 0; y < 2; y++)
                for (int x = 0; x < 10; x++) {
                    uint32_t a = back ? (at - y * 640 - x) : (at + y * 640 + x);
                    int      i = (back ? -x : x) & 3; /* the source register: the first pixel */

                    CHECK(AT(a % 640, a / 640) == 0x11 * (i + 1) + 0x44 * y, "host pattern %d,%d: %02X", x, y, AT(a % 640, a / 640));
                }
        }
        ereg(1, 1, 0x400);
        ereg(1, 0, 0x908);
        CHECK(irq9 == 1, "the engine's interrupt");
        ereg(1, 1, 0x000);
        CHECK(irq9 == 0, "the interrupt cleared");
    }
#undef AT
}

/* ---- the cursor -------------------------------------------------------- */

static void
cursor_regs(int ctl, int x, int y, int org, uint32_t col)
{
    if (card->c33) {
        for (int i = 0; i < 3; i++) {
            /* primary, secondary, auxiliary: a byte of col each, the same in all three bytes */
            for (int k = 0; k < 3; k++)
                ereg(2, 3 + i * 3 + k, (col >> (i * 8)) & 0xff);
        }
        ereg(2, 1, 0x1000 * 0 + 0xc00);
        ereg(2, 2, 0x1c);
        ereg(2, 0x0c, org);
        ereg(2, 0x0d, x);
        ereg(2, 0x0e, y);
    } else {
        ereg(2, 3, col & 0xff);
        ereg(2, 4, (col >> 8) & 0xff);
        ereg(2, 8, (col >> 16) & 0xff);
        ereg(2, 1, 0xc00);
        ereg(2, 2, 0x1c);
        ereg(2, 5, org);
        ereg(2, 6, x);
        ereg(2, 7, y);
    }
    ereg(2, 0, ctl);
}

#define CUR_AT 0x1cc00u /* the pattern's address, in counter addresses */

/* Column c of row r has code (c + r) & 3; its AND bit is bit 1. */
static void
load_cursor(int size)
{
    for (int r = 0; r < size; r++)
        for (int b = 0; b < (size >> 3); b++) {
            const uint32_t a = ((CUR_AT + ((r * (size >> 3)) >> 1)) << 2) + (((r * (size >> 3)) & 1) << 1) + b * 2;
            uint8_t        am = 0;
            uint8_t        xm = 0;

            for (int i = 0; i < 8; i++) {
                const int code = (b * 8 + i + r) & 3;

                am |= (code >> 1) << (7 - i);
                xm |= (code & 1) << (7 - i);
            }
            if (sv->bpp >= 8 && (sv->crtc[0x14] & 0x40)) {
                sv->vram[book_c4(a)]     = am;
                sv->vram[book_c4(a + 1)] = xm;
            } else {
                sv->vram[a & (sv->vram_max - 1)]       = am;
                sv->vram[(a + 1) & (sv->vram_max - 1)] = xm;
            }
        }
}

static int
cursor_code(int c, int r)
{
    return (c + r) & 3;
}

/* A dot under the cursor: the byte (8 bits a pixel) the DAC gets. */
static uint8_t
cursor_mix(int code, int mode, uint8_t under, uint32_t col)
{
    switch (code) {
        case 0:
            return mode ? (col >> 8) : 0x00;
        case 1:
            return mode ? col : 0xff;
        case 2:
            return under;
        default:
            if (mode == 3)
                return col >> 16;
            return ~(under ^ ((mode == 2) ? (col >> 16) : 0));
    }
}

static void
test_cursor(void)
{
    const uint32_t col = 0x5a3c81;

    if (card->memory < 1024)
        return;
    BOTH(set_depth(8); mode_640(8); fill_vram());
    for (int mode = 0; mode < 4; mode++)
        for (int big = 0; big < 2; big++) {
            const int size = big ? 64 : 32;

            load_cursor(size);
            cursor_regs(0x800 | (big << 9) | (mode << 5), 203, 77, (3 << 6) | 5, col);
            run_frames(2);
            for (int r = -1; r <= size; r += 3)
                for (int c = -1; c <= size; c++) {
                    const int     x     = 203 - 5 + c;
                    const int     y     = 77 - 3 + r;
                    const uint8_t under = sv->vram[book_c4(y * 640 + x)];
                    const int     on    = (r >= 0) && (r < size) && (c >= 0) && (c < size);
                    const uint8_t v     = on ? cursor_mix(cursor_code(c, r), mode, under, col) : under;

                    CHECK(pixel(x, y) == pal(v), "cursor mode %d, %d dots, at %d,%d: %06X, expected %06X", mode, size, c, r,
                          pixel(x, y), pal(v));
                }
        }
    /* Plane protection: the auxiliary colour's two high bits, or four with AR10 bit 7. */
    for (int p = 0; p < 2; p++) {
        const uint8_t keep = p ? 0xf0 : 0xc0;

        attr(0x10, p ? 0xc1 : 0x41);
        cursor_regs(0x800 | 0x200 | 0x100 | (1 << 5), 203, 77, 0, col);
        run_frames(2);
        for (int c = 0; c < 8; c++) {
            const uint8_t under = sv->vram[book_c4(77 * 640 + 203 + c)];
            uint8_t       v     = cursor_mix(cursor_code(c, 0), 1, under, col);

            if (cursor_code(c, 0) == 3)
                v = (v & ~keep) | ((col >> 16) & keep);
            CHECK(pixel(203 + c, 77) == pal(v), "protection %d, column %d: %06X, expected %06X", p, c, pixel(203 + c, 77), pal(v));
        }
    }
    attr(0x10, 0x41);
    /* Off the top and the left. */
    cursor_regs(0x800 | 0x200 | (3 << 5), 4, 2, (10 << 6) | 20, col);
    run_frames(2);
    for (int c = 16; c < 64; c++) {
        const uint8_t v = cursor_mix(cursor_code(c, 8 + 5), 3, sv->vram[book_c4(5 * 640 + c - 16)], col);

        CHECK(pixel(c - 16, 5) == pal(v), "off the corner, column %d", c);
    }
    /* A move in the picture takes effect with the next frame. */
    cursor_regs(0x800 | 0x200 | (3 << 5), 100, 100, 0, col);
    run_frames(2);
    run_lines(120);
    ereg(2, card->c33 ? 0x0e : 7, 300);
    run_lines(((vgacore_t *) sv->vgacore)->vtotal - 120);
    CHECK(pixel(101, 150) == pal(cursor_mix(cursor_code(1, 50), 3, sv->vram[book_c4(150 * 640 + 101)], col)),
          "moved in the middle of a frame: its lower half is gone");
    run_frames(1);
    CHECK(pixel(101, 150) == pal(sv->vram[book_c4(150 * 640 + 101)]), "the old place is drawn again");
    CHECK(pixel(101, 300) == pal(cursor_mix(cursor_code(1, 0), 3, 0, col)), "the new place");
    /* A new pattern address waits for the control register. */
    ereg(2, 1, 0x000);
    run_frames(2);
    CHECK(pixel(101, 300) == pal(cursor_mix(cursor_code(1, 0), 3, 0, col)), "the pattern's address waits");
    cursor_regs(0, 100, 100, 0, col);
    run_frames(2);
    picture("cursor off", 0, 640, 8, 640, 480);

    /* 16 colours: past the attribute controller. */
    BOTH(mode_640(4); fill_vram());
    load_cursor(64);
    cursor_regs(0x800 | 0x200 | (1 << 5), 100, 100, 0, col);
    run_frames(2);
    CHECK(pixel(100, 100) == pal((col >> 8) & 0xff), "planar, secondary: %06X", pixel(100, 100));
    CHECK(pixel(101, 100) == pal(col & 0xff), "planar, primary: %06X", pixel(101, 100));
    cursor_regs(0, 0, 0, 0, col);

    /* 16 bits a pixel. The C31's columns are bytes, the C33's pixels. */
    BOTH(set_depth(16); mode_640(16); fill_vram());
    load_cursor(64);
    cursor_regs(0x800 | 0x200 | (3 << 5), card->c33 ? 100 : 200, 100, 0, col);
    run_frames(2);
    if (card->c33) {
        CHECK(pixel(100, 100) == (t16[0x3c3c] & 0xffffff), "16 bpp, secondary: %06X", pixel(100, 100));
        CHECK(pixel(101, 100) == (t16[0x8181] & 0xffffff), "16 bpp, primary: %06X", pixel(101, 100));
        CHECK(pixel(102, 100) == want_dot(0, 1280, 16, 102, 100), "16 bpp, transparent");
        CHECK(pixel(103, 100) == (t16[0x5a5a] & 0xffffff), "16 bpp, auxiliary: %06X", pixel(103, 100));
    } else {
        CHECK(pixel(100, 100) == (t16[0x813c] & 0xffffff), "16 bpp, secondary and primary: %06X", pixel(100, 100));
        CHECK((pixel(101, 100) & 0xf80000) == (t16[0x5a00] & 0xf80000), "16 bpp, the high byte auxiliary: %06X", pixel(101, 100));
        CHECK(pixel(132, 100) == want_dot(0, 1280, 16, 132, 100), "16 bpp, 64 bytes wide");
    }
    cursor_regs(0, 0, 0, 0, col);
    BOTH(set_depth(8); mode_640(8));
}

/* The SpeedStar 24X: the Misc Output bits alone pick the ICD2061's register. */
static void
test_clock(void)
{
    static const double hz[4] = { 25000000.0, 28000000.0, 77000000.0, 77000000.0 };

    if (!main3->core || !card->local || card->c33)
        return;
    icd2061_set_clocks(sv->clock_gen, 14318184.0f, 25000000.0f, 28000000.0f, 77000000.0f);
    for (int i = 0; i < 16; i++) {
        gdc(0x0c, (i & 4) ? 0x02 : 0x00);
        seq(0x12, (i & 8) ? 0x04 : 0x00);
        CHECK(paradise_core_clock(sv, i & 3) == hz[i & 3], "clock %d, PR2 %d, USR0 %d: %f", i & 3, (i >> 2) & 1, i >> 3, paradise_core_clock(sv, i & 3));
    }
    gdc(0x0c, 0x02);
    seq(0x12, 0x00);
}

/* The VGA ports of the WD90C20 when the PS/55's port 3C3h turns them off and on again, and the CRTC behind them in monochrome. */
static void
test_io_map(const device_t *dev, const char *name)
{
    paradise_t *c;
    uint8_t     misc;
    uint8_t     old;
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
#define IO_CMD(v)                                        \
    do {                                                 \
        if (v)                                           \
            paradise_wd90c20_vga_enable(c, 0x03c3);      \
        else                                             \
            paradise_wd90c20_vga_disable(c, 0x03c3);     \
    } while (0)
#define IO_MISC(v) PARADISE_OUT(c)(0x3c2, (v), c)
    misc = c->svga.miscout | 2; /* the RAM stays on */
    IO_CMD(3);
    IO_COUNT_TEST(c, IO_CMD, IO_MISC, misc, c->core, CHECK);
    IO_MISC(misc | 1);
    IO_CMD(3);
    IO_MISC(misc & ~1);
    PARADISE_OUT(c)(0x3b4, 0x0f, c);
    old = PARADISE_IN(c)(0x3b5, c);
    PARADISE_OUT(c)(0x3b5, 0x5a, c);
    CHECK(PARADISE_IN(c)(0x3b5, c) == 0x5a, "%s: CR0F through 3B5h: %02x", name, PARADISE_IN(c)(0x3b5, c));
    PARADISE_OUT(c)(0x3b5, old, c);
#undef IO_CMD
#undef IO_MISC
#define DAC_OUT(p, v) PARADISE_OUT(c)((p), (v), c)
#define DAC_IN(p)     PARADISE_IN(c)((p), c)
    DAC_PORTS_TEST(DAC_OUT, DAC_IN, CHECK, 0);
#undef DAC_OUT
#undef DAC_IN
    card = NULL;
    paradise_close(c);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("WD90C3X_CARD");

    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    setvbuf(stdout, NULL, _IONBF, 0);
    for (int i = 0; i < 256; i++) {
        t6[i]   = ((i & 63) * 255) / 63;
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
    TIMER_USEC   = (uint64_t) (cpuclock / 1000000.0 * 4294967296.0);
    VGACONST1    = (uint64_t) (cpuclock / 25175000.0 * 4294967296.0);
    VGACONST2    = (uint64_t) (cpuclock / 28322000.0 * 4294967296.0);
    for (int i = 0; i < (int) (sizeof(cards) / sizeof(cards[0])); i++) {
        if (only && strcmp(only, cards[i].name))
            continue;
        start_card(&cards[i]);
        CHECK(!!main3->core == !legacy, "core %d", main3->core);
        /* PR11 bits 7-4 latch the straps: open pins read 1; on the local bus the BIOS expects bit 7 low. */
        if (!legacy)
            CHECK((main3->svga.crtc[0x2a] & 0xf0) == ((cards[i].dev->flags & DEVICE_VLB) ? 0x70 : 0xf0), "PR11 %02X", main3->svga.crtc[0x2a]);
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_ports();
        test_dac();
        test_clock();
        if (!legacy) {
            test_memory();
            test_pictures();
            test_timing();
        }
        test_engine();
        test_transfer();
        if (!legacy)
            test_cursor();
        paradise_close(main3);
        if (twin)
            paradise_close(twin);
        CHECK(!cores_left, "the VGA core's state was not freed");
    }
    test_io_map(&paradise_wd90c20_5535s_device, "wd90c20_5535s");
    printf("%s: %d checks, %d failures\n", legacy ? "old core" : "VGA core", checks, failures);
    return failures ? 1 : 0;
}
