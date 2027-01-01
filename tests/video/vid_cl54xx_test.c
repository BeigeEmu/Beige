/*
 * Beige: tests of the Cirrus Logic GD54xx cards (src/video/vid_cl54xx.c: the Acumos
 * AVGA1/AVGA2 as GD5401/5402, and GD5420 to GD5480).
 *
 * The card is included as C and built on the VGA core, then on the old code
 * ("legacy" as the first argument); a small bus model stands for the machine.
 * What is drawn and shown is compared with the data books' rules, written out again
 * here: the memory map and its banks, the extended write modes, the BitBLT engine,
 * every pixel format, the cursor, the video window, the clocks and the interrupt.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_cl54xx.c"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"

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
int       pc98_gfx_mode(void) { return 0; }
uint64_t  VGACONST1;
uint64_t  VGACONST2;
cpu_state_t cpu_states[1]; /* cpu_state is (*cpu_cur): processor 0 here */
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
const machine_t machines[] = { { .bus_flags = MACHINE_AT } };
void *i2c_gpio_init(char *bus_name) { (void) bus_name; return NULL; }
void i2c_gpio_close(void *dev_handle) { (void) dev_handle; }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { (void) dev_handle; (void) scl; (void) sda; }
uint8_t i2c_gpio_get_scl(void *dev_handle) { (void) dev_handle; return 1; }
uint8_t i2c_gpio_get_sda(void *dev_handle) { (void) dev_handle; return 1; }
void *i2c_gpio_get_bus(void *dev_handle) { (void) dev_handle; return NULL; }
void *ddc_init(void *i2c) { (void) i2c; return NULL; }
void ddc_close(void *eeprom) { (void) eeprom; }
int machine_at_acera1g_init(const machine_t *m) { (void) m; return 0; }
int machine_at_advantage40xxd_init(const machine_t *m) { (void) m; return 0; }
int machine_at_dells333sl_init(const machine_t *m) { (void) m; return 0; }
int machine_at_sb486pv_init(const machine_t *m) { (void) m; return 0; }
int rom_init_interleaved(rom_t *r, const char *l, const char *h, uint32_t a, int sz, int m, int o, uint32_t f) { (void) r; (void) l; (void) h; (void) a; (void) sz; (void) m; (void) o; (void) f; return 0; }
uint8_t mca_add(uint8_t (*r)(uint16_t, void *), void (*w)(uint16_t, uint8_t, void *), uint8_t (*fb)(void *), void (*rs)(void *), void *p) { (void) r; (void) w; (void) fb; (void) rs; (void) p; return 0; }
const device_t pc98_wsn_sound_device = { 0 };
void pc98_wsn_snd_set_ctrl(void *priv, uint8_t fm, uint8_t id, uint8_t pcm) { (void) priv; (void) fm; (void) id; (void) pcm; }
void pc98_gfx_mode_listen(void (*fn)(void *), void *priv) { (void) fn; (void) priv; }
vinput_t *vinput_init(void) { return NULL; }
void vinput_close(vinput_t *v) { (void) v; }
double vinput_field_period(const vinput_t *v) { (void) v; return 16683.0; }
void always_log(const char *fmt, ...) { (void) fmt; }
void timer_on_auto(pc_timer_t *timer, double period) { (void) timer; (void) period; }

static int blits;

void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

/* The VGA core (vid_vga_core.c) raises the retrace interrupt, which nothing
   here looks at, and reads the time of a running timer callback, which the
   tests never run: they call the callbacks themselves. */
int       timer_cb_active = 0;
uint128_t timer_cb_ts     = 0;
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }

/* Enabled timers, as the timer list would hold them. */
#define MAX_TIMERS 32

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
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}
/* vid_svga.c tells the Bt481's 24 bpp renderers apart; no Bt481 here. */
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; }
int machine_has_bus(int m, uintptr_t bus_flags) { (void) m; return !!(machines[0].bus_flags & bus_flags); }

/* The 8514/A and XGA are never attached here; svga calls the XGA test
   hooks on every legacy-window access, which do nothing without one. */
void ibm8514_set_poll(svga_t *svga) { (void) svga; abort(); }
void ibm8514_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_output_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_redraw(svga_t *svga) { (void) svga; abort(); }
void xga_write_test(uint32_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
uint8_t xga_read_test(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
void xga_set_poll(svga_t *svga) { (void) svga; abort(); }
void xga_recalctimings(svga_t *svga) { (void) svga; abort(); }

const char *machine_get_internal_name(void) { return "test"; }
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { (void) dev; return NULL; }
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; (void) slot; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
static int config_memory;
static int config_revision;
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? config_memory : (!strcmp(name, "revision") ? config_revision : 0); }
void video_clamp_vram(uint64_t flags, int *size) { (void) flags; (void) size; }

int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}

#define MAX_MAPPINGS 32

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
/* As in mem.c, moving a mapping also enables it. */
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_base_ignore(mem_mapping_t *map, uint32_t mask) { map->base_ignore = mask; }
void mem_mapping_set_p(mem_mapping_t *map, void *priv) { map->priv = priv; }
static void *io_map[0x10000];
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; for (int i = 0; i < s; i++) io_map[b + i] = (void *) ib; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) iw; (void) il; (void) ib; (void) ob; (void) ow; (void) ol; (void) p; for (int i = 0; i < s; i++) io_map[b + i] = NULL; }

int video_set_override(int val) { (void) val; return 0; }
int vinput_is_pal(const vinput_t *v) { (void) v; return 0; }
int vinput_width(const vinput_t *v) { (void) v; return 720; }
int vinput_field_lines(const vinput_t *v) { (void) v; return 240; }
void vinput_next_field(vinput_t *v) { (void) v; }
int vinput_field(const vinput_t *v) { (void) v; return 0; }
const uint8_t *vinput_line(const vinput_t *v, int line) { (void) v; (void) line; return NULL; }
void *saa711x_init_config(void *i2c) { (void) i2c; return NULL; }
void saa711x_close(void *p) { (void) p; }
void saa711x_reset(void *p) { (void) p; }
void saa711x_set_source(void *p, vinput_t *v) { (void) p; (void) v; }
int saa711x_output_ready(void *p) { (void) p; return 0; }
int saa711x_window(void *p, struct vpx_window_t *w) { (void) p; memset(w, 0, sizeof(*w)); return 0; }
void *px0002_init(void *i2c, uint8_t id) { (void) i2c; (void) id; return NULL; }
void px0002_close(void *p) { (void) p; }
void *pcf8574_init(void *i2c, uint8_t a) { (void) i2c; (void) a; return NULL; }
void pcf8574_close(void *p) { (void) p; }
tvtuner_t *tvtuner_init(void *i2c, uint8_t a, int type) { (void) i2c; (void) a; (void) type; return NULL; }
void tvtuner_close(tvtuner_t *t) { (void) t; }

/* ---- harness ---------------------------------------------------------- */

#define LIN 0xe0000000u

typedef struct {
    const char *name;
    int         local;
    int         flags;
    int         memory; /* the option: KB, from the 5429 up MB */
    int         rev_b;  /* the 5446's option */
} card_t;

static const card_t cards[] = {
    { "5401", CIRRUS_ID_CLGD5401, DEVICE_ISA16, 256 },
    { "5402", CIRRUS_ID_CLGD5402, DEVICE_ISA16, 512 },
    { "5420", CIRRUS_ID_CLGD5420, DEVICE_ISA16, 1024 },
    { "5422", CIRRUS_ID_CLGD5422, DEVICE_ISA16, 1024 },
    { "5424", CIRRUS_ID_CLGD5424, DEVICE_VLB, 1024 },
    { "5426", CIRRUS_ID_CLGD5426, DEVICE_VLB, 2048 },
    { "5428", CIRRUS_ID_CLGD5428, DEVICE_VLB, 2048 },
    { "5429", CIRRUS_ID_CLGD5429, DEVICE_VLB, 2 },
    { "5430", CIRRUS_ID_CLGD5430, DEVICE_PCI, 2 },
    { "5434", CIRRUS_ID_CLGD5434, DEVICE_PCI, 4 },
    { "5436", CIRRUS_ID_CLGD5436, DEVICE_PCI, 4 },
    { "5440", CIRRUS_ID_CLGD5440 | 0x400, DEVICE_PCI, 2 },
    { "5446", CIRRUS_ID_CLGD5446, DEVICE_PCI, 4 },
    { "5446 2 MB", CIRRUS_ID_CLGD5446, DEVICE_PCI, 2 },
    { "5446B", CIRRUS_ID_CLGD5446, DEVICE_PCI, 4, 1 },
    { "5480", CIRRUS_ID_CLGD5480, DEVICE_PCI, 4 },
};

static const card_t *card;
static gd54xx_t     *cl;
static svga_t       *sv;
static int           id;
static bitmap_t      bmp;
static int           failures;
static int           checks;
static int           max_shown = 60;
static uint32_t      seed = 1;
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

static uint32_t
rnd(uint32_t n)
{
    seed = seed * 1103515245u + 12345u;
    return ((seed >> 8) ^ (seed >> 20)) % n;
}

/* The current card's mapping at an address, the last added first. */
static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) && ((mappings[i]->priv == cl) || (mappings[i]->priv == sv)))
            return mappings[i];
    return NULL;
}

static void
wr(uint32_t a, uint32_t v, int n)
{
    mem_mapping_t *m = find(a);

    if (!m)
        return;
    if ((n == 4) && m->write_l)
        m->write_l(a, v, m->priv);
    else if (n == 4) {
        m->write_w(a, v, m->priv);
        m->write_w(a + 2, v >> 16, m->priv);
    } else if (n == 2)
        m->write_w(a, v, m->priv);
    else
        m->write_b(a, v, m->priv);
}

static uint32_t
rd(uint32_t a, int n)
{
    mem_mapping_t *m = find(a);

    if (!m)
        return 0xffffffffu >> ((4 - n) * 8);
    if ((n == 4) && m->read_l)
        return m->read_l(a, m->priv);
    if (n == 4)
        return m->read_w(a, m->priv) | ((uint32_t) m->read_w(a + 2, m->priv) << 16);
    return (n == 2) ? m->read_w(a, m->priv) : m->read_b(a, m->priv);
}

static void out(uint16_t p, uint8_t v) { gd54xx_out(p, v, cl); }
static uint8_t in(uint16_t p) { return gd54xx_in(p, cl); }
static void crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); }

static void
hdr(int v)
{
    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    out(0x3c6, v);
}

/* The hidden DAC register at 3C6h: four reads open it. A read of it shuts it again, but not on
   the 5428, nor on the 5430 to 5446 as long as no other port is used. */
static void
test_hdr_reads(void)
{
    const int alpine = (id >= CIRRUS_ID_CLGD5430) && (id <= CIRRUS_ID_CLGD5446);
    const int open   = alpine || (id == CIRRUS_ID_CLGD5428);

    if (id < CIRRUS_ID_CLGD5422)
        return;
    hdr(0);
    out(0x3c6, 0xff);
    CHECK(in(0x3c6) == 0xff, "the pixel mask");
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    out(0x3c6, 0xc5);
    CHECK((cl->ramdac.ctrl == 0xc5) == open, "HDR written after five reads: %02x", cl->ramdac.ctrl);
    in(0x3c8);
    out(0x3c6, 0xff);
    hdr(0xe1);
    CHECK(cl->ramdac.ctrl == 0xe1, "HDR written after four reads: %02x", cl->ramdac.ctrl);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    CHECK(in(0x3c6) == 0xe1, "HDR read");
    if (alpine) {
        in(0x3c4);
        out(0x3c6, 0xff);
        CHECK(cl->ramdac.ctrl == 0xe1, "HDR shut by another port: %02x", cl->ramdac.ctrl);
    }
    in(0x3c8);
    out(0x3c6, 0xff);
    CHECK(in(0x3c6) == 0xff, "the pixel mask again");
    hdr(0);
}

static void
start_card(const card_t *d, int legacy)
{
    static device_t dev;

    memset(&dev, 0, sizeof(dev));
    card            = d;
    config_memory   = d->memory;
    config_revision = d->rev_b;
    vga_legacy_core = legacy;
    dev.local       = d->local;
    dev.flags       = d->flags;
    if (!bmp.dat) {
        bmp.w = bmp.h = 2048;
        bmp.dat = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    cl = gd54xx_init(&dev);
    sv = &cl->svga;
    id = sv->crtc[0x27];
    if (cl->pci) {
        cl_pci_write(0, 0x13, 1, LIN >> 24, cl);
        cl_pci_write(0, 0x04, 1, 3, cl);
    }
    out(0x3c2, 0x23);
    seq(0x06, 0x12); /* the extensions unlocked */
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
    in(0x3da);
    out(0x3c0, 0x20);
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, i & 63);
        out(0x3c9, (i >> 2) & 63);
        out(0x3c9, (i * 5) & 63);
    }
    for (uint32_t i = 0; i < sv->vram_max; i++)
        sv->vram[i] = (i * 2654435761u) >> 24;
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

static void
use(gd54xx_t *c)
{
    cl = c;
    sv = &c->svga;
}

static uint32_t
pal(int i)
{
    return makecol32(t6[i & 63], t6[(i >> 2) & 63], t6[(i * 5) & 63]) & 0xffffff;
}

/* ---- the display ------------------------------------------------------ */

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
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    if (!c) { /* the old code: two calls a line */
        for (int i = 0; i < 2 * sv->vtotal * (n + 1); i++)
            svga_poll(sv);
        return;
    }
    do
        run_lines(1);
    while (c->vc != 0);
    run_lines(c->vtotal * n);
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    return bmp.line[(c->act_y + y) & 2047][c->act_x + x] & 0xffffff;
}

/* 40 characters by 64 lines (a field's, interlaced) of 60 by 320, packed pixels. */
static void
set_mode(int sr7, int dac, int pitch, int ilace)
{
    seq(0x07, (sv->seqregs[0x07] & 0xf0) | sr7);
    hdr(dac);
    crtc(0x11, 0);
    crtc(0x00, 60 - 5);
    crtc(0x01, 39);
    crtc(0x02, 41);
    crtc(0x03, 0x80 | 26);
    crtc(0x04, 45);
    crtc(0x05, 0x80 | 18);
    crtc(0x06, 320 - 256 - 2);
    crtc(0x12, 63);
    crtc(0x10, 290 - 256);
    crtc(0x15, 284 - 256);
    crtc(0x16, 60);
    crtc(0x07, 0x1d); /* bit 8 of the total, the sync start, the blanking start and the line compare */
    crtc(0x09, 0x40);
    crtc(0x11, 4);
    crtc(0x18, 0xff);
    crtc(0x13, pitch);
    crtc(0x14, 0);
    crtc(0x17, 0xe3);
    crtc(0x08, 0);
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    crtc(0x1a, ilace ? 1 : 0);
    crtc(0x1b, 0x22 | ((pitch >> 4) & 0x10));
}

typedef struct {
    const char *name;
    int         sr7;
    int         dac;
    int         bytes; /* a pixel */
    int         from;  /* the first chip with it, by its place in the list above */
    int         fmt;
} mode_rec_t;

static const mode_rec_t modes[] = {
    { "8 bpp", 0x01, 0x00, 1, 0, 8 },
    { "5-5-5, clock x2", 0x03, 0xc0, 2, 3, 15 },
    { "5-5-5 mix", 0x03, 0x90, 2, 3, 115 },
    { "5-6-5, clock x2", 0x03, 0xc1, 2, 3, 16 },
    { "5-6-5", 0x07, 0xc1, 2, 5, 16 },
    { "8-8-8", 0x05, 0xc5, 3, 3, 24 },
    { "8-8-8-8", 0x09, 0xc5, 4, 9, 32 },
    { "grey", 0x01, 0xc8, 1, 5, 80 },
    { "3-3-2", 0x01, 0xc9, 1, 5, 81 },
};

static int
card_index(void)
{
    return (int) (card - cards);
}

static int
has_mode(const mode_rec_t *m)
{
    if (card_index() < m->from)
        return 0;
    if ((m->bytes == 4) && (id == CIRRUS_ID_CLGD5440))
        return 0;
    return (m->fmt != 115) || (id != CIRRUS_ID_CLGD5480);
}

static uint32_t
want(int fmt, uint32_t a)
{
    const uint8_t *v = sv->vram;
    const uint32_t m = sv->vram_mask;
    const uint32_t w = v[a & m] | (v[(a + 1) & m] << 8);

    switch (fmt) {
        case 8:
            return pal(v[a & m]);
        case 80:
            return t8[v[a & m]] & 0xffffff;
        case 81:
            return t332[v[a & m]] & 0xffffff;
        case 115:
            return (w & 0x8000) ? pal(w & 255) : (t15[w] & 0xffffff);
        case 15:
            return t15[w] & 0xffffff;
        case 16:
            return t16[w] & 0xffffff;
        default:
            return w | (v[(a + 2) & m] << 16);
    }
}

static void
picture(const mode_rec_t *m, uint32_t start, int h, const char *what)
{
    int bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < 320; x++) {
            const uint32_t w = want(m->fmt, start + (uint32_t) (y * 320 + x) * m->bytes);

            if ((pixel(x, y) != w) && !bad++)
                CHECK(0, "%s, %s at %d,%d: %06x not %06x", m->name, what, x, y, pixel(x, y), w);
        }
    checks++;
}

static int
mode_pitch(const mode_rec_t *m)
{
    /* The 5434's 32 bit pixels: CR13 counts 16 bytes. */
    return (320 * m->bytes) >> (((m->bytes == 4) && (id < CIRRUS_ID_CLGD5436)) ? 4 : 3);
}

static void
test_formats(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        const mode_rec_t *m = &modes[i];
        uint32_t          start;

        if (!has_mode(m))
            continue;
        set_mode(m->sr7, m->dac, mode_pitch(m), 0);
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        CHECK((c->hdispend == 40) && (c->htotal == 60) && (c->vdispend == 64) && (c->vtotal == 320),
              "%s: timing %d %d %d %d", m->name, c->hdispend, c->htotal, c->vdispend, c->vtotal);
        CHECK((c->act_w == 320) && (c->act_h == 64), "%s: size %dx%d", m->name, c->act_w, c->act_h);
        picture(m, 0, 64, "from 0");

        /* The start address, with a bit past 16 where there is memory for it. */
        start = 0x1234;
        crtc(0x0c, 0x12);
        if (sv->vram_max >= (512 << 10)) {
            start |= 0x10000;
            crtc(0x1b, sv->crtc[0x1b] | 0x01);
        }
        crtc(0x0d, 0x34);
        run_frames(2);
        picture(m, start * 4, 64, "start");

        /* A write shows in the next picture. */
        gdc(0x09, (start * 4 + 0x3000) >> 12);
        wr(0xa0000 + ((start * 4) & 0xfff), 0x5a3c, 2);
        CHECK(sv->vram[start * 4 + 0x3000] == 0x3c, "%s: the write", m->name);
        gdc(0x09, 0);
        run_frames(2);
        picture(m, start * 4, 64, "written");
        crtc(0x1b, sv->crtc[0x1b] & ~1);

        /* Interlaced: the same picture from two fields. */
        set_mode(m->sr7, m->dac, mode_pitch(m), 1);
        run_frames(4);
        CHECK(c->ext.ilace && (c->act_h == 128), "%s: interlaced %d lines", m->name, c->act_h);
        picture(m, 0, 128, "interlaced");
        crtc(0x1a, 0);
    }
    hdr(0);
}

/* SR07's 24 bit pixels (a byte a VCLK) with the DAC in its palette mode: each byte is a pixel, as
   the Imagine 128's DAC shows the GD5424's mode 10Fh. */
static void
test_bytes(void)
{
    const mode_rec_t m = { "8-8-8 bytes", 0x05, 0x00, 3, 3, 8 };
    vgacore_t       *c = (vgacore_t *) sv->vgacore;

    /* From the 5436 on VCLK is the pixel rate. */
    if ((card_index() < m.from) || ((id >= CIRRUS_ID_CLGD5436) && (id != CIRRUS_ID_CLGD5440)))
        return;
    for (int border = 0; border < 2; border++) {
        int      bad = 0;
        uint64_t was;

        set_mode(m.sr7, 0xc5, mode_pitch(&m), 0);
        run_frames(2);
        was = c->char_ticks * (uint64_t) c->htotal;
        set_mode(m.sr7, m.dac, mode_pitch(&m), 0);
        if (border)
            crtc(0x1b, sv->crtc[0x1b] & ~0x20);
        run_frames(2);
        CHECK((c->hdispend == 120) && (c->htotal == 180) && (c->act_w == 960) && (c->act_h == 64), "timing %d %d, size %dx%d",
              c->hdispend, c->htotal, c->act_w, c->act_h);
        CHECK(llabs((long long) (c->char_ticks * (uint64_t) c->htotal - was)) <= c->htotal * 2, "the line's time changed");
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 960; x++)
                if ((pixel(x, y) != pal(sv->vram[y * 960 + x])) && !bad++)
                    CHECK(0, "at %d,%d: %06x not %06x", x, y, pixel(x, y), pal(sv->vram[y * 960 + x]));
        checks++;
    }
    hdr(0);
}

/* CR1A bit 1: CR0C and the extensions wait for CR0D. */
static void
test_start(void)
{
    set_mode(0x01, 0, 40, 0);
    if (card_index() < 2)
        return;
    crtc(0x1a, 0x02);
    crtc(0x0c, 0x05);
    run_frames(2);
    picture(&modes[0], 0, 64, "CR0C alone");
    crtc(0x0d, 0x00);
    run_frames(2);
    picture(&modes[0], 0x500 * 4, 64, "CR0D the same");
    crtc(0x1a, 0);
    crtc(0x0c, 0x06);
    run_frames(2);
    picture(&modes[0], 0x600 * 4, 64, "at once");
}

static uint32_t
right_border(void)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    return bmp.line[(c->act_y + 30) & 2047][c->act_x + c->act_w + 4] & 0xffffff;
}

static void
test_blanking(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    /* By display enable: no border whatever the registers say. */
    set_mode(0x01, 0, 40, 0);
    crtc(0x02, 44);
    crtc(0x07, 0x15);
    crtc(0x15, 70);
    attr(0x11, 5);
    in(0x3da);
    out(0x3c0, 0x20);
    run_frames(2);
    CHECK((c->out_w == 320) && (c->out_h == 64), "by display enable: %dx%d", c->act_w, c->act_h);

    /* By the registers: the border, in AR11's colour or the extended palette's. */
    crtc(0x1b, 0x02);
    crtc(0x15, 80);
    crtc(0x16, 310 & 255);
    run_frames(3);
    CHECK((c->act_w == 320) && (c->out_w > 320) && (c->out_h > 64), "a border: %dx%d", c->out_w, c->out_h);
    CHECK(right_border() == pal(5), "AR11's colour: %06x", right_border());
    seq(0x12, 0x02);
    out(0x3c8, 2);
    out(0x3c9, 63);
    out(0x3c9, 1);
    out(0x3c9, 2);
    out(0x3c7, 2);
    CHECK((in(0x3c9) == 63) && (in(0x3c9) == 1) && (in(0x3c9) == 2), "the extended palette read back");
    seq(0x12, 0x80);
    run_frames(3);
    CHECK(right_border() == ((id > CIRRUS_ID_CLGD5422) ? (makecol32(t6[63], t6[1], t6[2]) & 0xffffff) : pal(5)),
          "SR12 bit 7: %06x", right_border());
    seq(0x12, 0);
    out(0x3c7, 2);
    CHECK((in(0x3c9) == 2) && (in(0x3c9) == 0) && (in(0x3c9) == 10), "entry 2 is as it was");

    /* CR1A 5:4: two more bits of the horizontal blanking end. */
    if (id > CIRRUS_ID_CLGD5422) {
        crtc(0x1b, 0x82);
        crtc(0x1a, 0x10);
        CHECK(c->hblank_end_mask == 0xff, "CR1B bit 7");
        crtc(0x1a, 0);
    }
    attr(0x11, 0);
    in(0x3da);
    out(0x3c0, 0x20);
}

/* What the Acumos data sheets have that the later manuals do not. */
static void
test_acumos(void)
{
    vgacore_t *c    = (vgacore_t *) sv->vgacore;
    int        seen = 0;

    /* 132-column text: one character map, SR03 bits 2-0 its number. */
    set_mode(0x00, 0, 40, 0);
    gdc(0x06, 0x0e);
    attr(0x10, 0);
    seq(0x03, 0x05);
    CHECK(!c->ext.font_sel, "VGA text has two maps");
    if (id == CIRRUS_ID_CLGD5401)
        crtc(0x00, 0x9f);
    else
        crtc(0x1b, 0x42);
    CHECK(c->ext.font_sel == ((id == CIRRUS_ID_CLGD5480) ? 0 : 6), "map 5: %d", c->ext.font_sel);
    seq(0x03, 0x02);
    CHECK(c->ext.font_sel == ((id == CIRRUS_ID_CLGD5480) ? 0 : 3), "map 2: %d", c->ext.font_sel);
    seq(0x03, 0);
    gdc(0x06, 0x05);
    attr(0x10, 0x41);
    in(0x3da);
    out(0x3c0, 0x20);
    if (id != CIRRUS_ID_CLGD5402) {
        set_mode(0x01, 0, 40, 0);
        return;
    }

    /* The AVGA2's BIOS: CR02 as CR01, blanking ending in the first line and character. */
    set_mode(0x01, 0, 40, 0);
    crtc(0x1b, 0x02);
    crtc(0x02, 39);
    crtc(0x15, 63);
    crtc(0x07, 0x15);
    crtc(0x16, 0);
    run_frames(2);
    CHECK((c->act_w == 320) && (c->act_h == 64), "the picture whole: %dx%d", c->act_w, c->act_h);

    /* Interlaced: no border, no line compare, the field in 3DAh bit 6. */
    set_mode(0x01, 0, 40, 1);
    crtc(0x1b, 0x02);
    crtc(0x18, 20);
    crtc(0x07, 0x0d);
    run_frames(3);
    CHECK((c->out_w == 320) && (c->out_h == 128), "interlaced: %dx%d", c->out_w, c->out_h);
    CHECK(c->line_compare > c->vtotal, "no line compare: %d", c->line_compare);
    for (int f = 0; f < 4; f++) {
        run_lines(c->vtotal);
        CHECK(!(in(0x3da) & 0x40) == !!c->field, "the field's bit, field %d", c->field);
        seen |= 1 << c->field;
    }
    CHECK(seen == 3, "both fields");
    set_mode(0x01, 0, 40, 0);
}

static uint32_t
cursor_want(int x, int y, uint32_t under, int size, uint32_t base)
{
    const uint32_t a  = base + y * ((size == 64) ? 16 : 4) + (x >> 3);
    const int      p0 = (sv->vram[a] >> (7 - (x & 7))) & 1;
    const int      p1 = (sv->vram[a + ((size == 64) ? 8 : 128)] >> (7 - (x & 7))) & 1;

    if (!p0 && !p1)
        return under;
    if (p0 && !p1)
        return under ^ 0xffffff;
    return p0 ? (makecol32(t6[10], t6[20], t6[30]) & 0xffffff) : (makecol32(t6[40], t6[50], t6[60]) & 0xffffff);
}

static void
test_cursor(void)
{
    if (id < CIRRUS_ID_CLGD5420)
        return;
    seq(0x12, 0x02);
    out(0x3c8, 0);
    out(0x3c9, 40);
    out(0x3c9, 50);
    out(0x3c9, 60);
    out(0x3c8, 15);
    out(0x3c9, 10);
    out(0x3c9, 20);
    out(0x3c9, 30);
    for (int large = 0; large <= (id >= CIRRUS_ID_CLGD5422); large++) {
        const int      size = large ? 64 : 32;
        const uint32_t base = sv->vram_max - 0x4000 + (large ? (2 << 10) : (5 << 8));

        for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
            const mode_rec_t *m = &modes[i];

            if (!has_mode(m))
                continue;
            set_mode(m->sr7, m->dac, mode_pitch(m), 0);
            seq(0x12, 0x01 | (large << 2));
            seq(0x13, large ? 8 : 5);
            for (int pass = 0; pass < 2; pass++) {
                const int cx  = pass ? 299 : 13;
                const int cy  = pass ? 50 : 3;
                int       bad = 0;

                out(0x3c4, 0x10 | ((cx & 7) << 5));
                out(0x3c5, cx >> 3);
                out(0x3c4, 0x11 | ((cy & 7) << 5));
                out(0x3c5, cy >> 3);
                run_frames(3);
                for (int y = 0; y < 64; y++)
                    for (int x = 0; x < 320; x++) {
                        uint32_t w = want(m->fmt, (uint32_t) (y * 320 + x) * m->bytes);

                        if ((x >= cx) && (x < (cx + size)) && (y >= cy) && (y < (cy + size)))
                            w = cursor_want(x - cx, y - cy, w, size, base);
                        if ((pixel(x, y) != w) && !bad++)
                            CHECK(0, "%s, %d at %d,%d: %06x not %06x", m->name, size, x, y, pixel(x, y), w);
                    }
                checks++;
            }
        }
    }
    seq(0x12, 0);
    hdr(0);
    run_frames(2);
}

/* 320 pixels on 400 lines (VESA's and DirectDraw's 320x200) in every format, on both cores: the whole picture at the
   format's own rate, shown twice as wide, the pointer too; with doubling off as it is. The clock is held against
   gd54xx_core_clock()'s, which test_clock() checks. */
static void
test_320(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    seq(0x12, 0x02);
    out(0x3c8, 0);
    out(0x3c9, 40);
    out(0x3c9, 50);
    out(0x3c9, 60);
    out(0x3c8, 15);
    out(0x3c9, 10);
    out(0x3c9, 20);
    out(0x3c9, 30);
    out(0x3c2, 0x2f); /* VCLK3 */
    seq(0x0e, 0x4a);
    seq(0x1e, 0x2b);
    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        const mode_rec_t *m = &modes[i];

        if (!has_mode(m))
            continue;
        for (int off = 0; off < 2; off++) {
            const int      wide = !off;
            const int      ptr  = id >= CIRRUS_ID_CLGD5420;
            const int      cx   = 299;
            const int      cy   = 20;
            const uint32_t base = sv->vram_max - 0x4000 + (5 << 8);
            int            bad  = 0;
            int            w;
            int            h;
            double         hz;

            disable_doubling = off;
            set_mode(m->sr7, m->dac, mode_pitch(m), 0);
            /* 449 lines, 400 shown, each twice */
            crtc(0x11, 0);
            crtc(0x06, 0xbf);
            crtc(0x07, 0x1f);
            crtc(0x09, 0x41);
            crtc(0x10, 0x9c);
            crtc(0x12, 0x8f);
            crtc(0x15, 0x96);
            crtc(0x16, 0xb9);
            if (ptr) {
                seq(0x12, 0x01);
                seq(0x13, 5);
                out(0x3c4, 0x10 | ((cx & 7) << 5));
                out(0x3c5, cx >> 3);
                out(0x3c4, 0x11 | ((cy & 7) << 5));
                out(0x3c5, cy >> 3);
            }
            svga_recalctimings(sv);
            hz = (cpuclock * 4294967296.0) / sv->clock;
            if (id != CIRRUS_ID_CLGD5401) /* its four clocks are fixed */
                CHECK(fabs((hz / gd54xx_core_clock(sv, 3)) - 1.0) < 0.0001, "%s, 320x200: %.0f Hz, not %.0f", m->name, hz, gd54xx_core_clock(sv, 3));
            if (c)
                vgacore_invalidate(sv);
            else if (off) /* only one line of each pair is drawn */
                continue;
            else
                sv->fullchange = sv->monitor->mon_changeframecount = 3;
            run_frames(3);
            w = c ? (c->act_w * c->out_rep) : sv->hdisp;
            h = c ? c->act_h : sv->dispend;
            CHECK((w == (320 << wide)) && (h == 400), "%s, 320x200, doubling %s: %dx%d", m->name, off ? "off" : "on", w, h);
            for (int y = 0; y < 400; y++)
                for (int x = 0; x < (320 << wide); x++) {
                    const int      px = x >> wide;
                    const uint32_t at = c ? bmp.line[(c->act_y + y) & 2047][(c->act_x << wide) + x] : bmp.line[(sv->y_add + y) & 2047][sv->x_add + x];
                    uint32_t       e  = want(m->fmt, (uint32_t) ((y >> 1) * 320 + px) * m->bytes);

                    if (ptr && (px >= cx) && (px < (cx + 32)) && (y >= cy) && (y < (cy + 32)))
                        e = cursor_want(px - cx, y - cy, e, 32, base);
                    if (((at & 0xffffff) != e) && !bad++)
                        CHECK(0, "%s, 320x200, doubling %s, at %d,%d: %06x not %06x", m->name, off ? "off" : "on", x, y, at & 0xffffff, e);
                }
            checks++;
        }
    }
    disable_doubling = 0;
    seq(0x12, 0);
    hdr(0);
    out(0x3c2, 0x23);
}

static void
test_clock(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    set_mode(0x01, 0, 40, 0);
    out(0x3c2, 0x2f); /* VCLK3 */
    seq(0x0e, 0x4a);
    seq(0x1e, 0x2b); /* 14.318 x 74 / (21 x 2) = 25.227 MHz */
    svga_recalctimings(sv);
    if (id == CIRRUS_ID_CLGD5401) {
        /* Its four are fixed. */
        static const double hz[4] = { 25057000.0, 28189000.0, 41164000.0, 35795000.0 };

        for (int i = 0; i < 4; i++) {
            out(0x3c2, 0x23 | (i << 2));
            svga_recalctimings(sv);
            CHECK(fabs((sv->clock * hz[i]) / (cpuclock * 4294967296.0) - 1.0) < 0.0001, "clock %d: %f", i, sv->clock);
        }
        out(0x3c2, 0x23);
        return;
    }
    CHECK(fabs((sv->clock * 25227272.7) / (cpuclock * 4294967296.0) - 1.0) < 0.0001, "VCLK3: %f", sv->clock);
    if (card_index() >= 3) {
        const double one = sv->clock;

        set_mode(0x03, 0xc1, 80, 0); /* a VCLK a byte */
        CHECK(fabs(sv->clock / one - ((id >= CIRRUS_ID_CLGD5436) ? 1.0 : 2.0)) < 0.001, "SR07 code 1: %f", sv->clock / one);
        set_mode(0x05, 0xc5, 120, 0);
        CHECK(fabs(sv->clock / one - ((id >= CIRRUS_ID_CLGD5436) ? 1.0 : 3.0)) < 0.001, "SR07 code 2: %f", sv->clock / one);
    }
    hdr(0);
    out(0x3c2, 0x23);
    if (id >= CIRRUS_ID_CLGD5434) {
        set_mode(0x01, 0, 40, 0);
        crtc(0x1c, 7 << 3);
        CHECK(c->ext.line_adj == 4, "CR1C");
        CHECK(llabs(c->line_extra - (int64_t) (sv->clock * 4)) <= 1, "four clocks more a line");
        run_frames(2);
        picture(&modes[0], 0, 64, "longer lines");
        crtc(0x1c, 0);
    }
}

/* CR31 to CR3F: the video window, 5-5-5 at 1:1 and at twice the size, over 8 bits a pixel. */
static void
test_overlay(void)
{
    const uint32_t src = 0x30000;

    if (id < CIRRUS_ID_CLGD5446)
        return;
    set_mode(0x01, 0, 40, 0);
    for (int zoom = 0; zoom < 2; zoom++) {
        int bad = 0;

        crtc(0x31, zoom ? 128 : 0);
        crtc(0x32, zoom ? 128 : 0);
        crtc(0x33, 16 / 4); /* region 1: the dwords left of the window */
        crtc(0x34, 160 / 4);
        crtc(0x35, 0);
        crtc(0x36, 0);
        crtc(0x37, 10);
        crtc(0x38, 41);
        crtc(0x39, 0);
        crtc(0x3a, (src >> 2) & 255);
        crtc(0x3b, (src >> 10) & 255);
        crtc(0x3c, (src >> 18) & 15);
        crtc(0x3d, 640 >> 3);
        crtc(0x3f, 0);
        crtc(0x3e, 0x01 | (4 << 1));
        run_frames(3);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 320; x++) {
                uint32_t w = want(8, y * 320 + x);

                if ((y >= 10) && (y <= 41) && (x >= 16) && (x < 176)) {
                    const uint32_t a = src + ((y - 10) >> zoom) * 640 + ((x - 16) >> zoom) * 2;
                    const uint32_t v = sv->vram[a] | (sv->vram[a + 1] << 8);

                    w = (((v << 3) & 0xf8) | ((v >> 2) & 7)) | (((v << 6) & 0xf800) | ((v << 1) & 0x700)) |
                        (((v << 9) & 0xf80000) | ((v << 4) & 0x70000));
                }
                if ((pixel(x, y) != w) && !bad++)
                    CHECK(0, "zoom %d at %d,%d: %06x not %06x", zoom, x, y, pixel(x, y), w);
            }
        checks++;
    }
    /* Off again. */
    crtc(0x3e, 0);
    run_frames(2);
    picture(&modes[0], 0, 64, "the window off");

    /* CR1A bit 1: the window waits for CR37. */
    crtc(0x1a, 2);
    crtc(0x37, 5);
    crtc(0x3e, 9);
    run_frames(2);
    CHECK(cl->ov_shown.wvs == 5, "CR37 hands over: %d", cl->ov_shown.wvs);
    crtc(0x38, 30);
    run_frames(2);
    CHECK(cl->ov_shown.wve == 41, "CR38 waits: %d", cl->ov_shown.wve);
    crtc(0x37, 5);
    run_frames(2);
    CHECK(cl->ov_shown.wve == 30, "... for CR37, written the same: %d", cl->ov_shown.wve);
    crtc(0x3e, 0);
    crtc(0x1a, 0);
}

/* A video window 160 x 32 at 16,10 of a 320-pixel 8-bit picture, 1:1, from src. */
static void
window(int fmt, uint32_t src, int pitch)
{
    crtc(0x31, 0);
    crtc(0x32, 0);
    crtc(0x33, 16 / 4);
    crtc(0x34, 160 / 4);
    crtc(0x35, 0);
    crtc(0x36, 0);
    crtc(0x37, 10);
    crtc(0x38, 41);
    crtc(0x39, 0);
    crtc(0x3a, (src >> 2) & 255);
    crtc(0x3b, (src >> 10) & 255);
    crtc(0x3c, (src >> 18) & 15);
    crtc(0x3d, pitch >> 3);
    crtc(0x3e, 0x01 | (fmt << 1));
}

static int
clamp8(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

static uint32_t
yuv(int y, int u, int v)
{
    const int l = (298 * (y - 16)) >> 8;

    u -= 128;
    v -= 128;
    return (clamp8(l + ((409 * v) >> 8)) << 16) | (clamp8(l - ((100 * u + 208 * v) >> 8)) << 8) | clamp8(l + ((516 * u) >> 8));
}

static int
plane(int p, int x, int y)
{
    return (p == 0) ? ((x * 3 + y * 5) % 250) : ((p == 1) ? (40 + ((x * 7 + y * 11) % 180)) : (50 + ((x * 13 + y * 3) % 160)));
}

/* What is in the window against the planes: step the pixels of a source pixel, left its first one. */
static void
window_is(const char *what, int left, int cw, int ch)
{
    int bad = 0;

    run_frames(3);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 160; x++) {
            const uint32_t w = yuv(plane(0, x, y), plane(1, x / cw, y / ch), plane(2, x / cw, y / ch));

            if ((pixel(left + x, y + 10) != w) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(left + x, y + 10), w);
        }
    checks++;
}

/* Blanking that ends past the line does not cover the start of the next one. */
static void
test_blank_past_line(void)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    set_mode(0x01, 0, 40, 0);
    crtc(0x1b, 0x02);
    crtc(0x03, 0x80 | 5); /* 69 of 60 characters */
    crtc(0x05, 18);
    run_frames(3);
    CHECK((c->act_w == 320) && (pixel(8, 12) == want(8, 12 * 320 + 8)), "blanking past the line: %d wide, %06x", c->act_w, pixel(8, 12));
}

/* The fourth aperture of the 5446 and 5480, the "video aperture", in its modes; CR5D; the 5480's
   YUV 4:2:0 window. */
static void
test_video_aperture(void)
{
    const uint32_t ap   = 0xc00000;
    const int      c5480 = (id == CIRRUS_ID_CLGD5480);
    const uint32_t mask = sv->vram_mask;

    if (id < CIRRUS_ID_CLGD5436)
        return;
    set_mode(0x01, 0, 40, 0);
    cl->linear_mask   = 0x3fffff;
    cl->aperture_mask = 3;
    if (id < CIRRUS_ID_CLGD5446) { /* the 5436's is reserved */
        sv->vram[0x30000] = 0x5a;
        gd54xx_writeb_linear(ap + 0x30000, 0x11, cl);
        CHECK((sv->vram[0x30000] == 0x5a) && (gd54xx_readb_linear(ap + 0x30000, cl) == 0xff), "reserved");
        return;
    }
    crtc(0x3e, 0);
    crtc(0x3f, 0);
    if (c5480)
        crtc(0x63, 0);

    /* CR3F bit 4 clear: the frame buffer as it is, in every size and write mode. */
    gd54xx_writel_linear(ap + 0x30000, 0x44332211, cl);
    gd54xx_writew_linear(ap + 0x30004, 0x6655, cl);
    gd54xx_writeb_linear(ap + 0x30006, 0x77, cl);
    for (int i = 0; i < 7; i++)
        CHECK(sv->vram[0x30000 + i] == 0x11 * (i + 1), "plain %d: %02x", i, sv->vram[0x30000 + i]);
    CHECK(gd54xx_readl_linear(ap + 0x30000, cl) == 0x44332211, "plain readl");
    CHECK(gd54xx_readw_linear(ap + 0x30004, cl) == 0x6655, "plain readw");
    CHECK(gd54xx_readb_linear(ap + 0x30006, cl) == 0x77, "plain readb");

    /* BT.601's red, yellow and blue, in UYVY, as the colours they are. */
    for (int i = 0; i < 3; i++) {
        static const uint32_t bar[3] = { 0x51f0515a, 0xd292d210, 0x296e29f0 };

        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 168; x += 2)
                gd54xx_writel_linear(ap + 0x30000 + y * 512 + x * 2, bar[i], cl);
        window(0, 0x30000, 512);
        run_frames(3);
        const uint32_t c = pixel(60, 20);
        const int      cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
        CHECK((i == 0) ? ((cr > 250) && (cg < 4) && (cb < 4)) :
              (i == 1) ? ((cr > 250) && (cg > 250) && (cb < 4)) : ((cr < 4) && (cg < 4) && (cb > 250)), "bar %d: %06x", i, c);
    }

    /* A packed picture through it, and CR5D: the window two bytes on, then the picture too. */
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 168; x += 2)
            gd54xx_writel_linear(ap + 0x30000 + y * 512 + x * 2,
                                 plane(1, x / 2, y) | (plane(0, x, y) << 8) | (plane(2, x / 2, y) << 16) | ((uint32_t) plane(0, x + 1, y) << 24), cl);
    window(0, 0x30000, 512);
    window_is("packed", 16, 2, 1);
    crtc(0x5d, 0x02);
    window_is("CR5D bits 1-0", 18, 2, 1);
    crtc(0x5d, 0x30);
    run_frames(3);
    CHECK((pixel(16 + 162, 12) == yuv(plane(0, 162, 2), plane(1, 81, 2), plane(2, 81, 2))) &&
          (pixel(16 + 163, 12) == want(8, 12 * 320 + 179)), "CR5D bits 5-4: %06x %06x", pixel(178, 12), pixel(179, 12));
    crtc(0x5d, 0x00);
    crtc(0x3a, (0x30000 >> 2) & 255);
    window(4, 0x30000, 512);
    crtc(0x5d, 0x08);
    run_frames(3);
    {
        const uint32_t v = sv->vram[0x30002] | (sv->vram[0x30003] << 8);
        const uint32_t w = (((v << 3) & 0xf8) | ((v >> 2) & 7)) | (((v << 6) & 0xf800) | ((v << 1) & 0x700)) |
                           (((v << 9) & 0xf80000) | ((v << 4) & 0x70000));

        CHECK(pixel(16, 10) == w, "CR5D bits 3-2: %06x not %06x", pixel(16, 10), w);
    }
    crtc(0x5d, 0x00);
    crtc(0x3e, 0);

    if (!c5480) {
        /* The planar assist: figure 9-1's places, then a picture of three planes. */
        const uint32_t base = 0x20000;

        memset(&sv->vram[0x100000 & mask], 0, 16);
        crtc(0x3f, 0x10);
        gd54xx_writel_linear(ap + 0x100000, 0x04030201, cl);
        gd54xx_writel_linear(ap + 0x180000, 0x14131211, cl);
        gd54xx_writel_linear(ap + 0x1c0000, 0x24232221, cl);
        {
            static const uint8_t to[12] = { 1, 2, 0x11, 0x21, 3, 4, 0x12, 0x22, 0, 0, 0x13, 0x23 };

            for (int i = 0; i < 12; i++)
                CHECK(sv->vram[(0x100000 + i) & mask] == to[i], "figure 9-1, %d: %02x", i, sv->vram[(0x100000 + i) & mask]);
        }
        CHECK(gd54xx_readl_linear(ap + 0x180000, cl) == 0x14131211, "the V plane read back");
        for (int y = 0; y < 32; y++) {
            for (int x = 0; x < 160; x += 4)
                gd54xx_writel_linear(ap + base / 2 + y * 256 + x,
                                     plane(0, x, y) | (plane(0, x + 1, y) << 8) | (plane(0, x + 2, y) << 16) | ((uint32_t) plane(0, x + 3, y) << 24), cl);
            for (int x = 0; x < 80; x++) {
                gd54xx_writeb_linear(ap + 0xc0000 + base / 4 + y * 128 + x, plane(1, x, y / 2), cl);
                gd54xx_writeb_linear(ap + 0x80000 + base / 4 + y * 128 + x, plane(2, x, y / 2), cl);
            }
        }
        window(0, base, 512);
        window_is("planar", 16, 2, 2);
        crtc(0x3e, 0);
    } else {
        /* The 4:2:0 assist: U to the even bytes, V to the odd ones. */
        const uint32_t ybase  = 0x20000;
        const uint32_t uvbase = 0x28000;

        crtc(0x63, 0x01);
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 160; x++)
                gd54xx_writeb_linear(ybase + y * 256 + x, plane(0, x, y), cl);
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 80; x += 2) {
                gd54xx_writew_linear(ap + uvbase / 2 + y * 128 + x, plane(1, x, y) | (plane(1, x + 1, y) << 8), cl);
                gd54xx_writew_linear(ap + 0x200000 + uvbase / 2 + y * 128 + x, plane(2, x, y) | (plane(2, x + 1, y) << 8), cl);
            }
        CHECK((sv->vram[uvbase] == plane(1, 0, 0)) && (sv->vram[uvbase + 1] == plane(2, 0, 0)), "U and V together");
        window(3, ybase, 256);
        crtc(0x4c, 0x10);
        crtc(0x3a, (uvbase >> 2) & 255);
        crtc(0x3b, (uvbase >> 10) & 255);
        crtc(0x3c, (uvbase >> 18) & 15);
        out(0x3d4, 0x3b);
        CHECK(in(0x3d5) == ((uvbase >> 10) & 255), "CR3B of the chrominance: %02x", in(0x3d5));
        crtc(0x4c, 0x00);
        out(0x3d4, 0x3b);
        CHECK(in(0x3d5) == ((ybase >> 10) & 255), "CR3B of the luminance: %02x", in(0x3d5));
        window_is("4:2:0", 16, 2, 2);

        /* From Window 1 Source 2. */
        crtc(0x66, 0x40);
        crtc(0x5e, 0x10);
        crtc(0x3a, 0x55);
        crtc(0x60, (ybase >> 2) & 255);
        crtc(0x61, (ybase >> 10) & 255);
        crtc(0x63, (ybase >> 14) & 0xf0);
        crtc(0x4c, 0x10);
        crtc(0x60, (uvbase >> 2) & 255);
        crtc(0x61, (uvbase >> 10) & 255);
        crtc(0x63, (uvbase >> 14) & 0xf0);
        crtc(0x4c, 0x00);
        window_is("4:2:0 from source 2", 16, 2, 2);
        crtc(0x5e, 0);
        crtc(0x66, 0);
        crtc(0x3e, 0);
    }

    /* Decimation, RGB: the low word of every dword, at half the offset, CR3F bit 0 for A21. */
    memset(&sv->vram[0x10000], 0xee, 64);
    crtc(0x3e, 4 << 1);
    crtc(0x3f, 0x10);
    for (int i = 0; i < 8; i++)
        gd54xx_writel_linear(ap + 0x20000 + i * 4, (0x2001 + i * 2) * 0x10000u + 0x2000 + i * 2, cl);
    for (int i = 0; i < 8; i++)
        CHECK((sv->vram[0x10000 + i * 2] | (sv->vram[0x10001 + i * 2] << 8)) == 0x2000 + i * 2, "one of two, %d", i);
    CHECK(sv->vram[0x10010] == 0xee, "... and no more");
    gd54xx_writew_linear(ap + 0x20020, 0x1234, cl);
    gd54xx_writew_linear(ap + 0x20022, 0x5678, cl);
    gd54xx_writeb_linear(ap + 0x20024, 0x99, cl);
    CHECK((sv->vram[0x10010] == 0x34) && (sv->vram[0x10011] == 0x12) && (sv->vram[0x10012] == 0xee), "words, no bytes");
    if (mask >= 0x3fffff) {
        crtc(0x3f, 0x11);
        sv->vram[0x210000] = 0;
        gd54xx_writew_linear(ap + 0x20000, 0xabcd, cl);
        CHECK(sv->vram[0x210000] == 0xcd, "CR3F bit 0");
    }
    if (c5480) {
        memset(&sv->vram[0x8000], 0xee, 64);
        crtc(0x3f, 0x10);
        crtc(0x63, 0x02);
        for (int i = 0; i < 8; i++)
            gd54xx_writel_linear(ap + 0x20000 + i * 4, (0x2001 + i * 2) * 0x10000u + 0x2000 + i * 2, cl);
        for (int i = 0; i < 4; i++)
            CHECK((sv->vram[0x8000 + i * 2] | (sv->vram[0x8001 + i * 2] << 8)) == 0x2000 + i * 4, "one of four, %d", i);
        CHECK(sv->vram[0x8008] == 0xee, "... and no more");
        /* YUV 4:2:2: both colours and every second pixel's Y. */
        crtc(0x63, 0x00);
        crtc(0x3f, 0x18);
        gd54xx_writel_linear(ap + 0x20000, 0x40302010, cl);
        gd54xx_writel_linear(ap + 0x20004, 0x80706050, cl);
        CHECK((sv->vram[0x10000] == 0x10) && (sv->vram[0x10001] == 0x20) && (sv->vram[0x10002] == 0x70) && (sv->vram[0x10003] == 0x60),
              "YUV: %02x %02x %02x %02x", sv->vram[0x10000], sv->vram[0x10001], sv->vram[0x10002], sv->vram[0x10003]);
    }
    crtc(0x3e, 0);
    crtc(0x3f, 0);
}

/* SR12 bit 6 on the 5480: a direct colour picture through three tables of 8 bits. */
static void
test_gamma(void)
{
    int bad = 0;

    if (id != CIRRUS_ID_CLGD5480)
        return;
    set_mode(0x05, 0xc5, 120, 0);
    seq(0x12, 0x40);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, i ^ 0xff);
        out(0x3c9, i);
        out(0x3c9, (i * 3) & 0xff);
    }
    run_frames(3);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 320; x++) {
            const uint8_t *v = &sv->vram[y * 960 + x * 3];
            const uint32_t w = ((uint32_t) (v[2] ^ 0xff) << 16) | (v[1] << 8) | ((v[0] * 3) & 0xff);

            if ((pixel(x, y) != w) && !bad++)
                CHECK(0, "gamma at %d,%d: %06x not %06x", x, y, pixel(x, y), w);
        }
    checks++;
    out(0x3c7, 200);
    CHECK(in(0x3c9) == (200 ^ 0xff), "8 bits read back");
    in(0x3c9);
    in(0x3c9);
    seq(0x12, 0);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, i & 63);
        out(0x3c9, (i >> 2) & 63);
        out(0x3c9, (i * 5) & 63);
    }
    set_mode(0x01, 0, 40, 0);
    run_frames(3);
    CHECK(pixel(5, 5) == want(8, 5 * 320 + 5), "6 bits again");
}

static int
gr_rd(int idx)
{
    out(0x3ce, idx);
    return in(0x3cf);
}

static void
gr_wr(int idx, int v)
{
    out(0x3ce, idx);
    out(0x3cf, v);
}

/* With the 5480's DAC clock doubled (GR18 bit 5) the video window has a pixel for every two. */
static void
test_doubled_zoom(void)
{
    static uint32_t ref[32][160];
    int             bad = 0;

    if (id != CIRRUS_ID_CLGD5480)
        return;
    set_mode(0x01, 0, 40, 0);
    for (int i = 0; i < 0x8000; i++)
        sv->vram[0x40000 + i] = (uint8_t) (i * 7 + (i >> 6));
    window(0, 0x40000, 320);
    crtc(0x31, 0x80);
    run_frames(3);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 160; x++)
            ref[y][x] = pixel(16 + x, y + 10);
    crtc(0x31, 0);
    run_frames(3);
    CHECK(pixel(16 + 40, 14) != ref[4][40], "not zoomed");
    gr_wr(0x18, 0x20);
    run_frames(3);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 160; x++)
            bad += pixel(16 + x, y + 10) != ref[y][x];
    CHECK(!bad, "doubled: %d pixels differ", bad);
    gr_wr(0x18, 0);
    crtc(0x3e, 0);
}

/* With CR17 bit 2 the window's lines count the scanline counter, two lines a step; its source goes on every line. */
static void
test_halved_lines(void)
{
    int bad = 0;

    if (id < CIRRUS_ID_CLGD5446)
        return;
    set_mode(0x01, 0, 40, 0);
    for (int i = 0; i < 0x8000; i++)
        sv->vram[0x40000 + i] = (uint8_t) (i * 7 + (i >> 6));
    window(0, 0x40000, 320);
    run_frames(3);
    const uint32_t top = pixel(16, 10);
    const uint32_t mid = pixel(16, 25);

    crtc(0x17, 0xe7);
    crtc(0x37, 10);
    crtc(0x38, 41);
    run_frames(3);
    CHECK(top != mid, "the source's lines differ");
    CHECK(pixel(16, 20) == top, "the window starts on line 20: %06x not %06x", pixel(16, 20), top);
    CHECK(pixel(16, 35) == mid, "its 16th line is the source's: %06x not %06x", pixel(16, 35), mid);
    for (int x = 0; x < 160; x++) {
        bad += pixel(16 + x, 19) != want(8, 19 * 320 + 16 + x);
        bad += pixel(16 + x, 84) != want(8, 84 * 320 + 16 + x);
    }
    CHECK(!bad, "the graphics on either side: %d pixels differ", bad);
    crtc(0x3e, 0);
    crtc(0x17, 0xe3);
}

/* What the graphics controller's extensions read back. */
static void
test_gr_readback(void)
{
    const int g46 = (id == CIRRUS_ID_CLGD5446) || (id == CIRRUS_ID_CLGD5480);
    const int m18 = (id == CIRRUS_ID_CLGD5480) ? 0xe8 : (((id == CIRRUS_ID_CLGD5446) || (id == CIRRUS_ID_CLGD5436)) ? 0x7f :
                    ((id == CIRRUS_ID_CLGD5430) ? 0x03 : -1));

    gr_wr(0x18, 0x5a);
    if (m18 >= 0)
        CHECK(gr_rd(0x18) == (0x5a & m18), "GR18 %02x", gr_rd(0x18));
    gr_wr(0x18, 0);
    if (m18 >= 0)
        CHECK(gr_rd(0x18) == 0, "GR18 %02x", gr_rd(0x18));
    if (g46) {
        int seen = 0;

        for (int i = 0x19; i <= 0x1f; i++) {
            gr_wr(i, 0x35 + i);
            CHECK(gr_rd(i) == 0x35 + i, "GR%02x %02x", i, gr_rd(i));
            gr_wr(i, 0);
        }
        gr_wr(0x17, 0x64);
        CHECK((gr_rd(0x17) & 0xfc) == 0x64, "GR17 %02x", gr_rd(0x17));
        gr_wr(0x17, 0);
        for (int i = 0; i < 400; i++) {
            const int l = ((gr_rd(0x17) & 3) << 8) | gr_rd(0x16);

            CHECK(l == (sv->vc & 0x3ff), "line %d not %d", l, sv->vc);
            seen |= l;
            sv->timer.callback(sv->timer.priv);
        }
        CHECK(seen > 0x3f, "the line counter moves: %x", seen);
    }
    if (id == CIRRUS_ID_CLGD5480) {
        gr_wr(0x3a, 0x77);
        CHECK(gr_rd(0x3a) == 0x77, "GR3A %02x", gr_rd(0x3a));
        gr_wr(0x44, 0x9c);
        gr_wr(0x45, 0x05);
        CHECK((gr_rd(0x44) == 0x9c) && (gr_rd(0x45) == 0x05), "GR44/45 %02x %02x", gr_rd(0x44), gr_rd(0x45));
    }
}

static void
test_vga(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    /* The monochrome addresses, and only those. */
    out(0x3c2, 0x22);
    out(0x3b4, 0x0e);
    out(0x3b5, 0x77);
    CHECK((sv->crtc[0x0e] == 0x77) && (in(0x3b5) == 0x77) && (in(0x3b4) == 0x0e), "3B5h");
    out(0x3d5, 0x11);
    CHECK((sv->crtc[0x0e] == 0x77) && (in(0x3d5) == 0xff), "3D5h is not there");
    out(0x3c2, 0x23);

    /* CR11 bit 7 protects CR0 to CR7. */
    crtc(0x11, 0x04);
    crtc(0x00, 0x55);
    crtc(0x11, 0x84);
    crtc(0x00, 0x22);
    CHECK(sv->crtc[0x00] == 0x55, "CR11 bit 7");
    crtc(0x11, 0x04);

    /* SR06's lock. */
    if (id < CIRRUS_ID_CLGD5429) {
        seq(0x06, 0);
        out(0x3c4, 6);
        CHECK(in(0x3c5) == 0x0f, "locked: %02x", in(0x3c5));
        seq(0x06, 0x12);
        out(0x3c4, 6);
        CHECK(in(0x3c5) == 0x12, "unlocked: %02x", in(0x3c5));
    }

    /* Write modes 4 and 5 need GR0B bit 2. */
    if (id >= CIRRUS_ID_CLGD5422) {
        gdc(0x0b, 0);
        gdc(5, 0x44);
        CHECK(!(sv->writemode & 4), "GR0B bit 2 clear");
        gdc(0x0b, 0x04);
        gdc(5, 0x44);
        CHECK(sv->writemode == 4, "write mode 4");
        gdc(5, 0x40);
        gdc(0x0b, 0);
    }

    out(0x3ce, 5);
    CHECK(in(0x3cf) == 0x40, "GR05: %02x", in(0x3cf));
    gdc(9, 0x5a);
    out(0x3ce, 9);
    CHECK(in(0x3cf) == 0x5a, "GR09: %02x", in(0x3cf));
    gdc(9, 0);
    out(0x3d4, 0x27);
    CHECK((in(0x3d5) & 0xfc) == (id & 0xfc), "CR27: %02x", in(0x3d5));

    /* A reset puts the registers back, and the core follows. */
    gd54xx_reset(cl);
    CHECK(!(c->flags & VGACORE_PACKED_C4) && c->ext.mem_256k && !c->ext.pix8, "reset");
    CHECK(sv->crtc[0x27] == id, "reset keeps the ID");
}

/* ---- the CPU's side ---------------------------------------------------- */

/* A byte written through the window by the manuals' data path, in packed or planar modes,
   with GR0B's extensions. */
static void
ref_write(uint8_t *v, uint32_t off, uint8_t val, const uint8_t *latch)
{
    const uint8_t *gr   = sv->gdcreg;
    const int      by16 = (gr[0x0b] & 0x10) && (id >= CIRRUS_ID_CLGD5426) && (id != CIRRUS_ID_CLGD5424);
    const int      by8  = gr[0x0b] & 0x02;
    const int      ext  = gr[0x0b] & 0x04;
    const int      l8   = gr[0x0b] & 0x08;
    const int      wm   = gr[5] & (ext ? 7 : 3);
    const int      c4   = sv->seqregs[4] & 8;
    const int      lvl  = (sv->seqregs[7] & 1) ? ((id >= CIRRUS_ID_CLGD5446) ? 2 : ((id >= CIRRUS_ID_CLGD5429) ? 1 : 0)) : 0;

    if (wm >= 4) {
        for (int i = 0; i < 8; i++) {
            const int bit = (val >> (7 - i)) & 1;

            if (((wm == 4) && !bit) || !(sv->seqregs[2] & (0x80 >> i)))
                continue; /* SR02 enables the pixels, the first by bit 7 */
            if (by16) {
                if (((off << 4) + i * 2) >= sv->vram_max)
                    continue;
                v[(off << 4) + i * 2]     = bit ? gr[0x01] : gr[0x00];
                v[(off << 4) + i * 2 + 1] = bit ? gr[0x11] : gr[0x10];
            } else if (((off << 3) + i) < sv->vram_max)
                v[(off << 3) + i] = bit ? gr[0x01] : gr[0x00];
        }
        return;
    }
    for (int i = 0; i < (by8 ? 8 : 4); i++) {
        uint32_t a;
        uint8_t  d = (val >> (gr[3] & 7)) | (val << (8 - (gr[3] & 7)));
        uint8_t  m = gr[8];
        int      f = (gr[3] >> 3) & 3;
        int      w = wm;

        if (by8)
            a = (off << 3) | i;
        else if (c4) {
            if (i != (int) (off & 3))
                continue;
            a = off;
        } else
            a = (off << 2) | i;
        if (sv->decode_mask == sv->vram_mask)
            a &= sv->vram_mask; /* no room for more: it wraps */
        if (a >= sv->vram_max)
            continue;
        if (!(sv->seqregs[2] & ((by8 && ext) ? (0x80 >> i) : (1 << i))))
            continue;
        if (by8 && !l8 && (i > 3))
            continue;
        if (c4 && (lvl == 2)) {
            d = val;
            f = 0;
            if (w > 1)
                w = 0;
        }
        if (w == 1) {
            v[a] = latch[i];
            continue;
        }
        if (w == 0) {
            if (!lvl && (gr[1] & (1 << i)))
                d = (gr[0] & (1 << i)) ? 0xff : 0;
        } else if (w == 2)
            d = (val & (1 << i)) ? 0xff : 0;
        else {
            m &= d;
            d = (gr[0] & (1 << i)) ? 0xff : 0;
        }
        if (f == 1)
            d &= latch[i];
        else if (f == 2)
            d |= latch[i];
        else if (f == 3)
            d ^= latch[i];
        v[a] = (d & m) | (latch[i] & ~m);
    }
}

static void
test_memory(void)
{
    uint8_t *ref = malloc(sv->vram_max);

    memcpy(ref, sv->vram, sv->vram_max);
    crtc(0x1b, 0x02);
    for (int n = 0; n < 4000; n++) {
        const int packed = (id < CIRRUS_ID_CLGD5420) ? 0 : (int) rnd(2);
        const int c4     = packed;
        int       grb    = 0;
        uint8_t   latch[8];
        uint32_t  a;
        uint32_t  off;

        if (id >= CIRRUS_ID_CLGD5422)
            grb = rnd(2) ? 0 : (rnd(8) << 1);
        if ((id >= CIRRUS_ID_CLGD5426) && (id != CIRRUS_ID_CLGD5424) && (grb & 4) && !rnd(3))
            grb = 0x14;
        seq(7, packed);
        seq(4, c4 ? 0x0e : 0x06);
        gdc(0x0b, grb | rnd(2));
        seq(2, rnd(3) ? rnd(256) : 0xff);
        gdc(0, rnd(256));
        gdc(1, rnd(2) ? rnd(256) : 0);
        if (id >= CIRRUS_ID_CLGD5426) {
            gdc(0x10, rnd(256));
            gdc(0x11, rnd(256));
        }
        gdc(3, rnd(2) ? 0 : rnd(32));
        gdc(5, 0x40 | ((grb & 4) ? rnd(6) : rnd(4)));
        gdc(8, rnd(2) ? 0xff : rnd(256));
        gdc(4, rnd(4));
        gdc(9, rnd(8));
        gdc(0x0a, rnd(8));
        a   = rnd(0x10000);
        off = (sv->gdcreg[0x09] << 12) + a;
        if ((sv->gdcreg[0x0b] & 1) && (a & 0x8000))
            off = (sv->gdcreg[0x0a] << 12) + (a & 0x7fff);

        /* A read fills the latches: 4 bytes, or with GR0B bit 3 eight. */
        {
            const uint32_t at = (grb & 0x10) ? (off << 4) : ((grb & 2) ? (off << 3) : (c4 ? (off & ~3) : (off << 2)));
            const uint8_t  r  = rd(0xa0000 + a, 1);

            if ((at < sv->vram_max) && !(grb & 0x10)) {
                const int pl = (grb & 2) ? (sv->gdcreg[4] & 7) : (c4 ? (int) (off & 3) : (sv->gdcreg[4] & 3));

                CHECK(r == sv->vram[at | pl], "%d: read %05x GRB %02x c4 %d: %02x not %02x", n, off, grb, c4, r, sv->vram[at | pl]);
            }
        }
        memcpy(latch, sv->latch.b, 8);
        if (n & 1) {
            const uint8_t v = rnd(256);

            ref_write(ref, off, v, latch);
            wr(0xa0000 + a, v, 1);
        } else {
            const uint32_t v    = rnd(65536) | (rnd(65536) << 16);
            const int      size = rnd(2) ? 2 : 4;

            a &= 0x7ffc;
            off = (sv->gdcreg[0x09] << 12) + a;
            for (int i = 0; i < size; i++)
                ref_write(ref, off + i, v >> (i * 8), latch);
            wr(0xa0000 + a, v, size);
        }
        if (memcmp(ref, sv->vram, sv->vram_max)) {
            uint32_t d = 0;

            while (ref[d] == sv->vram[d])
                d++;
            CHECK(0, "%d: write %05x GRB %02x GR5 %02x GR3 %02x GR1 %02x SR2 %02x packed %d: %05x %02x not %02x", n, off,
                  sv->gdcreg[0x0b], sv->gdcreg[5], sv->gdcreg[3], sv->gdcreg[1], sv->seqregs[2], packed, d, sv->vram[d], ref[d]);
            memcpy(ref, sv->vram, sv->vram_max);
        }
        checks++;
    }
    gdc(0x0b, 0);
    gdc(0, 0);
    gdc(1, 0);
    gdc(3, 0);
    gdc(4, 0);
    gdc(5, 0x40);
    gdc(8, 0xff);
    gdc(9, 0);
    gdc(0x0a, 0);
    seq(2, 0x0f);
    seq(4, 0x0e);
    seq(7, 1);
    free(ref);
}

/* CR1B bit 1 clear: IBM's 256 KB; set in chain 4: address bits 16 and 17 in place of 0 and 1. */
static void
test_wrap(void)
{
    if (id < CIRRUS_ID_CLGD5420)
        return;
    seq(7, 0);
    crtc(0x1b, 0x02);
    gdc(9, 0x10);
    wr(0xa0000 + 0x1234, 0x5a, 1);
    CHECK(sv->vram[0x1235 * 4] == 0x5a, "A16 in place of A0");
    CHECK(rd(0xa0000 + 0x1234, 1) == 0x5a, "... and read back");
    seq(4, 0x06);
    wr(0xa0000 + 0x1234, 0x33, 1);
    CHECK(sv->vram[0x11234 * 4] == 0x33, "planar, past 256 KB");
    crtc(0x1b, 0x00);
    wr(0xa0000 + 0x1234, 0xa7, 1);
    CHECK(sv->vram[0x1234 * 4] == 0xa7, "wraps at 256 KB");
    gdc(9, 0);
    seq(4, 0x0e);
    crtc(0x1b, 0x02);
    seq(7, 1);
}

/* ---- the blitter, on both cores ---------------------------------------- */

static gd54xx_t *twin[2];

static void
both_gdc(int i, int v)
{
    for (int t = 0; t < 2; t++) {
        use(twin[t]);
        gdc(i, v);
    }
}

static void
test_blitter(void)
{
    static const uint8_t rops[] = { 0x00, 0x05, 0x06, 0x09, 0x0b, 0x0d, 0x0e, 0x50, 0x59, 0x6d, 0x90, 0x95, 0xad, 0xd0, 0xd6, 0xda };
    int                  differ = 0;

    if ((id < CIRRUS_ID_CLGD5426) || (id == CIRRUS_ID_CLGD5424))
        return;
    twin[0] = cl;
    start_card(card, 1);
    twin[1] = cl;
    for (int t = 0; t < 2; t++) {
        use(twin[t]);
        for (uint32_t i = 0; i < sv->vram_max; i++)
            sv->vram[i] = (i * 2654435761u) >> 24;
        seq(7, 1);
        crtc(0x1b, 0x02);
    }
    for (int n = 0; n < 1500; n++) {
        const int bpp   = (id >= CIRRUS_ID_CLGD5436) ? (int) rnd(4) : (int) rnd(2);
        const int bytes = bpp + 1;
        const int w     = (1 + rnd(40)) * bytes;
        const int h     = 1 + rnd(24);
        const int kind  = rnd(5); /* a copy, backwards, a pattern, an expansion, from the CPU */
        int       mode  = bpp << 4;
        uint32_t  dst   = 0x8000 + rnd(0x20000);
        uint32_t  src   = 0x40000 + rnd(0x20000);

        if (kind == 1) {
            mode |= 1;
            dst += h * 512;
            src += h * 512;
        } else if (kind == 2) {
            mode |= 0x40 | (rnd(2) ? 0x80 : 0);
            src &= ~0xffu;
        } else if (kind == 3)
            mode |= 0x80;
        else if (kind == 4)
            mode |= 0x04 | (rnd(2) ? 0x80 : 0);
        if ((mode & 0x80) && rnd(2))
            mode |= 0x08;
        for (int i = 0; i < 2; i++) {
            both_gdc(i, rnd(256));
            both_gdc(0x10 + i, rnd(256));
            if (id >= CIRRUS_ID_CLGD5434) {
                both_gdc(0x12 + i, rnd(256));
                both_gdc(0x14 + i, rnd(256));
            }
        }
        both_gdc(0x20, (w - 1) & 255);
        both_gdc(0x21, (w - 1) >> 8);
        both_gdc(0x22, (h - 1) & 255);
        both_gdc(0x23, (h - 1) >> 8);
        both_gdc(0x24, 0);
        both_gdc(0x25, 2);
        both_gdc(0x26, 0);
        both_gdc(0x27, 2);
        both_gdc(0x28, dst & 255);
        both_gdc(0x29, dst >> 8);
        both_gdc(0x2a, dst >> 16);
        both_gdc(0x2c, src & 255);
        both_gdc(0x2d, src >> 8);
        both_gdc(0x2e, src >> 16);
        both_gdc(0x2f, 0);
        both_gdc(0x30, mode);
        both_gdc(0x32, rops[rnd(sizeof(rops))]);
        if (id >= CIRRUS_ID_CLGD5436)
            both_gdc(0x33, ((mode & 0x80) && rnd(2)) ? ((kind == 2) ? 4 : 2) : 0);
        both_gdc(0x31, 2);
        for (int i = 0; (kind == 4) && (i < 100000) && twin[0]->countminusone; i++) {
            const uint32_t v = rnd(65536) | (rnd(65536) << 16);

            for (int t = 0; t < 2; t++) {
                use(twin[t]);
                wr(0xa0000, v, 4);
            }
        }
        for (int t = 0; t < 2; t++) {
            use(twin[t]);
            CHECK(!twin[t]->countminusone, "%d: the CPU's data not all taken", n);
            gdc(0x31, 4);
            gdc(0x31, 0);
        }
        checks++;
        if (memcmp(twin[0]->svga.vram, twin[1]->svga.vram, sv->vram_max)) {
            if (!differ++)
                CHECK(0, "blit %d, mode %02x: the cores differ", n, mode);
            memcpy(twin[0]->svga.vram, twin[1]->svga.vram, sv->vram_max);
        }
        if (!(n % 300)) {
            /* And the picture shows it: one before the blit, one after. */
            use(twin[0]);
            gdc(0, 0);
            gdc(1, 0);
            if (!n)
                set_mode(0x01, 0, 40, 0);
            crtc(0x0c, 0x20);
            run_frames(2);
            picture(&modes[0], 0x2000 * 4, 64, "after a blit");
        }
    }
    CHECK(twin[0]->svga.vram[0x8000] != 0x100, "ran");
    use(twin[1]);
    gd54xx_close(cl);
    use(twin[0]);
    gdc(0, 0);
    gdc(1, 0);
}

/* The linear aperture. */
static void
test_linear(void)
{
    uint32_t base = LIN;

    if (id < CIRRUS_ID_CLGD5422)
        return;
    if (id <= CIRRUS_ID_CLGD5429)
        base = 14 << 20;
    else if (!cl->pci)
        return;
    if (cl->core)
        set_mode(0x01, 0, 40, 0);
    seq(7, 0xe1);
    for (int i = 0; i < 400; i++) {
        const uint32_t a = rnd(sv->vram_max - 4);
        const uint32_t v = rnd(65536) | (rnd(65536) << 16);
        const int      n = 1 << rnd(3);

        wr(base + a, v, n);
        CHECK(!memcmp(&sv->vram[a], &v, n), "%d at %05x", n, a);
        CHECK(rd(base + a, n) == (v & (0xffffffffu >> ((4 - n) * 8))), "read %d at %05x: %x not %x", n, a, rd(base + a, n), v);
    }
    if (cl->core) {
        run_frames(2);
        picture(&modes[0], 0, 64, "linear");
    }
    seq(7, 0x01);
}

/* Where SR17 bits 2 and 6 put the BitBLT registers in the linear aperture: at its top, whatever
   the memory size; the 5480 at the top of the populated memory and of each place it repeats. */
static void
test_linear_mmio(void)
{
    const int      populated = (id == CIRRUS_ID_CLGD5480);
    const uint32_t top       = 0x400000 - 256;
    const uint32_t memtop    = sv->vram_max - 256;
    const uint8_t  keep      = sv->seqregs[0x17];

    if ((id < CIRRUS_ID_CLGD5430) || !cl->pci)
        return;
    seq(7, 0xe1);
    cl->linear_mask = 0x3fffff;
    sv->seqregs[0x17] = (keep & ~0x44) | 0x44;
    for (uint32_t a = memtop; a < 0x400000; a += sv->vram_max) {
        const int regs = populated || (a == top);

        sv->vram[memtop] = 0x5a;
        cl->blt.bg_col   = 0;
        gd54xx_writeb_linear(a, 0x77, cl);
        CHECK((cl->blt.bg_col & 0xff) == (regs ? 0x77 : 0), "write at %06x: background %02x", a, cl->blt.bg_col & 0xff);
        CHECK(sv->vram[memtop] == (regs ? 0x5a : 0x77), "write at %06x: memory %02x", a, sv->vram[memtop]);
        gd54xx_writew_linear(a, 0x3344, cl);
        CHECK((cl->blt.bg_col & 0xffff) == (regs ? 0x3344 : 0), "word write at %06x: %04x", a, cl->blt.bg_col & 0xffff);
        sv->vram[memtop] = 0x5a;
        CHECK(gd54xx_readb_linear(a, cl) == (regs ? 0x44 : 0x5a), "read at %06x: %02x", a, gd54xx_readb_linear(a, cl));
        CHECK((gd54xx_readw_linear(a, cl) & 0xff) == (regs ? 0x44 : 0x5a), "word read at %06x", a);
        CHECK((gd54xx_readl_linear(a, cl) & 0xff) == (regs ? 0x44 : 0x5a), "dword read at %06x", a);
    }
    sv->seqregs[0x17] = keep & ~0x44;
    gd54xx_writeb_linear(memtop, 0x21, cl);
    CHECK(sv->vram[memtop] == 0x21, "registers off: memory");
    sv->seqregs[0x17] = keep;
    cl->blt.bg_col    = 0;
    seq(7, 0x01);
}

/* A blit of 64x4 bytes to 8000h whose data come from the CPU, in GR31's way. */
static void
cpu_blit(int gr31)
{
    static const uint8_t v[] = { 63, 0, 3, 0, 64, 0, 64, 0, 0x00, 0x80, 0x00, 0, 0, 0, 0, 0, 0x04, 0, 0x0d };

    memset(&sv->vram[0x8000], 0, 0x200);
    for (unsigned i = 0; i < sizeof(v); i++)
        if (i != 0x11)
            gdc(0x20 + i, v[i]);
    gdc(0x33, 0);
    gdc(0x31, gr31 | 2);
}

/* What the 5446's revisions tell apart: the PCI memory they claim, the registers in it, the subsystem
   numbers, and where a blit takes the CPU's data. */
static void
test_revision(void)
{
    const int     b    = card->rev_b;
    const uint8_t sr17 = sv->seqregs[0x17];
    int           bad  = 0;

    if (id != CIRRUS_ID_CLGD5446)
        return;
    out(0x3c2, 0x23); /* bit 1: the memory answers */
    /* Plain writes, whatever the tests before left. */
    seq(4, 0x0e);
    gdc(1, 0);
    gdc(3, 0);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(8, 0xff);
    gdc(0x0b, 0);
    out(0x3d4, 0x25);
    CHECK(in(0x3d5) == (b ? 0x23 : 0x22), "CR25 %02x", in(0x3d5));
    CHECK(cl_pci_read(0, 0x08, 1, cl) == (b ? 0x45 : 0), "revision %02x", cl_pci_read(0, 0x08, 1, cl));
    for (int i = 0; i < 4; i++)
        cl_pci_write(0, 0x14 + i, 1, 0xff, cl);
    CHECK(cl_pci_read(0, 0x14, 1, cl) == 0, "14h: %02x", cl_pci_read(0, 0x14, 1, cl));
    CHECK(cl_pci_read(0, 0x15, 1, cl) == (b ? 0xf0 : 0), "15h: %02x", cl_pci_read(0, 0x15, 1, cl));
    CHECK(cl_pci_read(0, 0x17, 1, cl) == (b ? 0xff : 0), "17h: %02x", cl_pci_read(0, 0x17, 1, cl));
    for (int i = 0; i < 4; i++)
        cl_pci_write(0, 0x18 + i, 1, 0xff, cl);
    CHECK(!cl_pci_read(0, 0x18, 1, cl) && !cl_pci_read(0, 0x1b, 1, cl), "18h");
    cl_pci_write(0, 0x13, 1, 0xff, cl);
    CHECK(cl_pci_read(0, 0x13, 1, cl) == (b ? 0xfe : 0xff), "13h: %02x", cl_pci_read(0, 0x13, 1, cl));
    cl_pci_write(0, 0x13, 1, LIN >> 24, cl);

    /* The subsystem numbers: from the ROM, written only with SR17 bit 3. */
    for (int i = 0; i < 3; i++)
        cl->bios_rom.rom[0x7ffc + i] = 0x31 + i;
    cl_pci_load_subsystem(cl);
    for (int i = 0; i < 4; i++) {
        cl_pci_write(0, 0x2c + i, 1, 0xa0 + i, cl);
        CHECK(cl_pci_read(0, 0x2c + i, 1, cl) == ((b && (i < 3)) ? (0x31 + i) : 0), "%02xh: %02x", 0x2c + i, cl_pci_read(0, 0x2c + i, 1, cl));
    }
    seq(0x17, sr17 | 0x08);
    for (int i = 0; i < 4; i++) {
        cl_pci_write(0, 0x2c + i, 1, 0xa0 + i, cl);
        CHECK(cl_pci_read(0, 0x2c + i, 1, cl) == (b ? (0xa0 + i) : 0), "%02xh written: %02x", 0x2c + i, cl_pci_read(0, 0x2c + i, 1, cl));
    }
    seq(0x17, sr17 & ~0x44);

    /* The registers in 4 KB of memory, whatever SR17 says. */
    for (int i = 0; i < 4; i++)
        cl_pci_write(0, 0x14 + i, 1, (LIN - 0x10000000) >> (i * 8), cl);
    CHECK((find(LIN - 0x10000000) != NULL) == b, "the registers' memory");
    seq(2, 0x0f);
    wr(LIN - 0x10000000 + 4, 0x0302, 2);
    CHECK(sv->seqregs[2] == (b ? 3 : 0x0f), "SR2 through memory: %02x", sv->seqregs[2]);
    seq(2, 0x0f);
    cl->blt.bg_col = 0;
    wr(LIN - 0x10000000 + 0x100, 0x12345678, 4);
    CHECK(cl->blt.bg_col == (b ? 0x12345678 : 0), "background through memory: %08x", cl->blt.bg_col);

    /* The CPU's data. */
    seq(7, 0xe1);
    CHECK((find(LIN + 0x1000000) != NULL) == b, "the second 16 MB");
    cpu_blit(0);
    for (int i = 0; i < 64; i++)
        wr(LIN + 0x100, 0x01010101u * (i + 1), 4);
    CHECK(!cl->countminusone, "data through the first window");
    for (int i = 0; i < 256; i++)
        bad += sv->vram[0x8000 + i] != (i / 4 + 1);
    CHECK(!bad, "first window: %d wrong", bad);
    if (b) {
        /* GR31 bit 6: through the second window, with the first one free for the memory. */
        bad = 0;
        cpu_blit(0x40);
        for (int i = 0; i < 64; i++) {
            wr(LIN + 0x1000100, 0x01010101u * (i + 1), 4);
            wr(LIN + 0x20000 + i * 4, 0x02020202u * (i + 1), 4);
        }
        CHECK(!cl->countminusone, "data through the second window");
        for (int i = 0; i < 256; i++)
            bad += (sv->vram[0x8000 + i] != (i / 4 + 1)) + (sv->vram[0x20000 + i] != ((2 * (i / 4 + 1)) & 0xff));
        CHECK(!bad, "second window: %d wrong", bad);
        /* With no blit waiting, dropped. */
        sv->vram[0x100] = 0x5a;
        wr(LIN + 0x1000100, 0x77777777, 4);
        CHECK(sv->vram[0x100] == 0x5a, "written with no blit: %02x", sv->vram[0x100]);
        /* An expansion there too, and not at BC000h. */
        cpu_blit(0x40);
        gdc(0x30, 0x84);
        CHECK(!find(0xbc000) && find(LIN + 0x1000000) && (find(LIN + 0x1000000)->size == 0x1000000), "an expansion's window");
    }
    gdc(0x31, 4);
    gdc(0x31, 0);
    gdc(0x30, 0);
    seq(7, 0x01);
    seq(0x17, sr17);
}

int
main(int argc, char **argv)
{
    const int   legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    const char *only   = getenv("CL_CARD");

    TIMER_USEC = (uint64_t) (cpuclock / 1000000.0 * 4294967296.0);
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
        n_mappings = 0;
        start_card(&cards[i], legacy);
        CHECK(cl->core == !legacy, "which core");
        DAC_PORTS_TEST(out, in, CHECK, 0);
        test_hdr_reads();
        test_linear();
        test_linear_mmio();
        test_320();
        if (cl->core) {
            test_formats();
            test_bytes();
            test_start();
            test_blanking();
            test_cursor();
            test_clock();
            test_acumos();
            test_overlay();
            test_video_aperture();
            test_gamma();
            test_gr_readback();
            test_doubled_zoom();
            test_halved_lines();
            test_blank_past_line();
            test_wrap();
            test_memory();
            test_blitter();
            test_vga();
        }
        test_revision();
        gd54xx_close(cl);
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
