/*
 * Beige: tests of the Tseng ET4000/W32, W32i and W32p (src/video/vid_et4000w32.c).
 *
 * The card is included as C and built on the VGA core, then on the old code
 * ("legacy" as the first argument); a small bus model stands for the machine.
 * The drawings the accelerator makes are compared with a renderer of the
 * test's own, written from Tseng's data books: random rectangles in every
 * direction, patterns, data and mix from the CPU and mix from the memory.
 * On the VGA core also: the memory maps, the key, the banks, the interrupts.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../../src/video/vid_et4000w32.c"
#include "vid_dac_ports.h"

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
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; for (int i = 0; i < s; i++) io_map[b + i] = (void *) ib; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) iw; (void) il; (void) ib; (void) ob; (void) ow; (void) ol; (void) p; for (int i = 0; i < s; i++) io_map[b + i] = NULL; }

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

static et4000w32p_t *et;
static svga_t       *sv;
static uint8_t      *ref;
static bitmap_t      bmp;
static int           failures;
static int           checks;
static uint32_t      seed = 1;
static uint32_t      mmio; /* the registers */
static uint32_t      aper; /* aperture 0 */

#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            if (failures++ < 40) {                          \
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

static void out(uint16_t p, uint8_t v) { (et->core ? et4000w32_core_out : et4000w32p_out)(p, v, et); }
static uint8_t in(uint16_t p) { return (et->core ? et4000w32_core_in : et4000w32p_in)(p, et); }
static void crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }

static void
start_card(int type, int pci)
{
    static device_t d;

    memset(&d, 0, sizeof(d));
    n_mappings = 0;
    d.local    = type;
    d.flags    = pci ? DEVICE_PCI : DEVICE_VLB;
    if (!bmp.dat) {
        bmp.w = bmp.h = 2048;
        bmp.dat = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    et = et4000w32p_init(&d);
    sv = &et->svga;
    out(0x3c2, 0x23);
    out(0x3bf, 3);
    out(0x3d8, 0xa0);
    if (pci)
        et4000w32p_pci_write(0, 4, 1, 3, et);
    /* 64 KB at A0000h, the apertures at B8000h, the registers at BFF00h */
    seq(2, 0x0f);
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(8, 0xff);
    crtc(0x36, 0x28);
    mmio = 0xbff00;
    aper = 0xb8000;
    if (!ref)
        ref = malloc(2 << 20);
    for (uint32_t i = 0; i < sv->vram_max; i++)
        sv->vram[i] = rnd(256);
    memcpy(ref, sv->vram, 2 << 20);
}

static void r8(int r, uint32_t v) { wr(mmio + r, v, 1); }
static void r16(int r, uint32_t v) { wr(mmio + r, v, 2); }
static void r32(int r, uint32_t v) { wr(mmio + r, v, 4); }

static uint8_t
rop3(uint8_t rop, uint8_t p, uint8_t s, uint8_t d)
{
    uint8_t o = 0;

    for (int i = 0; i < 8; i++)
        o |= ((rop >> ((((p >> i) & 1) << 2) | (((s >> i) & 1) << 1) | ((d >> i) & 1))) & 1) << i;
    return o;
}

/* ---- the accelerator -------------------------------------------------- */

enum { FROM_SCREEN, CPU_SOURCE, CPU_MIX, MEM_MIX };

typedef struct op_t {
    int      kind, w, h, dir, fg, bg, size;
    uint32_t dst, src, pat, mix; /* mix in bits */
    int      pitch, spitch, mpitch;
    uint8_t  data[64][256];
} op_t;

/* The drawing as the book has it. */
static void
draw_ref(const op_t *o)
{
    const int sx = (o->dir & 1) ? -1 : 1;
    const int sy = (o->dir & 2) ? -1 : 1;

    for (int y = 0; y < o->h; y++)
        for (int x = 0; x < o->w; x++) {
            uint32_t d   = o->dst + sy * y * o->pitch + sx * x;
            uint32_t s   = o->src + sy * y * o->spitch + sx * x;
            uint32_t p   = (o->pat & ~63) | (((o->pat & 56) + sy * y * 8) & 56) | ((o->pat + sx * x) & 7);
            uint32_t m   = o->mix + sy * y * o->mpitch + sx * x;
            uint8_t  src = (o->kind == CPU_SOURCE) ? o->data[y][x] : ref[s & 0x1fffff];
            int      on  = 1;

            if (o->kind == MEM_MIX)
                on = (ref[(m >> 3) & 0x1fffff] >> (m & 7)) & 1;
            else if (o->kind == CPU_MIX)
                on = o->data[y][x] & 1;
            ref[d & 0x1fffff] = rop3(on ? o->fg : o->bg, ref[p & 0x1fffff], src, ref[d & 0x1fffff]);
        }
}

static void
compare(const char *what, const op_t *o, int n)
{
    const int bad = memcmp(ref, sv->vram, 2 << 20);

    if (bad) {
        for (uint32_t i = 0; i < (2 << 20); i++)
            if (ref[i] != sv->vram[i]) {
                CHECK(0, "%s rev %d #%d kind %d %dx%d dir %d dst %06x fg %02x bg %02x size %d: first at %06x %02x for %02x", what, et->rev, n, o->kind, o->w, o->h,
                      o->dir, o->dst, o->fg, o->bg, o->size, i, sv->vram[i], ref[i]);
                break;
            }
    } else
        CHECK(1, "-");
    memcpy(ref, sv->vram, 2 << 20);
}

static void
random_op(op_t *o, int kind, int p)
{
    memset(o, 0, sizeof(*o));
    o->kind  = kind;
    o->w     = 1 + rnd((kind == FROM_SCREEN) ? 200 : 120);
    o->h     = 1 + rnd(20);
    o->dir   = rnd(4);
    o->fg    = rnd(256);
    o->bg    = rnd(256);
    o->pitch = 640 + rnd(3) * 192;
    o->spitch = 640;
    /* the corner the directions start from; the maps apart from one another */
    o->dst = 0x080000 + 64 * 1024 + rnd(1024);
    o->src = 0x010000 + 64 * 1024 + rnd(1024);
    o->pat = 0x100000 + rnd(64);
    o->size = 1 << rnd(3);
    if (!et->core && (o->dir & 1))
        o->size = 1; /* the old code takes a wide write's low byte first */
    if (p) {
        o->mpitch = 8 * (1 + rnd(40));
        o->mix    = (kind == CPU_MIX) ? rnd(8) : (0x140000u * 8 + 4096 * 8 + rnd(64));
        if (kind == CPU_SOURCE)
            o->src &= ~3; /* the bytes' lanes; decreasing from the end of a dword */
        if ((kind == CPU_SOURCE) && (o->dir & 1))
            o->src |= 3;
    } else if (kind != FROM_SCREEN) {
        /* whole transfers a line */
        const int unit = o->size * ((kind == CPU_MIX) ? 8 : 1);

        o->w = ((o->w + unit - 1) / unit) * unit;
    }
    for (int y = 0; y < o->h; y++)
        for (int x = 0; x < o->w; x++)
            o->data[y][x] = rnd(256);
}

static void
run_op(const op_t *o, int p)
{
    const int dec = o->dir & 1;

    r8(0x13, 0x77); /* every aperture to the accelerator */
    r32(0x80, o->pat);
    r32(0x84, o->src);
    r16(0x88, 7);
    r16(0x8a, o->spitch - 1);
    r16(0x8c, o->pitch - 1);
    r8(0x8f, o->dir);
    r8(0x90, 0x33);
    r8(0x92, 0x77);
    r16(0x98, o->w - 1);
    r16(0x9a, o->h - 1);
    r8(0x9d, 0);
    r8(0x9e, o->bg);
    r8(0x9f, o->fg);
    if (p) {
        r8(0x8e, 0);
        r8(0x9c, (o->kind == CPU_SOURCE) ? 1 : ((o->kind == CPU_MIX) ? 2 : ((o->kind == MEM_MIX) ? 8 : 0)));
        r32(0xa4, o->mix);
        r16(0xa8, o->mpitch - 1);
        r8(0x31, 0x10);
        r32(0xa0, o->dst);
    } else {
        r8(0x8e, (o->size == 4) ? 2 : (o->size - 1));
        r8(0x9c, (o->kind == CPU_SOURCE) ? 1 : ((o->kind == CPU_MIX) ? 2 : 0));
        r32(0xa0, o->dst);
        r8(0x31, 0x09);
    }
    if (o->kind == FROM_SCREEN || o->kind == MEM_MIX) {
        CHECK(!(rd(mmio + 0x36, 1) & 4), "still busy");
        return;
    }
    CHECK(rd(mmio + 0x36, 1) & 4, "not busy before its data");
    for (int y = 0; y < o->h; y++) {
        if (o->kind == CPU_SOURCE) {
            for (int x = 0; x < o->w;) {
                int      n = (p && ((x & 3) || ((o->w - x) < o->size))) ? 1 : o->size;
                uint32_t v = 0;

                for (int i = 0; i < n; i++)
                    v |= (uint32_t) o->data[y][x + i] << ((dec ? (n - 1 - i) : i) * 8);
                wr(aper + (dec ? (4 - n) - (x & 3) : (x & 3)), v, n);
                x += n;
            }
        } else if (p) {
            int bit = (o->mix + ((o->dir & 2) ? -y : y) * o->mpitch) & 7;

            for (int x = 0; x < o->w;) {
                uint32_t v = 0;

                do {
                    v |= (uint32_t) (o->data[y][x] & 1) << bit;
                    bit += dec ? -1 : 1;
                    x++;
                } while ((x < o->w) && (bit >= 0) && (bit < 8));
                bit &= 7;
                wr(aper, v, 1);
            }
        } else
            for (int x = 0; x < o->w; x += o->size * 8) {
                uint32_t v = 0;

                for (int i = 0; i < o->size * 8; i++)
                    v |= (uint32_t) (o->data[y][x + i] & 1) << (dec ? (o->size * 8 - 1 - i) : i);
                wr(aper, v, o->size);
            }
    }
    CHECK(!(rd(mmio + 0x36, 1) & 4), "busy after its data, kind %d rev %d %dx%d size %d", o->kind, et->rev, o->w, o->h, o->size);
    r8(0x30, 0x10);
    r8(0x30, 0x00);
}

static void
test_accelerator(void)
{
    static op_t o;
    const int   p = et->rev >= ET4000W32P_REVB;

    for (int kind = FROM_SCREEN; kind <= (p ? MEM_MIX : CPU_MIX); kind++)
        for (int n = 0; n < 120; n++) {
            random_op(&o, kind, p);
            draw_ref(&o);
            run_op(&o, p);
            compare("drawing", &o, n);
        }
}

/* The W32's implicit start: the destination is where the CPU writes. */
static void
test_implicit(void)
{
    r32(0x00, 0x30000);
    r8(0x13, 0x77);
    r8(0x8e, 0);
    r8(0x8f, 0);
    r8(0x90, 0x77);
    r8(0x92, 0x77);
    r16(0x98, 3);
    r16(0x9a, 0);
    r8(0x9d, 0);
    r8(0x9c, 0x01);
    r8(0x9f, 0xcc);
    r8(0x31, 0x00);
    for (int i = 0; i < 4; i++)
        wr(aper + 0x123 + i, 0x41 + i, 1);
    memcpy(&ref[0x30123], "ABCD", 4);
    CHECK(!memcmp(ref, sv->vram, 2 << 20), "source data at the written address");

    /* mix data: eight bytes of destination a byte of data */
    r8(0x9c, 0x02);
    r16(0x98, 7);
    r8(0x9f, 0xff);
    r8(0x9e, 0x00);
    wr(aper + 0x40, 0x0f, 1);
    memset(&ref[0x30200], 0xff, 4);
    memset(&ref[0x30204], 0x00, 4);
    CHECK(!memcmp(ref, sv->vram, 2 << 20), "mix data at eight times the written address");

    /* the source goes on where the last one ended */
    r8(0x9c, 0x00);
    r8(0x9f, 0xcc);
    r16(0x98, 15);
    r16(0x8a, 15);
    r32(0x84, 0x1000);
    r32(0xa0, 0x32000);
    r8(0x31, 0x09);
    r8(0x9d, 0x01);
    r32(0xa0, 0x32010);
    r8(0x31, 0x09);
    r8(0x9d, 0x00);
    memcpy(&ref[0x32000], &ref[0x1000], 32);
    CHECK(!memcmp(ref, sv->vram, 2 << 20), "reload of the source address");
    memcpy(ref, sv->vram, 2 << 20);
}

/* A W32p line: a run of pixels, both ends, one and two bytes a pixel. */
static void
test_line(void)
{
    r8(0x13, 0x77);
    r8(0x9c, 0);
    r8(0x9e, 0xff);
    r8(0x9f, 0xff);
    r8(0x90, 0x77);
    r8(0x92, 0x77);
    r8(0x9d, 0);
    r16(0x8c, 639);
    r8(0x31, 0x10);
    for (int deep = 0; deep < 2; deep++) {
        r8(0x8e, deep << 4);
        r8(0x8f, 0x84); /* a line, X major, X+ Y+ */
        r16(0x98, deep ? (10 * 2 - 1) & ~1 : 9);
        r16(0x9a, 0xfff);
        r16(0xac, 5);  /* minor */
        r16(0xae, 10); /* major */
        r32(0xa0, 0x50000);
        CHECK(!(rd(mmio + 0x36, 1) & 4), "a line ends");
        CHECK(sv->vram[0x50000] == 0xff, "a line draws its first pixel");
        memcpy(ref, sv->vram, 2 << 20);
    }
}

/* ---- the VGA core's side ---------------------------------------------- */

static void
test_key(void)
{
    CHECK(io_map[0x3bf] && io_map[0x3ba] && io_map[0x3b4] && io_map[0x3d8], "the key's and the monochrome ports");
    CHECK(!io_map[0x3bc] && !io_map[0x3be], "a parallel port's are left alone");
    out(0x3d8, 0x29);
    out(0x3bf, 0x01);
    crtc(0x31, 0x3c);
    CHECK(in(0x3d5) != 0x3c, "CR31 wrote without the key");
    crtc(0x33, 0x52);
    CHECK(in(0x3d5) == 0x52, "CR33 needs no key");
    crtc(0x33, 0);
    out(0x3bf, 0x03);
    out(0x3d8, 0xa0);
    crtc(0x31, 0x3c);
    CHECK(in(0x3d5) == 0x3c, "CR31 with the key");
    crtc(0x31, 0x40);
}

static void
test_memory(void)
{
    const int p = et->rev >= ET4000W32P_REVB;

    /* banks: six bits, reads and writes apart */
    out(0x3cd, 0x21);
    out(0x3cb, 0x01);
    wr(0xa0010, 0x5a, 1);
    CHECK(sv->vram[0x110010] == 0x5a, "write bank 11h");
    sv->vram[0x020010] = 0x77;
    CHECK(rd(0xa0010, 1) == 0x77, "read bank 2");
    out(0x3cd, 0);
    out(0x3cb, 0);

    /* an aperture to the memory */
    r8(0x13, 0x70);
    r32(0x04, 0x123400);
    wr(0xba010, 0xdeadbeef, 4);
    CHECK(!memcmp(&sv->vram[0x123410], "\xef\xbe\xad\xde", 4), "aperture 1");
    CHECK(rd(0xba010, 4) == 0xdeadbeef, "aperture 1 reads");
    CHECK(rd(mmio + 4, 4) == 0x123400, "its base reads back");
    r32(0x08, 0x80000);
    sv->vram[0x20] = 0x01;
    wr(0xbc020, 0x99, 1);
    CHECK((sv->vram[p ? 0x20 : 0x80020]) == 0x99, "aperture 2's base: fixed on the W32p");

    /* GR6 map 3: the apertures at A8000h */
    gdc(6, 0x0d);
    CHECK(rd(0xaff00 + 4, 4) == 0x123400, "the registers at AFF00h");
    CHECK(find(0xb8000) == &sv->mapping, "text memory at B8000h");
    gdc(6, 0x05);

    /* the linear map */
    crtc(0x30, 0x04);
    if (et->pci)
        et4000w32p_pci_write(0, 0x13, 1, 0xe0, et);
    const uint32_t l = et->linearbase;

    crtc(0x36, 0x10);
    CHECK(l && find(l) == &et->linear_mapping, "linear at %08x", l);
    wr(l + 0x1abcd0, 0x11223344, 4);
    CHECK(sv->vram[0x1abcd0] == 0x44 && sv->vram[0x1abcd3] == 0x11, "linear write");
    CHECK(rd(l + 0x1abcd0, 4) == 0x11223344, "linear read");
    CHECK(rd(l + 0x200000, 1) == 0xff, "past the memory");
    CHECK(!find(0xa0000), "no window with the linear map");
    crtc(0x36, 0x38);
    CHECK(rd(l + 0x3fff04, 4) == 0x123400, "the registers at the end of the linear map");
    r8(0x13, 0x70);
    wr(l + 0x3fff13, 0x70, 1);
    wr(l + 0x3fff00, 0x40000, 4);
    if (et->rev >= ET4000W32P_REVD) {
        wr(l + 0x80000, 0x5c, 1);
        CHECK(sv->vram[0xc0000] == 0x5c, "revision C and D: aperture 0 first, 1 MB");
    } else {
        wr(l + 0x210000, 0x5c, 1);
        CHECK(sv->vram[0x50000] == 0x5c, "aperture 0 at 2 MB, 512 KB");
        wr(l + 0x10, 0xa7, 1);
        CHECK(sv->vram[0x10] == 0xa7, "... after the memory");
    }
    crtc(0x36, 0x28);
    memcpy(ref, sv->vram, 2 << 20);
}

static void
test_interrupts(void)
{
    r8(0x35, 0x0e);
    r8(0x34, 0x82); /* the end of an operation */
    CHECK(!et->irq_state, "quiet");
    r8(0x13, 0x77);
    r8(0x9c, 0);
    r16(0x98, 0);
    r16(0x9a, 0);
    r32(0xa0, 0x100);
    if (et->rev < ET4000W32P_REVB)
        r8(0x31, 0x09);
    else {
        r8(0x31, 0x10);
        r32(0xa0, 0x100);
    }
    CHECK(et->irq_state, "the accelerator's interrupt");
    CHECK(rd(mmio + 0x35, 1) & 0x02, "its status");
    r8(0x35, 0x02);
    CHECK(!et->irq_state, "acknowledged");
    r8(0x34, 0);
    memcpy(ref, sv->vram, 2 << 20);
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

/* The sprite on a line of a 256-colour mode, and the CRTCB window. */
static void
test_sprite(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        row = -1;

    out(0x217a, 0xf7); out(0x217b, 0x80);
    out(0x217a, 0xef); out(0x217b, 0x02);
    out(0x217a, 0xe4); out(0x217b, 10);
    out(0x217a, 0xe5); out(0x217b, 0);
    out(0x217a, 0xe6); out(0x217b, 3);
    CHECK(!et4000w32_core_pointer(sv, 9, 0), "above the sprite");
    CHECK(et4000w32_core_pointer(sv, 10, 0) && c->keep_idx, "on it");
    CHECK(et4000w32_crtcb_row(et, 10, &row) && (row == 3), "its preset: row %d", row);
    CHECK(et4000w32_core_pointer(sv, 70, 0) && !et4000w32_core_pointer(sv, 71, 0), "61 lines are left of 64");
    out(0x217a, 0xef); out(0x217b, 0x06);
    CHECK(et4000w32_core_pointer(sv, 134, 0) && !et4000w32_core_pointer(sv, 135, 0), "125 of 128");
    out(0x217a, 0xef); out(0x217b, 0x03);
    out(0x217a, 0xee); out(0x217b, 0x43); /* each line twice */
    CHECK(et4000w32_crtcb_row(et, 13, &row) && (row == 1), "CRTCB row %d", row);
    CHECK(!et4000w32_core_pointer(sv, 14, 0), "CRTCB height");
    out(0x217a, 0xec);
    CHECK((in(0x217b) >> 4) == et->rev, "the revision");
    out(0x217a, 0xf7); out(0x217b, 0);
}

/* The VESA modes 10Dh and 10Eh, 320x200 in high colour: each pixel is shown twice, as its lines are,
   on the W32p (40 characters of 16 bytes at half the dot clock) as on the W32i (80 of 8 bytes).
   The W32p's was 1280 wide. With the doubling turned off a W32p's pixel is shown once. */
static void
test_320(void)
{
    static const uint8_t h[2][6] = { { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80 }, { 0x2d, 0x27, 0x28, 0x90, 0x2b, 0xa0 } };
    static const uint8_t v[][2]  = { { 0x06, 0xbf }, { 0x07, 0x1f }, { 0x08, 0 }, { 0x09, 0x41 }, { 0x0c, 0 }, { 0x0d, 0 }, { 0x10, 0x9c }, { 0x12, 0x8f },
                                     { 0x13, 0x50 }, { 0x14, 0x40 }, { 0x15, 0x96 }, { 0x16, 0xb9 }, { 0x17, 0xab }, { 0x18, 0xff }, { 0x11, 0x8e } };
    vgacore_t           *c       = (vgacore_t *) sv->vgacore;
    const int            p       = et->rev >= ET4000W32P_REVB;
    int                  bad;

    seq(0, 3);
    seq(1, p ? 0x09 : 0x01);
    crtc(0x11, 0);
    for (int r = 0; r < 6; r++)
        crtc(r, h[p][r]);
    for (unsigned r = 0; r < sizeof(v) / sizeof(v[0]); r++)
        crtc(v[r][0], v[r][1]);
    crtc(0x33, 0);
    crtc(0x35, 0);
    crtc(0x3f, 0);
    in(0x3da);
    out(0x3c0, 0x12);
    out(0x3c0, 0x0f);
    out(0x3c0, 0x36);
    out(0x3c0, p ? 0x20 : 0x00);
    for (int bpp = 15; bpp <= 16; bpp++) {
        sv->bpp = bpp;
        svga_recalctimings(sv);
        do
            run_lines(1);
        while (c->vc != 0);
        run_lines(c->vtotal * 2);
        bad = 0;
        CHECK((c->act_w == 640) && (c->act_h == 400), "320x200 in %d bits: %dx%d", bpp, c->act_w, c->act_h);
        for (int y = 0; y < c->act_h; y++)
            for (int x = 0; x < c->act_w; x++) {
                const uint8_t *a = &sv->vram[(y >> 1) * 640 + (x >> 1) * 2];
                const uint32_t w = a[0] | (a[1] << 8);
                const uint32_t e = ((bpp == 15) ? video_15to32[w] : video_16to32[w]) & 0xffffff;

                bad += (bmp.line[(c->act_y + y) & 2047][c->act_x + x] & 0xffffff) != e;
            }
        CHECK(!bad, "320x200 in %d bits: %d wrong pixels", bpp, bad);
    }
    if (p) {
        disable_doubling = 1;
        svga_recalctimings(sv);
        CHECK(c->act_w == 320, "320x200 with the doubling off: %d wide", c->act_w);
        disable_doubling = 0;
    }
    seq(1, 1);
    in(0x3da);
    out(0x3c0, 0x36);
    out(0x3c0, 0);
    sv->bpp = 8;
    svga_recalctimings(sv);
}

/* The old code's picture width, with the horizontal registers of a W32p BIOS's VESA modes.
   A 24-bit pixel takes three byte clocks, so a character clock is 8/3 pixels (16/3 with AR16
   bit 5), not 2 or 5: 112h was 486 wide and 115h 750. */
static void
test_old_widths(void)
{
    static const struct {
        const char *name;
        int         bpp, ar16, cr3f, width;
        uint8_t     h[6]; /* CR0-CR5 */
    } m[] = {
        { "101h", 8, 0x00, 0x00, 640, { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0xa0 } },
        { "111h", 16, 0x20, 0x00, 640, { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0xa0 } },
        { "112h", 24, 0x00, 0x01, 640, { 0x25, 0xef, 0xf2, 0x86, 0xf7, 0xb7 } },
        { "114h", 16, 0x20, 0x00, 800, { 0x7f, 0x63, 0x63, 0x83, 0x6b, 0x3b } },
        { "115h", 24, 0x20, 0x80, 800, { 0xc1, 0x95, 0x95, 0x85, 0xa0, 0x38 } }
    };

    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        crtc(0x11, 0);
        for (int r = 0; r < 6; r++)
            crtc(r, m[i].h[r]);
        crtc(0x17, 0xab);
        crtc(0x3f, m[i].cr3f);
        in(0x3da);
        out(0x3c0, 0x36);
        out(0x3c0, m[i].ar16);
        sv->bpp = m[i].bpp;
        svga_recalctimings(sv);
        CHECK(sv->hdisp == m[i].width, "card %d, %s: %d wide, not %d", et->card_type, m[i].name, sv->hdisp, m[i].width);
    }
    sv->bpp = 8;
}

/* The STB Lightspeed's modes, with the registers its BIOS sets: the line and the field rate. Its
   clocks come from a chip beside the RAMDAC; they stayed at 14.318 MHz but for the first two. */
static void
test_stb_clocks(void)
{
    static const struct {
        const char *name;
        uint8_t     cr[8]; /* CR0-CR7 */
        uint8_t     misc, cr31, cr34, cr35, cr3f, sr7, ar16;
        double      khz, hz;
    } m[] = {
        { "101h", { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0xa0, 0x0b, 0x3e }, 0xe3, 0x00, 0x88, 0x00, 0x00, 0xfc, 0x80, 31.47, 59.94 },
        { "102h", { 0x7f, 0x63, 0x64, 0x02, 0x6a, 0x3d, 0x77, 0xf0 }, 0xe3, 0x00, 0x8a, 0x00, 0x00, 0xfc, 0x00, 37.88, 59.84 },
        { "104h", { 0x99, 0x7f, 0x7f, 0x1d, 0x83, 0x37, 0x2f, 0xf5 }, 0x27, 0x40, 0x8a, 0x80, 0x00, 0xbc, 0x00, 35.52, 86.96 },
        { "106h", { 0xcb, 0x9f, 0xa0, 0x8e, 0xa9, 0x24, 0x4f, 0x52 }, 0x23, 0x00, 0x8a, 0x9b, 0x00, 0xbc, 0x00, 48.08, 87.02 },
        { "110h", { 0xc3, 0x9f, 0xa1, 0x85, 0xa7, 0x1f, 0x0b, 0x3e }, 0xe3, 0x00, 0x88, 0x00, 0x00, 0xbc, 0x80, 31.47, 59.94 },
        { "112h", { 0x25, 0xef, 0xf2, 0x86, 0xf7, 0x97, 0x0b, 0x3e }, 0xef, 0x00, 0x8a, 0x00, 0x01, 0xbc, 0x80, 31.46, 59.92 },
        { "115h", { 0xca, 0x95, 0x95, 0x8e, 0xa3, 0x1c, 0x77, 0xf0 }, 0xeb, 0x00, 0x8a, 0x00, 0x80, 0xbc, 0xa0, 38.04, 60.10 }
    };
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    seq(0, 3);
    seq(1, 1);
    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        double khz, hz;

        crtc(0x11, 0);
        for (int r = 0; r < 8; r++)
            crtc(r, m[i].cr[r]);
        crtc(0x17, 0xe3);
        crtc(0x31, m[i].cr31);
        crtc(0x34, m[i].cr34);
        crtc(0x35, m[i].cr35);
        crtc(0x3f, m[i].cr3f);
        seq(7, m[i].sr7);
        out(0x3c2, m[i].misc);
        in(0x3da);
        out(0x3c0, 0x36);
        out(0x3c0, m[i].ar16);
        svga_recalctimings(sv);
        if (c)
            khz = cpuclock * 4294967296.0 / ((double) c->char_ticks * c->htotal + (double) c->line_extra) / 1000.0;
        else
            khz = cpuclock * 4294967296.0 / ((double) sv->dispontime + (double) sv->dispofftime) / 1000.0;
        /* A field of an interlaced mode is half a line longer than the count of whole ones. */
        hz = khz * 1000.0 / ((c ? c->vtotal : sv->vtotal) + ((m[i].cr35 & 0x80) ? 0.5 : 0.0));
        CHECK(fabs(khz - m[i].khz) < 0.05, "mode %s: %.2f kHz, not %.2f", m[i].name, khz, m[i].khz);
        CHECK(fabs(hz - m[i].hz) < 0.1, "mode %s: %.2f Hz, not %.2f", m[i].name, hz, m[i].hz);
    }
}

int
main(int argc, char **argv)
{
    static const struct { int type, pci; } cards[] = {
        { MACHSPEED_VGA_GUI_2400S, 0 }, { HERCULES_DYNAMITE_PRO_VLB, 0 }, { VIDEOMAGIC_ETW32PVS, 0 },
        { STB_LIGHTSPEED, 1 }, { CARDEX_REVC, 1 }, { GENERIC_REVD, 1 }
    };
    static uint32_t t6[256], t15[65536], t16[65536];

    vga_legacy_core = (argc > 1) && !strcmp(argv[1], "legacy");
    video_6to8 = video_8togs = video_8to32 = t6;
    video_15to32 = t15;
    video_16to32 = t16;
    for (int i = 0; i < 65536; i++) { /* any tables that keep the values apart */
        t15[i] = (i & 0x7fff) * 499;
        t16[i] = i * 251;
    }
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        start_card(cards[i].type, cards[i].pci);
        CHECK(et->core == !vga_legacy_core, "which core");
        crtc(0x31, sv->crtc[0x31] & ~0x40); /* RS2 low: the palette */
        DAC_PORTS_TEST(out, in, CHECK, 0);
        test_accelerator();
        if (et->rev < ET4000W32P_REVB)
            test_implicit();
        else
            test_line();
        if (et->core) {
            test_key();
            test_memory();
            test_interrupts();
            test_sprite();
            test_320();
            test_accelerator();
        }
        et4000w32p_close(et);
    }
    start_card(STB_LIGHTSPEED, 0);
    test_stb_clocks();
    et4000w32p_close(et);
    /* The Stealth 32's clock chip is set up, not its RAMDAC (which was overwritten). */
    start_card(DIAMOND_STEALTH_32, 1);
    CHECK(!((const int *) sv->ramdac)[1], "the RAMDAC's index is %08x", ((const int *) sv->ramdac)[1]);
    et4000w32p_close(et);
    if (vga_legacy_core) {
        static const struct { int type, pci; } all[] = {
            { MACHSPEED_VGA_GUI_2400S, 0 }, { MACHSPEED_VGA_GUI_2400S | 0x100, 0 }, /* on-board */
            { AXIS_MICRODEVICE_ET4W32_5, 0 }, { HERCULES_DYNAMITE_PRO_VLB, 0 },
            { STB_LIGHTSPEED, 0 }, { VIDEOMAGIC_ETW32PVS, 0 }, { CARDEX_REVC, 1 }, { CARDEX_REVD, 1 },
            { DIAMOND_STEALTH_32, 1 }, { GENERIC_REVD, 1 }
        };

        for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
            start_card(all[i].type, all[i].pci);
            test_old_widths();
            et4000w32p_close(et);
        }
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
