/*
 * Beige: tests of the IGS CyberPro 2000 and 2010 (src/video/vid_igs_cyberpro.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c.
 * With "legacy" as the first argument the same cards run on the old code and only the checks that
 * hold for both run (the registers, the memory paths). On the core, every card also gets a twin on
 * the old code with the same registers: width, height, line period, line count and depth are
 * compared with what the old code works out, and the picture with the memory as Reports\VGA core -
 * IGS CyberPro data-book rules lays it out: 3CF/77 MSL 8/15/16/24/32 bpp packed linear, 3CF/10 the
 * start's bits 19:16, 3CF/15 the offset's bits 9:8, 3CF/11 the overflow and interlace, B0h/B1h the
 * VCLK, the hidden RAMDAC's bypass and 8-bit DAC, the sprite (32x32, 64x64, its colours and
 * inversion), the video window with and without its colour key, the retrace interrupt through
 * 3CF/12, the segment banks (3CF/31, 32 with BIU SEGON) and the window past the fitted memory.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_igs_cyberpro.c"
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
vinput_t *vinput_init(void) { return NULL; }
void vinput_close(vinput_t *vin) { (void) vin; }
int vinput_width(const vinput_t *vin) { (void) vin; return 720; }
int vinput_field_lines(const vinput_t *vin) { (void) vin; return 240; }
double vinput_field_period(const vinput_t *vin) { (void) vin; return 16683.0; }
void vinput_next_field(vinput_t *vin) { (void) vin; }
int vinput_field(const vinput_t *vin) { (void) vin; return 0; }
static uint8_t vin_buf[1440];
static int     vin_last = -1; /* the last picture line asked for, */
static int     vin_bad;       /* and how many outside the picture */
/* Line n: Y from the pixel, U and V from the line. */
const uint8_t *
vinput_line(const vinput_t *vin, int line)
{
    (void) vin;
    vin_bad += (line < 0) || (line >= 240);
    vin_last = line;
    for (int x = 0; x < 720; x++) {
        vin_buf[x * 2]     = 16 + (x >> 2);
        vin_buf[x * 2 + 1] = (x & 1) ? 100 : line;
    }
    return vin_buf;
}
void *saa711x_init_config(void *i2c) { (void) i2c; return NULL; }
void saa711x_close(void *priv) { (void) priv; }
void saa711x_set_source(void *priv, vinput_t *src) { (void) priv; (void) src; }
int saa711x_output_ready(void *priv) { (void) priv; return 1; }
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

/* ---- harness ---------------------------------------------------------- */


typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "2000-1M", &cyberpro2000_pci_device, 1 },
    { "2000-2M", &cyberpro2000_pci_device, 2 },
    { "2000-4M", &cyberpro2000_pci_device, 4 },
    { "2010-4M", &cyberpro2010_pci_device, 4 },
};

static const card_t *card;
static int           legacy;
static cyberpro_t   *m;     /* the card the helpers talk to */
static cyberpro_t   *main3; /* the card under test */
static cyberpro_t   *twin;  /* the same board on the old code (core runs only) */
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
use(cyberpro_t *c)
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

static void    out(uint16_t p, uint8_t v) { cyberpro_out(p, v, m); }
static uint8_t in(uint16_t p) { return cyberpro_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
/* An extended register: 3CEh index 10h and up, 3CFh data. */
static void    ext(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static uint8_t ext_in(int i) { out(0x3ce, i); return in(0x3cf); }

/* The hidden RAMDAC control (3C6h with 3CF/56 bit 2): bit 1 the 8-bit DAC, bit 4 the bypass. */
static void
ramdac(int v)
{
    const uint8_t e56 = m->ext[0x56];

    ext(0x56, e56 | 0x04);
    out(0x3c6, v);
    ext(0x56, e56);
}

static void
cursor_colours(int r0, int g0, int b0, int r1, int g1, int b1)
{
    const uint8_t e56 = m->ext[0x56];

    ext(0x56, e56 | 0x04);
    out(0x3c8, 0);
    out(0x3c9, r0);
    out(0x3c9, g0);
    out(0x3c9, b0);
    out(0x3c9, r1);
    out(0x3c9, g1);
    out(0x3c9, b1);
    ext(0x56, e56);
}

/* The palette through 3C8h/3C9h: a scrambled one (kind 0) or the identity (kind 1, for the
   high colour that goes through it with an 8-bit DAC). */
static uint8_t pal_rgb[256][3];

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

/* What the DAC makes of palette entry i, part k. */
static int
pal_part(int i, int k)
{
    if (m->ramdac_ctrl & RAMDAC_DAC8BIT)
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
    cyberpro_pci_write(0, 0x13, 1, 0xe0, m); /* the 16 MB window at E0000000h */
    cyberpro_pci_write(0, PCI_REG_COMMAND, 1, 0x03, m);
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
    ramdac(0);
    load_pal(0);
}

static cyberpro_t *
make_card(const card_t *d, int old)
{
    cyberpro_t *c;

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

/* Run the same register writes on the twin and the card. */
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
    /* Interlaced, the registers count a field's lines: the frame is twice that. */
    CHECK(c->act_h == (o->dispend << (c->ext.ilace ? 1 : 0)), "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what, newline,
          oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal,
          o->vtotal);
    CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
    if (getenv("CP_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d clock %f; new htotal %d dots %d div %d vtotal %d clk %f w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, o->clock, c->htotal, c->dots, c->dot_div, c->vtotal, c->dot_clock, c->act_w,
               c->act_h);
}

/* ---- modes ------------------------------------------------------------- */

/* A vertical value v: bits 7:0 in a CRTC register, 8 and 9 in the overflow registers,
   10 in 3CF/11 (bit b10). */
static void
vert(int reg, int v, int b8_reg, int b8_bit, int b9_reg, int b9_bit, int b10)
{
    crtc(reg, v & 0xff);
    out(0x3d4, b8_reg);
    out(0x3d5, (in(0x3d5) & ~(1 << b8_bit)) | (((v >> 8) & 1) << b8_bit));
    if (b9_reg >= 0) {
        out(0x3d4, b9_reg);
        out(0x3d5, (in(0x3d5) & ~(1 << b9_bit)) | (((v >> 9) & 1) << b9_bit));
    }
    ext(0x11, (m->ext[0x11] & ~b10) | ((v & 0x400) ? b10 : 0));
}

static int mode_pitch; /* bytes a line */
static int mode_bytes; /* bytes a pixel */

/* A packed mode of w x h at bpp (8, 15, 16, 24, 32) as cyber2000fb programs one: the
   horizontal registers in characters of 8 pixels, the offset in 8 bytes, 3CF/77 MSL. */
static void
mode(int w, int h, int bpp, int vt)
{
    const int hd    = w / 8;
    const int ht    = hd + 24;
    const int msl   = (bpp == 8) ? 0x01 : (bpp == 15) ? 0x06 : (bpp == 16) ? 0x02 : (bpp == 24) ? 0x04 : 0x03;
    const int lines = vt ? vt : (h + 45);

    mode_bytes = (bpp + 7) / 8;
    mode_pitch = w * mode_bytes;
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    crtc(0x11, 0x00);
    crtc(0x00, ht - 5);
    crtc(0x01, hd - 1);
    crtc(0x02, hd);
    crtc(0x03, 0x80 | ((ht - 1) & 0x1f));
    crtc(0x04, hd + 4);
    crtc(0x05, (((ht - 1) & 0x20) << 2) | ((hd + 8) & 0x1f));
    crtc(0x07, 0x00);
    crtc(0x08, 0x00);
    crtc(0x09, 0x00);
    ext(0x11, m->ext[0x11] & 0x20);
    vert(0x06, lines - 2, 0x07, 0, 0x07, 5, 0x01);
    vert(0x12, h - 1, 0x07, 1, 0x07, 6, 0x02);
    vert(0x10, h + 10, 0x07, 2, 0x07, 7, 0x04);
    vert(0x15, h, 0x07, 3, 0x09, 5, 0x08);
    vert(0x18, 0x7ff, 0x07, 4, 0x09, 6, 0x10);
    crtc(0x11, 0x0c);
    crtc(0x16, (lines - 1) & 0xff);
    crtc(0x13, (mode_pitch >> 3) & 0xff);
    ext(0x15, (m->ext[0x15] & ~0x30) | (((mode_pitch >> 11) & 3) << 4));
    crtc(0x14, 0x00);
    crtc(0x17, 0xe3);
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    ext(0x10, 0x00);
    ext(0x77, msl);
}

static uint32_t
vram_at(uint32_t a)
{
    return sv->vram[a & sv->vram_mask];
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
    const int      lut = !(m->ramdac_ctrl & RAMDAC_BYPASS);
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
        ri = (v >> 8) & 0xf8;
        gi = (v >> 3) & 0xfc;
        bi = (v << 3) & 0xf8;
    } else {
        ri = (v >> 7) & 0xf8;
        gi = (v >> 2) & 0xf8;
        bi = (v << 3) & 0xf8;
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
            const int x = xs[i] * w / 320;
            const int y = ys[j] * h / 200;
            const uint32_t want = expect(x, y, base, bpp);
            const uint32_t got  = pixel(x, y);

            if ((got != want) && (bad++ < 4))
                CHECK(0, "%s: pixel %d,%d is %06X, memory gives %06X", what, x, y, got, want);
            checks++;
        }
}

/* ---- tests ------------------------------------------------------------- */

/* 3CEh keeps all eight index bits; 3CF/10 and up are the card's, 3CF/40-4F banked by FAh. */
static void
test_regs(void)
{
    out(0x3ce, 0x7e);
    CHECK(in(0x3ce) == 0x7e, "3CE index reads %02X", in(0x3ce));
    ext(0x50, 0x5a);
    CHECK(ext_in(0x50) == 0x5a, "3CF/50 reads %02X", ext_in(0x50));
    ext(0xfa, 0);
    ext(0x41, 0x11);
    ext(0xfa, 1);
    ext(0x41, 0x22);
    CHECK(ext_in(0x41) == 0x22, "bank 1 41h reads %02X", ext_in(0x41));
    ext(0xfa, 0);
    CHECK(ext_in(0x41) == 0x11, "bank 0 41h reads %02X", ext_in(0x41));
    /* The VGA's own graphics registers are still the VGA's. */
    gdc(8, 0x3c);
    out(0x3ce, 8);
    CHECK(in(0x3cf) == 0x3c, "GR08 reads %02X", in(0x3cf));
    CHECK(sv->gdcreg[8] == 0x3c, "GR08 not the VGA's: %02X", sv->gdcreg[8]);
    gdc(8, 0xff);
    out(0x3ce, 0x18); /* GR08 again through an index past 0Fh: not aliased */
    out(0x3cf, 0x00);
    CHECK(sv->gdcreg[8] == 0xff, "3CF/18 reached GR08");
    ext(0x18, 0);
    /* The hidden RAMDAC control and the sprite colours behind 3C6-3C9 with 3CF/56 bit 2. */
    ramdac(RAMDAC_DAC8BIT);
    ext(0x56, 0x04);
    CHECK(in(0x3c6) == RAMDAC_DAC8BIT, "hidden 3C6 reads %02X", in(0x3c6));
    ext(0x56, 0);
    out(0x3c6, 0xff);
    CHECK(in(0x3c6) == 0xff, "the pixel mask reads %02X", in(0x3c6));
    ramdac(0);
}

/* The A0000h window with BIU SEGON: 3CF/31 the write bank, 3CF/32 the read bank, 64 KB each. */
static void
test_banks(void)
{
    const uint32_t banks = sv->vram_max >> 16;

    mode(640, 480, 8, 0);
    ext(0x33, BIU_SEGON);
    for (uint32_t b = 0; b < banks; b += (banks > 4) ? 3 : 1) {
        ext(0x31, b);
        wr(0xa0123, 0x40 + b, 1);
        CHECK(sv->vram[(b << 16) + 0x123] == 0x40 + b, "bank %u: write landed elsewhere", b);
        sv->vram[(b << 16) + 0x456] = 0x80 + b;
        ext(0x32, b);
        CHECK(rd(0xa0456, 1) == 0x80 + b, "bank %u: read %02X", b, rd(0xa0456, 1));
    }
    /* Read and write banks are apart. */
    ext(0x31, 1);
    ext(0x32, 0);
    sv->vram[0x10] = 0x77;
    wr(0xa0010, 0x99, 1);
    CHECK(rd(0xa0010, 1) == 0x77, "read bank 0 reads %02X", rd(0xa0010, 1));
    CHECK(sv->vram[0x10010] == 0x99, "write bank 1 not written");
    /* Without SEGON both are bank 0. */
    ext(0x33, 0);
    wr(0xa0020, 0x5c, 1);
    CHECK(sv->vram[0x20] == 0x5c, "no SEGON: not bank 0");
    ext(0x31, 0);
    ext(0x32, 0);
    /* 3CF/33 DISABSEG takes the A0000h window away, a Misc Output write too. */
    ext(0x33, BIU_DISABSEG);
    CHECK(find(0xa0000) == NULL, "DISABSEG: the A0000h window stays");
    out(0x3c2, 0x21);
    out(0x3c2, 0x23);
    CHECK(find(0xa0000) == NULL, "DISABSEG: a Misc Output write brought the A0000h window back");
    ext(0x33, 0);
    CHECK(find(0xa0000) != NULL, "no DISABSEG: no A0000h window");
    fill_vram();
}

/* The linear window (PCI 13h, 3CF/33 LINEAREN): memory at its start, FFh past the fitted
   memory and writes there lost; the BIOS sizes memory so. */
static void
test_linear(void)
{
    const uint32_t lin = 0xe0000000;
    const uint32_t sz  = sv->vram_max;

    ext(0x33, BIU_LINEAREN);
    wr(lin + 0x1234, 0xa5, 1);
    CHECK(sv->vram[0x1234] == 0xa5, "linear byte write");
    wr(lin + 0x2000, 0x11223344, 4);
    CHECK((sv->vram[0x2000] == 0x44) && (sv->vram[0x2003] == 0x11), "linear dword write");
    CHECK(rd(lin + 0x2000, 4) == 0x11223344, "linear dword read %08X", rd(lin + 0x2000, 4));
    CHECK(rd(lin + 0x2001, 2) == 0x2233, "linear word read %04X", rd(lin + 0x2001, 2));
    if (sz < (8 << 20)) {
        const uint8_t keep = sv->vram[0];

        CHECK(rd(lin + sz, 1) == 0xff, "past the memory reads %02X", rd(lin + sz, 1));
        CHECK(rd(lin + sz - 2, 4) == ((0xffffu << 16) | (sv->vram[sz - 1] << 8) | sv->vram[sz - 2]), "a dword across the end reads %08X",
              rd(lin + sz - 2, 4));
        wr(lin + sz, (uint8_t) ~keep, 1);
        CHECK(sv->vram[0] == keep, "a write past the memory wrapped");
        /* A word across the end: its low byte only. */
        wr(lin + sz - 1, 0x5a00 | (uint8_t) ~keep, 2);
        CHECK(sv->vram[sz - 1] == (uint8_t) ~keep, "a word across the end: low byte %02X", sv->vram[sz - 1]);
        CHECK(sv->vram[0] == keep, "a word across the end wrapped");
        wr(lin + sz, 0x5a00 | (uint8_t) ~keep, 2);
        CHECK(sv->vram[0] == keep, "a word past the memory wrapped");
    }
    ext(0x33, 0);
    CHECK(find(lin) == NULL, "the window stays without LINEAREN");
    fill_vram();
}

/* Every depth through the LUT and past it, with a 6- and an 8-bit DAC. */
static void
test_depths(void)
{
    static const int bpps[] = { 8, 15, 16, 24, 32 };
    char             what[64];

    for (unsigned i = 0; i < sizeof(bpps) / sizeof(bpps[0]); i++)
        for (int r = 0; r < 4; r++) {
            const int bpp = bpps[i];
            const int ctl = ((r & 1) ? RAMDAC_BYPASS : 0) | ((r & 2) ? RAMDAC_DAC8BIT : 0);
            const int w   = (bpp >= 24) && (sv->vram_max < (2 << 20)) ? 320 : 640;
            const int h   = (bpp >= 24) && (sv->vram_max < (2 << 20)) ? 240 : 480;

            if ((bpp == 8) && (r & 1))
                continue;
            snprintf(what, sizeof(what), "%dx%dx%d ctl %02X", w, h, bpp, ctl);
            BOTH(mode(w, h, bpp, 0); ramdac(ctl); load_pal(0));
            WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
            run_frames(2);
            check_picture(what, w, h, 0, bpp);
            if (twin)
                compare_old(what);
        }
    BOTH(ramdac(0));
}

/* 3CF/10 the start's bits 19:16, 3CF/15 the offset's bits 9:8, 3CF/11 bit 10 of the
   vertical values and interlace, B0h/B1h the clock of selects 2 and 3. */
static void
test_timing(void)
{
    char what[64];

    /* The start address above 64 KB (in 4-byte units: the CRTC counts doublewords of
       packed memory). */
    BOTH(mode(640, 400, 8, 0); ext(0x10, 0x11); crtc(0x0c, 0x02); crtc(0x0d, 0x00));
    run_frames(2);
    check_picture("start 10200h x 4", 640, 400, (0x10200u << 2) & sv->vram_mask, 8);
    if (twin)
        compare_old("start");
    /* Bit 4 clear: 3CF/10's address bits do nothing. */
    BOTH(ext(0x10, 0x01));
    run_frames(2);
    check_picture("start 0200h x 4", 640, 400, 0x200u << 2, 8);

    /* An offset past 255: a 2560-byte line. */
    if (sv->vram_max >= (2 << 20)) {
        BOTH(mode(1280, 480, 16, 0));
        run_frames(2);
        check_picture("1280x480x16", 1280, 480, 0, 16);
        if (twin)
            compare_old("1280x480x16");
    }

    /* More than 1024 lines: bit 10 of each vertical value from 3CF/11. */
    if (sv->vram_max >= (2 << 20)) {
        BOTH(mode(1280, 1024, 8, 1066));
        run_frames(1);
        CHECK(((vgacore_t *) sv->vgacore)->vtotal == 1066, "1280x1024: %d lines", ((vgacore_t *) sv->vgacore)->vtotal);
        CHECK(((vgacore_t *) sv->vgacore)->act_h == 1024, "1280x1024: %d high", ((vgacore_t *) sv->vgacore)->act_h);
        check_picture("1280x1024x8", 1280, 1024, 0, 8);
        if (twin)
            compare_old("1280x1024x8");
    }

    /* 1600x1200: bit 10 of the display end, retrace start and line compare too (the
       line compare at 7FFh, past the picture: no split at line 1023). */
    if (sv->vram_max >= (2 << 20)) {
        BOTH(mode(1600, 1200, 8, 1250));
        run_frames(1);
        CHECK(((vgacore_t *) sv->vgacore)->act_h == 1200, "1600x1200: %d high", ((vgacore_t *) sv->vgacore)->act_h);
        CHECK(((vgacore_t *) sv->vgacore)->vsync_start == 1210, "1600x1200: retrace at %d", ((vgacore_t *) sv->vgacore)->vsync_start);
        check_picture("1600x1200x8", 1600, 1200, 0, 8);
        if (twin)
            compare_old("1600x1200x8");
    }

    /* Interlaced: the registers count a field's lines (384 of a 768-line frame). */
    BOTH(mode(1024, 384, 8, 408); ext(0x11, m->ext[0x11] | 0x20));
    run_frames(2);
    CHECK(((vgacore_t *) sv->vgacore)->ext.ilace, "3CF/11 bit 5 not interlaced");
    /* CR15 384 as written: a field's line, not halved. */
    CHECK(((vgacore_t *) sv->vgacore)->vblank_start == 384, "interlaced: field blank start %d, want 384",
          ((vgacore_t *) sv->vgacore)->vblank_start);
    CHECK(((vgacore_t *) sv->vgacore)->act_h == 768, "interlaced 1024x768: %d high", ((vgacore_t *) sv->vgacore)->act_h);
    check_picture("1024x768x8 interlaced", 1024, 768, 0, 8);
    if (twin)
        compare_old("interlaced");
    BOTH(ext(0x11, m->ext[0x11] & ~0x20));

    /* The VCLK on clock selects 2 and 3; 0 and 1 the VGA's. */
    for (int sel = 0; sel < 4; sel++) {
        const double want = (sel < 2) ? (sel ? 28322000.0 : 25175000.0) : (14318180.0 * (0x5a + 1) / (0x0b + 1) / 2.0);

        snprintf(what, sizeof(what), "clock select %d", sel);
        BOTH(mode(640, 480, 8, 0); ext(0xb0, 0x5a); ext(0xb1, 0x4b); out(0x3c2, 0x23 | (sel << 2)));
        run_frames(1);
        CHECK(fabs(((vgacore_t *) sv->vgacore)->dot_clock - want) < 2.0, "%s: %.0f Hz, want %.0f", what,
              ((vgacore_t *) sv->vgacore)->dot_clock, want);
        if (twin)
            compare_old(what);
    }
    BOTH(out(0x3c2, 0x23); ext(0xb0, 0xd2); ext(0xb1, 0x9d));

    /* MSL 09h and 0Ah: 8 and 16 bits a pixel, as 01h and 02h. */
    BOTH(mode(640, 480, 8, 0); ext(0x77, 0x09));
    run_frames(2);
    check_picture("MSL 09h", 640, 480, 0, 8);
    if (twin)
        compare_old("MSL 09h");
    BOTH(mode(640, 480, 16, 0); ext(0x77, 0x0a));
    run_frames(2);
    check_picture("MSL 0Ah", 640, 480, 0, 16);
    if (twin)
        compare_old("MSL 0Ah");

    /* The packed modes address memory by bytes whatever CR14 and CR17 say (the BIOS
       and cyber2000fb program them differently). */
    BOTH(mode(640, 480, 16, 0); crtc(0x14, 0x20); crtc(0x17, 0xab));
    run_frames(2);
    check_picture("CR14 20h CR17 ABh", 640, 480, 0, 16);

    /* Only a graphics mode (GR06 bit 0) with 256-colour shifting (GR05 bit 6) is
       extended. */
    BOTH(mode(640, 480, 16, 0); gdc(6, 0x04));
    run_frames(1);
    CHECK(sv->bpp != 16, "GR06 bit 0 clear: still %d bpp", sv->bpp);
    if (twin)
        compare_old("GR06 bit 0 clear");
    BOTH(mode(640, 480, 16, 0); gdc(5, 0x00));
    run_frames(1);
    CHECK(sv->bpp != 16, "GR05 bit 6 clear: still %d bpp", sv->bpp);
    if (twin)
        compare_old("GR05 bit 6 clear");

    /* Leaving the extended modes: MSL 0 is the VGA's own 256 colours (mode 13h). */
    BOTH(mode(640, 480, 8, 0); ext(0x77, 0));
    run_frames(1);
    CHECK(sv->bpp == 8, "MSL 0: bpp %d", sv->bpp);
    if (twin)
        compare_old("MSL 0");
}

/* The sprite: 2 bits a pixel from the low bits, 0 colour 0, 1 colour 1, 2 the picture,
   3 the picture inverted; 32x32 in the last 256 bytes of its 1 KB block at 8 a row,
   64x64 the whole block at 16 a row. */
static void
test_cursor(void)
{
    const uint32_t blk = sv->vram_max - 1024;

    BOTH(mode(640, 480, 8, 0));
    load_pal(0);
    for (int big = 0; big < 2; big++)
        for (int dac8 = 0; dac8 < 2; dac8++) {
            const int      size = big ? 64 : 32;
            const int      bpl  = size >> 2;
            const uint32_t at   = blk + (big ? 0 : 0x300);
            const int      cx   = 101 + big * 30;
            const int      cy   = 57;
            uint32_t       c0;
            uint32_t       c1;
            int            bad = 0;

            ramdac(dac8 ? RAMDAC_DAC8BIT : 0);
            load_pal(0);
            for (int i = 0; i < size * bpl; i++)
                sv->vram[at + i] = (uint8_t) ((i * 37) ^ (i >> 3));
            cursor_colours(0x31, 0x0a, 0x2f, 0x05, 0x3e, 0x12);
            c0 = dac8 ? 0x310a2f : ((0x31 << 2 | 0x31 >> 4) << 16) | ((0x0a << 2 | 0x0a >> 4) << 8) | (0x2f << 2 | 0x2f >> 4);
            c1 = dac8 ? 0x053e12 : ((0x05 << 2 | 0x05 >> 4) << 16) | ((0x3e << 2 | 0x3e >> 4) << 8) | (0x12 << 2 | 0x12 >> 4);
            ext(0x50, cx & 0xff);
            ext(0x51, cx >> 8);
            ext(0x53, cy & 0xff);
            ext(0x54, cy >> 8);
            ext(0x52, 0);
            ext(0x55, 0);
            ext(0x56, 0x01 | (big ? 0x02 : 0));
            vgacore_invalidate(sv);
            run_frames(2);
            for (int y = -1; y <= size; y++)
                for (int x = -1; x <= size; x++) {
                    const uint32_t bg = expect(cx + x, cy + y, 0, 8);
                    uint32_t       want = bg;
                    const uint32_t got  = pixel(cx + x, cy + y);

                    if ((x >= 0) && (x < size) && (y >= 0) && (y < size)) {
                        const int p = (sv->vram[at + y * bpl + (x >> 2)] >> ((x & 3) << 1)) & 3;

                        want = (p == 0) ? c0 : (p == 1) ? c1 : (p == 3) ? (bg ^ 0xffffff) : bg;
                    }
                    checks++;
                    if ((got != want) && (bad++ < 4))
                        CHECK(0, "sprite %d dac8 %d: %d,%d is %06X, want %06X", size, dac8, x, y, got, want);
                }
            /* Moved past its top-left: the offsets 3CF/52 and 3CF/55. */
            ext(0x52, 3);
            ext(0x55, 5);
            run_frames(2);
            {
                const int p    = sv->vram[at + 5 * bpl] & 3; /* sprite pixel 3,5 */
                const int pp   = (sv->vram[at + 5 * bpl] >> 6) & 3;
                const uint32_t bg = expect(cx, cy, 0, 8);
                const uint32_t w0 = (pp == 0) ? c0 : (pp == 1) ? c1 : (pp == 3) ? (bg ^ 0xffffff) : bg;

                (void) p;
                CHECK(pixel(cx, cy) == w0, "sprite %d offset 3,5: %06X, want %06X", size, pixel(cx, cy), w0);
                /* 5 rows fewer: nothing on its last 5 lines. */
                for (int y = size - 5; y < size; y++)
                    for (int x = 0; x < size - 3; x++) {
                        checks++;
                        if ((pixel(cx + x, cy + y) != expect(cx + x, cy + y, 0, 8)) && (bad++ < 8))
                            CHECK(0, "sprite %d offset 3,5: drawn on %d,%d", size, x, y);
                    }
            }
            ext(0x52, 0);
            ext(0x55, 0);
            /* Moved in mid-frame: the frame keeps the place it started with. */
            run_frames(1);
            run_lines(10);
            ext(0x50, (cx + 200) & 0xff);
            ext(0x51, (cx + 200) >> 8);
            run_frames(0);
            {
                const int p = sv->vram[at] & 3;
                const uint32_t bg = expect(cx, cy, 0, 8);
                const uint32_t w0 = (p == 0) ? c0 : (p == 1) ? c1 : (p == 3) ? (bg ^ 0xffffff) : bg;

                CHECK(pixel(cx, cy) == w0, "sprite %d moved in mid-frame: %06X at the old place, want %06X", size, pixel(cx, cy), w0);
            }
            ext(0x50, cx & 0xff);
            ext(0x51, cx >> 8);
            /* Off by 3CF/56 bit 0, or hidden by 3CF/51 bit 7. */
            ext(0x51, (cx >> 8) | 0x80);
            run_frames(2);
            CHECK(pixel(cx + 4, cy + 4) == expect(cx + 4, cy + 4, 0, 8), "sprite %d hidden by 51h bit 7", size);
            ext(0x51, cx >> 8);
            ext(0x56, 0);
            run_frames(2);
            CHECK(pixel(cx + 4, cy + 4) == expect(cx + 4, cy + 4, 0, 8), "sprite %d off", size);
        }
    ramdac(0);
    load_pal(0);
    fill_vram();
}

/* The video window: 32-bit RGB at 1:1 from C0h-C2h, with and without the colour compare. */
static void
test_overlay(void)
{
    const uint32_t vstart = 0x80000;
    const int      vpitch = 256 * 4;
    const int      xs = 100, xe = 200, ys = 50, ye = 90;
    const uint8_t  key = 0x3a;
    int            bad = 0;

    BOTH(mode(640, 480, 8, 0));
    load_pal(0);
    ext(0xc0, (vstart >> 2) & 0xff);
    ext(0xc1, (vstart >> 10) & 0xff);
    ext(0xc2, (vstart >> 18) & 0x0f);
    ext(0xc3, (vpitch >> 3) & 0xff);
    ext(0xc4, (vpitch >> 11) & 3);
    ext(0xcd, 0);
    ext(0xc5, xs & 0xff);
    ext(0xc6, xs >> 8);
    ext(0xc7, xe & 0xff);
    ext(0xc8, xe >> 8);
    ext(0xc9, ys & 0xff);
    ext(0xca, ys >> 8);
    ext(0xcb, ye & 0xff);
    ext(0xcc, ye >> 8);
    ext(0xd3, 0);
    ext(0xd4, 0);
    ext(0xd7, 0);
    ext(0xd8, 0);
    ext(0xdb, 0x04);
    ext(0xce, key);
    /* Unkeyed. */
    ext(0xdc, 0x82);
    run_frames(2);
    for (int y = ys - 1; y <= ye; y++)
        for (int x = xs - 1; x <= xe; x += 3) {
            const int      in_win = (x >= xs) && (x < xe) && (y >= ys) && (y < ye);
            const uint32_t va     = vstart + (y - ys) * vpitch + (x - xs) * 4;
            const uint32_t want   = in_win ? ((vram_at(va + 2) << 16) | (vram_at(va + 1) << 8) | vram_at(va)) : expect(x, y, 0, 8);

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "window: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    /* Keyed: video only where the graphics byte is the key. */
    for (int y = ys; y < ye; y++)
        for (int x = xs; x < xe; x++)
            sv->vram[y * mode_pitch + x] = ((x ^ y) & 4) ? key : (uint8_t) (key + 1 + (x & 7));
    ext(0xdc, 0x80);
    vgacore_invalidate(sv);
    run_frames(2);
    bad = 0;
    for (int y = ys; y < ye; y++)
        for (int x = xs; x < xe; x += 2) {
            const uint32_t va   = vstart + (y - ys) * vpitch + (x - xs) * 4;
            const uint32_t want = (sv->vram[y * mode_pitch + x] == key) ? ((vram_at(va + 2) << 16) | (vram_at(va + 1) << 8) | vram_at(va))
                                                                       : expect(x, y, 0, 8);

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "keyed window: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    /* Off. */
    ext(0xdc, 0x02);
    run_frames(2);
    CHECK(pixel(xs + 5, ys + 5) == expect(xs + 5, ys + 5, 0, 8), "window off still shown");

    /* At 16 bits green's lowest bit is not compared: the key (0, 4, 0) matches 0000h. */
    BOTH(mode(640, 480, 16, 0));
    ext(0xce, 0x00);
    ext(0xcf, 0x04);
    ext(0xd0, 0x00);
    for (int x = xs; x < xe; x++) {
        static const uint16_t px[4] = { 0x0000, 0x0020, 0x0040, 0x0001 };

        sv->vram[ys * mode_pitch + x * 2]     = px[x & 3] & 0xff;
        sv->vram[ys * mode_pitch + x * 2 + 1] = px[x & 3] >> 8;
    }
    ext(0xdc, 0x80);
    vgacore_invalidate(sv);
    run_frames(2);
    bad = 0;
    for (int x = xs; x < xe; x++) {
        const uint32_t va    = vstart + (x - xs) * 4;
        const uint32_t video = (vram_at(va + 2) << 16) | (vram_at(va + 1) << 8) | vram_at(va);
        const uint32_t want  = ((x & 3) < 2) ? video : expect(x, ys, 0, 16);

        checks++;
        if ((pixel(x, ys) != want) && (bad++ < 4))
            CHECK(0, "16-bit key: %d is %06X, want %06X", x, pixel(x, ys), want);
    }
    ext(0xdc, 0x02);
    ext(0xce, key);
    ext(0xcf, 0);
    BOTH(mode(640, 480, 8, 0));

    /* Interlaced: the window's lines are a field's, so each shows on two lines. */
    for (int y = ys; y < ye; y++)
        for (int x = xs; x < xe; x++)
            sv->vram[y * mode_pitch + x] = (uint8_t) (x ^ y);
    BOTH(mode(1024, 384, 8, 408); ext(0x11, m->ext[0x11] | 0x20));
    mode_pitch = 1024;
    ext(0xdc, 0x82);
    run_frames(2);
    bad = 0;
    for (int y = 2 * ys - 2; y <= 2 * ye + 1; y++)
        for (int x = xs - 1; x <= xe; x += 5) {
            const int      fl     = y >> 1;
            const int      in_win = (x >= xs) && (x < xe) && (fl >= ys) && (fl < ye);
            const uint32_t va     = vstart + (fl - ys) * vpitch + (x - xs) * 4;
            const uint32_t want   = in_win ? ((vram_at(va + 2) << 16) | (vram_at(va + 1) << 8) | vram_at(va)) : expect(x, y, 0, 8);

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "interlaced window: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    ext(0xdc, 0x02);
    BOTH(ext(0x11, m->ext[0x11] & ~0x20));
    fill_vram();
}

/* The vertical retrace interrupt (CR11 bit 5 clear enables, bit 4 clear acknowledges)
   reaches INTA only with 3CF/12 bit 0. */
static void
test_irq(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        seen;

    mode(640, 480, 8, 0);
    run_frames(1);
    ext(0x12, 0x00);
    crtc(0x11, 0x0c);
    crtc(0x11, 0x1c);
    seen = 0;
    for (int i = 0; i < c->vtotal + 2; i++) {
        run_lines(1);
        seen |= pci_irq_level;
    }
    CHECK(!seen, "INTA without 3CF/12 bit 0");
    CHECK(in(0x3c2) & 0x80, "3C2 bit 7 not set at the retrace");
    ext(0x12, 0x01);
    CHECK(pci_irq_level, "3CF/12 bit 0 with an interrupt pending: INTA low");
    crtc(0x11, 0x0c);
    CHECK(!pci_irq_level, "INTA still set after the acknowledge");
    crtc(0x11, 0x1c);
    seen = 0;
    for (int i = 0; i < c->vtotal + 2; i++) {
        run_lines(1);
        seen |= pci_irq_level;
    }
    CHECK(seen, "no INTA at the retrace");
    crtc(0x11, 0x2c); /* bit 5: disabled */
    CHECK(!pci_irq_level, "INTA set while disabled");
    ext(0x12, 0x00);
    crtc(0x11, 0x0c);
}

/* The 2D engine's 8x8 pattern tiles, programmed as the drivers do it (cop_tile_color()):
   a tile sticks to the screen, whatever the source map's width says. */
static void
cop_w(int reg, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++)
        cop_writeb(main3, reg + i, v >> (i * 8));
}

static void
test_tiles(void)
{
    enum { IGA2K, IGS_NT, IGA168X };
    static const char *const names[3] = { "IGA2K.DRV", "IGS.DLL", "IGA168X.DRV" };
    static const uint8_t     mono[8]  = { 0x80, 0x41, 0x22, 0x14, 0x08, 0x17, 0x2f, 0x5e };
    uint8_t *const           v        = sv->vram;
    const int                w = 21, h = 19, tile = 0x30000;

    for (int bpp = 1; bpp <= 4; bpp++) {
        const int unit = (bpp == 3) ? 1 : bpp;
        const int tpx  = tile / unit;

        for (int drv = IGA2K; drv <= IGA168X; drv++) {
            for (int kind = 0; kind < 3; kind++) { /* a colour tile, a mono one, a mono one with +150h = x */
                for (int at = 0; at < 9; at++) {
                    const int x = 40 + at, y = 24 + (at * 5) % 8;
                    int       bad = 0;

                    if ((bpp == 3) && (drv == IGS_NT)) /* it writes +7Ah = 0 there */
                        continue;
                    if ((drv != IGA2K) && (kind == 2))
                        continue;
                    memset(v, 0, 0x20000);
                    for (int i = 0; i < 0x4000; i++)
                        v[tile + i] = 0xee;
                    for (int i = 0; i < 64 * bpp; i++)
                        v[tile + i] = i * 3 + (i >> 6) + 1;
                    if (kind)
                        memcpy(v + tile, mono, 8);
                    cop_w(0x11, 0, 1);
                    cop_w(0x1c, bpp - 1, 1);
                    cop_w(0x18, 328 - 1, 2); /* the last bitmap's */
                    cop_w(0x218, 256 * (bpp / unit) - 1, 2);
                    cop_w(0x48, 0x0303, 2);
                    cop_w(0x4a, 0, 1);
                    cop_w(0x50, 0xffffffff, 4);
                    cop_w(0x58, 0x5a5a5a5a, 4);
                    cop_w(0x5c, 0xa5a5a5a5, 4);
                    cop_w(0x60, w - 1, 2);
                    cop_w(0x62, h - 1, 2);
                    cop_w(0x178, (y * 256 + x) * (bpp / unit), 4);
                    cop_w(0x78, (bpp == 3) ? x : 0, 1);
                    cop_w(0x150, (kind == 2) ? x : 0, 1);
                    cop_w(0x7a, (drv == IGA168X) ? 3 : y, 1); /* IGA168X: left over */
                    if ((bpp == 3) || kind)
                        cop_w(0x7a, y & 7, 1);
                    cop_w(0x170, (kind || (drv == IGS_NT)) ? tpx : (tpx + (y & 7) * 8 * (bpp / unit)), 4);
                    if (drv == IGS_NT)
                        cop_w(0x7a, y, 1);
                    cop_w(0x7c, kind ? 0x08002000 : 0x28009000, 4);
                    for (int py = 0; py < 64; py++) {
                        for (int px = 0; px < 100; px++) {
                            const int in = (px >= x) && (px < x + w) && (py >= y) && (py < y + h);

                            for (int b = 0; b < bpp; b++) {
                                int want = 0;

                                if (in && kind)
                                    want = (mono[py & 7] & (0x80 >> (px & 7))) ? 0x5a : 0xa5;
                                else if (in)
                                    want = v[tile + ((py & 7) * 8 + (px & 7)) * bpp + b];
                                bad += v[(py * 256 + px) * bpp + b] != want;
                            }
                        }
                    }
                    CHECK(!bad, "%s, %s tile, %d bytes a pixel, at %d,%d: %d bytes wrong", names[drv],
                          kind ? "mono" : "colour", bpp, x, y, bad);
                }
            }
        }
    }
}

/* The CRTC indexes from 40h are the card's, not the VGA's again. */
static void
test_crtc_ext(void)
{
    const uint8_t old4 = (out(0x3d4, 0x04), in(0x3d5));
    const uint8_t old5 = (out(0x3d4, 0x05), in(0x3d5));

    crtc(0x44, 0x59);
    crtc(0x45, 0x90);
    out(0x3d4, 0x44);
    CHECK((in(0x3d4) == 0x44) && (in(0x3d5) == 0x59), "CR44");
    out(0x3d4, 0x45);
    CHECK(in(0x3d5) == 0x90, "CR45");
    out(0x3d4, 0x04);
    CHECK(in(0x3d5) == old4, "CR04 changed by CR44");
    out(0x3d4, 0x05);
    CHECK(in(0x3d5) == old5, "CR05 changed by CR45");
    crtc(0x44, 0);
    crtc(0x45, 0);
}

/* The capture port as the Windows 95 capture driver programs it: an NTSC line in 352 bytes
   on the 8-bit bus, lines 12-254 from the vertical sync, and both synchronous freezes. */
static void
test_capture(void)
{
    static const uint8_t set[][2] = {
        { 0xeb, 0x00 }, { 0xec, 0x40 }, { 0xed, 0x00 }, { 0xee, 0x2c }, { 0xea, 0x00 }, { 0xa4, 0x11 },
        { 0xa5, 0x50 }, { 0xa6, 0x00 }, { 0x60, 0x0f }, { 0x61, 0x00 }, { 0x62, 0x90 }, { 0x63, 0x05 },
        { 0x64, 0x0c }, { 0x65, 0x00 }, { 0x66, 0xfe }, { 0x67, 0x00 }, { 0x68, 0x00 }, { 0x69, 0x08 },
        { 0x6a, 0x00 }, { 0x6b, 0x04 }, { 0x6c, 0x00 }, { 0x6d, 0x08 }, { 0x6e, 0x1e }, { 0x6f, 0x08 }
    };
    uint8_t *const v   = &sv->vram[0x10000];
    int            bad = 0;

    for (unsigned i = 0; i < sizeof(set) / sizeof(set[0]); i++)
        ext(set[i][0], set[i][1]);
    memset(v, 0xee, 0x10000);
    main3->vin = (vinput_t *) &vin_buf;
    ext(0xe8, 0x41);
    cyberpro_vin_timer(main3);
    for (int x = 1; x < 176; x++)
        bad += (v[x * 2] < v[x * 2 - 2]) || (v[x * 2] > v[x * 2 - 2] + 1);
    CHECK(!bad, "capture: %d steps wrong along a line", bad);
    CHECK((v[0] >= 16) && (v[0] <= 19) && (v[350] >= 190) && (v[350] <= 194), "capture: line from %d to %d", v[0], v[350]);
    CHECK(v[1] <= 2, "capture: the first line is picture line %d", v[1]);
    CHECK((v[119 * 352] != 0xee) && (v[119 * 352 + 1] >= 232), "capture: line 119 is picture line %d", v[119 * 352 + 1]);
    CHECK((vin_last == 239) && !vin_bad, "capture: ends at picture line %d, %d outside", vin_last, vin_bad);

    /* A5h bit 7 freezes at the field's start, and E5h says so. */
    ext(0xa5, 0xd0);
    CHECK(!(ext_in(0xe5) & 0x02), "frozen before the field's start");
    cyberpro_vin_timer(main3);
    CHECK(ext_in(0xe5) & 0x02, "A5h bit 7 does not freeze");
    v[0] = 0xee;
    cyberpro_vin_timer(main3);
    CHECK(v[0] == 0xee, "a frozen capture writes");
    ext(0xa5, 0x50);
    cyberpro_vin_timer(main3);
    CHECK(!(ext_in(0xe5) & 0x02) && (v[0] != 0xee), "the freeze stays");
    ext(0xe8, 0);
    main3->vin = NULL;
    fill_vram();
}

/* Text out as IGA2K.DRV draws an icon's mask over a wallpaper: 32 rows of 32 pixels as a
   stream of dwords, the size registers still those of the last glyph (7x9). */
static void
test_text_out(void)
{
    const uint32_t lin = 0xe0000000;
    uint8_t *const v   = sv->vram;
    const int      x = 21, y = 2;
    int            bad = 0;

    memset(v, 0x11, 0x20000);
    ext(0x33, BIU_LINEAREN | BIU_COPREN);
    cop_w(0x11, 0, 1);
    cop_w(0x1c, 1, 1);
    cop_w(0x18, 1023, 2);
    cop_w(0x218, 1023, 2);
    cop_w(0x48, 0x0303, 2);
    cop_w(0x4a, 0, 1);
    cop_w(0x50, 0xffffffff, 4);
    cop_w(0x58, 0x5a5a5a5a, 4);
    cop_w(0x5c, 0xa5a5a5a5, 4);
    cop_w(0x60, 6, 2);
    cop_w(0x62, 8, 2);
    cop_w(0x178, y * 1024 + x, 4);
    cop_w(0x7c, 0x08001000, 4);
    for (int r = 0; r < 32; r++) {
        wr(lin, 0x040f0000 | (0x8001 + r), 4);
        wr(lin, 0x040f0000 | (0x4002 + r), 4);
        wr(lin, 0x08000000, 4);
    }
    wr(lin, 0x0f000000, 4);
    CHECK(!main3->cop.host_dir, "the end command did not end the text");
    for (int py = 0; py < 48; py++) {
        for (int px = 0; px < 100; px++) {
            const uint32_t a    = (py * 1024 + px) * 2;
            const int      c    = px - x;
            const int      r    = py - y;
            int            want = 0x1111;

            if ((c >= 0) && (c < 32) && (r >= 0) && (r < 32))
                want = ((((c < 16) ? (0x8001 + r) : (0x4002 + r)) >> (15 - (c & 15))) & 1) ? 0x5a5a : 0xa5a5;
            bad += (v[a] | (v[a + 1] << 8)) != want;
        }
    }
    CHECK(!bad, "text out past the size registers: %d pixels wrong", bad);
    ext(0x33, 0);
    fill_vram();
}

int
main(int argc, char **argv)
{
    const char *only = getenv("CP_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("CP_SHOW"))
        max_shown = atoi(getenv("CP_SHOW"));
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
        test_linear();
        test_tiles();
        test_text_out();
        test_crtc_ext();
        test_capture();
        if (!legacy) {
            test_depths();
            test_timing();
            test_cursor();
            test_overlay();
            test_irq();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
