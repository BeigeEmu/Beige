/*
 * Beige: tests of the Chips & Technologies 82C450, 82C451 and 82C452 (src/video/vid_chips_45x.c).
 *
 * The card is included as C and built on the VGA core, then on the old code ("legacy" as the
 * first argument); a small bus model stands for the machine. The packed chain 4 (XR0B bit 2, the
 * 82C451's XR04 bit 2) divides the CPU's address by 4 and is no business of the display's: the
 * picture must have the same size and the same pixels whatever it says. The 82C452's Windows
 * 3.1 driver turns it off and on while it draws in 640x480 in 256 colours.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_chips_45x.c"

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
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor) { (void) x; (void) y; (void) w; (void) h; (void) monitor; }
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

static const char *rom_missing[3]; /* parts of the names of files the ROM set lacks */
static char        rom_loaded[256];
static const char *card_bios = "v102";

int
rom_present(const char *fn)
{
    for (int i = 0; i < 3; i++)
        if (rom_missing[i] && strstr(fn, rom_missing[i]))
            return 0;
    return 1;
}
const char *device_get_config_bios(const char *name) { return strcmp(name, "bios") ? "" : card_bios; }
static int card_memory = 512;
int device_get_config_int(const char *name) { return strcmp(name, "memory") ? 0 : card_memory; }

int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) address; (void) mask; (void) file_offset; (void) flags;
    snprintf(rom_loaded, sizeof(rom_loaded), "%s", fn);
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}

static mem_mapping_t *window;

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    (void) exec; (void) flags;
    map->base = base;
    map->size = size;
    map->priv = priv;
    mem_mapping_set_handler(map, read_b, read_w, read_l, write_b, write_w, write_l);
    map->enable = 1;
    window      = map; /* the card's only one that is used */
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

static const struct {
    const char *name;
    int         type;
} cards[] = {
    { "82C450", CHIPS_82C450 },
    { "82C451", CHIPS_82C451 },
    { "82C452", CHIPS_82C452 },
};

static const char  *card;
static chips_45x_t *ct;
static svga_t      *sv;
static bitmap_t     bmp;
static uint32_t     t6[256];
static int          failures;
static int          checks;

#define CHECK(cond, ...)                                             \
    do {                                                             \
        checks++;                                                    \
        if (!(cond) && (failures++ < 40)) {                          \
            printf("FAIL %s %s:%d: ", card, __func__, __LINE__);     \
            printf(__VA_ARGS__);                                     \
            printf("\n");                                            \
        }                                                            \
    } while (0)

static void out(uint16_t p, uint8_t v) { (ct->core ? chips_core_out : chips_45x_out)(p, v, ct); }
static uint8_t in(uint16_t p) { return (ct->core ? chips_core_in : chips_45x_in)(p, ct); }
static void crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); }
static void xr(int i, int v) { out(0x3d6, i); out(0x3d7, v); }

/* The packed chain 4 on or off; on, the 82C450 and 82C452 also go to their banks, as their BIOSes do. */
static void
pack(int on)
{
    if (ct->type == CHIPS_82C451)
        xr(0x04, on ? 0x04 : 0x00);
    else
        xr(0x0b, on ? 0x05 : 0x03);
}

/* Two pictures. */
static void
run(void)
{
    if (ct->core) {
        vgacore_t *c = (vgacore_t *) sv->vgacore;

        for (int i = 0; (i < c->vtotal * 2) || (c->vc != 0); i++) {
            timer_cb_active = 1;
            timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal + (uint128_t) (int128_t) c->line_extra;
            vgacore_poll(sv);
            timer_cb_active = 0;
            tsc             = (uint64_t) (c->line_start_full >> 32);
        }
    } else {
        for (int i = 0; i < 525 * 2 * 3; i++)
            svga_poll(sv);
    }
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    return (ct->core ? bmp.line[c->act_y + y][c->act_x + x] : bmp.line[sv->y_add + y][sv->x_add + x]) & 0xffffff;
}

static uint32_t
pal(int i)
{
    return makecol32(t6[i & 63], t6[(i >> 2) & 63], t6[(i * 5) & 63]) & 0xffffff;
}

/* 256 colours at `chars` characters of 8 dots, two dots a pixel, 480 lines: with 160 what the
   82C450's and 82C452's BIOSes set for 640x480, the CRTC in byte mode; with dword a longer or
   shorter mode 13h. */
static void
mode(int chars, int dword)
{
    out(0x3c2, (chars > 100) ? 0xeb : 0xe3);
    crtc(0x11, 0);
    crtc(0x00, chars + 40 - 5);
    crtc(0x01, chars - 1);
    crtc(0x02, chars);
    crtc(0x03, 0x80 | ((chars + 39) & 0x1f));
    crtc(0x04, chars + 6);
    crtc(0x05, (((chars + 39) & 0x20) << 2) | ((chars + 30) & 0x1f));
    crtc(0x06, 0x0b);
    crtc(0x07, 0x3e);
    crtc(0x08, 0);
    crtc(0x09, 0x40);
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    crtc(0x10, 0xea);
    crtc(0x11, 0x0c);
    crtc(0x12, 0xdf);
    crtc(0x13, chars / 2);
    crtc(0x14, dword ? 0x40 : 0x00);
    crtc(0x15, 0xe7);
    crtc(0x16, 0x04);
    crtc(0x17, dword ? 0xa3 : 0xe3);
    crtc(0x18, 0xff);
}

/* The memory byte of a pixel. In doubleword mode for the first 4096 counts only: which address
   bits then move down to A0-A1 is each core's own affair, not this card's. */
static uint32_t
place(int x, int y, int chars, int dword)
{
    const uint32_t ma = y * chars + (x >> 2);

    return ((dword ? (ma << 2) : ma) << 2) | (x & 3);
}

static void
picture(int w, int step, int chars, int dword, const char *what)
{
    int bad = 0;

    CHECK((sv->hdisp == w) && (sv->dispend == 480), "%s: %dx%d, not %dx480", what, sv->hdisp, sv->dispend, w);
    if (sv->hdisp != w)
        return;
    for (int y = 0; y < 48; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t e = pal(sv->vram[place(x / step, y, chars, dword) & sv->vram_mask]);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
}

static void
start_card(int n, int legacy)
{
    static device_t dev;

    memset(&dev, 0, sizeof(dev));
    card            = cards[n].name;
    vga_legacy_core = legacy;
    dev.local       = cards[n].type;
    dev.flags       = DEVICE_ISA16;
    dev.config      = (n == 0) ? chips_82c450_config : NULL;
    if (!bmp.dat) {
        bmp.w = bmp.h = 2048;
        bmp.dat       = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    ct             = chips_45x_init(&dev);
    sv             = &ct->svga;
    ct->ext_enable = 0x80; /* 103h: the extension registers */
    out(0x3c2, 0xe3);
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
}

/* ---- the tests -------------------------------------------------------- */

/* The picture's size and pixels don't follow the packed chain 4. */
static void
test_picture(void)
{
    /* chars, doubleword mode, width shown, output pixels a pixel */
    static const int m[][4] = {
        { 160, 0, 640, 1 }, /* 640x480 */
        { 80, 1, 640, 2 },  /* mode 13h's line */
        { 80, 0, 640, 2 },  /* the same in byte mode */
        { 100, 0, 800, 2 }, /* 400 pixels of a program's own */
    };

    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++)
        for (int n = 0; n < 4; n++) {
            char what[64];

            snprintf(what, sizeof(what), "%d characters%s, packed %s", m[i][0], m[i][1] ? " in doubleword mode" : "", (n & 1) ? "off" : "on");
            if (n & 2) { /* the bit alone changes, the mode stays */
                pack(!(n & 1));
            } else {
                pack(!(n & 1));
                mode(m[i][0], m[i][1]);
            }
            run();
            picture(m[i][2], m[i][3], m[i][0], m[i][1], what);
        }
}

/* The CPU's side follows it at once: byte A is plane A & 3 at A >> 2, or at A with bits 0-1 taken away. */
static void
test_cpu(void)
{
    mode(160, 0);
    for (int n = 0; n < 6; n++) {
        const int      on = !(n & 1);
        const uint32_t a  = 0x1234 + n * 0x101;
        const uint32_t at = on ? a : (((a & 0xfffc) << 2) | (a & 3));

        pack(on);
        sv->vram[at] = 0;
        window->write_b(0xa0000 + a, 0x5a + n, window->priv);
        CHECK(sv->vram[at] == (0x5a + n), "packed %d: the byte at %04x is not at %05x", on, a, at);
        CHECK(window->read_b(0xa0000 + a, window->priv) == (0x5a + n), "packed %d: %04x reads %02x", on, a, window->read_b(0xa0000 + a, window->priv));
    }
}

/* The base registers reach further than the memory does, and the address wraps round it: the
   82C450's mode 72h (1024x768 in 16 colours) and drivers that copy from the bottom up go there. */
static void
test_wrap(void)
{
    /* sequencer mode, XR0B, shift from a plane address to the CPU's */
    static const int m[][3] = {
        { 0x06, 0x01, 0 }, /* planes, a single map */
        { 0x0e, 0x05, 2 }, /* packed pixels, a single map */
        { 0x06, 0x03, 0 }, /* planes, two maps */
        { 0x0e, 0x07, 2 }, /* packed pixels, two maps */
    };
    const int unit = (ct->type == CHIPS_82C452) ? 12 : 10;
    const int last = (ct->type == CHIPS_82C452) ? 0x3f : 0xff;

    if (ct->type == CHIPS_82C451)
        return; /* its four pages are its memory */
    mode(160, 0);
    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        const uint32_t size = sv->vram_max >> (2 - m[i][2]);

        seq(4, m[i][0]);
        gdc(5, m[i][2] ? 0x40 : 0x00);
        xr(0x0b, m[i][1]);
        for (int b = 0; b <= last; b++) {
            for (uint32_t a = 0x123; a < 0x8000; a += 0x3a00) {
                const uint32_t to  = (a + ((uint32_t) b << (unit + m[i][2]))) & (size - 1);
                const uint32_t at  = m[i][2] ? to : (to << 2);
                const uint8_t  val = (uint8_t) (0x35 + b + (a >> 8));

                xr(0x10, b);
                sv->vram[at] = (uint8_t) ~val;
                window->write_b(0xa0000 + a, val, window->priv);
                CHECK(sv->vram[at] == val, "SR04 %02x XR0B %02x: base %02x, %04x is not written at %05x", m[i][0], m[i][1], b, a, at);
                CHECK(window->read_b(0xa0000 + a, window->priv) == val, "SR04 %02x XR0B %02x: base %02x, %04x reads %02x, not %02x",
                      m[i][0], m[i][1], b, a, window->read_b(0xa0000 + a, window->priv), val);
            }
        }
    }
    xr(0x10, 0);
    seq(4, 0x0e);
    gdc(5, 0x40);
}

/* An 82C450 with 256 KB: two of the four chips. With XR04 bit 0 (512 KB) the addresses past
   64K of a plane find nothing, which is how its BIOS sizes the memory; without it they wrap. */
static void
test_small(void)
{
    seq(4, 0x06);
    gdc(5, 0x00);
    for (int two = 0; two < 2; two++)
        for (int n = 0; n < 2; n++) {
            xr(0x0b, two ? 0x03 : 0x01);
            xr(0x04, n ? 0x21 : 0x20);
            xr(0x10, 0x40);
            memset(sv->vram, 0x11, sv->vram_max);
            for (int a = 0; a < 16; a++)
                window->write_b(0xa0000 + a, 0x80 + a, window->priv);
            for (int a = 0; a < 16; a++) {
                const uint8_t r = window->read_b(0xa0000 + a, window->priv);

                CHECK((r == (0x80 + a)) == !n, "XR04 bit 0 %d: plane address %05x reads %02x", n, 0x10000 + a, r);
                CHECK(sv->vram[a << 2] == (n ? 0x11 : (0x80 + a)), "XR04 bit 0 %d: the byte at %02x is %02x", n, a, sv->vram[a << 2]);
            }
            xr(0x10, 0x3f); /* the last 1K there is */
            window->write_b(0xa0005, 0x77, window->priv);
            CHECK(window->read_b(0xa0005, window->priv) == 0x77, "XR04 bit 0 %d: the last 1K", n);
        }
}

/* The 82C450 loads the BIOS chosen, or the first of its list that the ROM set has. */
static void
test_bios(int legacy)
{
    static const char *const v102 = "82C450 1.0.2.vbi";
    static const char *const beta = "ct82c450.bin";
    static const char *const qp   = "QP-VGA4";
    const struct {
        const char *chosen;
        const char *missing[3];
        const char *loaded;
    } t[] = {
        { "v102", { NULL }, v102 },
        { "v102beta", { NULL }, beta },
        { "qpvga4", { NULL }, qp },
        { "v102", { v102, qp }, beta }, /* only the file that Beige used to ask for */
        { "qpvga4", { v102, qp }, beta },
        { "v102", { v102, beta }, qp },
        { "v102beta", { beta }, v102 },
        { "unknown", { NULL }, v102 },
        { "v102", { v102, beta, qp }, v102 }, /* none: the default, as ever */
    };

    CHECK(!strcmp(chips_82c450_config[0].default_string, "v102"), "the default is %s", chips_82c450_config[0].default_string);
    CHECK((chips_82c450_config[0].type == CONFIG_BIOS) && (chips_82c450_device.available == NULL), "device_available() looks for the BIOSes");
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        card_bios = t[i].chosen;
        memcpy(rom_missing, t[i].missing, sizeof(rom_missing));
        rom_loaded[0] = 0;
        start_card(0, legacy);
        CHECK(strstr(rom_loaded, t[i].loaded) != NULL, "%s chosen, case %u: loaded %s, not %s", t[i].chosen, i, rom_loaded, t[i].loaded);
        chips_45x_close(ct);
    }
    card_bios = "v102";
    memset(rom_missing, 0, sizeof(rom_missing));
}

int
main(int argc, char **argv)
{
    const int legacy = (argc > 1) && !strcmp(argv[1], "legacy");

    TIMER_USEC = (uint64_t) (cpuclock / 1000000.0 * 4294967296.0);
    for (int i = 0; i < 64; i++)
        t6[i] = (i * 255) / 63;
    video_6to8 = t6;
    for (int i = 0; i < (int) (sizeof(cards) / sizeof(cards[0])); i++) {
        const int before = failures;

        start_card(i, legacy);
        CHECK(ct->core == !legacy, "which core");
        test_picture();
        test_cpu();
        test_wrap();
        printf("%s: %s\n", card, (failures == before) ? "ok" : "FAILED");
        chips_45x_close(ct);
    }
    test_bios(legacy);
    card_memory = 256;
    start_card(0, legacy);
    test_wrap();
    test_small();
    chips_45x_close(ct);
    printf("%d checks, %d failed\n", checks, failures);
    return !!failures;
}
