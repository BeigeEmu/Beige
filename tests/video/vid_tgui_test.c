/*
 * Beige: tests of the Trident TGUI cards (src/video/vid_tgui9440.c: TGUI9400CXi, 9440AGi,
 * 9660XGi, 9680XGi).
 *
 * The card is included as C and built on the VGA core, then on the old code ("legacy" as
 * the first argument); a small bus model stands for the machine. No Trident data book for
 * these chips is at hand: what is drawn and shown is compared with the rules XFree86 3.3.6,
 * Xorg's xf86-video-trident and VGADOC's TRIDENT.TXT give, and with what the cards' BIOSes
 * set: the pixel formats, the offset and start address bits, the 9400CXi's paging mode and
 * TKD8001 DAC, the clocks, the cursor, the 9680's video window, the banks, the linear
 * aperture and the blitter's writes.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_tgui9440.c"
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
void always_log(const char *fmt, ...) { (void) fmt; }
void timer_on_auto(pc_timer_t *timer, double period) { (void) timer; (void) period; }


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
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; } /* the 9400CXi's DAC on the old code */
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; (void) slot; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
static int config_memory;
int device_get_config_int(const char *name) { return strcmp(name, "memory") ? 0 : config_memory; }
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


/* ---- harness ---------------------------------------------------------- */

#define LIN  0xe0000000u
#define VLIN 0x00e00000u /* CR21 0Eh: the VLB cards' aperture at 14 MB */

typedef struct {
    const char *name;
    int         local;
    int         flags;
    int         memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "9400CXi", TGUI_9400CXI, DEVICE_VLB, 2 },
    { "9440VLB", TGUI_9440, DEVICE_VLB, 2 },
    { "9440PCI", TGUI_9440, DEVICE_PCI, 2 },
    { "9660", TGUI_9660, DEVICE_PCI, 4 },
    { "9680", TGUI_9680, DEVICE_PCI, 4 },
};

static const card_t *card;
static tgui_t       *tg;
static svga_t       *sv;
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

static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) && ((mappings[i]->priv == tg) || (mappings[i]->priv == sv)))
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

static void    out(uint16_t p, uint8_t v) { tgui_out(p, v, tg); }
static uint8_t in(uint16_t p) { return tgui_in(p, tg); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static uint8_t seq_in(int i) { out(0x3c4, i); return in(0x3c5); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); }
static void    ger(int i, uint32_t v, int n) { for (int k = 0; k < n; k++) tgui_accel_out(0x2120 + i + k, v >> (k * 8), tg); }

/* The DAC's command register, behind four reads of 3C6h. */
static void
hdr(int v)
{
    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    out(0x3c6, v);
}

static int
hdr_in(void)
{
    int v;

    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    v = in(0x3c6);
    in(0x3c8);
    return v;
}

/* The linear aperture on (CR21 bit 5); on the VLB cards CR21 also holds its base. */
static void
lin_on(void)
{
    crtc(0x21, tg->pci ? 0x20 : (0x30 | (VLIN >> 20)));
}

/* Old mode SR0D, for the 9400CXi's paging. */
static void
old_sr0d(int v)
{
    seq(0x0b, 0); /* writing the version register selects the old registers */
    seq(0x0d, v);
    seq_in(0x0b); /* reading it, the new ones */
}

static void
start_card(const card_t *d, int legacy)
{
    static device_t dev;

    memset(&dev, 0, sizeof(dev));
    card            = d;
    config_memory   = d->memory;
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
    tg = tgui_init(&dev);
    sv = &tg->svga;
    if (tg->pci) {
        tgui_pci_write(0, 0x13, 1, LIN >> 24, tg);
        tgui_pci_write(0, 0x04, 1, 3, tg);
    }
    out(0x3c2, 0x23);
    seq_in(0x0b);
    seq(0x0e, 0x82); /* new mode, bank 0, CR21/29/2A/38 writable */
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

static uint32_t
pal(int i)
{
    return makecol32(t6[i & 63], t6[(i >> 2) & 63], t6[(i * 5) & 63]) & 0xffffff;
}

/* ---- the display ------------------------------------------------------ */

static void set_timing(int chars, int offset, int ilace);

/* 320x64 in 256 colours, a byte a dot, 320 bytes a line: the 9440 and later through CR2A
   bit 6, the 9400CXi through paging mode. */
static void
mode8(void)
{
    hdr(0);
    if (tg->type == TGUI_9400CXI) {
        old_sr0d(0x10);
        set_timing(40, 20, 0);
    } else {
        crtc(0x2a, 0x40);
        set_timing(40, 40, 0);
    }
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

    if (!c)
        return bmp.line[(sv->y_add + y) & 2047][sv->x_add + x] & 0xffffff;
    return bmp.line[(c->act_y + y) & 2047][c->act_x + x] & 0xffffff;
}

/* A picture of `chars` characters (of 8 dots, or 16 with GR0F bit 3) by 64 lines, the BIOS's way:
   doubleword mode, CR13 in 8 bytes, its bit 8 in CR29 bit 4 and bit 9 (96xx) in bit 5. */
static void
set_timing(int chars, int offset, int ilace)
{
    crtc(0x11, 0);
    crtc(0x00, chars + 20 - 5);
    crtc(0x01, chars - 1);
    crtc(0x02, chars + 1);
    crtc(0x03, 0x80 | ((chars + 15) & 0x1f)); /* blanking to chars + 15, sync chars + 5 to + 10 */
    crtc(0x04, chars + 5);
    crtc(0x05, (((chars + 15) & 0x20) << 2) | ((chars + 10) & 0x1f));
    crtc(0x06, 320 - 256 - 2);
    crtc(0x12, 63);
    crtc(0x10, 290 - 256);
    crtc(0x15, 284 - 256);
    crtc(0x16, 60);
    crtc(0x07, 0x1d);
    crtc(0x09, 0x40);
    crtc(0x11, 4);
    crtc(0x18, 0xff);
    crtc(0x13, offset & 0xff);
    crtc(0x29, ((offset >> 4) & 0x10) | ((offset >> 4) & 0x20));
    crtc(0x14, 0x40);
    crtc(0x17, 0xa3);
    crtc(0x08, 0);
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    crtc(0x27, 0);
    crtc(0x1e, 0x80 | (ilace ? 0x04 : 0));
}

typedef struct {
    const char *name;
    int         dac;   /* the DAC's command register */
    int         cr38;  /* the pixel bus: 9440, 96xx */
    int         gr0f;  /* the clock divider bits */
    int         bytes; /* a pixel */
    int         fmt;
    int         from;  /* the first chip with it */
} fmt_t;

static const fmt_t fmts[] = {
    { "8 bpp", 0x00, 0x00, 0x00, 1, 8, TGUI_9440 },
    { "5-5-5", 0x10, 0x04, 0x08, 2, 15, TGUI_9440 },
    { "5-6-5", 0x30, 0x04, 0x08, 2, 16, TGUI_9440 },
    { "8-8-8", 0xd0, 0x08, 0x40, 3, 24, TGUI_9440 },
    { "8-8-8-8", 0xd0, 0x09, 0x00, 4, 32, TGUI_9660 },
};

static uint32_t
want(int fmt, uint32_t a)
{
    const uint8_t *v = sv->vram;
    const uint32_t m = sv->vram_mask;
    const uint32_t w = v[a & m] | (v[(a + 1) & m] << 8);

    switch (fmt) {
        case 8:
            return pal(v[a & m]);
        case 15:
            return t15[w & 0x7fff] & 0xffffff;
        case 16:
            return t16[w] & 0xffffff;
        default:
            return w | (v[(a + 2) & m] << 16);
    }
}

static int
picture(int fmt, int bytes, uint32_t start, uint32_t pitch, int w, int h, const char *what)
{
    int bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t e = want(fmt, start + (uint32_t) y * pitch + (uint32_t) x * bytes);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
    return !bad;
}

/* 9440 and later: every pixel format, the offset's bits 8 and 9, the start address to bit 19, interlace. */
static void
test_formats(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    for (unsigned i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
        const fmt_t *f = &fmts[i];
        uint32_t     pitch;
        uint32_t     start;

        if (tg->type < f->from)
            continue;
        crtc(0x2a, 0x40);
        crtc(0x38, (tg->type >= TGUI_9660) ? f->cr38 : (f->cr38 | 0x10));
        gdc(0x0f, f->gr0f);
        hdr(f->dac);
        CHECK(hdr_in() == f->dac, "%s: the DAC command reads back %02x", f->name, hdr_in());
        set_timing(40, 40 * f->bytes, 0);
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        CHECK((c->hdispend == 40) && (c->vdispend == 64) && (c->act_w == 320) && (c->act_h == 64), "%s: %d chars, %dx%d", f->name, c->hdispend, c->act_w, c->act_h);
        CHECK(sv->bpp == f->fmt, "%s: svga bpp %d", f->name, sv->bpp);
        picture(f->fmt, f->bytes, 0, 320 * f->bytes, 320, 64, f->name);

        /* A longer line: CR29 bit 4 is the offset's bit 8 (and bit 5 its bit 9 on the 96xx). */
        pitch = (tg->type >= TGUI_9660) ? 0x3c0 : 0x1c0;
        set_timing(40, pitch, 0);
        run_frames(2);
        picture(f->fmt, f->bytes, 0, pitch * 8, 320, 64, "offset past 8 bits");

        /* An offset of 0 is 100h. */
        set_timing(40, 0, 0);
        run_frames(2);
        picture(f->fmt, f->bytes, 0, 0x100 * 8, 320, 64, "offset 0");
        /* The same with CR13 written alone, as STB's Windows 3.1 driver leaves it, and back. */
        crtc(0x13, 0xc0);
        run_frames(2);
        picture(f->fmt, f->bytes, 0, 0xc0 * 8, 320, 64, "offset back from 0");
        crtc(0x13, 0x00);
        run_frames(2);
        picture(f->fmt, f->bytes, 0, 0x100 * 8, 320, 64, "offset 0 written last");
        set_timing(40, pitch, 0);

        /* The start address in doublewords: CR0C-0D, CR1E bit 5 (with bit 7) and CR27 bits 0-2. */
        start = 0x31234;
        crtc(0x0c, 0x12);
        crtc(0x0d, 0x34);
        crtc(0x1e, 0x80 | 0x20);
        crtc(0x27, 0x01);
        run_frames(2);
        picture(f->fmt, f->bytes, start * 4, pitch * 8, 320, 64, "start");

        /* A CPU write through the linear aperture shows in the next picture. */
        wr((tg->pci ? LIN : VLIN) + start * 4 + 5 * pitch * 8, 0x00c3a55a, 4);
        CHECK(sv->vram[start * 4 + 5 * pitch * 8] == 0x5a, "%s: the linear write", f->name);
        run_frames(2);
        picture(f->fmt, f->bytes, start * 4, pitch * 8, 320, 64, "written");

        /* Interlaced: the vertical registers count a field, CR13 one line of the picture. */
        set_timing(40, 40 * f->bytes, 1);
        run_frames(4);
        CHECK(c->ext.ilace && (c->act_h == 128), "%s: interlaced %d lines", f->name, c->act_h);
        picture(f->fmt, f->bytes, 0, 320 * f->bytes, 320, 128, "interlaced");
    }
    hdr(0);
    gdc(0x0f, 0);
    crtc(0x38, (tg->type >= TGUI_9660) ? 0 : 0x10);
}

/* The 96xx's 16-bit pixel bus in 256 colours (CR38 bit 0): 16 pixels a character clock. */
static void
test_pixbus(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    if (tg->type < TGUI_9660)
        return;
    crtc(0x2a, 0x40);
    crtc(0x38, 0x01);
    set_timing(20, 40, 0);
    run_frames(2);
    CHECK(c->act_w == 320, "16 pixels a character: %d wide", c->act_w);
    picture(8, 1, 0, 320, 320, 64, "16-bit bus");
    crtc(0x38, 0);
}

/* The 9400CXi: the 8900's paging mode (old SR0D bit 4: CR13 and the start in 8 bytes, a byte a dot),
   its TKD8001 DAC's high colour formats, and GR0F bit 3's 16 dots a character clock. */
static void
test_9400(void)
{
    static const struct {
        int dac, fmt, bytes;
    } d[] = { { 0x00, 8, 1 }, { 0xa0, 15, 2 }, { 0xe0, 16, 2 }, { 0xc0, 24, 3 } };
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    if (tg->type != TGUI_9400CXI)
        return;
    old_sr0d(0x10);
    for (unsigned i = 0; i < sizeof(d) / sizeof(d[0]); i++) {
        hdr(d[i].dac);
        CHECK(hdr_in() == d[i].dac, "TKD8001 command %02x reads %02x", d[i].dac, hdr_in());
        set_timing(40 * d[i].bytes, 20 * d[i].bytes, 0);
        run_frames(2);
        CHECK((c->act_w == 320) && (c->act_h == 64), "%d bpp paged: %dx%d", d[i].fmt, c->act_w, c->act_h);
        picture(d[i].fmt, d[i].bytes, 0, 320 * d[i].bytes, 320, 64, "paging mode");

        /* The start address in 8 bytes; CR1E bit 5 its bit 16. */
        crtc(0x0c, 0x01);
        crtc(0x0d, 0x23);
        crtc(0x1e, 0xa0);
        run_frames(2);
        picture(d[i].fmt, d[i].bytes, 0x10123 * 8, 320 * d[i].bytes, 320, 64, "paged start");

        /* GR0F bit 3: 16 dots a character clock, half the characters for the same line. */
        gdc(0x0f, 0x08);
        set_timing(20 * d[i].bytes, 20 * d[i].bytes, 0);
        run_frames(2);
        CHECK(c->act_w == 320, "%d bpp, 16 dots a character: %d wide", d[i].fmt, c->act_w);
        picture(d[i].fmt, d[i].bytes, 0, 320 * d[i].bytes, 320, 64, "16 dots a character");
        gdc(0x0f, 0);
    }
    hdr(0);

    /* Interlaced in paging mode: CR13 holds two lines. */
    set_timing(40, 40, 1);
    run_frames(4);
    CHECK(c->ext.ilace && (c->act_h == 128), "interlaced %d lines", c->act_h);
    picture(8, 1, 0, 320, 320, 128, "paged interlaced");

    /* The line total below the display's end (mode 10Fh): taken as nine bits. */
    set_timing(40, 20, 0);
    crtc(0x11, 0);
    crtc(0x00, 0x24);
    crtc(0x01, 0xef);
    crtc(0x11, 4);
    run_frames(1);
    CHECK(c->htotal == 0x24 + 5 + 256, "line total %d", c->htotal);
    old_sr0d(0);
}

/* The clocks: the 9440's PLL at 43C8h-43C9h, read back, with its dividers; the 9400CXi's
   sixteen fixed ones picked through 3DBh, and SR0D's dividers. */
static void
test_clock(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    if (tg->type == TGUI_9400CXI) {
        static const double mhz[16] = { 25.175, 28.322, 44.9, 36.0, 57.272, 65.0, 50.35, 40.0, 88.0, 98.0, 118.8, 108.0, 72.0, 77.0, 80.0, 75.0 };
        static const double div[4]  = { 1.0, 2.0, 4.0, 1.5 };

        for (int s = 0; s < 16; s++) {
            out(0x3db, s);
            CHECK(in(0x3db) == s, "3DB reads %02x", in(0x3db));
            CHECK(((in(0x3cc) >> 2) & 3) == (s & 3), "3DB %x: Misc Output %02x", s, in(0x3cc));
            for (int k = 0; k < 4; k++) {
                seq(0x0d, (s >> 2 & 1) | (k << 1));
                CHECK(fabs(c->dot_clock - mhz[s] * 1e6 / div[k]) < 1.0, "clock %x/%d: %.0f", s, k, c->dot_clock);
            }
        }
        seq(0x0d, 0);
        out(0x3db, 0);
        return;
    }
    out(0x3c2, 0x23);
    CHECK(fabs(c->dot_clock - 25175000.0) < 1.0, "clock 0: %.0f", c->dot_clock);
    out(0x3c2, 0x27);
    CHECK(fabs(c->dot_clock - 28322000.0) < 1.0, "clock 1: %.0f", c->dot_clock);
    for (int i = 0; i < 40; i++) {
        const int    n  = 40 + rnd(88); /* 31 to 192 MHz */
        const int    m  = rnd(10);
        const int    k  = rnd(2);
        const int    v  = n | (m << 7) | (k << 12);
        const double hz = 14318180.0 * (n + 8) / ((m + 2) << k);

        out(0x43c8, v & 0xff);
        out(0x43c9, v >> 8);
        out(0x3c2, 0x2b);
        CHECK((in(0x43c8) | (in(0x43c9) << 8)) == v, "43C8h reads %04x not %04x", in(0x43c8) | (in(0x43c9) << 8), v);
        CHECK(fabs(c->dot_clock - hz) < 1.0, "PLL %04x: %.0f not %.0f", v, c->dot_clock, hz);
        out(0x3db, 0x20);
        CHECK(fabs(c->dot_clock - hz / 2) < 1.0, "3DB bit 5: %.0f", c->dot_clock);
        out(0x3db, 0);
        gdc(0x0f, 0x08);
        CHECK(fabs(c->dot_clock - hz / 2) < 1.0, "GR0F bit 3: %.0f", c->dot_clock);
        gdc(0x0f, 0x40);
        CHECK(fabs(c->dot_clock - hz / 3) < 1.0, "GR0F bit 6: %.0f", c->dot_clock);
        gdc(0x0f, 0);

        /* The 96xx's 16-bit pixel bus in 256 colours: 3DBh bit 5 halves the DAC's clock, not the pixels'. */
        if (tg->type >= TGUI_9660) {
            gdc(5, 0x40);
            crtc(0x2a, 0x40);
            crtc(0x38, 0x01);
            out(0x3db, 0x20);
            CHECK(fabs(c->dot_clock - hz) < 1.0, "16-bit bus, 3DB bit 5: %.0f not %.0f", c->dot_clock, hz);
            crtc(0x38, 0x00);
            CHECK(fabs(c->dot_clock - hz / 2) < 1.0, "8-bit bus, 3DB bit 5: %.0f", c->dot_clock);
            out(0x3db, 0);
        }
    }
    out(0x3c2, 0x23);
}

static double
pixel_clock(void)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    return c ? c->dot_clock : (cpuclock * 4294967296.0 / sv->clock);
}

/* The divider of the 9440 and later is one, in SR0D (new) bits 1-2 and in 3DBh bits 5-6: how the Windows
   98 driver halves the clock for 320x240 (31.5 kHz, 60 Hz), and how the BIOS's next mode undoes it. */
static void
test_divider(void)
{
    static const double div[4] = { 1.0, 2.0, 4.0, 1.5 };
    const double        hz     = 14318180.0 * (0x42 + 8) / (0x13 + 2) / 2.0; /* 25.2 MHz */

    if (tg->type < TGUI_9440)
        return;
    gdc(0x0f, 0);
    gdc(5, 0x40);
    crtc(0x38, (tg->type >= TGUI_9660) ? 0 : 0x10);
    out(0x43c8, 0xc2);
    out(0x43c9, 0x19);
    out(0x3c2, 0xeb);
    for (int was = 0; was < 4; was++)
        for (int k = 0; k < 4; k++) {
            out(0x3db, 0x03 | (was << 5));
            CHECK(fabs((pixel_clock() / (hz / div[was])) - 1.0) < 0.0001, "3DBh divides by %.1f: %.0f Hz", div[was], pixel_clock());
            seq_in(0x0b);
            CHECK((seq_in(0x0d) & 0x06) == (was << 1), "3DBh %02x: SR0D %02x", 0x03 | (was << 5), seq_in(0x0d));

            /* the driver, on the mode the BIOS has set */
            seq(0x0d, (seq_in(0x0d) & ~0x06) | 0x30 | (k << 1));
            CHECK(fabs((pixel_clock() / (hz / div[k])) - 1.0) < 0.0001, "SR0D divides by %.1f: %.0f Hz", div[k], pixel_clock());
            CHECK(in(0x3db) == (0x03 | (k << 5)), "SR0D %02x: 3DBh %02x", 0x30 | (k << 1), in(0x3db));

            /* the BIOS, setting the next: 3DBh, then SR0D but for bits 1-2 */
            out(0x3db, in(0x3db) & 0x1f);
            seq(0x0d, (seq_in(0x0d) & 0xcf) | 0x30);
            CHECK(fabs((pixel_clock() / hz) - 1.0) < 0.0001, "the BIOS's next mode: %.0f Hz not %.0f", pixel_clock(), hz);
        }
    out(0x3db, 0);
    seq(0x0d, 0);
    out(0x3c2, 0x23);
}

/* The cursor: 32 or 64 pixels square, two planes a row (four bytes each for 32 pixels), Windows
   (AND, XOR) or X11 style; the 96xx's colours in CR48-CR4F; CR46-CR47 the first pixel shown. */
/* The 9440 and later, 320x200 scanned twice (the 9440 BIOS's 10Dh-10Fh): 640x400, each pixel drawn
   twice across as each line is, the cursor's too; with the doubling option off 320 wide, and 320x64
   as it is. */
static void
test_320(void)
{
    vgacore_t     *c    = (vgacore_t *) sv->vgacore;
    const uint32_t addr = 0x30000;

    for (unsigned i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
        const fmt_t *f = &fmts[i];

        if (tg->type < f->from)
            continue;
        for (int off = 0; off < 2; off++) {
            const int wide = !off;
            int       width;
            int       height;
            uint64_t  line;
            int       bad = 0;

            disable_doubling = off;
            crtc(0x2a, 0x40);
            crtc(0x38, (tg->type >= TGUI_9660) ? f->cr38 : (f->cr38 | 0x10));
            gdc(0x0f, f->gr0f);
            hdr(f->dac);
            set_timing(40, 40 * f->bytes, 0);
            line = c ? (c->char_ticks * c->htotal) : 0;
            /* 449 lines, 400 shown */
            crtc(0x11, 0);
            crtc(0x06, 0xbf);
            crtc(0x07, 0x1f);
            crtc(0x09, 0x41);
            crtc(0x10, 0x9c);
            crtc(0x12, 0x8f);
            crtc(0x15, 0x96);
            crtc(0x16, 0xb9);
            for (int k = 0; k < 256; k++)
                sv->vram[addr + k] = rnd(256);
            crtc(0x40, 300 & 0xff);
            crtc(0x41, 300 >> 8);
            crtc(0x42, 20);
            crtc(0x43, 0);
            crtc(0x44, addr >> 10);
            crtc(0x45, 0);
            crtc(0x46, 0);
            crtc(0x47, 0);
            crtc(0x48, 0x21);
            crtc(0x4c, 0x87);
            crtc(0x49, 0);
            crtc(0x4a, 0);
            crtc(0x4d, 0);
            crtc(0x4e, 0);
            crtc(0x50, 0x80); /* 32 pixels, AND and XOR planes */
            if (c)
                vgacore_invalidate(sv);
            else if (off) /* only one line of each pair is drawn, and so half of the pointer's */
                continue;
            else
                sv->fullchange = sv->monitor->mon_changeframecount = 3;
            run_frames(2);
            width  = c ? c->act_w : sv->hdisp;
            height = c ? c->act_h : sv->dispend;
            CHECK((width == (320 << wide)) && (height == 400), "%s, 320x200, doubling %s: %dx%d", f->name, off ? "off" : "on", width, height);
            CHECK(!c || llabs((long long) (c->char_ticks * c->htotal) - (long long) line) < c->htotal, "%s, 320x200: the line's time changed", f->name);
            for (int y = 0; y < 400; y++)
                for (int x = 0; x < (320 << wide); x++) {
                    const int px = (x >> wide) - 300;
                    const int cy = y - 20;
                    uint32_t  e  = want(f->fmt, (uint32_t) ((y >> 1) * 320 + (x >> wide)) * f->bytes);

                    if ((px >= 0) && (px < 32) && (cy >= 0) && (cy < 32)) {
                        const uint32_t q  = addr + cy * 8 + (px >> 3);
                        const int      p0 = (sv->vram[q] >> (7 - (px & 7))) & 1;
                        const int      p1 = (sv->vram[q + 4] >> (7 - (px & 7))) & 1;

                        if (!p0) {
                            if (c && (tg->type >= TGUI_9660)) { /* the old code's is black and white */
                                const int v = p1 ? 0x21 : 0x87;

                                e = (f->fmt == 8) ? pal(v) : ((f->fmt == 15) ? t15[v] : ((f->fmt == 16) ? t16[v] : (uint32_t) v)) & 0xffffff;
                            } else
                                e = p1 ? 0xffffff : 0x000000;
                        } else if (p1)
                            e ^= 0xffffff;
                    }
                    if ((pixel(x, y) != e) && !bad++)
                        CHECK(0, "%s, 320x200, doubling %s, at %d,%d: %06x not %06x", f->name, off ? "off" : "on", x, y, pixel(x, y), e);
                }
            checks++;
            crtc(0x50, 0);
        }
    }
    disable_doubling = 0;
    hdr(0);
    gdc(0x0f, 0);
    crtc(0x38, (tg->type >= TGUI_9660) ? 0 : 0x10);
}

static void
test_cursor(void)
{
    const uint32_t addr = 0x30000;

    if (tg->type < TGUI_9440)
        return;
    crtc(0x2a, 0x40);
    hdr(0);
    set_timing(40, 40, 0);
    crtc(0x48, 0x21);
    crtc(0x4c, 0x87);
    for (int mode = 0; mode < 4; mode++) {
        const int      size  = (mode & 1) ? 64 : 32;
        const int      x11   = mode >> 1;
        const int      x0    = 100 + mode;
        const int      y0    = 7 + mode;
        const int      xoff  = mode * 3;
        const int      yoff  = mode * 2;
        const uint32_t fg    = (tg->type >= TGUI_9660) ? pal(0x21) : 0xffffff;
        const uint32_t bg    = (tg->type >= TGUI_9660) ? pal(0x87) : 0x000000;
        int            bad   = 0;

        for (int i = 0; i < size * size / 4; i++)
            sv->vram[addr + i] = rnd(256);
        vgacore_invalidate(sv);
        crtc(0x40, x0 & 0xff);
        crtc(0x41, x0 >> 8);
        crtc(0x42, y0 & 0xff);
        crtc(0x43, y0 >> 8);
        crtc(0x44, (addr >> 10) & 0xff);
        crtc(0x45, addr >> 18);
        crtc(0x46, xoff);
        crtc(0x47, yoff);
        crtc(0x50, 0x80 | (x11 ? 0x40 : 0) | ((size == 64) ? 1 : 0));
        run_frames(2);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 320; x++) {
                const int row = y - y0 + yoff;
                const int px  = x - x0 + xoff;
                uint32_t  e   = pal(sv->vram[y * 320 + x]);

                if ((row >= yoff) && (row < size) && (px >= xoff) && (px < size)) {
                    const uint32_t q  = addr + row * (size / 4) + ((px >> 5) << 3) + ((px & 31) >> 3);
                    const int      p0 = (sv->vram[q] >> (7 - (px & 7))) & 1;
                    const int      p1 = (sv->vram[q + 4] >> (7 - (px & 7))) & 1;

                    if (x11) {
                        if (p0)
                            e = p1 ? fg : bg;
                    } else if (!p0)
                        e = p1 ? fg : bg;
                    else if (p1)
                        e ^= 0xffffff;
                }
                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "%d px %s at %d,%d: %06x not %06x", size, x11 ? "X11" : "Windows", x, y, pixel(x, y), e);
            }
        checks++;
    }
    crtc(0x50, 0);
    run_frames(2);
    picture(8, 1, 0, 320, 320, 64, "cursor off");
}

/* The banks: SR0E (new mode) for writing, GR0E for reading with GR0F bit 0, 3D8h-3D9h with
   GR0F bit 2; old mode's 128 KB banks in SR0E bits 1-2. */
/* Where a byte of the window is in vram[]: the old code keeps the 9400CXi's memory
   interleaved by doublewords, the core packs it. */
static uint32_t
vaddr(uint32_t a)
{
    return (!tg->core && (tg->type == TGUI_9400CXI)) ? dword_remap(sv, a) : a;
}

static void
test_banks(void)
{
    const int nb = sv->vram_max >> 16;

    crtc(0x21, tg->pci ? 0 : 0x10); /* no linear aperture (the 9440 and later then have no window at A0000h); 2 MB, as the BIOS sets it */
    gdc(6, 0x05);
    for (int i = 0; i < 40; i++) {
        const int      wb  = rnd(nb);
        const int      rb  = rnd(nb);
        const uint32_t off = rnd(0x10000);
        const uint8_t  v   = rnd(256);

        gdc(0x0f, 0x01);
        seq(0x0e, wb ^ 0x02);
        gdc(0x0e, rb ^ 0x02);
        CHECK((seq_in(0x0e) & 0x3f) == wb, "SR0E reads %02x", seq_in(0x0e));
        wr(0xa0000 + off, v, 1);
        CHECK(sv->vram[vaddr((wb << 16) + off)] == v, "write bank %d at %04x", wb, off);
        CHECK(rd(0xa0000 + off, 1) == sv->vram[vaddr((rb << 16) + off)], "read bank %d at %04x", rb, off);

        gdc(0x0f, 0x05);
        out(0x3d8, rb);
        out(0x3d9, wb);
        CHECK((in(0x3d8) == rb) && (in(0x3d9) == wb), "3D8h-3D9h read %02x %02x", in(0x3d8), in(0x3d9));
        wr(0xa0000 + off, v ^ 0xff, 1);
        CHECK(sv->vram[vaddr((rb << 16) + off)] == (uint8_t) (v ^ 0xff), "3D8h write bank %d", rb);
        CHECK(rd(0xa0000 + off, 1) == sv->vram[vaddr((wb << 16) + off)], "3D9h read bank %d", wb);

        /* GR0F bit 2 still set: SR0E and GR0E bank too (Windows 98's own Trident driver). */
        seq(0x0e, wb ^ 0x02);
        gdc(0x0e, rb ^ 0x02);
        wr(0xa0000 + off, v ^ 0x55, 1);
        CHECK(sv->vram[vaddr((wb << 16) + off)] == (uint8_t) (v ^ 0x55), "SR0E write bank %d with GR0F bit 2", wb);
        CHECK(rd(0xa0000 + off, 1) == sv->vram[vaddr((rb << 16) + off)], "GR0E read bank %d with GR0F bit 2", rb);
        gdc(0x0f, 0x04);
        seq(0x0e, rb ^ 0x02);
        wr(0xa0000 + off, v ^ 0xaa, 1);
        CHECK(sv->vram[vaddr((rb << 16) + off)] == (uint8_t) (v ^ 0xaa), "SR0E bank %d, single, with GR0F bit 2", rb);
        CHECK(rd(0xa0000 + off, 1) == (uint8_t) (v ^ 0xaa), "SR0E read bank %d, single, with GR0F bit 2", rb);
    }
    gdc(0x0f, 0);
    seq(0x0e, 0x82);

    /* Old mode: 128 KB banks at A0000h-BFFFFh (TRIDENT.TXT; the old code took SR0E as 64 KB banks). */
    gdc(6, 0x01);
    if (!tg->core) {
        gdc(6, 0x05);
        lin_on();
        return;
    }
    for (int b = 0; b < 4; b++) {
        seq(0x0b, 0);
        seq(0x0e, (b << 1) | 0x49); /* bits 0, 3 and 6 are no part of the bank */
        wr(0xa0000 + 0x1ffff - b, 0x40 + b, 1);
        CHECK(sv->vram[(b << 17) + 0x1ffff - b] == 0x40 + b, "old mode bank %d", b);
        seq_in(0x0b);
    }
    gdc(6, 0x05);
    seq(0x0e, 0x82);
    lin_on();
}

/* The linear aperture: PCI BAR 0, or CR21 on the VLB cards. */
static void
test_linear(void)
{
    const uint32_t base = tg->pci ? LIN : VLIN;

    lin_on();
    if (!tg->pci)
        CHECK(tg->linear_base == VLIN, "CR21: base %08x", tg->linear_base);
    for (int i = 0; i < 400; i++) {
        const uint32_t a = rnd(sv->vram_max - 4);
        const uint32_t v = rnd(65536) | (rnd(65536) << 16);
        const int      n = 1 << rnd(3);

        wr(base + a, v, n);
        /* The old code keeps the 9400CXi's memory interleaved by doublewords. */
        if (tg->core || (tg->type >= TGUI_9440))
            CHECK(!memcmp(&sv->vram[a], &v, n), "%d at %06x", n, a);
        CHECK(rd(base + a, n) == (v & (0xffffffffu >> ((4 - n) * 8))), "read %d at %06x: %x not %x", n, a, rd(base + a, n), v);
    }
    if (tg->core) {
        mode8();
        run_frames(2);
        picture(8, 1, 0, 320, 320, 64, "linear");
        /* Written through the aperture after a picture was drawn: the next one shows it. */
        for (uint32_t a = 0; a < 320 * 64;) {
            const int n = 1 << ((a / (320 * 22)) % 3); /* bytes, then words, then doublewords */

            wr(base + a, rnd(65536) | (rnd(65536) << 16), n);
            a += n;
        }
        run_frames(2);
        picture(8, 1, 0, 320, 320, 64, "linear, redrawn");
        old_sr0d(0);
    }
}

/* The blitter's solid fill: in memory on both cores, and in the next picture on the new one. */
static void
test_blitter(void)
{
    uint8_t *copy;
    int      bad = 0;

    if (tg->type < TGUI_9440)
        return;
    crtc(0x2a, 0x40);
    hdr(0);
    set_timing(40, 40, 0);
    if (tg->core)
        run_frames(2);
    copy = malloc(320 * 64);
    memcpy(copy, sv->vram, 320 * 64);
    ger(0x02, 0, 1);       /* GER22: the depth from the mode */
    ger(0x07, 0xf0, 1);    /* the pattern */
    ger(0x08, 0x4004, 4);  /* solid fill, the source from the display */
    ger(0x0c, 0x5a, 4);    /* foreground */
    ger(0x18, 37, 2);      /* destination x */
    ger(0x1a, 11, 2);      /* destination y */
    ger(0x1c, 0, 2);
    ger(0x1e, 0, 2);
    ger(0x20, 50 - 1, 2);  /* width */
    ger(0x22, 20 - 1, 2);  /* height */
    ger(0x04, 1, 1);       /* BitBLT */
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 320; x++) {
            const int     in_rect = (x >= 37) && (x < 87) && (y >= 11) && (y < 31);
            const uint8_t e       = in_rect ? 0x5a : copy[y * 320 + x];

            if ((sv->vram[y * 320 + x] != e) && !bad++)
                CHECK(0, "fill at %d,%d: %02x not %02x", x, y, sv->vram[y * 320 + x], e);
        }
    checks++;
    if (tg->core) {
        run_frames(2);
        picture(8, 1, 0, 320, 320, 64, "filled");
    }
    free(copy);
}

/* The 9680's video window: an RGB 5-6-5 source, unscaled, over an 8 bpp picture, with and
   without a colour key. */
static void
test_overlay(void)
{
    vgacore_t     *c    = (vgacore_t *) sv->vgacore;
    const uint32_t src  = 0x100000;
    int            bad  = 0;
    int            wx   = 0;
    int            wy   = 0;

    if (tg->type != TGUI_9680)
        return;
    crtc(0x2a, 0x40);
    hdr(0);
    set_timing(40, 40, 0);
    for (int i = 0; i < 64 * 128; i++)
        sv->vram[src + i] = rnd(256);
    /* The window from x 40 to 104, y 8 to 40, as the driver counts them (from the end of sync). */
    crtc(0x80, 0x00);
    crtc(0x81, 0x00);
    crtc(0x82, 0x00);
    crtc(0x83, 0x00);
    crtc(0x8f, 0x09); /* RGB, pixels and lines repeated */
    crtc(0x90, 128);
    crtc(0x91, 0);
    crtc(0x92, (src >> 3) & 0xff);
    crtc(0x93, (src >> 11) & 0xff);
    crtc(0x94, (src >> 19) & 0x07);
    crtc(0x86, 114); /* 74 dots from the end of sync to the picture */
    crtc(0x87, 0);
    crtc(0x88, 35); /* 27 lines from the end of sync to the picture */
    crtc(0x89, 0);
    crtc(0x8a, 178);
    crtc(0x8b, 0);
    crtc(0x8c, 67);
    crtc(0x8d, 0);
    crtc(0x8e, 0x10);
    CHECK(sv->overlay.ena && (tg->ovl.w == 64) && (tg->ovl.h == 32) && (tg->ovl.x == 40) && (tg->ovl.y == 8), "window %d %dx%d at %d,%d", sv->overlay.ena, tg->ovl.w, tg->ovl.h, tg->ovl.x, tg->ovl.y);
    wx = tg->ovl.x;
    wy = tg->ovl.y;
    run_frames(2);
    (void) c;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 320; x++) {
            uint32_t e = pal(sv->vram[y * 320 + x]);

            if ((x >= wx) && (x < wx + 64) && (y >= wy) && (y < wy + 32)) {
                const uint16_t w = sv->vram[src + (y - wy) * 128 + (x - wx) * 2] | (sv->vram[src + (y - wy) * 128 + (x - wx) * 2 + 1] << 8);

                e = ((((w >> 11) & 0x1f) << 3) << 16) | ((((w >> 5) & 0x3f) << 2) << 8) | ((w & 0x1f) << 3);
            }
            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "window at %d,%d (from %d,%d): %06x not %06x", x, y, wx, wy, pixel(x, y), e);
        }
    checks++;

    /* The colour key: the window only where the picture has colour 0x33. */
    out(0x83c8, 0x30);
    out(0x83c6, 0x33);
    out(0x83c8, 0x37);
    out(0x83c6, 0x01);
    run_frames(2);
    bad = 0;
    for (int y = wy; y < wy + 32; y++)
        for (int x = wx; x < wx + 64; x++) {
            const uint8_t  p = sv->vram[y * 320 + x];
            const uint16_t w = sv->vram[src + (y - wy) * 128 + (x - wx) * 2] | (sv->vram[src + (y - wy) * 128 + (x - wx) * 2 + 1] << 8);
            uint32_t       e = pal(p);

            if (pal(p) == pal(0x33))
                e = ((((w >> 11) & 0x1f) << 3) << 16) | ((((w >> 5) & 0x3f) << 2) << 8) | ((w & 0x1f) << 3);
            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "keyed window at %d,%d: %06x not %06x", x, y, pixel(x, y), e);
        }
    checks++;

    /* The keyed window on a 320x200 picture: twice as wide, like the picture. */
    crtc(0x11, 0);
    crtc(0x06, 0xbf);
    crtc(0x07, 0x1f);
    crtc(0x09, 0x41);
    crtc(0x10, 0x9c);
    crtc(0x12, 0x8f);
    crtc(0x15, 0x96);
    crtc(0x16, 0xb9);
    run_frames(2);
    wx = tg->ovl.x;
    wy = tg->ovl.y;
    CHECK((c->act_w == 640) && (wx == 40) && (wy >= 0) && (tg->ovl.w == 64) && (tg->ovl.h == 32), "320x200: %d wide, the window %dx%d at %d,%d", c->act_w, tg->ovl.w, tg->ovl.h, wx, wy);
    bad = 0;
    for (int y = 0; y < 400; y++)
        for (int x = 0; x < 640; x++) {
            const int     px = x >> 1;
            const uint8_t p  = sv->vram[(y >> 1) * 320 + px];
            uint32_t      e  = pal(p);

            if ((pal(p) == pal(0x33)) && (px >= wx) && (px < wx + 64) && (y >= wy) && (y < wy + 32)) {
                const uint32_t q = src + (y - wy) * 128 + (px - wx) * 2;
                const uint16_t w = sv->vram[q] | (sv->vram[q + 1] << 8);

                e = ((((w >> 11) & 0x1f) << 3) << 16) | ((((w >> 5) & 0x3f) << 2) << 8) | ((w & 0x1f) << 3);
            }
            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "320x200, the window at %d,%d: %06x not %06x", x, y, pixel(x, y), e);
        }
    checks++;
    set_timing(40, 40, 0);
    out(0x83c6, 0);
    crtc(0x8e, 0);
    run_frames(2);
    picture(8, 1, 0, 320, 320, 64, "window off");
}

/* Plain VGA on top: mode 13h's doubled dots, text. */
static void
test_vga(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    crtc(0x2a, 0);
    old_sr0d(0);
    hdr(0);
    set_timing(40, 20, 0);
    crtc(0x14, 0x40);
    run_frames(2);
    CHECK(c->act_w == 320, "mode 13h style: %d wide", c->act_w);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 320; x++)
            if (pixel(x, y) != pal(sv->vram[y * 160 + x / 2])) {
                CHECK(0, "doubled dots at %d,%d", x, y);
                y = 64;
                break;
            }
    checks++;
}

/* The PCI chips' INTA is the vertical retrace interrupt; the VLB chips raise nothing.
   Old-mode SR0E bit 6 raised INTA on the old code. */
static void
test_irq(void)
{
    hdr(0);
    set_timing(80, 40, 0);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x20); /* held clear, disabled */
    seq(0x0b, 0);
    seq(0x0e, 0x00); /* old mode: bit 6 clear */
    seq_in(0x0b);
    CHECK(!tg->irq_state, "old SR0E bit 6 clear raised INTA");
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x10); /* enabled, not held */
    run_frames(2);
    CHECK(tg->irq_state == (tg->pci ? 1 : 0), "retrace: INTA %d", tg->irq_state);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x00); /* bit 4 clear: cleared */
    CHECK(!tg->irq_state, "CR11 bit 4 clear left INTA %d", tg->irq_state);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x30); /* bit 5: disabled */
    run_frames(2);
    CHECK(!tg->irq_state, "CR11 bit 5 set: INTA %d", tg->irq_state);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x20);
}

/* The registers the BIOSes set for some modes, and what the card then shows: the line rate (kHz), the
   field rate (Hz), and the picture's width. On both cores. */
static void
test_bios_modes(void)
{
    static const struct {
        const char *name;
        int         type; /* the card; the 9660's are the 9680's too */
        uint8_t     cr[25];
        uint8_t     misc, r3db, gr5, gr0f, cr1e, cr2a, cr38, hdr, sr0d, ar10;
        uint16_t    pll;
        int         width;
        double      khz, hz;
    } m[] = {
        /* 16 colours, 75 MHz, interlaced */
        { "106h", TGUI_9400CXI, { 0x62, 0x4f, 0x53, 0x04, 0x53, 0x81, 0x19, 0x1d, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x8a, 0xff, 0x00, 0x00, 0x03, 0x14, 0xe7, 0xff },
          0x2f, 0x0f, 0x00, 0x0c, 0x84, 0x00, 0x00, 0x00, 0x00, 0x01, 0, 1280, 45.51, 80.41 },
        /* 320x200, 50.35 MHz */
        { "10Dh", TGUI_9400CXI, { 0xc3, 0x9f, 0xa1, 0x84, 0xa6, 0x00, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x50, 0x40, 0x96, 0xb9, 0xa3, 0xff },
          0x2f, 0x06, 0x40, 0x04, 0x80, 0x00, 0x00, 0xa0, 0x00, 0x41, 0, 640, 31.47, 70.09 },
        /* 320x200, 75 MHz */
        { "10Fh", TGUI_9400CXI, { 0x24, 0xef, 0xf2, 0x85, 0xf5, 0x95, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x80, 0x40, 0x96, 0xb9, 0xa3, 0xff },
          0x6f, 0x0f, 0x40, 0x04, 0x80, 0x00, 0x00, 0xc0, 0x00, 0x41, 0, 640, 31.57, 70.30 },
        /* 72 MHz */
        { "113h", TGUI_9400CXI, { 0xfb, 0xc7, 0xc9, 0x9d, 0xd1, 0x83, 0x6f, 0xf0, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x58, 0x8a, 0x57, 0x64, 0x40, 0x58, 0x6f, 0xa3, 0xff },
          0x2f, 0x0c, 0x40, 0x04, 0x80, 0x00, 0x00, 0xa0, 0x10, 0x41, 0, 800, 35.16, 56.25 },
        /* 88 MHz, interlaced */
        { "115h", TGUI_9400CXI, { 0xb4, 0x95, 0x97, 0x96, 0x9d, 0x92, 0x4a, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2f, 0x81, 0x2b, 0x2c, 0x40, 0x2f, 0x47, 0xa3, 0xff },
          0xa3, 0x08, 0x40, 0x0c, 0x84, 0x00, 0x00, 0xc0, 0x10, 0x41, 0, 800, 29.73, 89.55 },
        /* 16 colours, 135 MHz */
        { "106h", TGUI_9660, { 0x65, 0x4f, 0x50, 0x88, 0x52, 0xbb, 0x13, 0xb2, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x82, 0xff, 0x50, 0x00, 0x00, 0x13, 0xe7, 0xff },
          0x2b, 0x00, 0x00, 0x0c, 0x80, 0x00, 0x10, 0x00, 0x00, 0x01, 0x02ba, 1280, 79.60, 74.67 },
        /* 135 MHz, two pixels a clock */
        { "107h", TGUI_9660, { 0x65, 0x4f, 0x50, 0x88, 0x51, 0xba, 0x13, 0xb2, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x82, 0xff, 0xa0, 0x40, 0x00, 0x13, 0xa7, 0xff },
          0x2b, 0x20, 0x40, 0x06, 0x80, 0x40, 0x01, 0x00, 0x00, 0x41, 0x02ba, 1280, 79.60, 74.67 },
        /* 512x480 in 16 bits, 77 MHz: a pixel is four dots, not drawn twice */
        { "70h", TGUI_9400CXI, { 0x95, 0x7f, 0x82, 0x97, 0x81, 0x14, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xea, 0x8c, 0xdf, 0x80, 0x40, 0xe7, 0x03, 0xa3, 0xff },
          0xe7, 0x0d, 0x40, 0x0c, 0x80, 0x00, 0x00, 0xa0, 0x00, 0x41, 0x0000, 512, 31.25, 59.52 },
        /* 640x400 in 16 bits, 88 MHz; the blanking starts at the last character */
        { "72h", TGUI_9400CXI, { 0xb2, 0x9f, 0x9f, 0x80, 0x9f, 0x10, 0xbf, 0x1f, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x9f, 0x9c, 0x0e, 0x8f, 0xa0, 0x40, 0x96, 0xb9, 0xa3, 0xff },
          0x63, 0x08, 0x40, 0x0c, 0x80, 0x00, 0x00, 0xa0, 0x00, 0x41, 0x0000, 636, 30.05, 66.94 },
        /* 320x200 on lines scanned twice, 25.2 MHz halved */
        { "10Dh", TGUI_9440, { 0x2d, 0x27, 0x28, 0x90, 0x2a, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x50, 0x40, 0x96, 0xb9, 0xa3, 0xff },
          0x6b, 0x00, 0x40, 0x0e, 0x80, 0x40, 0x14, 0x10, 0x00, 0x41, 0x19c2, 640, 31.53, 70.23 },
        /* the same in 24 bits, 40 MHz in three */
        { "10Fh", TGUI_9440, { 0x30, 0x27, 0x28, 0x93, 0x2b, 0x90, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x80, 0x40, 0x96, 0xb9, 0xa3, 0xff },
          0x6b, 0x00, 0x40, 0x46, 0x80, 0x40, 0x18, 0xd0, 0x00, 0x41, 0x1430, 640, 31.52, 70.20 }
    };

    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        const vgacore_t *c = (vgacore_t *) sv->vgacore;
        double           khz;
        double           hz;
        int              width;

        if ((m[i].type == TGUI_9660) ? (tg->type < TGUI_9660) : (tg->type != m[i].type))
            continue;
        crtc(0x11, 0);
        for (int r = 0; r < 25; r++)
            if (r != 0x11)
                crtc(r, m[i].cr[r]);
        crtc(0x1e, m[i].cr1e);
        gdc(5, m[i].gr5);
        gdc(0x0f, m[i].gr0f);
        if (tg->type != TGUI_9400CXI) {
            crtc(0x2a, m[i].cr2a);
            crtc(0x38, m[i].cr38);
            out(0x43c8, m[i].pll & 0xff);
            out(0x43c9, m[i].pll >> 8);
        } else
            old_sr0d(m[i].sr0d);
        hdr(m[i].hdr);
        out(0x3c2, m[i].misc);
        out(0x3db, m[i].r3db);
        attr(0x10, m[i].ar10);
        in(0x3da);
        out(0x3c0, 0x20);
        if (tg->core) {
            run_frames(2);
            width = c->act_w;
            khz   = cpuclock * 4294967296.0 / ((double) c->char_ticks * c->htotal + (double) c->line_extra) / 1000.0;
            hz    = khz * 1000.0 / c->vtotal;
        } else {
            width = sv->hdisp;
            khz   = cpuclock * 4294967296.0 / ((double) sv->dispontime + (double) sv->dispofftime) / 1000.0;
            hz    = khz * 1000.0 / (sv->vtotal * ((sv->crtc[0x17] & 0x04) ? 2 : 1));
        }
        CHECK(width == m[i].width, "mode %s: %d wide, not %d", m[i].name, width, m[i].width);
        CHECK(fabs(khz - m[i].khz) < 0.05, "mode %s: %.2f kHz, not %.2f", m[i].name, khz, m[i].khz);
        CHECK(fabs(hz - m[i].hz) < 0.1, "mode %s: %.2f Hz, not %.2f", m[i].name, hz, m[i].hz);
        if (!strcmp(m[i].name, "72h")) {
            /* The picture starts at the first pixel. */
            int bad = 0;

            if (!c)
                sv->fullchange = sv->monitor->mon_changeframecount = 3;
            for (int x = 0; x < width; x++)
                wr(0xa0000 + x * 2, (x * 257 + 1) & 0x7fff, 2);
            run_frames(2);
            for (int x = 0; x < width; x++)
                bad += pixel(x, 0) != (t15[(x * 257 + 1) & 0x7fff] & 0xffffff);
            CHECK(!bad, "mode %s: %d wrong pixels in the first line", m[i].name, bad);
        }
    }
    out(0x3db, 0);
    out(0x3c2, 0x23);
    crtc(0x1e, 0x80);
    crtc(0x38, 0);
    hdr(0);
    gdc(5, 0x40);
    gdc(0x0f, 0);
    attr(0x10, 0x41);
    in(0x3da);
    out(0x3c0, 0x20);
    if (tg->type == TGUI_9400CXI)
        old_sr0d(0);
}

/* The old code's picture width: the whole display, also where the blanking starts right after
   it. The 9400CXi's 24-bit pixels take three byte clocks, so a character clock is 8/3 of them
   (16/3 with GR0F bit 3), not 2 or 5: 640x480 was 484 or 610 wide. The left border is the four
   characters between the blanking's end and the line's: with GR0F bit 3 the line total was
   doubled for it, and 1280x1024 ran off the buffer and showed 368 columns. */
static void
test_old_widths(void)
{
    if (tg->type == TGUI_9400CXI) {
        static const struct {
            int dac, bpp, bytes;
        } d[] = { { 0x00, 8, 1 }, { 0xa0, 15, 2 }, { 0xe0, 16, 2 }, { 0xc0, 24, 3 } };

        old_sr0d(0x10);
        for (unsigned i = 0; i < sizeof(d) / sizeof(d[0]); i++)
            for (int wide = 0; wide < 2; wide++) {
                const int chars = (80 * d[i].bytes) >> wide;

                hdr(d[i].dac);
                gdc(0x0f, wide ? 0x08 : 0x00);
                set_timing(chars, 80 * d[i].bytes, 0);
                CHECK(sv->bpp == d[i].bpp, "svga bpp %d not %d", sv->bpp, d[i].bpp);
                CHECK(sv->hdisp == 640, "%d bpp, %d characters: %d wide", d[i].bpp, chars, sv->hdisp);
                CHECK(sv->left_overscan == ((32 << wide) / d[i].bytes), "%d bpp, %d characters: the left border %d", d[i].bpp, chars, sv->left_overscan);
            }
        old_sr0d(0);
        gdc(0x0f, 0);

        /* Modes 10Eh and 10Fh, without paging: 320 pixels on lines scanned twice, each drawn twice
           across too. 10Fh's line total is taken as nine bits. */
        hdr(0xe0);
        set_timing(160, 80, 0);
        crtc(0x09, 0x41);
        CHECK(sv->hdisp == 640, "10Eh: %d wide", sv->hdisp);
        hdr(0xc0);
        set_timing(240, 120, 0);
        crtc(0x09, 0x41);
        crtc(0x11, 0);
        crtc(0x00, 0x24);
        CHECK((sv->hdisp == 640) && (sv->htotal == 0x24 + 5 + 256), "10Fh: %d wide, line total %d", sv->hdisp, sv->htotal);
    } else
        for (unsigned i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
            if (tg->type < fmts[i].from)
                continue;
            crtc(0x2a, 0x40);
            crtc(0x38, (tg->type >= TGUI_9660) ? fmts[i].cr38 : (fmts[i].cr38 | 0x10));
            gdc(0x0f, fmts[i].gr0f);
            hdr(fmts[i].dac);
            set_timing(80, 80 * fmts[i].bytes, 0);
            CHECK(sv->hdisp == 640, "%s: %d wide", fmts[i].name, sv->hdisp);
        }
    hdr(0);
    gdc(0x0f, 0);
}

int
main(int argc, char **argv)
{
    const int   legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    const char *only   = getenv("TG_CARD");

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
        CHECK(tg->core == !legacy, "which core");
        DAC_PORTS_TEST(out, in, CHECK, 0);
        test_linear();
        test_banks();
        test_blitter();
        if (!tg->core) {
            /* 43C8h-43C9h read back on the old code too. */
            out(0x43c8, 0x5a);
            out(0x43c9, 0x13);
            CHECK((in(0x43c8) == 0x5a) && (in(0x43c9) == 0x13), "43C8h reads %02x%02x", in(0x43c9), in(0x43c8));
            test_old_widths();
            test_divider();
            test_bios_modes();
            test_320();
        } else {
            test_formats();
            test_pixbus();
            test_9400();
            test_clock();
            test_divider();
            test_bios_modes();
            test_cursor();
            test_320();
            test_overlay();
            test_vga();
            test_irq();
        }
        tgui_close(tg);
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
