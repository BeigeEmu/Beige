/*
 * Beige: tests of the Chips & Technologies HiQV cards (src/video/vid_chips_69000.c:
 * 65550, 65554, 69000, 69030).
 *
 * The card is included as C and built on the VGA core, then on the old code
 * ("legacy" as the first argument); a small bus model stands for the machine.
 * The BitBLT engine's drawings are compared with a renderer of the test's own,
 * written from the data books. On the VGA core also with and without its short
 * cuts, and the display: the extended timing, the start address' hand-over, every
 * pixel format, both cursors in every mode, the video window, the address wrap.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_chips_69000.c"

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
void debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }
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
void *device_add(const device_t *dev) { return dev->init(dev); }
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; (void) slot; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
int device_get_config_int(const char *name) { (void) name; return 2; }
void video_clamp_vram(uint64_t flags, int *size) { (void) flags; (void) size; }

int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}

#define MAX_MAPPINGS 16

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
void mem_mapping_set_p(mem_mapping_t *map, void *priv) { map->priv = priv; }
static void *io_map[0x10000];
#include "vid_io_count.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, 1); (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; for (int i = 0; i < s; i++) io_map[b + i] = (void *) ib; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, -1); (void) iw; (void) il; (void) ib; (void) ob; (void) ow; (void) ol; (void) p; for (int i = 0; i < s; i++) io_map[b + i] = NULL; }

/* The last mapping added that has the address. */
static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && (a >= mappings[i]->base) && (a - mappings[i]->base < mappings[i]->size))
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
    else if ((n == 2) && m->write_w)
        m->write_w(a, v, m->priv);
    else
        for (int i = 0; i < n; i++)
            m->write_b(a + i, v >> (i * 8), m->priv);
}

static uint32_t
rd(uint32_t a, int n)
{
    mem_mapping_t *m = find(a);
    uint32_t       v = 0;

    if (!m)
        return 0xffffffff;
    if ((n == 4) && m->read_l)
        return m->read_l(a, m->priv);
    for (int i = 0; i < n; i++)
        v |= (uint32_t) m->read_b(a + i, m->priv) << (i * 8);
    return v;
}

/* ---- harness ---------------------------------------------------------- */

#define LIN 0xe0000000u
#define MM  (LIN + 0x400000u)

static chips_69000_t *ch;
static svga_t        *sv;
static uint8_t       *ref;
static bitmap_t       bmp;
static int            failures;
static int            checks;
static int            max_shown = 40;
static uint32_t       seed = 1;
static uint32_t       t6[256];
static uint32_t       t15[65536];
static uint32_t       t16[65536];

#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            if (failures++ < max_shown) {                          \
                printf("FAIL %s:%d: ", __func__, __LINE__); \
                printf(__VA_ARGS__);                        \
                printf("\n");                               \
            }                                               \
        }                                                   \
    } while (0)

static uint32_t
rnd(uint32_t n)
{
    seed = seed * 1103515245u + 12345u;
    return ((seed >> 8) ^ (seed >> 20)) % n;
}

static void out(uint16_t p, uint8_t v) { chips_69000_out(p, v, ch); }
static uint8_t in(uint16_t p) { return chips_69000_in(p, ch); }
static void crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); }
static void xr(int i, int v) { out(0x3d6, i); out(0x3d7, v); }
static void fr(int i, int v) { out(0x3d0, i); out(0x3d1, v); }
static void mr(int i, int v) { out(0x3d2, i); out(0x3d3, v); }

static void
load_pal(void)
{
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, i & 63);
        out(0x3c9, (i >> 2) & 63);
        out(0x3c9, (i * 5) & 63);
    }
}

static void
start_card(int local)
{
    static device_t d;

    memset(&d, 0, sizeof(d));
    n_mappings = 0;
    d.local    = local;
    d.flags    = (local & CHIPS_LOCAL_VLB) ? DEVICE_VLB : DEVICE_PCI;
    if (!bmp.dat) {
        bmp.w = bmp.h = 2048;
        bmp.dat = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    tsc = 0;
    ch  = chips_69000_init(&d);
    sv  = &ch->svga;
    if (ch->vlb) {
        xr(0x06, LIN >> 24);
        xr(0x05, 0);
    } else {
        chips_69000_pci_write(0, 0x13, 1, LIN >> 24, ch);
        chips_69000_pci_write(0, 0x04, 1, 3, ch);
    }
    if (ch->chip == CHIPS_69030)
        out(0x3cd, 0x11); /* pipeline A, as its BIOS leaves it */
    out(0x3c2, 0x2b); /* clock 2 */
    xr(0xc8, 0x17);
    xr(0xc9, 0x07);
    xr(0xcb, 0x00);
    xr(0x40, 0x03);
    xr(0x0a, 0x07);
    seq(0, 3);
    seq(1, 1);
    seq(2, 0x0f);
    seq(4, 0x0e);
    gdc(0, 0);
    gdc(1, 0);
    gdc(3, 0);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x11, 0);
    attr(0x12, 0x0f);
    attr(0x13, 0);
    attr(0x14, 0);
    in(0x3da);
    out(0x3c0, 0x20);
    load_pal();
    for (uint32_t i = 0; i < sv->vram_max; i++)
        sv->vram[i] = rnd(256);
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

/* ---- the BitBLT engine ------------------------------------------------ */

typedef struct {
    int      bpp, w, h, xd, yd; /* bytes a pixel, pixels, the directions */
    uint32_t src, dst, pat;     /* of the first pixel drawn */
    int      span_s, span_d;    /* spans */
    uint8_t  rop;
    uint32_t ctl;               /* BR04 bits past the ROP and directions */
    uint32_t fg, bg;
} blt_t;

static uint8_t
rop3(uint8_t rop, uint8_t p, uint8_t s, uint8_t d)
{
    uint8_t o = 0;

    for (int i = 0; i < 8; i++)
        o |= ((rop >> ((((p >> i) & 1) << 2) | (((s >> i) & 1) << 1) | ((d >> i) & 1))) & 1) << i;
    return o;
}

/* One pixel on ref; s is its source's bytes. */
static void
ref_pixel(const blt_t *b, int x, int y, const uint8_t *s)
{
    const uint32_t mask = sv->vram_mask;
    const uint32_t d    = b->dst + (uint32_t) (y * b->yd * b->span_d) + (uint32_t) (x * b->xd * b->bpp);
    const int      row  = (((b->ctl >> 20) & 7) + y * b->yd) & 7;
    const int      col  = (int) (b->dst / b->bpp + (uint32_t) (x * b->xd)) & 7;
    uint8_t        p[3];

    if (b->ctl & (1 << 18)) {
        const int on = (b->ctl & (1 << 19)) ? 0 : ((ref[(b->pat + row) & mask] >> (7 - col)) & 1);

        if (!on && (b->ctl & (1 << 17)))
            return;
        for (int i = 0; i < b->bpp; i++)
            p[i] = (on ? b->fg : b->bg) >> (i * 8);
    } else
        for (int i = 0; i < b->bpp; i++)
            p[i] = ref[(b->pat + row * 8 * ((b->bpp == 3) ? 4 : b->bpp) + col * b->bpp + i) & mask];
    for (int i = 0; i < b->bpp; i++)
        ref[(d + i) & mask] = rop3(b->rop, p[i], s[i], ref[(d + i) & mask]);
}

static void
ref_copy(const blt_t *b)
{
    for (int y = 0; y < b->h; y++)
        for (int x = 0; x < b->w; x++) {
            uint8_t s[3];

            for (int i = 0; i < b->bpp; i++)
                s[i] = ref[(b->src + (uint32_t) (y * b->yd * b->span_s) + (uint32_t) (x * b->xd * b->bpp) + i) & sv->vram_mask];
            ref_pixel(b, x, y, s);
        }
}

/* The engine is given the last byte of a pixel when it goes leftwards. */
static void
start_blt(const blt_t *b, int host)
{
    const int back = (b->xd < 0) ? (b->bpp - 1) : 0;

    xr(0x20, (b->bpp - 1) << 4);
    wr(MM + 0x00, (b->span_s & 0xffff) | ((uint32_t) b->span_d << 16), 4);
    wr(MM + 0x04, b->bg, 4);
    wr(MM + 0x08, b->fg, 4);
    wr(MM + 0x10, b->rop | ((b->xd < 0) ? 0x100 : 0) | ((b->yd < 0) ? 0x200 : 0) | b->ctl | (host ? (1 << 10) : 0), 4);
    wr(MM + 0x14, b->pat, 4);
    wr(MM + 0x18, host ? b->src : (b->src + back), 4);
    wr(MM + 0x1c, b->dst + back, 4);
    wr(MM + 0x20, (b->w * b->bpp) | ((uint32_t) b->h << 16), 4);
}

static int
same(const char *what, int n, const blt_t *b)
{
    const int diff = memcmp(ref, sv->vram, sv->vram_max);

    if (diff) {
        uint32_t at = 0;

        while (ref[at] == sv->vram[at])
            at++;
        CHECK(0, "%s %d: bpp %d %dx%d dir %d %d src %x dst %x pat %x spans %d %d rop %02x ctl %x: first at %x, %02x not %02x",
              what, n, b->bpp, b->w, b->h, b->xd, b->yd, b->src, b->dst, b->pat, b->span_s, b->span_d, b->rop, b->ctl, at, sv->vram[at], ref[at]);
        memcpy(ref, sv->vram, sv->vram_max);
    } else
        checks++;
    return !diff;
}

static void
random_blt(blt_t *b)
{
    static const uint8_t rops[] = { 0xcc, 0xcc, 0xf0, 0xf0, 0x66, 0x5a, 0xb8, 0xe2 };

    memset(b, 0, sizeof(*b));
    b->bpp = 1 + rnd(3);
    b->w   = 1 + rnd(40);
    b->h   = 1 + rnd(20);
    b->xd  = rnd(2) ? 1 : -1;
    b->yd  = rnd(2) ? 1 : -1;
    b->span_s  = 160 + rnd(200);
    b->span_d  = 160 + rnd(200);
    b->src = 0x10000 + rnd(0x8000);
    b->dst = rnd(3) ? (0x40000 + rnd(0x8000)) : (b->src + rnd(600)); /* some over themselves */
    b->dst -= b->dst % b->bpp; /* whole pixels from 0: the patterns' columns count them */
    b->pat = 0x80000 + (rnd(256) << 8);
    b->rop = rnd(4) ? rops[rnd(8)] : rnd(256);
    b->fg  = rnd(1 << 24);
    b->bg  = rnd(1 << 24);
    b->ctl = rnd(8) << 20;
    switch (rnd(4)) {
        case 0:
            b->ctl |= 1 << 18;
            break;
        case 1:
            b->ctl |= 3 << 17;
            break;
        case 2:
            b->ctl |= 6 << 17; /* solid */
            break;
        default:
            break;
    }
}

static void
test_blitter(void)
{
    blt_t b;

    memcpy(ref, sv->vram, sv->vram_max);
    for (int n = 0; n < 2000; n++) {
        random_blt(&b);
        if (ch->core)
            ch->blt_slow = n & 1;
        ref_copy(&b);
        start_blt(&b, 0);
        CHECK(!ch->engine_active, "done");
        if (!same("memory", n, &b) && (failures > max_shown))
            return;
    }
    ch->blt_slow = 0;

    /* Fills and copies at the end of the memory and past it. */
    for (int n = 0; n < 200; n++) {
        random_blt(&b);
        b.rop = rnd(2) ? 0xcc : 0xf0;
        b.ctl = (b.rop == 0xf0) ? (6 << 17) : 0;
        b.dst = sv->vram_max - rnd(4000);
        b.dst -= b.dst % b.bpp;
        ref_copy(&b);
        start_blt(&b, 0);
        same("wrap", n, &b);
    }

    /* The same from the CPU, a whole quadword at a time. */
    for (int n = 0; n < 300; n++) {
        int bytes;

        random_blt(&b);
        b.xd = b.yd = 1;
        b.src = 0;
        start_blt(&b, 1);
        bytes = (b.w * b.bpp + 7) & ~7;
        for (int y = 0; y < b.h; y++) {
            uint8_t line[128];

            for (int i = 0; i < bytes; i++)
                line[i] = rnd(256);
            for (int i = 0; i < bytes; i += 4)
                wr(MM + 0x10000, line[i] | (line[i + 1] << 8) | (line[i + 2] << 16) | ((uint32_t) line[i + 3] << 24), 4);
            for (int x = 0; x < b.w; x++)
                ref_pixel(&b, x, y, &line[x * b.bpp]);
        }
        CHECK(!ch->engine_active, "the CPU's data is all in");
        same("cpu", n, &b);
    }

    /* Colour expansion, of every alignment, from the memory and the CPU: bits dropped before the
       first line, and before and after each. */
    for (int n = 0; n < 1200; n++) {
        static uint8_t bits[2048];
        const int      host  = rnd(2);
        const int      trans = rnd(2);
        const int      align = 1 + rnd(5);
        const int      unit  = (align == 1) ? 1 : (4 << (align - 1));
        const int      skip  = rnd(3) ? 0 : rnd(64);
        const int      clip  = rnd(2) ? rnd(8) : rnd(64);
        const int      tail  = rnd(2) ? rnd(64) : 0;
        const uint32_t fg    = rnd(1 << 24);
        const uint32_t bg    = rnd(1 << 24);
        int            pos   = skip;

        random_blt(&b);
        b.xd = b.yd = 1;
        b.ctl |= (1 << 12) | (trans << 13);
        wr(MM + 0x24, bg, 4);
        wr(MM + 0x28, fg, 4);
        wr(MM + 0x0c, clip | (tail << 8) | (skip << 16) | (align << 24) | (8 << 24), 4); /* the colours of BR09 and BR0A */
        b.src = host ? 0 : 0xa0000; /* nothing is drawn there */
        for (unsigned i = 0; i < sizeof(bits); i++)
            bits[i] = host ? rnd(256) : ref[0xa0000 + i];
        start_blt(&b, host);
        for (int y = 0; y < b.h; y++) {
            for (int x = 0; x < b.w; x++) {
                const int      at   = pos + clip + x;
                const int      on   = (bits[at >> 3] >> (7 - (at & 7))) & 1;
                const uint32_t v    = on ? fg : bg;
                const uint8_t  c[3] = { v, v >> 8, v >> 16 };

                if (on || !trans)
                    ref_pixel(&b, x, y, c);
            }
            pos += clip + b.w;
            if (y < (b.h - 1))
                pos += tail;
            pos = (pos + unit - 1) & ~(unit - 1);
        }
        if (host)
            for (int i = 0; i < ((pos + 7) >> 3); i++)
                wr(MM + 0x10000 + (i & 3), bits[i], 1);
        CHECK(!ch->engine_active, "the bits are all in");
        same(host ? "mono cpu" : "mono memory", n, &b);
    }
}

/* ---- the display (new core) ------------------------------------------- */

static void
run_lines(int n)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal;
        vgacore_poll(sv);
        timer_cb_active = 0;
        tsc             = (uint64_t) (c->line_start_full >> 32);
    }
}

/* To the top of a picture, then n whole ones. */
static void
run_frames(int n)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    do
        run_lines(1);
    while (c->vc != 0);
    run_lines(c->vtotal * n);
}

/* 320 pixels by 64 lines (a field's, interlaced) in the extended timing. */
static void
set_mode(int fmt, int bytes, int ilace)
{
    xr(0x09, 0x01);
    xr(0x81, 0x10 | fmt);
    crtc(0x11, 0);
    crtc(0x00, 60);
    crtc(0x01, 39);
    crtc(0x02, 41);
    crtc(0x03, 0x80 | (58 & 31));
    crtc(0x04, 45);
    crtc(0x05, ((58 & 32) << 2) | 18);
    crtc(0x3c, 58 & 0xc0);
    crtc(0x38, 0);
    crtc(0x06, 320 - 256 - 2); /* 320 lines in all */
    crtc(0x30, 1);
    crtc(0x07, 0xff); /* not looked at */
    crtc(0x12, (ilace ? 128 : 64) - 1);
    crtc(0x31, 0);
    crtc(0x10, 290 - 256);
    crtc(0x32, 1);
    crtc(0x11, 4);
    crtc(0x15, 284 - 256);
    crtc(0x33, 1);
    crtc(0x16, 315 - 256);
    crtc(0x09, 0);
    crtc(0x13, (320 * bytes) >> 3);
    crtc(0x41, (320 * bytes) >> 11);
    crtc(0x70, ilace ? 0x80 : 0);
    crtc(0x14, 0);
    crtc(0x17, 0xe3);
    crtc(0x08, 0);
    crtc(0x18, 0x10); /* in VGA modes the picture splits here */
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    crtc(0x40, 0x80);
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    return bmp.line[(c->act_y + y) & 2047][c->act_x + x] & 0xffffff;
}

static uint32_t
want(int fmt, uint32_t a)
{
    const uint8_t *v = sv->vram;
    const uint32_t m = sv->vram_mask;
    const uint32_t w = v[a & m] | (v[(a + 1) & m] << 8);
    const uint32_t l = w | (v[(a + 2) & m] << 16);

    switch (fmt) {
        case 2:
            return makecol32(t6[v[a & m] & 63], t6[(v[a & m] >> 2) & 63], t6[(v[a & m] * 5) & 63]) & 0xffffff;
        case 4:
            return t15[w] & 0xffffff;
        case 5:
            return t16[w] & 0xffffff;
        default:
            return l;
    }
}

static void
picture(int fmt, int bytes, uint32_t start, const char *what)
{
    int bad = 0;

    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 320; x++) {
            const uint32_t w = want(fmt, start + (uint32_t) (y * 320 + x) * bytes);

            if ((pixel(x, y) != w) && !bad++)
                CHECK(0, "%s: format %d at %d,%d: %06x not %06x", what, fmt, x, y, pixel(x, y), w);
        }
    checks++;
}

static void
test_formats(void)
{
    static const struct { int fmt, bytes; } f[] = { { 2, 1 }, { 4, 2 }, { 5, 2 }, { 6, 3 }, { 7, 4 } };
    const uint32_t start = 0x11234 * 4;
    vgacore_t     *c     = (vgacore_t *) sv->vgacore;
    uint32_t       v;
    uint32_t       w;
    uint32_t       at;

    xr(0x80, 0);
    for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); i++) {
        const int fmt = f[i].fmt;
        const int n   = f[i].bytes;

        set_mode(fmt, n, 0);
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        CHECK((c->hdispend == 40) && (c->htotal == 60) && (c->vdispend == 64) && (c->vtotal == 320) && (c->vsync_start == 290),
              "timing %d %d %d %d", c->hdispend, c->htotal, c->vdispend, c->vtotal);
        CHECK((c->act_w == 320) && (c->act_h == 64), "size %dx%d", c->act_w, c->act_h);
        picture(fmt, n, 0, "from 0");

        /* A start address past 64 K addresses; it waits for CR40 bit 7. */
        crtc(0x0c, 0x12);
        crtc(0x0d, 0x34);
        crtc(0x40, 0x01);
        run_frames(2);
        picture(fmt, n, 0, "not handed over yet");
        crtc(0x40, 0x81);
        out(0x3d4, 0x40);
        CHECK(in(0x3d5) == 0x81, "pending");
        run_frames(2);
        picture(fmt, n, start, "handed over");
        out(0x3d4, 0x40);
        CHECK(in(0x3d5) == 0x01, "the chip clears the bit");
        crtc(0x0d, 0x99);
        run_frames(2);
        picture(fmt, n, start, "and keeps the address");

        /* A write shows in the next picture, by either way in. */
        wr(LIN + start + 5 * 320 * n + 12, 0x5a3c7799, 4);
        run_frames(2);
        picture(fmt, n, start, "linear write");
        at = start + 7 * 320 * n + 8;
        xr(0x0e, at >> 16);
        wr(0xa0000 + (at & 0xffff), 0x12345678, 4);
        xr(0x0e, 0);
        run_frames(2);
        CHECK(sv->vram[at] == 0x78, "paged write");
        picture(fmt, n, start, "paged write");

        /* Interlaced: the same picture from two fields. */
        set_mode(fmt, n, 1);
        run_frames(4);
        CHECK(c->ext.ilace && (c->vdispend == 64) && (c->vtotal == 160) && (c->act_h == 128), "interlaced %d %d %d",
              c->vdispend, c->vtotal, c->act_h);
        picture(fmt, n, 0, "interlaced");
    }

    /* A blanking end of six bits on the 65550 and 65554, of eight on the 69000s: 80 + 32. */
    set_mode(2, 1, 0);
    crtc(0x00, 120);
    crtc(0x02, 60);
    crtc(0x03, 0x80 | (112 & 31));
    crtc(0x05, ((112 & 32) << 2) | 18);
    crtc(0x3c, 112 & 0xc0);
    run_frames(2);
    CHECK(c->act_w == 320, "blanking: %d pixels", c->act_w);
    crtc(0x3c, 0);
    run_frames(2);
    CHECK((c->act_w == 320) == ((ch->chip == CHIPS_65550) || (ch->chip == CHIPS_65554)), "without CR3C: %d pixels", c->act_w);

    /* The gamma table. */
    set_mode(6, 3, 0);
    xr(0x82, 8);
    run_frames(2);
    v = want(6, 0);
    w = (sv->pallook[(v >> 16) & 255] & 0xff0000) | (sv->pallook[(v >> 8) & 255] & 0xff00) | (sv->pallook[v & 255] & 0xff);
    CHECK(pixel(0, 0) == w, "gamma: %06x not %06x", pixel(0, 0), w);
    /* At 16 bpp with the ramp C&T's Win98 driver loads (64 steps, the last at FCh-FFh): white is white. */
    set_mode(5, 2, 0);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++)
        for (int k = 0; k < 3; k++)
            out(0x3c9, i >> 2);
    sv->vram[0] = sv->vram[1] = 0xff;
    sv->vram[2] = 0x00;
    sv->vram[3] = 0x80; /* red 10h: 84h */
    vgacore_mark(sv, 0);
    xr(0x82, 8);
    run_frames(2);
    CHECK(pixel(0, 0) == (sv->pallook[0xff] & 0xffffff) && pixel(0, 0) == 0xffffff, "gamma, 16 bpp white: %06x", pixel(0, 0));
    CHECK(pixel(1, 0) == (sv->pallook[0x84] & 0xff0000), "gamma, 16 bpp red 10h: %06x", pixel(1, 0));
    xr(0x82, 0);
    load_pal();
    set_mode(6, 3, 0);

    /* Sync off: the monitor sleeps, and wakes. */
    xr(0x61, 0x0a);
    run_frames(2);
    CHECK(test_monitor.mon_dpms, "asleep");
    xr(0x61, 0);
    run_frames(2);
    CHECK(!test_monitor.mon_dpms, "awake");
    picture(6, 3, 0, "awake");
}

static void
cursor_colour(int i, uint32_t rgb)
{
    const uint8_t xr80 = ch->ext_regs[0x80];

    xr(0x80, xr80 | 1);
    out(0x3c8, i);
    out(0x3c9, rgb >> 16);
    out(0x3c9, rgb >> 8);
    out(0x3c9, rgb);
    xr(0x80, xr80);
}

static void
cursor_at(int base, int x, int y)
{
    xr(base + 4, abs(x) & 0xff);
    xr(base + 5, (abs(x) >> 8) | ((x < 0) ? 0x80 : 0));
    xr(base + 6, abs(y) & 0xff);
    xr(base + 7, (abs(y) >> 8) | ((y < 0) ? 0x80 : 0));
}

/* XR80 bit 1: the border has cursor 1's colour 2. */
static void
test_border(void)
{
    const uint8_t xr80 = ch->ext_regs[0x80];

    sv->fullchange = 0;
    xr(0x80, 0x80);
    cursor_colour(6, 0x123456);
    CHECK(sv->overscan_color == sv->pallook[sv->attrregs[0x11] & sv->dac_mask], "AR11's border");
    xr(0x80, 0x82);
    CHECK(sv->overscan_color == makecol32(0x12, 0x34, 0x56), "its own: %06x", sv->overscan_color);
    cursor_colour(6, 0xfedcba);
    CHECK(sv->overscan_color == makecol32(0xfe, 0xdc, 0xba), "a new colour: %06x", sv->overscan_color);
    svga_recalctimings(sv);
    CHECK(sv->overscan_color == makecol32(0xfe, 0xdc, 0xba), "kept by a new timing: %06x", sv->overscan_color);
    xr(0x80, xr80);
    svga_recalctimings(sv);
}

/* The colour under a cursor's pixel cx, cy over the graphics' w. */
static uint32_t
cursor_want(int mode, uint32_t pat, int cx, int cy, const uint32_t *col, uint32_t w)
{
    const uint32_t a  = pat + ((mode == 1) ? ((cy / 2) * 16 + (cy & 1) * 4) : (cy * 16)) + cx / 8;
    const int      b0 = (sv->vram[a] >> (7 - (cx & 7))) & 1;
    const int      b1 = (sv->vram[a + 8] >> (7 - (cx & 7))) & 1;

    switch (mode) {
        case 1:
        case 5:
            return !b0 ? col[b1] : (b1 ? (w ^ 0xffffff) : w);
        case 2:
            return col[2 + b0];
        case 3:
            return b0 ? col[2] : w;
        case 4:
            return (b0 && !b1) ? w : col[b0 * 2 + b1];
        default:
            return col[b0 * 2 + b1];
    }
}

static void
test_cursors(void)
{
    static const uint32_t col[8] = { 0x102030, 0x405060, 0x708090, 0xa0b0c0, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00 };
    static const int      pos[][2] = { { 20, 10 }, { -9, -7 }, { 300, 50 } };
    const uint32_t        pat = sv->vram_max - 0x4000;

    set_mode(5, 2, 0);
    xr(0x80, 0x80); /* 8-bit DAC */
    for (int i = 0; i < 8; i++)
        cursor_colour(i, col[i]);
    for (int n = 0; n < 2; n++) {
        const int base = 0xa0 + n * 8;

        for (int i = 0; i < 18; i++) {
            const int mode = 1 + i / 3;
            const int p    = i % 3;
            const int size = (mode == 1) ? 32 : (((mode == 2) || (mode == 3)) ? 128 : 64);
            const int h    = (p == 1) ? 24 : size;
            int       bad  = 0;

            xr(0x80, 0x90);
            xr(base + 2, (pat >> 8) & 0xff);
            xr(base + 3, pat >> 16);
            xr(base + 1, 24 / 4 - 1);
            xr(base, 0x10 | mode | ((p == 1) ? 8 : 0));
            cursor_at(base, pos[p][0], pos[p][1]);
            run_frames(2);
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 320; x++) {
                    const int cx = x - pos[p][0];
                    const int cy = y - pos[p][1];
                    uint32_t  w  = want(5, (y * 320 + x) * 2);

                    if ((cx >= 0) && (cx < size) && (cy >= 0) && (cy < h))
                        w = cursor_want(mode, pat, cx, cy, &col[n ? 0 : 4], w);
                    if ((pixel(x, y) != w) && !bad++)
                        CHECK(0, "cursor %d mode %d place %d at %d,%d: %06x not %06x", n + 1, mode, p, x, y, pixel(x, y), w);
                }
            checks++;
        }
        xr(base, 0);
    }

    /* Half a position is no position; cursor 1 also needs XR80 bit 4. */
    xr(0xa0, 0x15);
    cursor_at(0xa0, 20, 10);
    run_frames(1);
    CHECK(chips_core_pointer(sv, 10, 0) && !chips_core_pointer(sv, 9, 0), "in place");
    xr(0xa6, 80);
    xr(0xa7, 0);
    run_frames(1);
    CHECK(chips_core_pointer(sv, 10, 0), "still");
    cursor_at(0xa0, 20, 80);
    CHECK(chips_core_pointer(sv, 10, 0), "until the vertical sync");
    run_frames(1);
    CHECK(!chips_core_pointer(sv, 10, 0) && chips_core_pointer(sv, 80, 0), "moved");
    xr(0x80, 0x80);
    CHECK(!chips_core_pointer(sv, 80, 0), "off");
    xr(0x80, 0);
    xr(0xa0, 0);
    run_frames(2);
    picture(5, 2, 0, "no cursor left behind");

    /* The blink. */
    xr(0x80, 0x10);
    xr(0xa0, 0x95);
    for (int rate = 0; rate < 8; rate += 7) {
        int on    = 0;
        int turns = 0;
        int last  = -1;

        fr(0x19, 0x80 | rate);
        for (int i = 0; i < 64; i++) {
            int now;

            run_lines(((vgacore_t *) sv->vgacore)->vtotal);
            now = chips_core_pointer(sv, 80, 0);
            on += now;
            turns += (last >= 0) && (now != last);
            last = now;
        }
        CHECK((on == 32) && (abs(turns - 64 / (rate + 1)) <= 1), "rate %d: on %d of 64, %d turns", rate, on, turns);
    }
    xr(0xa0, 0);
    xr(0x80, 0);
}

/* The video window over 16 bpp graphics, and its colour key. */
static void
test_overlay(void)
{
    const vgacore_t *c  = (vgacore_t *) sv->vgacore;
    const uint32_t   at = 0x80000;
    int              sx;
    int              sy;

    set_mode(5, 2, 0);
    sx = (c->htotal - c->hblank_start - 1) * 8 - 9;
    sy = c->vtotal - 292 - 2; /* the sync is over on line 292 */
    mr(0x1e, 0);
    mr(0x1f, 0x08); /* 5-6-5 */
    mr(0x20, 0);
    mr(0x22, 0);
    mr(0x23, 0);
    mr(0x24, at >> 16);
    mr(0x28, 40 * 2 / 8 - 1);
    mr(0x2a, (sx + 50) & 255);
    mr(0x2b, (sx + 50) >> 8);
    mr(0x2c, (sx + 89) & 255);
    mr(0x2d, (sx + 89) >> 8);
    mr(0x2e, (sy + 10) & 255);
    mr(0x2f, (sy + 10) >> 8);
    mr(0x30, (sy + 29) & 255);
    mr(0x31, (sy + 29) >> 8);
    mr(0x3d, 0xf8);
    mr(0x3e, 0);
    mr(0x3f, 0xf8);
    mr(0x40, 0);
    mr(0x41, 0);
    mr(0x42, 0);
    for (int i = 0; i < 320 * 64; i += 3) {
        sv->vram[i * 2]     = 0x1f;
        sv->vram[i * 2 + 1] = 0xf8;
        vgacore_mark(sv, i * 2);
    }
    for (int key = 0; key < 2; key++) {
        int bad = 0;

        mr(0x3c, 1 | (key << 1));
        run_frames(2);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 320; x++) {
                uint32_t w = want(5, (y * 320 + x) * 2);

                if ((x >= 50) && (x < 90) && (y >= 10) && (y < 30) && (!key || (w == (t16[0xf81f] & 0xffffff))))
                    w = want(5, at + ((y - 10) * 40 + x - 50) * 2);
                if ((pixel(x, y) != w) && !bad++)
                    CHECK(0, "window, key %d, at %d,%d: %06x not %06x", key, x, y, pixel(x, y), w);
            }
        checks++;
    }
    /* XR82 bit 2: the video, and it alone, through the palette. */
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++)
        for (int k = 0; k < 3; k++)
            out(0x3c9, 63 - (i >> 2));
    xr(0x82, 4);
    mr(0x3c, 1);
    run_frames(2);
    {
        int bad = 0;

        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 320; x++) {
                uint32_t w = want(5, (y * 320 + x) * 2);

                if ((x >= 50) && (x < 90) && (y >= 10) && (y < 30)) {
                    w = want(5, at + ((y - 10) * 40 + x - 50) * 2);
                    w = (sv->pallook[(w >> 16) & 255] & 0xff0000) | (sv->pallook[(w >> 8) & 255] & 0xff00) |
                        (sv->pallook[w & 255] & 0xff);
                }
                bad += pixel(x, y) != w;
            }
        CHECK(!bad, "XR82 bit 2: %d pixels differ", bad);
    }
    xr(0x82, 0);
    load_pal();

    mr(0x3c, 0x20);
    run_frames(2);
    CHECK((pixel(0, 0) | pixel(60, 20) | pixel(319, 63)) == 0, "blanked");
    mr(0x3c, 0x80);
    run_frames(2);
    CHECK(pixel(5, 5) == (want(5, (5 * 320 + 5) * 2) & 0xfefefe), "the lowest bits off");
    mr(0x3c, 0);
    run_frames(2);
    picture(5, 2, 0, "no window left behind");
}

/* The VGA side: XR40 bit 1's wrap, the old registers, the two CRTC addresses, a reset. */
static void
test_vga(void)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    xr(0x40, 0x03);
    xr(0x0a, 0x07);
    xr(0x0e, 0x05);
    wr(0xa1234, 0xab, 1);
    CHECK(sv->vram[0x51234] == 0xab, "page 5");
    CHECK((rd(LIN + 0x51234, 4) & 0xff) == 0xab, "linear");
    xr(0x40, 0x01);
    wr(0xa1235, 0xcd, 1);
    CHECK(sv->vram[0x51235] == 0xcd, "the pages do not wrap at 256 KB");
    CHECK(rd(LIN + 0x91235, 1) == rd(LIN + 0x11235, 1), "the linear window does");
    xr(0x40, 0x03);
    /* As the BIOSes (paged alone) and the Windows drivers (linear alone) leave them. */
    for (int i = 1; i < 4; i++) {
        xr(0x0a, i);
        for (uint32_t o = 0; o < 64; o++) {
            if (i & 1)
                wr(0xa4320 + o, (o * 7 + i) & 0xff, 1);
            else
                wr(LIN + 0x54320 + o, (o * 7 + i) & 0xff, 1);
            CHECK(sv->vram[0x54320 + o] == ((o * 7 + i) & 0xff), "XR0A = %d, byte %d", i, o);
        }
        wr(((i & 2) ? (LIN + 0x50000) : 0xa0000) + 0x6002, 0x11223344 + i, 4);
        CHECK(!memcmp(&sv->vram[0x56002], &(uint32_t) { 0x11223344 + i }, 4), "XR0A = %d, a dword", i);
    }
    xr(0x0a, 0x07);
    if (sv->vram_max < 0x400000) {
        wr(LIN + sv->vram_max + 0x777, 0x42, 1);
        CHECK(sv->vram[0x777] == 0x42, "past the memory");
    }

    /* IBM's: CR07 and CR09 count again, CR0C and CR0D without CR40. */
    xr(0x0a, 0x06);
    xr(0x09, 0x00);
    xr(0x81, 0x00);
    crtc(0x11, 0x04);
    crtc(0x07, 0x1f);
    crtc(0x09, 0x00);
    CHECK((c->vtotal == 320) && (c->vdispend == 63 + 1 + 256), "CR07: %d %d", c->vtotal, c->vdispend);
    CHECK(c->htotal == 65, "the five characters: %d", c->htotal);
    CHECK(!c->ext.pix8 && !c->ext.ilace && !c->ext.row_hi, "nothing extended");
    crtc(0x0c, 0x56);
    crtc(0x0d, 0x78);
    run_frames(1);
    CHECK(c->start_latch == 0x5678, "the start: %x", c->start_latch);

    /* The attribute controller's two addresses. */
    xr(0x09, 0x02);
    out(0x3c0, 0x31);
    out(0x3c1, 0x2a);
    CHECK((sv->attrregs[0x11] == 0x2a) && ((in(0x3c0) & 0x1f) == 0x11) && (in(0x3c1) == 0x2a), "3C1h");
    out(0x3c1, 0x15);
    CHECK(sv->attrregs[0x11] == 0x15, "3C1h again, no toggle");
    xr(0x09, 0x00);
    attr(0x11, 0);
    in(0x3da);
    out(0x3c0, 0x20);

    /* The monochrome addresses, and only those. */
    out(0x3c2, 0x2a);
    out(0x3b4, 0x0e);
    out(0x3b5, 0x77);
    CHECK((sv->crtc[0x0e] == 0x77) && (in(0x3b5) == 0x77), "3B5h");
    out(0x3d5, 0x11);
    CHECK(sv->crtc[0x0e] == 0x77, "3D5h is not there");
    out(0x3b4, 0x30);
    out(0x3b5, 0x02);
    CHECK((sv->crtc[0x30] == 0x02) && (sv->crtc[0x10] != 0x02), "CR30 is not CR10");
    out(0x3c2, 0x2b);

    /* The 69030's second pipeline: its registers and indices are not the first one's. */
    if (ch->chip == CHIPS_69030) {
        crtc(0x0e, 0x21);
        out(0x3cd, 0x1a);
        crtc(0x0e, 0x43);
        out(0x3d6, 0x44);
        out(0x3cd, 0x11);
        CHECK((sv->crtc[0x0e] == 0x21) && (ch->ext_index != 0x44), "pipeline B");
    }

    /* A reset puts the registers back, and the core follows. */
    chips_69000_reset(ch);
    CHECK((c->vtotal == 257) && !c->ext.chain4, "reset: %d lines", c->vtotal);
}

/* The old core's high colour through the palette (XR82 bit 3): each field
   widened by repeating its top bits, and each from its own column. */
static void
test_conv(void)
{
    int bad = 0;

    load_pal();
    xr(0x82, 8);
    for (uint32_t c = 0; c < 65536; c++) {
        const uint32_t b = c & 31, r5 = (c >> 10) & 31, g5 = (c >> 5) & 31, r6 = c >> 11, g6 = (c >> 5) & 63;
        const uint32_t w15 = (sv->pallook[(r5 << 3) | (r5 >> 2)] & 0xff0000) |
                             (sv->pallook[(g5 << 3) | (g5 >> 2)] & 0x00ff00) | (sv->pallook[(b << 3) | (b >> 2)] & 0xff);
        const uint32_t w16 = (sv->pallook[(r6 << 3) | (r6 >> 2)] & 0xff0000) |
                             (sv->pallook[(g6 << 2) | (g6 >> 4)] & 0x00ff00) | (sv->pallook[(b << 3) | (b >> 2)] & 0xff);

        bad += (sv->conv_16to32(sv, c & 0x7fff, 15) & 0xffffff) != w15;
        bad += (sv->conv_16to32(sv, c, 16) & 0xffffff) != w16;
    }
    CHECK(!bad, "old core, high colour through the palette: %d colours differ", bad);
    xr(0x82, 0);
}

/* The VGA ports when the PCI Command register maps them anew. */
static void
test_io_map(void)
{
#define IO_CMD(v)  chips_69000_pci_write(0, 0x04, 1, (v), ch)
#define IO_MISC(v) out(0x3c2, (v))
    const uint8_t misc = sv->miscout;

    if (!ch->vlb)
        IO_COUNT_TEST(ch, IO_CMD, IO_MISC, misc, ch->core, CHECK);
    /* The chip's own registers don't move with Misc Output bit 0; the CRTC does. */
    for (int mono = 0; mono < 2; mono++) {
        IO_MISC((misc & ~1) | !mono);
        for (int i = 0; i < 2; i++) {
            const uint16_t port = i ? 0x3d2 : 0x3d0;
            const uint8_t  reg  = i ? 0x3c : 0x40;

            out(port, reg);
            out(port + 1, mono ? 0x05 : 0x04);
            CHECK(in(port + 1) == (mono ? 0x05 : 0x04), "%03xh %02x with Misc bit 0 %s: %02x", port, reg, mono ? "clear" : "set", in(port + 1));
            out(port - 0x20, reg);
            out(port - 0x1f, 0x02);
            CHECK(in(port + 1) == (mono ? 0x05 : 0x04), "%03xh written through %03xh", port + 1, port - 0x1f);
            out(port + 1, 0);
        }
        out(mono ? 0x3b4 : 0x3d4, 0x0f);
        out(mono ? 0x3b5 : 0x3d5, 0x5a + mono);
        CHECK(sv->crtc[0x0f] == (0x5a + mono), "CR0F with Misc bit 0 %s: %02x", mono ? "clear" : "set", sv->crtc[0x0f]);
        out(mono ? 0x3b5 : 0x3d5, 0);
    }
    IO_MISC(misc);
}

/* The 65550 with its BIOS's panel on: 1344x806 at 63 MHz, whatever the CRT's registers say. With the CRT on, their own
   rate at the clock 3C2h chooses. */
static double
frame_hz(void)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;
    const double     t = c ? ((double) c->char_ticks * c->htotal * c->vtotal) :
                             (sv->clock * sv->char_width * ((sv->seqregs[1] & 8) ? 2.0 : 1.0) * sv->htotal * sv->vtotal);

    return cpuclock * 4294967296.0 / t;
}

static void
test_panel_rate(void)
{
    static const struct {
        uint8_t r0, r6, r7, s1;
        double  dots;
    } m[] = {
        { 0x5f, 0x0b, 0x3e, 0x01, 800.0 * 525.0 },
        { 0x7f, 0x72, 0xf0, 0x01, 1056.0 * 628.0 },
        { 0x2d, 0xbf, 0x1f, 0x09, 800.0 * 449.0 },
    };

    if (ch->chip != CHIPS_65550)
        return;
    out(0x3c4, 0x01);
    xr(0xc8, 0x09);
    xr(0xc9, 0x03);
    xr(0xcb, 0x11);
    fr(0x03, 0x08);
    fr(0x23, 0xa3);
    fr(0x26, 0x00);
    fr(0x33, 0x24);
    fr(0x36, 0x03);
    xr(0x09, 0x00);
    xr(0x81, 0x00);
    out(0x3c2, 0x23);
    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        out(0x3d4, 0x11);
        out(0x3d5, 0x00);
        out(0x3d4, 0x00);
        out(0x3d5, m[i].r0);
        out(0x3d4, 0x06);
        out(0x3d5, m[i].r6);
        out(0x3d4, 0x07);
        out(0x3d5, m[i].r7);
        out(0x3c4, 0x01);
        out(0x3c5, m[i].s1);
        for (int panel = 0; panel < 2; panel++) {
            const double want = panel ? (63000000.0 / (1344.0 * 806.0)) : (25175000.0 / m[i].dots);

            fr(0x01, 1 + panel);
            svga_recalctimings(sv);
            CHECK(fabs((frame_hz() / want) - 1.0) < 0.001, "%s, CRT mode %u: %.2f Hz, not %.2f", panel ? "panel" : "CRT", i, frame_hz(), want);
        }
    }
    fr(0x01, 0x01);
    out(0x3c4, 0x01);
    out(0x3c5, 0x01);
}

int
main(int argc, char **argv)
{
    static const int cards[] = {
        (CHIPS_65550 << 8) | CHIPS_LOCAL_VLB, CHIPS_65550 << 8, CHIPS_65554 << 8, 0, 1, (CHIPS_69030 << 8) | 1
    };

    if (getenv("CHIPS_TEST_ALL"))
        max_shown = 1 << 30;
    vga_legacy_core = (argc > 1) && !strcmp(argv[1], "legacy");
    for (int i = 0; i < 64; i++)
        t6[i] = (i * 255) / 63;
    for (int i = 0; i < 65536; i++) {
        t15[i] = makecol32((((i >> 10) & 31) * 255) / 31, (((i >> 5) & 31) * 255) / 31, ((i & 31) * 255) / 31);
        t16[i] = makecol32((((i >> 11) & 31) * 255) / 31, (((i >> 5) & 63) * 255) / 63, ((i & 31) * 255) / 31);
    }
    video_6to8 = video_8togs = video_8to32 = t6;
    video_15to32 = t15;
    video_16to32 = t16;
    ref          = malloc(4 << 20);
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        const int before = failures;

        start_card(cards[i]);
        CHECK(ch->core == !vga_legacy_core, "which core");
        if (ch->chip == CHIPS_65550) { /* a real one's revision, in the PCI registers and in XR04 */
            out(0x3d6, 0x04);
            CHECK(in(0x3d7) == 0x05, "XR04 %02x", in(0x3d7));
            CHECK(ch->vlb || (chips_69000_pci_read(0, 0x08, 1, ch) == 0x05), "PCI revision %02x", chips_69000_pci_read(0, 0x08, 1, ch));
        }
        DAC_PORTS_TEST(out, in, CHECK, 0);
        { /* the cursor's own eight colours, behind the same ports while XR80 bit 0 is set */
            const uint8_t xr80 = ch->ext_regs[0x80];

            ch->ext_regs[0x80] = xr80 | 1;
            out(0x3c8, 0);
            for (int n = 0; n < 24; n++)
                out(0x3c9, n + 1);
            out(0x3c7, 2);
            for (int n = 6; n < 12; n++) {
                const uint8_t v = in(0x3c9);

                CHECK(v == n + 1, "cursor colour %d byte %d reads %02x, not %02x", n / 3, n % 3, v, n + 1);
            }
            ch->ext_regs[0x80] = xr80;
        }
        test_io_map();
        if (cards[i] != (CHIPS_65550 << 8)) /* the same engine as on the VL-Bus */
            test_blitter();
        if (ch->core) {
            test_formats();
            test_cursors();
            test_border();
            test_overlay();
            test_vga();
        } else
            test_conv();
        test_panel_rate();
        chips_69000_close(ch);
        if (failures != before)
            printf("card %04x: %d failed\n", cards[i], failures - before);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
