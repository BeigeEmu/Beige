/*
 * Beige: unit tests of the VGA/EGA core (src/video/vid_vga_core.c).
 *
 * The core is compiled into this test with stand-ins for the machine
 * around it: the timer (the test moves time itself), the PIC, the memory
 * map and the monitor. Each test programs the registers as IBM's BIOS
 * does for a mode, drives the line sequencer by hand and checks the
 * picture, the timing and the CPU's view of memory against the rules in
 * Reports\VGA core - IBM EGA and VGA rules 2026-12-18.md.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_vga_core.c"
#include "../../src/video/vid_vga_ksc5601.c"
#include "vid_dac_ports.h"

/* ---- stand-ins -------------------------------------------------------- */

cpu_state_t cpu_states[1];
uint64_t  tsc;
int       timer_cb_active;
uint128_t timer_cb_ts;
uint64_t  TIMER_USEC = 1ULL << 32;
double    cpuclock   = 33333333.0;
double    isa_timing;
int       disable_doubling;
int       vga_legacy_core;
int       enable_overscan = 1;
int       suppress_overscan;
int       ibm8514_active;
int       xga_active;
static uint32_t six_to_8[64];
uint32_t *video_6to8 = six_to_8;
static uint32_t hi_15[65536]; /* told apart by the top byte */
static uint32_t hi_16[65536];
uint32_t *video_8to32;
uint32_t *video_8togs;
uint32_t *video_15to32 = hi_15;
uint32_t *video_16to32 = hi_16;

static int irq_raised;
static int blits;

void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }

void
picint_common(uint16_t num, int level, int set, uint8_t *irq_state)
{
    (void) num;
    (void) level;
    if (irq_state)
        *irq_state = set;
    irq_raised = set;
}

void mem_mapping_set_handler(mem_mapping_t *m, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                             uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                             void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    (void) m; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl;
}
void mem_mapping_set_p(mem_mapping_t *m, void *p) { (void) m; (void) p; }
void mem_mapping_set_addr(mem_mapping_t *m, uint32_t base, uint32_t size) { (void) m; (void) base; (void) size; }
void mem_mapping_disable(mem_mapping_t *m) { (void) m; }

void video_force_resize_set_monitor(uint8_t res, monitor_t *m) { (void) res; (void) m; }
uint8_t video_force_resize_get_monitor(monitor_t *m) { (void) m; return 0; }
void set_screen_size_monitor(int x, int y, monitor_t *m) { (void) x; (void) y; (void) m; }
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *m) { (void) x; (void) y; (void) w; (void) h; (void) m; blits++; }
static int buffer_waits;
void video_wait_for_buffer_monitor(monitor_t *m) { (void) m; buffer_waits++; }
int  svga_coproc_recalctimings(svga_t *svga) { (void) svga; return 0; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }

/* ---- harness ---------------------------------------------------------- */

static svga_t    sv;
static monitor_t mon;
static bitmap_t  bmp;
static uint32_t *pix;
uint32_t video_timing_generation;
void video_timing_update(video_timing_t *t) { (void) t; }
static int failures;
static int checks;
static uint32_t setup_vram = 256 << 10; /* the next setup()'s memory */

#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            failures++;                                     \
            printf("FAIL %s:%d: ", __func__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
        }                                                   \
    } while (0)

static void
setup(uint32_t flags)
{
    if (sv.vgacore)
        vgacore_close(&sv);
    free(sv.vram);
    memset(&sv, 0, sizeof(sv));
    memset(&mon, 0, sizeof(mon));
    if (!pix)
        pix = calloc(2048 * 2048, 4);
    memset(pix, 0, 2048 * 2048 * 4);
    bmp.w = bmp.h = 2048;
    bmp.dat = pix;
    for (int y = 0; y < 2048; y++)
        bmp.line[y] = &pix[y * 2048];
    mon.target_buffer = &bmp;
    sv.monitor        = &mon;
    sv.vram_max       = setup_vram;
    sv.decode_mask    = 0x7fffff; /* as svga_init() */
    sv.vram           = calloc(sv.vram_max + 4096, 1);
    sv.timing.read_b = sv.timing.read_w = sv.timing.write_b = sv.timing.write_w = 1;
    for (int i = 0; i < 64; i++)
        six_to_8[i] = (i * 255) / 63;
    tsc             = 0;
    timer_cb_active = 0;
    irq_raised      = 0;
    /* As svga_init() leaves it: its timer running, with the old poll. */
    timer_enable(&sv.timer);
    vgacore_init(&sv, flags);
    CHECK(CORE(&sv)->line_running, "line sequencer started at init");
}

static void
out(uint16_t port, uint8_t val)
{
    vgacore_out(port, val, &sv);
}

static uint8_t
in(uint16_t port)
{
    return vgacore_in(port, &sv);
}

static const uint8_t mode3_crtc[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0x00, 0x4f, 0x0d, 0x0e, 0x00,
                                         0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x1f, 0x96, 0xb9, 0xa3, 0xff };
static const uint8_t mode3_attr[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3a,
                                         0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x0c, 0x00, 0x0f, 0x08, 0x00 };
static const uint8_t mode3_gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0e, 0x00, 0xff };
static const uint8_t mode3_seq[5]   = { 0x03, 0x00, 0x03, 0x00, 0x02 };

/* Mode 12h (640x480x16). */
static const uint8_t mode12_crtc[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00,
                                          0x00, 0x00, 0x00, 0xea, 0x8c, 0xdf, 0x28, 0x00, 0xe7, 0x04, 0xe3, 0xff };
static const uint8_t mode12_attr[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3a,
                                          0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x01, 0x00, 0x0f, 0x00, 0x00 };
static const uint8_t mode12_gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff };
static const uint8_t mode12_seq[5]   = { 0x03, 0x01, 0x0f, 0x00, 0x06 };

/* Mode 13h (320x200x256). */
static const uint8_t mode13_crtc[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00,
                                          0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };
static const uint8_t mode13_attr[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
                                          0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x41, 0x00, 0x0f, 0x00, 0x00 };
static const uint8_t mode13_gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0f, 0xff };
static const uint8_t mode13_seq[5]   = { 0x03, 0x01, 0x0f, 0x00, 0x0e };

static void
set_mode(uint8_t misc, const uint8_t *seq, const uint8_t *crtc, const uint8_t *attr, const uint8_t *gc)
{
    out(0x3c2, misc);
    for (int i = 0; i < 5; i++) {
        out(0x3c4, i);
        out(0x3c5, seq[i]);
    }
    out(0x3d4, 0x11);
    out(0x3d5, 0x00); /* unprotect */
    for (int i = 0; i < 25; i++) {
        out(0x3d4, i);
        out(0x3d5, crtc[i]);
    }
    in(0x3da);
    for (int i = 0; i < 21; i++) {
        out(0x3c0, i);
        out(0x3c0, attr[i]);
    }
    for (int i = 0; i < 9; i++) {
        out(0x3ce, i);
        out(0x3cf, gc[i]);
    }
    out(0x3c0, 0x20); /* palette address source: the display */
}

static void
set_dac(int idx, int r, int g, int b)
{
    out(0x3c8, idx);
    out(0x3c9, r);
    out(0x3c9, g);
    out(0x3c9, b);
}

/* Run the line sequencer for n line-end events. */
static void
run_lines(int n)
{
    vgacore_t *c = CORE(&sv);

    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + line_time(c);
        vgacore_poll(&sv);
        timer_cb_active = 0;
        tsc             = (uint64_t) (c->line_start_full >> 32);
    }
}

/* Run n whole frames from the start of the next one. A line samples the
   panning at its start, so the line running when a mode is set still has
   the old one: a frame is run first to settle. */
static void
run_frames(int n)
{
    vgacore_t *c = CORE(&sv);

    run_lines(1);
    for (int i = 0; (i < 10000) && (c->vc != 0); i++)
        run_lines(1);
    run_lines(c->vtotal * n);
}

/* What the screen buffer has for one of the core's output pixels (two each, where it widens a 320-pixel mode). */
static uint32_t
px(int x, int y)
{
    return pix[y * 2048 + x * CORE(&sv)->out_rep];
}

/* ---- tests ------------------------------------------------------------ */

static void
test_dac_ports(void)
{
    setup(0);
    DAC_PORTS_TEST(out, in, CHECK, 0);
}

static void
test_mode3_geometry(void)
{
    vgacore_t *c;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);

    CHECK(c->htotal == 100, "htotal %d", c->htotal);
    CHECK(c->hdispend == 80, "hdispend %d", c->hdispend);
    CHECK(c->dots == 9, "dots %d", c->dots);
    CHECK(c->vtotal == 449, "vtotal %d", c->vtotal);
    CHECK(c->vdispend == 400, "vdispend %d", c->vdispend);
    CHECK(c->vis_hchars == 82, "visible chars %d", c->vis_hchars);
    CHECK(c->vis_lines == 414, "visible lines %d", c->vis_lines);
    CHECK(c->out_w == 82 * 9, "out_w %d", c->out_w);
    CHECK(c->act_w == 720 && c->act_h == 400, "active %dx%d", c->act_w, c->act_h);
    CHECK(c->act_x == 18, "act_x %d (two border characters on the left: blanking ends at 98)", c->act_x);
    CHECK(c->act_y == 7, "act_y %d (7 border lines on top, 7 below)", c->act_y);
    /* 28.322 MHz / 9 / 100 = 31.47 kHz; 449 lines: 70.09 Hz. */
    CHECK(c->dot_clock == 28322000.0, "clock %f", c->dot_clock);
}

static void
test_mode3_text(void)
{
    vgacore_t *c;
    uint32_t   fg;
    uint32_t   bg;
    int        x0;
    int        y0;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    set_dac(0x01, 0, 0, 42);
    set_dac(0x3e, 63, 63, 0);
    set_dac(0x00, 0, 0, 0);

    /* 'A', yellow on blue, at the top left; font row 0 = 80h, row 1 = FFh. */
    vgacore_write(0xb8000, 0x41, &sv);
    vgacore_write(0xb8001, 0x1e, &sv);
    sv.vram[((0x41 * 32 + 0) << 2) | 2] = 0x80;
    sv.vram[((0x41 * 32 + 1) << 2) | 2] = 0xff;

    CHECK(sv.vram[0] == 0x41 && sv.vram[1] == 0x1e, "odd/even put char %02x attr %02x in planes 0/1", sv.vram[0], sv.vram[1]);
    CHECK(vgacore_read(0xb8001, &sv) == 0x1e, "read back the attribute");

    run_frames(1);
    fg = makecol32(255, 255, 0);
    bg = makecol32(0, 0, 170);
    x0 = c->act_x;
    y0 = c->act_y;
    CHECK(px(x0, y0) == fg, "row 0 dot 0 %08x", px(x0, y0));
    CHECK(px(x0 + 1, y0) == bg, "row 0 dot 1 %08x", px(x0 + 1, y0));
    CHECK(px(x0 + 8, y0) == bg, "9th dot is background for 41h: %08x", px(x0 + 8, y0));
    CHECK(px(x0 + 7, y0 + 1) == fg && px(x0 + 8, y0 + 1) == bg, "row 1 full, 9th dot background");
    CHECK(px(x0 - 1, y0) == makecol32(0, 0, 0), "border left of the display: %08x", px(x0 - 1, y0));
    CHECK(px(x0, y0 - 1) == makecol32(0, 0, 0), "border above");
    CHECK(blits >= 1, "a frame was blitted");
}

static void
test_ninth_dot(void)
{
    vgacore_t *c;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    set_dac(0x3e, 63, 63, 0);
    vgacore_write(0xb8000, 0xc4, &sv);
    vgacore_write(0xb8001, 0x0e, &sv);
    sv.vram[((0xc4 * 32) << 2) | 2] = 0xff;
    run_frames(1);
    CHECK(px(c->act_x + 8, c->act_y) == makecol32(255, 255, 0), "C4h repeats the 8th dot with AR10 bit 2");
}

static void
test_cursor(void)
{
    vgacore_t *c;
    int        y;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    set_dac(0x07, 42, 42, 42);
    for (int i = 0; i < 4; i++)
        vgacore_write(0xb8001 + i * 2, 0x07, &sv);
    /* Cursor at the second cell, rows 13-14 (CR0A 0D, CR0B 0E). */
    out(0x3d4, 0x0f);
    out(0x3d5, 0x01);
    run_frames(1);
    y = c->act_y + 13;
    CHECK(px(c->act_x + 9, y) == makecol32(170, 170, 170), "cursor row 13 drawn in the foreground");
    CHECK(px(c->act_x + 9, y - 1) == makecol32(0, 0, 0), "row 12 not cursor");
    CHECK(px(c->act_x, y) == makecol32(0, 0, 0), "cell 0 has no cursor");
}

static void
test_write_modes(void)
{
    setup(0);
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);

    /* Write mode 0, set/reset on planes 0 and 2 with value 5, bit mask F0h. */
    out(0x3ce, 0x00);
    out(0x3cf, 0x05);
    out(0x3ce, 0x01);
    out(0x3cf, 0x05);
    out(0x3ce, 0x08);
    out(0x3cf, 0xf0);
    vgacore_read(0xa0000, &sv); /* latch zeros */
    vgacore_write(0xa0000, 0x3c, &sv);
    CHECK(sv.vram[0] == 0xf0, "plane 0 = set/reset through the mask: %02x", sv.vram[0]);
    CHECK(sv.vram[1] == 0x30, "plane 1 = data through the mask: %02x", sv.vram[1]);
    CHECK(sv.vram[2] == 0xf0, "plane 2 %02x", sv.vram[2]);
    CHECK(sv.vram[3] == 0x30, "plane 3 %02x", sv.vram[3]);

    /* Read mode 1: colour compare 5 on all planes. */
    out(0x3ce, 0x05);
    out(0x3cf, 0x08);
    out(0x3ce, 0x02);
    out(0x3cf, 0x05);
    out(0x3ce, 0x07);
    out(0x3cf, 0x0f);
    sv.vram[4] = 0xff;
    sv.vram[5] = 0x00;
    sv.vram[6] = 0x0f;
    sv.vram[7] = 0x00;
    CHECK(vgacore_read(0xa0001, &sv) == 0x0f, "colour compare: %02x", vgacore_read(0xa0001, &sv));

    /* Write mode 1 copies the latches. */
    out(0x3ce, 0x05);
    out(0x3cf, 0x01);
    vgacore_write(0xa0002, 0x00, &sv);
    CHECK(sv.vram[8] == 0xff && sv.vram[10] == 0x0f, "write mode 1: latches copied");

    /* Write mode 2: data bit n fills plane n, logic XOR with the latch. */
    out(0x3ce, 0x05);
    out(0x3cf, 0x02);
    out(0x3ce, 0x08);
    out(0x3cf, 0xff);
    out(0x3ce, 0x03);
    out(0x3cf, 0x18); /* XOR */
    vgacore_read(0xa0001, &sv);
    vgacore_write(0xa0001, 0x01, &sv);
    CHECK(sv.vram[4] == 0x00 && sv.vram[5] == 0x00 && sv.vram[6] == 0x0f, "write mode 2 XOR: %02x %02x %02x",
          sv.vram[4], sv.vram[5], sv.vram[6]);

    /* Write mode 3: set/reset colour, mask = rotated data AND bit mask. */
    out(0x3ce, 0x03);
    out(0x3cf, 0x00);
    out(0x3ce, 0x05);
    out(0x3cf, 0x03);
    out(0x3ce, 0x00);
    out(0x3cf, 0x0a);
    out(0x3ce, 0x08);
    out(0x3cf, 0x3c);
    vgacore_read(0xa0003, &sv);
    vgacore_write(0xa0003, 0x0f, &sv);
    CHECK(sv.vram[12] == 0x00 && sv.vram[13] == 0x0c && sv.vram[15] == 0x0c, "write mode 3: %02x %02x %02x %02x",
          sv.vram[12], sv.vram[13], sv.vram[14], sv.vram[15]);
}

static void
test_mode12_pixels(void)
{
    vgacore_t *c;

    setup(0);
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    c = CORE(&sv);
    CHECK(c->vtotal == 525 && c->vdispend == 480, "mode 12h total %d display %d", c->vtotal, c->vdispend);
    CHECK(c->act_w == 640 && c->act_h == 480, "mode 12h active %dx%d", c->act_w, c->act_h);
    set_dac(0x3f, 63, 63, 63);
    set_dac(0x01, 0, 0, 42);
    /* Pixel 0 colour 15 (all planes bit 7), pixel 1 colour 1. */
    sv.vram[0] = 0xc0;
    sv.vram[1] = 0x80;
    sv.vram[2] = 0x80;
    sv.vram[3] = 0x80;
    run_frames(1);
    CHECK(px(c->act_x, c->act_y) == makecol32(255, 255, 255), "pixel 0 white: %08x", px(c->act_x, c->act_y));
    CHECK(px(c->act_x + 1, c->act_y) == makecol32(0, 0, 170), "pixel 1 blue: %08x", px(c->act_x + 1, c->act_y));
}

static void
test_mode13(void)
{
    vgacore_t *c;

    setup(0);
    set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    c = CORE(&sv);
    CHECK(c->dot_div == 1, "full dot clock, pixels two dots wide");
    CHECK(c->act_w == 640 && c->act_h == 400, "mode 13h active %dx%d (pixels doubled)", c->act_w, c->act_h);
    set_dac(0x5a, 10, 20, 30);
    set_dac(0x07, 1, 2, 3);
    vgacore_write(0xa0000, 0x5a, &sv);
    vgacore_write(0xa0001, 0x07, &sv);
    CHECK(sv.vram[0] == 0x5a && sv.vram[1] == 0x07, "chain 4 puts bytes 0/1 in planes 0/1");
    vgacore_write(0xa0004, 0x11, &sv);
    CHECK(sv.vram[4 << 2] == 0x11, "byte 4 at plane 0 offset 4");
    /* Row 100 (byte 32000, past 16K): A15-A14 go to offset bits 1-0, where
       the doubleword CRTC puts MA13-MA12. */
    set_dac(0x22, 63, 0, 63);
    vgacore_write(0xa0000 + 32000, 0x22, &sv);
    CHECK(sv.vram[((32000 & 0xfffc) | ((32000 >> 14) & 3)) << 2] == 0x22, "chain 4 offset of byte 32000");
    run_frames(1);
    CHECK(px(c->act_x, c->act_y) == makecol32(six_to_8[10], six_to_8[20], six_to_8[30]), "pixel 0 = DAC 5Ah: %08x",
          px(c->act_x, c->act_y));
    CHECK(px(c->act_x + 1, c->act_y) == px(c->act_x, c->act_y), "pixel 0 is two dots wide");
    CHECK(px(c->act_x + 2, c->act_y) == makecol32(six_to_8[1], six_to_8[2], six_to_8[3]), "pixel 1 = DAC 07h");
    CHECK(px(c->act_x, c->act_y + 1) == px(c->act_x, c->act_y), "double scanned");
    CHECK(px(c->act_x, c->act_y + 200) == makecol32(255, 0, 255), "byte 32000 shows at row 100: %08x", px(c->act_x, c->act_y + 200));
}

/* IBM's own VGA (svga->ibm_vga), as measured on a PS/2 Model 30 286 (upstream
   86Box #10017): the 128 KB window in sixteen register settings, and the
   256-colour shift with AR10 bit 6 clear. Any other VGA keeps the core's rules. */
static void
test_ibm_vga(void)
{
    static const uint16_t words[2][4]       = { { 0x1211, 0x2221, 0x3231, 0x4241 }, { 0x5453, 0x6463, 0x7473, 0x8483 } };
    static const uint16_t expected[3][2][4] = {
        { { 0x3231, 0x4241, 0x3231, 0x4241 }, { 0x5453, 0x6463, 0x5453, 0x6463 } },
        { { 0x1211, 0x2221, 0x3231, 0x4241 }, { 0x5453, 0x6463, 0x7473, 0x8483 } },
        { { 0x1212, 0x2222, 0x3232, 0x4242 }, { 0x5454, 0x6464, 0x7474, 0x8484 } }
    };
    static const int     result[16] = { 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 2 };
    static const uint8_t input[8]   = { 0x11, 0x11, 0x22, 0x12, 0x34, 0x12, 0x12, 0x21 };
    static const uint8_t dots[16]   = { 0x01, 0x11, 0x11, 0x11, 0x12, 0x22, 0x21, 0x12,
                                        0x23, 0x34, 0x41, 0x12, 0x21, 0x12, 0x22, 0x21 };
    vgacore_t           *c;

    setup(0);
    sv.ibm_vga = 1;
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    out(0x3c4, 2);
    out(0x3c5, 3);
    for (int n = 0; n < 16; n++) {
        out(0x3c2, 0xc3 | ((n & 4) << 3));
        out(0x3c4, 4);
        out(0x3c5, ((n & 1) << 1) | ((n & 8) >> 1));
        out(0x3ce, 5);
        out(0x3cf, (n & 8) ? 0x00 : 0x10);
        out(0x3ce, 6);
        out(0x3cf, 1 | (n & 2));
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < 4; i++) {
                int page = pass ? (3 - i) : i;

                vgacore_writew(0xa0000 + page * 0x8000, words[pass][page], &sv);
            }
            for (int page = 0; page < 4; page++) {
                uint32_t addr = 0xa0000 + page * 0x8000;
                uint16_t want = expected[result[n]][pass][page];
                uint16_t got  = vgacore_readw(addr, &sv);

                CHECK(got == want, "case %d pass %d at %05x: %04x, not %04x", n, pass, addr, got, want);
                got = vgacore_read(addr, &sv) | (vgacore_read(addr + 1, &sv) << 8);
                CHECK(got == want, "case %d pass %d at %05x by bytes: %04x, not %04x", n, pass, addr, got, want);
            }
        }
        for (int i = 0; i < 4; i++)
            vgacore_write(0xa0000 + i * 0x4000, 0x91 + i, &sv);
        for (int i = 0; i < 4; i++)
            CHECK(vgacore_read(0xa0000 + i * 0x4000, &sv) == 0x91 + i, "case %d: 16 KB block %d", n, i);
    }

    for (int ibm = 1; ibm >= 0; ibm--) {
        setup(0);
        sv.ibm_vga = ibm;
        set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
        c = CORE(&sv);
        for (int i = 0; i < 256; i++)
            set_dac(i, i & 63, i >> 6, 0);
        for (int i = 0; i < 8; i++)
            vgacore_write(0xa0000 + i, input[i], &sv);
        in(0x3da);
        out(0x3c0, 0x30);
        out(0x3c0, 0x01);
        run_frames(2);
        CHECK(c->act_w == 640, "still 640 dots: %d", c->act_w);
        for (int i = 0; i < 16; i++) {
            int idx = ibm ? dots[i] : (dots[i] & 0x0f);

            CHECK(px(c->act_x + i, c->act_y) == makecol32(six_to_8[idx & 63], six_to_8[idx >> 6], 0), "ibm %d dot %d: %08x, not DAC %02x",
                  ibm, i, px(c->act_x + i, c->act_y), idx);
        }
    }
}

static void
test_line_compare(void)
{
    vgacore_t *c;

    setup(0);
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    c = CORE(&sv);
    set_dac(0x3f, 63, 63, 63);
    /* Start address 100 rows down; line compare at 199: line 200 shows address 0. */
    out(0x3d4, 0x0c);
    out(0x3d5, (4000 >> 8));
    out(0x3d4, 0x0d);
    out(0x3d5, 4000 & 0xff);
    out(0x3d4, 0x18);
    out(0x3d5, 199);
    out(0x3d4, 0x07);
    out(0x3d5, 0x2e); /* line compare bit 8 clear */
    out(0x3d4, 0x09);
    out(0x3d5, 0x00); /* and bit 9 */
    for (int p = 0; p < 4; p++)
        sv.vram[p] = 0x80; /* address 0, pixel 0 white */
    run_frames(2);
    CHECK(px(c->act_x, c->act_y + 200) == makecol32(255, 255, 255), "line after the compare starts at 0");
    CHECK(px(c->act_x, c->act_y + 199) != makecol32(255, 255, 255), "the compare line itself does not");
    CHECK(px(c->act_x, c->act_y) != makecol32(255, 255, 255), "the top starts at the start address");
}

static void
test_status_and_irq(void)
{
    vgacore_t *c;
    int        saw_retrace = 0;
    int        saw_display = 0;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    /* Enable the interrupt: CR11 bit 5 = 0, bit 4 = 1. */
    out(0x3d4, 0x11);
    out(0x3d5, 0x1e);
    run_frames(1);
    for (int i = 0; i < c->vtotal; i++) {
        uint8_t s;

        tsc = (uint64_t) ((c->line_start_full + c->char_ticks * 10) >> 32);
        s   = in(0x3da);
        if (s & 0x08)
            saw_retrace++;
        if (!(s & 0x01))
            saw_display++;
        run_lines(1);
    }
    CHECK(saw_display == 400, "display enable on 400 lines at character 10: %d", saw_display);
    CHECK(saw_retrace == 2, "vertical retrace for 2 lines (CR10 9Ch to CR11 0Eh): %d", saw_retrace);
    CHECK(in(0x3c2) & 0x80, "retrace interrupt pending in Input Status 0");
    CHECK(irq_raised, "IRQ 2 raised");
    out(0x3d4, 0x11);
    out(0x3d5, 0x0e); /* clear */
    CHECK(!(in(0x3c2) & 0x80) && !irq_raised, "cleared by CR11 bit 4 = 0");
}

/* The underline: only for the attributes x000x001, on CR14's row, over the whole
   cell, the ninth dot too, and not in the cursor's way. */
static void
test_underline(void)
{
    static const uint8_t at[] = { 0x01, 0x07, 0x09, 0x81, 0x11, 0x70 };
    vgacore_t           *c;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    set_dac(0x01, 0, 0, 42);
    set_dac(0x39, 21, 21, 63);
    set_dac(0x07, 42, 42, 42);
    in(0x3da);
    out(0x3c0, 0x30);
    out(0x3c0, 0x04); /* AR10: no blink, so 81h is 01h on grey */
    out(0x3d4, 0x14);
    out(0x3d5, 0x0d);
    for (int i = 0; i < 6; i++) {
        vgacore_write(0xb8000 + i * 2, 0x20, &sv);
        vgacore_write(0xb8001 + i * 2, at[i], &sv);
    }
    out(0x3d4, 0x0a);
    out(0x3d5, 0x20); /* no cursor */
    run_frames(2);
    for (int i = 0; i < 6; i++) {
        const int want = (at[i] & 0x77) == 0x01;
        int       n[3] = { 0, 0, 0 };

        for (int r = 0; r < 3; r++) {
            uint32_t bg = px(c->act_x + i * 9, c->act_y + 5);

            for (int x = 0; x < 9; x++)
                n[r] += px(c->act_x + i * 9 + x, c->act_y + 12 + r) != bg;
        }
        CHECK(!n[0] && (n[1] == (want ? 9 : 0)) && !n[2], "underline of attribute %02x: %d, %d, %d dots on rows 12-14", at[i], n[0], n[1], n[2]);
    }
    out(0x3d4, 0x14);
    out(0x3d5, 0x1f);
    run_frames(1);
    CHECK(px(c->act_x, c->act_y + 13) == px(c->act_x, c->act_y + 5), "row 1Fh of 16-row characters: no underline");
}

/* CR08: the preset row scan and the byte panning show from the next frame. */
#define PRS_LIT(x, y) (px(c->act_x + (x), c->act_y + (y)) != makecol32(0, 0, 0))

static void
test_preset_row_scan(void)
{
    vgacore_t *c;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    set_dac(0x07, 42, 42, 42);
    vgacore_write(0xb8000, 0x41, &sv);
    vgacore_write(0xb8001, 0x07, &sv);
    vgacore_write(0xb8002, 0x42, &sv);
    vgacore_write(0xb8003, 0x07, &sv);
    sv.vram[((0x41 * 32 + 5) << 2) | 2] = 0xff;
    sv.vram[((0x42 * 32 + 7) << 2) | 2] = 0xff;
    out(0x3d4, 0x0a);
    out(0x3d5, 0x20);
    run_frames(3);
    CHECK(PRS_LIT(0, 5) && !PRS_LIT(0, 3) && PRS_LIT(9, 7), "text as set");
    out(0x3d4, 0x08);
    out(0x3d5, 0x02);
    run_frames(2);
    CHECK(PRS_LIT(0, 3) && !PRS_LIT(0, 5), "preset row scan 2");
    out(0x3d5, 0x20);
    run_frames(2);
    CHECK(PRS_LIT(0, 7) && !PRS_LIT(0, 5), "byte panning 1");
}

/* The border colour other engines read from svga_t follows the DAC, its mask and its width. */
static void
test_overscan_colour(void)
{
    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    in(0x3da);
    out(0x3c0, 0x31);
    out(0x3c0, 0x13);
    set_dac(0x13, 63, 0, 0);
    set_dac(0x03, 0, 42, 42);
    CHECK(sv.overscan_color == makecol32(255, 0, 0), "border colour 13h: %08x", sv.overscan_color);
    out(0x3c6, 0x0f);
    CHECK(sv.overscan_color == makecol32(0, 170, 170), "masked to 03h: %08x", sv.overscan_color);
    set_dac(0x03, 0, 0, 63);
    CHECK(sv.overscan_color == makecol32(0, 0, 255), "a write to the masked entry: %08x", sv.overscan_color);
    out(0x3c6, 0xff);
    vgacore_set_ramdac_type(&sv, RAMDAC_8BIT);
    CHECK(sv.overscan_color == makecol32(63, 0, 0), "8-bit DAC: %08x", sv.overscan_color);
}

/* The retrace ends where CR11's four bits meet the line counter, also when the
   counter runs at half speed (CR17 bit 2). */
static void
test_retrace_end(void)
{
    for (int half = 0; half < 2; half++) {
        vgacore_t *c;
        int        lines = 0;

        setup(0);
        set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
        c = CORE(&sv);
        if (half) {
            out(0x3d4, 0x17);
            out(0x3d5, 0xa7);
        }
        run_frames(2);
        for (int i = 0; i < c->vtotal; i++) {
            tsc = (uint64_t) ((c->line_start_full + c->char_ticks * 10) >> 32);
            if (in(0x3da) & 0x08)
                lines++;
            run_lines(1);
        }
        CHECK(lines == (half ? 4 : 2), "CR17 bit 2 = %d: retrace of %d lines", half, lines);
    }
}

static void
test_catch_up(void)
{
    vgacore_t *c;
    int        y;

    setup(0);
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    c = CORE(&sv);
    set_dac(0x00, 0, 0, 0);
    for (int i = 0; i < 80 * 480; i++)
        sv.vram[i << 2] = 0xff; /* colour 1 everywhere */
    run_frames(1);
    /* Mid-line: change DAC 1 when the beam is at character 40 of line 100. */
    while (c->vc != 100)
        run_lines(1);
    set_dac(0x01, 0, 0, 42);
    tsc = (uint64_t) ((c->line_start_full + c->char_ticks * 40) >> 32);
    set_dac(0x01, 63, 0, 0);
    run_lines(1);
    y = c->act_y + 100;
    CHECK(px(c->act_x + 8 * 30, y) == makecol32(0, 0, 170), "left of the change: old colour %08x", px(c->act_x + 8 * 30, y));
    CHECK(px(c->act_x + 8 * 50, y) == makecol32(255, 0, 0), "right of the change: new colour %08x", px(c->act_x + 8 * 50, y));
}

static void
test_ega_mode10(void)
{
    vgacore_t *c;
    /* IBM EGA BIOS mode 10h (ECD, 128K+). */
    static const uint8_t crtc[25] = { 0x5b, 0x4f, 0x53, 0x37, 0x52, 0x00, 0x6c, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00,
                                       0x00, 0x00, 0x00, 0x5e, 0x2b, 0x5d, 0x28, 0x0f, 0x5f, 0x0a, 0xe3, 0xff };
    static const uint8_t seq[5]   = { 0x03, 0x01, 0x0f, 0x00, 0x06 };
    static const uint8_t gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff };
    static const uint8_t attr[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3a,
                                       0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x01, 0x00, 0x0f, 0x00, 0x00 };

    setup(VGACORE_EGA);
    c                  = CORE(&sv);
    c->ega_monitor     = VGACORE_MON_ECD;
    set_mode(0xa7, seq, crtc, attr, gc);
    CHECK(c->dot_clock == 16257000.0, "EGA 350-line clock");
    CHECK(c->htotal == 0x5b + 2, "EGA htotal %d", c->htotal);
    CHECK(c->vdispend == 350, "EGA display lines %d", c->vdispend);
    CHECK(c->act_w == 640 && c->act_h == 350, "EGA mode 10h active %dx%d", c->act_w, c->act_h);
    sv.vram[0] = sv.vram[1] = sv.vram[2] = sv.vram[3] = 0x80;
    run_frames(1);
    CHECK(px(c->act_x, c->act_y) == makecol32(255, 255, 255), "colour 15 -> AR0F 3Fh white: %08x", px(c->act_x, c->act_y));
    CHECK(in(0x3cf) == 0xff, "EGA registers are write-only");
}

/* The EGA's light pen: the character under it goes to CR10/11 when there is
   light there; 3DB clears the latch, 3DC sets it by hand. */
static double pen_fx;
static double pen_fy;
static int    pen_on;

static int
pen_test_pos(svga_t *svga, double *x, double *y)
{
    (void) svga;
    *x = pen_fx;
    *y = pen_fy;
    return pen_on;
}

static int
pen_test_lit(svga_t *svga, int x, int y)
{
    (void) svga;
    return (px(x, y) & 0xffffff) != 0;
}

static void
test_ega_lightpen(void)
{
    static const uint8_t crtc[25] = { 0x5b, 0x4f, 0x53, 0x37, 0x52, 0x00, 0x6c, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00,
                                       0x00, 0x00, 0x00, 0x5e, 0x2b, 0x5d, 0x28, 0x0f, 0x5f, 0x0a, 0xe3, 0xff };
    static const uint8_t seq[5]   = { 0x03, 0x01, 0x0f, 0x00, 0x06 };
    static const uint8_t gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff };
    static const uint8_t attr[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3a,
                                       0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x01, 0x00, 0x0f, 0x00, 0x00 };
    const uint32_t       cell     = 100 * 80 + 10; /* line 100, dots 80-87 */
    int                  over     = enable_overscan;
    vgacore_t           *c;

    for (enable_overscan = 0; enable_overscan < 2; enable_overscan++) {
        setup(VGACORE_EGA);
        c              = CORE(&sv);
        c->ega_monitor = VGACORE_MON_ECD;
        c->pen_pos     = pen_test_pos;
        c->pen_lit     = pen_test_lit;
        set_mode(0xa7, seq, crtc, attr, gc);
        if (enable_overscan) {
            pen_fx = (c->act_x + 83.5) / (c->out_w - 1);
            pen_fy = (c->act_y + 100.5) / (c->out_h - 1);
        } else {
            pen_fx = 83.5 / (c->act_w - 1);
            pen_fy = 100.5 / (c->act_h - 1);
        }
        pen_on = 1;
        run_frames(2);
        CHECK(!(in(0x3da) & 0x02), "no light under the pen: not triggered");
        memset(&sv.vram[cell << 2], 0xff, 4);
        pen_on = 0;
        run_frames(2);
        CHECK(!(in(0x3da) & 0x02), "the pen is off the screen: not triggered");
        pen_on = 1;
        vgacore_invalidate(&sv);
        run_frames(2);
        CHECK(in(0x3da) & 0x02, "light under the pen: triggered");
        out(0x3d4, 0x10);
        CHECK(in(0x3d5) == (cell >> 8), "CR10 %02x", in(0x3d5));
        out(0x3d4, 0x11);
        CHECK(in(0x3d5) == (cell & 0xff), "CR11 %02x", in(0x3d5));
        out(0x3db, 0);
        CHECK(!(in(0x3da) & 0x02), "3DB clears the latch");
        run_frames(1); /* nothing drawn anew: the picture is still there */
        CHECK(in(0x3da) & 0x02, "triggered again in the next frame, its lines skipped as unchanged");
        pen_on = 0;
        (void) in(0x3db);
        CHECK(!(in(0x3da) & 0x02), "a read of 3DB clears it too");
        run_lines(20);
        out(0x3dc, 0);
        CHECK(in(0x3da) & 0x02, "3DC sets the latch");
        CHECK((c->lightpen >= c->ma_line) && (c->lightpen <= (c->ma_line + 80)), "3DC: the beam's address %04x", c->lightpen);
        out(0x3bb, 0);
        CHECK(in(0x3da) & 0x02, "3BB is not decoded in the colour map");
    }
    enable_overscan = over;
    /* A VGA has no light pen. */
    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    out(0x3dc, 0);
    CHECK(!CORE(&sv)->lightpen_latched, "VGA: 3DC does nothing");
}

/* Mode 10h as the IBM EGA BIOS sets it with 64 KB ([E 63/146] column 10):
   odd/even graphics (SR04 00h, GR06 07h) with shift load (SR01 bit 2), so
   bytes 2n and 2n+1 sit in planes 0/2 and 1/3 at offset 2n and show as 16
   pixels, the even byte first. */
static void
test_ega_mode10_64k(void)
{
    vgacore_t *c;
    static const uint8_t crtc[25] = { 0x5b, 0x4f, 0x53, 0x17, 0x50, 0xba, 0x6c, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00,
                                       0x00, 0x00, 0x00, 0x5e, 0x2b, 0x5d, 0x14, 0x0f, 0x5f, 0x0a, 0x8b, 0xff };
    static const uint8_t seq[5]   = { 0x03, 0x05, 0x0f, 0x00, 0x00 };
    static const uint8_t gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x07, 0x0f, 0xff };
    static const uint8_t attr[21] = { 0x00, 0x01, 0x00, 0x00, 0x04, 0x07, 0x00, 0x00, 0x00, 0x01, 0x00,
                                       0x00, 0x04, 0x07, 0x00, 0x00, 0x0b, 0x00, 0x05, 0x00, 0x00 };

    setup(VGACORE_EGA);
    c              = CORE(&sv);
    c->ega_monitor = VGACORE_MON_ECD;
    set_mode(0xa7, seq, crtc, attr, gc);
    vgacore_write(0xa0000, 0x00, &sv);
    vgacore_write(0xa0001, 0xff, &sv);
    vgacore_write(0xa0002, 0xff, &sv);
    vgacore_write(0xa0003, 0x00, &sv);
    CHECK(sv.vram[(0 << 2) | 1] == 0xff && sv.vram[(0 << 2) | 3] == 0xff && sv.vram[(0 << 2) | 0] == 0x00,
          "odd byte in planes 1/3 at offset 0");
    CHECK(sv.vram[(2 << 2) | 0] == 0xff && sv.vram[(2 << 2) | 2] == 0xff, "byte 2 in planes 0/2 at offset 2");
    run_frames(1);
    CHECK(px(c->act_x + 3, c->act_y) == makecol32(0, 0, 0), "pixel 3 (byte 0) black: %08x", px(c->act_x + 3, c->act_y));
    CHECK(px(c->act_x + 11, c->act_y) == makecol32(170, 170, 170), "pixel 11 (byte 1) colour 5: %08x", px(c->act_x + 11, c->act_y));
    CHECK(px(c->act_x + 19, c->act_y) == makecol32(170, 170, 170), "pixel 19 (byte 2) colour 5: %08x", px(c->act_x + 19, c->act_y));
    CHECK(px(c->act_x + 27, c->act_y) == makecol32(0, 0, 0), "pixel 27 (byte 3) black: %08x", px(c->act_x + 27, c->act_y));
}

/* Poll Input Status 1 as a CPU does, about once a character clock, and
   count the lines of active display between two vertical retraces (bit 0
   rising, bit 3 the retrace), as the IBM EGA BIOS's display test does at
   C000:0377-03D9. The line events come from a clock of their own, as the
   machine's timer gives them, the first one at the current line's start:
   an early event, as the timer gives after a reset. */
static int diag_seen;

static int
count_status_lines(void)
{
    vgacore_t *c     = CORE(&sv);
    int        phase = 0, lines = 0, prev = 1;
    uint128_t  ev    = c->line_start_full;
    uint64_t   step;

    step = (c->char_ticks >> 32) ? (c->char_ticks >> 32) : 1;
    tsc  = (uint64_t) (ev >> 32);
    for (int i = 0; (i < 4000000) && (phase < 3); i++) {
        uint8_t st;

        while (((uint128_t) tsc << 32) >= ev) {
            timer_cb_active = 1;
            timer_cb_ts     = ev;
            vgacore_poll(&sv);
            timer_cb_active = 0;
            ev += line_time(c);
        }
        st = in(0x3da);
        diag_seen |= st & 0x30;
        if ((phase == 0) && (st & 0x08))
            phase = 1; /* in retrace */
        else if ((phase == 1) && !(st & 0x08)) {
            phase = 2; /* retrace over: count */
            prev  = st & 1;
        } else if (phase == 2) {
            if (st & 0x08)
                phase = 3;
            else if ((st & 1) && !prev)
                lines++;
            prev = st & 1;
        }
        tsc += step;
    }
    return lines;
}

/* The IBM EGA BIOS's display test expects the mode's 350 lines; when it
   fails, the BIOS skips its memory test and reports 64 KB however much is
   fitted. */
static void
test_ega_status_lines(void)
{
    static const uint8_t crtc10[25] = { 0x5b, 0x4f, 0x53, 0x17, 0x50, 0xba, 0x6c, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00,
                                         0x00, 0x00, 0x00, 0x5e, 0x2b, 0x5d, 0x14, 0x0f, 0x5f, 0x0a, 0x8b, 0xff };
    static const uint8_t seq10[5]   = { 0x03, 0x05, 0x0f, 0x00, 0x00 };
    static const uint8_t gc10[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x07, 0x0f, 0xff };
    static const uint8_t attr10[21] = { 0x00, 0x01, 0x00, 0x00, 0x04, 0x07, 0x00, 0x00, 0x00, 0x01, 0x00,
                                         0x00, 0x04, 0x07, 0x00, 0x00, 0x0b, 0x00, 0x05, 0x00, 0x00 };
    /* Mode 1 on the Enhanced Color Display (column 1* of the BIOS table):
       40-column text, 350 lines, display enable skew 1. */
    static const uint8_t crtc1[25] = { 0x2d, 0x27, 0x2b, 0x2d, 0x28, 0x6d, 0x6c, 0x1f, 0x00, 0x0d, 0x0b, 0x0c, 0x00,
                                        0x00, 0x00, 0x00, 0x5e, 0x2b, 0x5d, 0x14, 0x0f, 0x5e, 0x0a, 0xa3, 0xff };
    static const uint8_t seq1[5]   = { 0x03, 0x0b, 0x03, 0x00, 0x03 };
    static const uint8_t gc1[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0e, 0x00, 0xff };
    static const uint8_t attr1[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3a,
                                        0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x08, 0x00, 0x0f, 0x00, 0x00 };
    double  keep_clock = cpuclock;
    int     lines;

    setup(VGACORE_EGA);
    CORE(&sv)->ega_monitor = VGACORE_MON_ECD;
    set_mode(0xa7, seq10, crtc10, attr10, gc10);
    lines = count_status_lines();
    CHECK(lines == 350, "mode 10: lines between retraces %d", lines);

    /* As the BIOS's POST runs it: mode 1, on an 8 MHz AT. */
    cpuclock = 8000000.0;
    setup(VGACORE_EGA);
    CORE(&sv)->ega_monitor = VGACORE_MON_ECD;
    set_mode(0xa7, seq1, crtc1, attr1, gc1);
    /* A row of full blocks in colour 15, palette 15 = 3Fh: the BIOS's
       next test (C000:03F6-0446) wants Input Status 1 bits 4-5 to follow
       the colour outputs AR12 bits 4-5 select. */
    for (int i = 0; i < 14; i++)
        sv.vram[((0xdb * 32 + i) << 2) | 2] = 0xff;
    for (int i = 0; i < 40; i++) {
        vgacore_write(0xb8000 + i * 2, 0xdb, &sv);
        vgacore_write(0xb8001 + i * 2, 0x0f, &sv);
    }
    in(0x3da);
    out(0x3c0, 0x0f);
    out(0x3c0, 0x3f);
    out(0x3c0, 0x32);
    out(0x3c0, 0x0f);
    diag_seen = 0;
    lines = count_status_lines();
    CHECK(lines == 350, "mode 1: lines between retraces %d", lines);
    CHECK(diag_seen == 0x30, "mode 1: Input Status 1 bits 4-5 seen %02x", diag_seen);
    cpuclock = keep_clock;
}

/* IBM's EGA BIOS writes attribute data at 3C1 (index at 3C0, data at 3C1)
   in its POST tests: the EGA takes it, and the flip-flop toggles. */
static void
test_ega_attr_3c1(void)
{
    setup(VGACORE_EGA);
    in(0x3da);
    out(0x3c0, 0x32); /* palette address source + index 12h */
    vgacore_out(0x3c1, 0x2f, &sv);
    CHECK(sv.attrregs[0x12] == 0x2f, "AR12 written through 3C1: %02x", sv.attrregs[0x12]);
    CHECK(!sv.attrff, "flip-flop back on the address after the 3C1 write");
}

/* The VGA's attribute registers end at AR14. Driver software tells a Tseng
   from other cards by whether AR16 keeps what is written, so only a card that
   says it has more (FLAG_EXT_AR) stores them. */
static void
test_attr_past_14(void)
{
    for (int ext = 0; ext < 2; ext++) {
        setup(0);
        if (ext)
            sv.adv_flags |= FLAG_EXT_AR;
        for (int i = 0x15; i < 0x20; i++) {
            in(0x3da);
            out(0x3c0, 0x20 | i);
            out(0x3c0, 0x5a);
            CHECK(!sv.attrff, "AR%02x: flip-flop back on the address after the write", i);
            CHECK(in(0x3c1) == (ext ? 0x5a : 0x00), "AR%02x reads %02x, extended registers %d", i, in(0x3c1), ext);
        }
        in(0x3da);
        out(0x3c0, 0x34);
        out(0x3c0, 0x05);
        CHECK(in(0x3c1) == 0x05, "AR14 is there, extended registers %d", ext);
        sv.adv_flags &= ~FLAG_EXT_AR;
    }
}

/* An EGA with 64 KB (16 KB a plane): offsets past it are the absent
   expansion card's -- writes lost, reads float -- as IBM's BIOS sizing
   (C000:068F) needs; within it the memory is unchanged. */
static void
test_ega_absent_memory(void)
{
    static const uint8_t crtc[25] = { 0x37, 0x27, 0x2d, 0x37, 0x31, 0x15, 0x04, 0x11, 0x00, 0x07, 0x06, 0x07, 0x00,
                                       0x00, 0x00, 0x00, 0xe1, 0x24, 0xc7, 0x14, 0x08, 0xe0, 0xf0, 0xa3, 0xff };
    static const uint8_t seq[5]   = { 0x03, 0x01, 0x01, 0x00, 0x06 }; /* plane 0, sequential, >64K bit as mode E */
    static const uint8_t gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff };
    static const uint8_t attr[21] = { 0 };

    setup(VGACORE_EGA);
    free(sv.vram);
    sv.vram_max = 64 << 10;
    sv.vram     = calloc(sv.vram_max + 4096, 1);
    set_mode(0x23, seq, crtc, attr, gc);
    vgacore_write(0xa0000, 0x5a, &sv);
    vgacore_write(0xa4000, 0xaa, &sv);
    CHECK(vgacore_read(0xa0000, &sv) == 0x5a, "offset 0 kept: %02x", vgacore_read(0xa0000, &sv));
    CHECK(vgacore_read(0xa4000, &sv) == 0xff, "offset 4000h floats: %02x", vgacore_read(0xa4000, &sv));
    CHECK(vgacore_read(0xa3fff, &sv) == 0x00, "offset 3FFFh is memory");
}

/* ---- unchanged-line skip ----------------------------------------------
   A line that shows what it showed last frame is not drawn again. The same
   random session (CPU writes, palette, start address, attribute and write
   mode changes, status reads, at random points of random lines) run with
   and without the skip must leave the same screen after every frame. */

static uint64_t skip_rs;

static uint32_t
skip_rnd(void)
{
    skip_rs ^= skip_rs << 13;
    skip_rs ^= skip_rs >> 7;
    skip_rs ^= skip_rs << 17;
    return (uint32_t) (skip_rs >> 11);
}

static void
skip_event(void)
{
    vgacore_t *c    = CORE(&sv);
    uint32_t   r    = skip_rnd() % 100;
    uint32_t   base = ((sv.gdcreg[6] & 0x0c) == 0x0c) ? 0xb8000 : (((sv.gdcreg[6] & 0x0c) == 0x08) ? 0xb0000 : 0xa0000);

    tsc = (uint64_t) ((c->line_start_full + (uint128_t) (skip_rnd() % (uint32_t) line_time(c))) >> 32);
    if (r < 60) {
        int      n = 1 + skip_rnd() % 40;
        uint32_t a = base + (skip_rnd() & 0x7fff);
        for (int i = 0; i < n; i++)
            vgacore_write(a + i, skip_rnd(), &sv);
    } else if (r < 70)
        in(0x3da);
    else if (r < 75)
        set_dac(skip_rnd() & 0xff, skip_rnd() & 63, skip_rnd() & 63, skip_rnd() & 63);
    else if (r < 80) {
        out(0x3d4, 0x0c + (skip_rnd() & 3));
        out(0x3d5, skip_rnd() & 0x0f);
    } else if (r < 85) {
        in(0x3da);
        out(0x3c0, 0x20 | (skip_rnd() % 0x14));
        out(0x3c0, skip_rnd() & 0x3f);
    } else if (r < 88) {
        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, skip_rnd() & 7);
    } else if (r < 92) {
        out(0x3ce, 5);
        out(0x3cf, sv.gdcreg[5] ^ (skip_rnd() & 3));
    } else if (r < 95) {
        out(0x3c4, 2);
        out(0x3c5, skip_rnd() & 15);
    } else
        vgacore_read(base + (skip_rnd() & 0x7fff), &sv);
}

static void
skip_session(uint64_t seed, int no_skip, int mode, int ega, uint64_t *hashes, int frames, long *skipped)
{
    skip_rs = seed;
    setup(ega ? VGACORE_EGA : 0);
    core_priv(CORE(&sv))->no_skip = no_skip;
    if (mode == 0)
        set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    else if (mode == 1)
        set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    else
        set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    for (uint32_t i = 0; i < sv.vram_max; i++)
        sv.vram[i] = skip_rnd();
    vgacore_invalidate(&sv); /* memory written behind the core's back */
    for (int i = 0; i < 256; i++)
        set_dac(i, skip_rnd() & 63, skip_rnd() & 63, skip_rnd() & 63);
    run_frames(1);
    for (int f = 0; f < frames; f++) {
        vgacore_t *c     = CORE(&sv);
        int        quiet = (skip_rnd() % 3) == 0;
        uint64_t   h     = 1469598103934665603ULL;

        for (int l = 0; l < c->vtotal; l++) {
            if (!quiet && ((skip_rnd() % 64) == 0))
                skip_event();
            *skipped += core_priv(c)->line_skip;
            run_lines(1);
        }
        for (int i = 0; i < 2048 * 1024; i++)
            h = (h ^ pix[i]) * 1099511628211ULL;
        hashes[f] = h;
    }
}

static uint32_t dac_px(int i);
static vgacore_t *ext_setup(int what, uint32_t flags, int mode13);

static void
test_line_skip(void)
{
    uint64_t a[20];
    uint64_t b[20];
    long     skipped = 0;
    long     dummy   = 0;

    for (int t = 0; t < 10; t++) {
        int mode = t % 3;
        int ega  = (t % 5) == 1;
        int same = 1;

        if (ega && (mode == 2))
            mode = 1;
        skip_session(0x5eed0000ULL + t, 0, mode, ega, a, 20, &skipped);
        skip_session(0x5eed0000ULL + t, 1, mode, ega, b, 20, &dummy);
        for (int f = 0; f < 20; f++)
            same &= (a[f] == b[f]);
        CHECK(same, "session %d (mode %d, %s): the screen with the line skip is the screen without it", t, mode, ega ? "EGA" : "VGA");
    }
    CHECK(skipped > 0, "some lines were skipped (%ld)", skipped);

    /* A still screen: after one frame every line is skipped. */
    setup(0);
    set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    run_frames(2);
    {
        vgacore_t *c = CORE(&sv);
        int        n = 0;

        buffer_waits = 0;
        for (int l = 0; l < c->vtotal; l++) {
            n += core_priv(c)->line_skip;
            run_lines(1);
        }
        CHECK(n == c->vis_lines, "still mode 13h: %d of %d visible lines skipped", n, c->vis_lines);
        CHECK(buffer_waits == 0, "a still frame waits for no screen buffer (%d)", buffer_waits);
        /* A write into line 100's memory: that line alone is drawn again (and its block's neighbours). */
        vgacore_write(0xa0000 + 100 * 320 + 5, 0x42, &sv);
        n = 0;
        while (c->vc != 0)
            run_lines(1);
        buffer_waits = 0;
        for (int l = 0; l < c->vtotal; l++) {
            n += core_priv(c)->line_skip;
            run_lines(1);
        }
        CHECK((n < c->vis_lines) && (n > c->vis_lines - 16), "after one write: %d of %d lines skipped", n, c->vis_lines);
        CHECK(buffer_waits == 1, "a frame with a line to draw waits once (%d)", buffer_waits);
    }

    /* The text cursor's blink draws no graphics line again; graphics that
       blink (AR10 bit 3) and text are drawn again at their change of phase. */
    for (int t = 0; t < 3; t++) {
        vgacore_t *c;
        int        drawn = 0;
        uint32_t   on;

        setup(0);
        if (t == 2)
            set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
        else
            set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
        c = CORE(&sv);
        if (t == 1) {
            in(0x3da);
            out(0x3c0, 0x30);
            out(0x3c0, 0x09);
            for (int i = 3; i < 640 * 4; i += 4)
                sv.vram[i] = 0xff;
            for (int i = 0; i < 64; i++)
                sv.pallook[i] = dac_px(i);
            vgacore_invalidate(&sv);
        }
        c->frame = 0;
        run_frames(2);
        on = px(c->act_x, c->act_y);
        for (int l = 0; l < 30 * c->vtotal; l++) {
            drawn += (c->line_y >= 0) && !core_priv(c)->line_skip;
            run_lines(1);
        }
        if (t == 0)
            CHECK(!drawn, "graphics: %d lines drawn again as the cursor blinks", drawn);
        else if (t == 1)
            CHECK(drawn >= c->vis_lines, "blinking graphics: %d lines drawn again as it blinks", drawn);
        else
            CHECK((drawn >= 3 * 16) && (drawn <= 4 * 16), "text: %d lines drawn again as the cursor blinks: its row's, at each change", drawn);
        if (t == 1) {
            while (!c->attr_blink_on || (c->frame & 0x0f) != 2)
                run_lines(1);
            run_frames(1);
            on = px(c->act_x, c->act_y);
            while (c->attr_blink_on || (c->frame & 0x0f) != 2)
                run_lines(1);
            run_frames(1);
            CHECK(on != px(c->act_x, c->act_y) && on == dac_px(sv.attrregs[8]) && px(c->act_x, c->act_y) == dac_px(sv.attrregs[0]), "blinking graphics: colour 8 turns to 0 (%08x, %08x; %08x %08x)", on, px(c->act_x, c->act_y), dac_px(sv.attrregs[8]), dac_px(sv.attrregs[0]));
        }
    }
}

/* Graphics that blink (AR10 bit 3): what the attribute controller makes of a
   4-bit value. Bit 3 blinks where plane 3 is set or left out by AR12, and is 1
   where it is clear. */
static uint8_t
blink_ar(int v, int on)
{
    const int planes = sv.attrregs[0x12] & 0x0f;
    int       idx    = v & planes & 7;

    if (on || ((planes & 8) && !(v & 8)))
        idx |= 8;
    return sv.attrregs[idx] & 0x3f;
}

/* A picture drawn in the given blink phase, by nothing but the frame counter. */
static void
blink_frame(int on)
{
    CORE(&sv)->frame = on ? 0x02 : 0x12;
    run_frames(2);
}

static void
test_graphics_blink(void)
{
    static const uint8_t bytes[2][4] = { { 0x55, 0x33, 0x0f, 0x00 }, { 0x55, 0x33, 0x0f, 0xff } }; /* planar: the 16 values */
    /* The BIOS's mode Fh: black, video, blinking video and intensified video in planes 0 and 2. */
    static const uint8_t modef_attr[21] = { 0x00, 0x08, 0x00, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x08, 0x00,
                                             0x00, 0x00, 0x18, 0x00, 0x00, 0x0b, 0x00, 0x05, 0x00, 0x00 };
    /* The EGA's mode 10h on the Enhanced Color Display; its mode Fh differs in the attributes. */
    static const uint8_t ega_crtc[25] = { 0x5b, 0x4f, 0x53, 0x37, 0x52, 0x00, 0x6c, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00,
                                           0x00, 0x00, 0x00, 0x5e, 0x2b, 0x5d, 0x28, 0x0f, 0x5f, 0x0a, 0xe3, 0xff };
    static const char *const names[4] = { "planar", "interleaved", "256 colours", "planar, dots doubled" };

    /* The EGA, then the VGA; each kind of shift register, short cuts and not. */
    for (int t = 0; t < 14; t++) {
        const int  ega  = t < 6;
        const int  kind = ega ? ((t >> 1) == 2 ? 3 : (t >> 1)) : ((t - 6) >> 1);
        vgacore_t *c;
        int        bad = 0;

        setup(ega ? VGACORE_EGA : 0);
        c              = CORE(&sv);
        c->ega_monitor = VGACORE_MON_ECD;
        if (ega)
            set_mode(0xa7, mode12_seq, ega_crtc, mode12_attr, mode12_gc);
        else if (kind == 2)
            set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
        else
            set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
        c->keep_idx = t & 1;
        if (kind == 1) {
            out(0x3ce, 5);
            out(0x3cf, 0x20);
        } else if (kind == 3) {
            out(0x3c4, 1);
            out(0x3c5, 0x09);
        }
        if (!ega) {
            for (int i = 0; i < 256; i++)
                set_dac(i, i & 0x3f, i >> 6, 0);
        }
        for (uint32_t i = 0; i < 80 * 16; i++)
            sv.vram[i] = (i < 8) ? bytes[i >> 2][i & 3] : ((kind == 2) ? (i * 0x1d) : (i * 0x35));
        for (int planes = 0; planes < 16; planes++) {
            in(0x3da);
            for (int i = 0; i < 16; i++) {
                out(0x3c0, i);
                out(0x3c0, 0x20 | i);
            }
            out(0x3c0, 0x12);
            out(0x3c0, planes);
            out(0x3c0, 0x30);
            out(0x3c0, (kind == 2) ? 0x49 : 0x09);
            for (int f = 0; f < 3; f++) { /* on, off, on: the registers stay as they are */
                const int on = !(f & 1);

                blink_frame(on);
                for (int x = 0; (x < 128) && !bad; x++) {
                    const int      px1 = (kind == 3) ? (x >> 1) : x;
                    const uint8_t *m   = &sv.vram[(px1 >> 3) << 2];
                    int            idx;

                    if (kind == 2) {
                        const uint8_t b = sv.vram[((x >> 3) << 4) + ((x >> 1) & 3)]; /* every fourth address */

                        idx = ((blink_ar(b >> 4, on) & 0x0f) << 4) | (blink_ar(b & 0x0f, on) & 0x0f);
                    } else if (kind == 1) {
                        const int o = (px1 >> 2) & 1;
                        const int s = 6 - ((px1 & 3) << 1);

                        idx = blink_ar(((m[o] >> s) & 3) | (((m[o + 2] >> s) & 3) << 2), on);
                    } else {
                        int v = 0;

                        for (int p = 0; p < 4; p++)
                            v |= ((m[p] >> (7 - (px1 & 7))) & 1) << p;
                        idx = blink_ar(v, on);
                    }
                    if (px(c->act_x + x, c->act_y) != vgacore_idx_rgb(&sv, idx)) {
                        printf("%s, dot %d is %08x, not %08x\n", names[kind], x, px(c->act_x + x, c->act_y), vgacore_idx_rgb(&sv, idx));
                        bad = 1;
                    }
                }
                CHECK(!bad, "%s %s blinks, planes %X, phase %d, short cuts %d", ega ? "EGA" : "VGA", names[kind], planes, on, !(t & 1));
            }
        }
    }

    /* Mode Fh's four colours: only the third blinks. */
    for (int ega = 0; ega < 2; ega++) {
        static const uint8_t vals[4]    = { 0, 1, 4, 5 };
        static const uint8_t want[2][4] = { { 0x00, 0x08, 0x18, 0x18 }, { 0x00, 0x08, 0x00, 0x18 } };
        vgacore_t           *c;

        setup(ega ? VGACORE_EGA : 0);
        c              = CORE(&sv);
        c->ega_monitor = VGACORE_MON_ECD;
        set_mode(ega ? 0xa7 : 0xe3, mode12_seq, ega ? ega_crtc : mode12_crtc, modef_attr, mode12_gc);
        for (int i = 0; !ega && (i < 256); i++)
            set_dac(i, i & 0x3f, i >> 6, 0);
        memcpy(sv.vram, bytes[0], 4);
        for (int f = 0; f < 4; f++) {
            blink_frame(!(f & 1));
            for (int i = 0; i < 4; i++)
                CHECK(px(c->act_x + vals[i], c->act_y) == vgacore_idx_rgb(&sv, want[!(f & 1)][i]), "%s mode Fh, colour %d, phase %d: %08x",
                      ega ? "EGA" : "VGA", vals[i], !(f & 1), px(c->act_x + vals[i], c->act_y));
        }
    }

    /* Pixels of two bits have no bit 3, and high colour is no colour of the palette's: the same
       picture with AR10 bit 3 as without. */
    for (int k = 0; k < 2; k++) {
        vgacore_t *c = ext_setup(k ? 14 : 5, 0, k);
        uint32_t   want[64];
        int        same = 1;
        int        seen = 0;

        for (int i = 0; i < 80 * 16; i++)
            sv.vram[i] = i * 0x35;
        for (int i = 0; k && (i < 65536); i++)
            hi_16[i] = makecol32(i >> 8, i & 0xff, 0);
        in(0x3da);
        for (int i = 0; i < 16; i++) {
            out(0x3c0, i);
            out(0x3c0, i);
        }
        out(0x3c0, 0x20);
        vgacore_invalidate(&sv);
        run_frames(2);
        for (int x = 0; x < 64; x++) {
            want[x] = px(c->act_x + x, c->act_y);
            seen += (want[x] != want[0]);
        }
        in(0x3da);
        out(0x3c0, 0x30);
        out(0x3c0, k ? 0x49 : 0x09);
        for (int f = 0; f < 2; f++) {
            blink_frame(!f);
            for (int x = 0; x < 64; x++)
                same &= (want[x] == px(c->act_x + x, c->act_y));
        }
        CHECK(seen && same, "%s with AR10 bit 3: the same picture in both phases", k ? "high colour" : "4 colours");
    }
}

/* ---- card hooks: the index line with its output hook (P70 plasma), the line
   render hook (JEGA) -------------------------------------------------- */

static int      hook_lines;
static int      hook_first_idx;
static uint32_t hook_marker = 0x00123456;

static void
hook_line(svga_t *svga, int y, int rows, int w)
{
    vgacore_t *c = CORE(svga);

    (void) w;
    hook_lines += rows;
    if (y == c->act_y) {
        hook_first_idx = c->line_idx[c->act_x];
        pix[y * 2048 + c->act_x] = hook_marker; /* after the core's copy: it stays */
    }
}

static void
render_line(svga_t *svga)
{
    vgacore_t *c = CORE(svga);
    uint32_t  *o;

    if (!c->line_active)
        return;
    o = vgacore_char_cell(svga, 0);
    if (o)
        o[0] = hook_marker;
    hook_lines++;
}

static void
test_card_hooks(void)
{
    vgacore_t *c;
    int        n;

    setup(0);
    set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    c = CORE(&sv);
    c->keep_idx  = 1;
    c->line_hook = hook_line;
    vgacore_write(0xa0000, 0x42, &sv);
    run_frames(1);
    hook_lines = 0;
    hook_first_idx = -1;
    vgacore_invalidate(&sv);
    run_lines(c->vtotal); /* one whole frame: run_frames() left the beam at line 0 */
    CHECK(hook_lines == c->vis_lines, "line hook: %d rows for %d visible lines", hook_lines, c->vis_lines);
    CHECK(hook_first_idx == 0x42, "line_idx holds the DAC index of the first pixel: %02x", hook_first_idx);
    CHECK(px(c->act_x, c->act_y) == hook_marker, "the hook's row is what goes out: %08x", px(c->act_x, c->act_y));
    CHECK(c->line_idx[0] == (sv.attrregs[0x11] & sv.dac_mask), "border dots carry the overscan index: %03x", c->line_idx[0]);
    /* Screen off: the index says so. */
    out(0x3c4, 1);
    out(0x3c5, mode13_seq[1] | 0x20);
    run_frames(1);
    hook_first_idx = -1;
    vgacore_invalidate(&sv);
    run_frames(1);
    CHECK(hook_first_idx == VGACORE_IDX_BLACK, "screen off: index %03x", hook_first_idx);
    c->line_hook = NULL;
    c->keep_idx  = 0;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    c->line_render = render_line;
    run_frames(1);
    hook_lines = 0;
    n          = 0;
    for (int l = 0; l < c->vtotal; l++) {
        n += core_priv(c)->line_skip;
        run_lines(1);
    }
    CHECK(n == 0, "no line skipped while a card renders: %d", n);
    CHECK(hook_lines == c->act_h, "render hook on every active line: %d of %d", hook_lines, c->act_h);
    CHECK(px(c->act_x, c->act_y) == hook_marker, "the render hook's dots go out: %08x", px(c->act_x, c->act_y));
    CHECK(vgacore_char_addr(&sv, 1) == 2, "word mode: character 1 at plane offset %u", vgacore_char_addr(&sv, 1));
    CHECK(vgacore_char_ma(&sv, 1) == c->ma_line + 1, "address counter of character 1");
    CHECK(vgacore_char_cell(&sv, c->hdispend) == NULL, "no cell past the display");
    c->line_render = NULL;
}

static double bad_hz;
static double
bad_clock(svga_t *svga, int sel)
{
    (void) svga;
    (void) sel;
    return bad_hz;
}

/* A clock generator that answers infinity or NaN (a PLL with a divider of 0,
   the 9FX 771's RGB528 at power-on): the core keeps its last clock, so lines
   keep their length and the emulation does not crawl. */
static void
test_bad_clock(void)
{
    vgacore_t *c;
    uint64_t   ticks;
    double     dot;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c     = CORE(&sv);
    ticks = c->char_ticks;
    dot   = c->dot_clock;
    c->clock_hz = bad_clock;
    bad_hz = INFINITY;
    vgacore_recalctimings(&sv);
    CHECK(c->dot_clock == dot, "an infinite clock keeps the last: %f Hz (was %f)", c->dot_clock, dot);
    CHECK(c->char_ticks == ticks, "and the character time: %llu (was %llu)", (unsigned long long) c->char_ticks, (unsigned long long) ticks);
    bad_hz = NAN;
    vgacore_recalctimings(&sv);
    CHECK(c->dot_clock == dot, "a NaN clock keeps the last: %f Hz", c->dot_clock);
    bad_hz = 5.0e12;
    vgacore_recalctimings(&sv);
    CHECK(c->dot_clock == dot, "a 5 THz clock keeps the last: %f Hz", c->dot_clock);
    bad_hz = 40000000.0;
    vgacore_recalctimings(&sv);
    CHECK(c->dot_clock == 40000000.0, "a real clock is taken again: %f Hz", c->dot_clock);
    c->clock_hz = NULL;
}

static int ven_on;
static int
ven_enabled(void *priv)
{
    (void) priv;
    return ven_on;
}

/* SVGA banks: an offset in CPU address units added in the A0000h maps;
   chain 4 keeps A16 and up where the doubleword address counter reads
   them; the card's own memory enable stands in for Misc Output bit 1. */
static void
test_svga_banks(void)
{
    vgacore_t *c;

    setup_vram = 512 << 10;
    setup(0);
    setup_vram = 256 << 10;
    set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    c = CORE(&sv);
    sv.write_bank = sv.read_bank = 0x10000;
    vgacore_write(0xa0000, 0x55, &sv);
    vgacore_write(0xa0005, 0x66, &sv);
    CHECK(sv.vram[1 << 2] == 0x55, "chain 4, bank 1: byte 0 in plane 0 at offset 1 (A16 into bit 0): %02x", sv.vram[1 << 2]);
    CHECK(sv.vram[(5 << 2) | 1] == 0x66, "chain 4, bank 1: byte 5 in plane 1 at offset 5");
    CHECK(vgacore_read(0xa0000, &sv) == 0x55, "read back through the bank");
    sv.read_bank = 0;
    CHECK(vgacore_read(0xa0000, &sv) == 0x00, "bank 0 is other memory");
    /* The CRTC reads it at address counter 4000h (doubleword mode). */
    out(0x3d4, 0x0c);
    out(0x3d5, 0x40);
    out(0x3d4, 0x0d);
    out(0x3d5, 0x00);
    run_frames(2);
    CHECK(c->vc == 0, "at line 0: %d", c->vc);
    CHECK(vgacore_char_addr(&sv, 0) == 1, "start 4000h: plane offset %05x (ma %05x)", vgacore_char_addr(&sv, 0), c->ma_line);
    /* Every bank of the 512 KB holds its own byte (a POST memory test). */
    for (int b = 0; b < 8; b++) {
        sv.write_bank = b << 16;
        vgacore_write(0xa1234, 0x10 + b, &sv);
        vgacore_write(0xaf001, 0x20 + b, &sv);
    }
    {
        int bad = 0;

        for (int b = 0; b < 8; b++) {
            sv.read_bank = b << 16;
            bad += (vgacore_read(0xa1234, &sv) != 0x10 + b) + (vgacore_read(0xaf001, &sv) != 0x20 + b);
        }
        CHECK(!bad, "8 banks of chain 4 keep their bytes: %d wrong", bad);
    }
    /* A bank past the 512 KB reaches no memory: writes are lost, reads give
       FFh, as in the old core. The ELSA Winner 2000AVI/3D's BIOS sizes its
       memory with bank 7Fh, 5Fh, 3Fh; with the banks wrapping it found 8 MB
       on a 4 MB card. */
    {
        uint8_t *before  = malloc(sv.vram_max);
        int      changed = 0;

        memcpy(before, sv.vram, sv.vram_max);
        sv.write_bank = sv.read_bank = 0x80000;
        vgacore_write(0xa0000, 0xa5, &sv);
        vgacore_writew(0xa0010, 0x1234, &sv);
        vgacore_writel(0xa0020, 0x89abcdef, &sv);
        CHECK(!memcmp(before, sv.vram, sv.vram_max), "a bank past the memory: nothing written");
        sv.write_bank = sv.read_bank = 0x70000;
        vgacore_writel(0xafffc, 0x13579bdf, &sv); /* the last doubleword: memory */
        for (uint32_t i = 0; i < sv.vram_max; i++)
            changed += before[i] != sv.vram[i];
        CHECK(changed == 4 && vgacore_readl(0xafffc, &sv) == 0x13579bdf, "the bank's last doubleword is memory: %d bytes", changed);
        sv.write_bank = sv.read_bank = 0x80000;
        CHECK(vgacore_read(0xa0000, &sv) == 0xff && vgacore_readw(0xa0010, &sv) == 0xffff && vgacore_readl(0xa0020, &sv) == 0xffffffff,
              "a bank past the memory reads FFh");
        /* A card that decodes only its memory (decode_mask, the C&T 65550/65554:
           their BIOSes size the memory by it) wraps, as in the old core. */
        sv.decode_mask = sv.vram_max - 1;
        sv.write_bank = sv.read_bank = 0x80000;
        vgacore_write(0xa1234, 0x5c, &sv);
        sv.read_bank = 0;
        CHECK(vgacore_read(0xa1234, &sv) == 0x5c, "decode_mask the memory: bank 8 is bank 0");
        sv.decode_mask = 0x7fffff;
        free(before);
        sv.write_bank = sv.read_bank = 0;
        vgacore_write(0xa1234, 0x10, &sv);
        CHECK(vgacore_read(0xa1234, &sv) == 0x10, "bank 0 is still there");
    }

    /* Planar (mode 12h): the bank moves the plane offset. */
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    sv.write_bank = sv.read_bank = 0x10000;
    vgacore_write(0xa0010, 0xff, &sv);
    CHECK(sv.vram[(0x10010 << 2) | 0] == 0xff && sv.vram[(0x10010 << 2) | 3] == 0xff, "planar, bank 1: plane offset 10010h");
    /* ... and past the 128 KB of each plane (512 KB) reaches nothing. */
    sv.write_bank = sv.read_bank = 0x20000;
    sv.vram[0x10 << 2] = 0x00;
    vgacore_write(0xa0010, 0xff, &sv);
    CHECK(sv.vram[0x10 << 2] == 0x00 && vgacore_read(0xa0010, &sv) == 0xff, "planar, a bank past the planes: no write, FFh");

    /* RAM off in Misc Output, on through the card's enable. */
    sv.write_bank = sv.read_bank = 0;
    out(0x3c2, 0xe1);
    vgacore_write(0xa0020, 0xff, &sv);
    CHECK(sv.vram[0x20 << 2] == 0x00, "Misc Output bit 1 clear: no write");
    sv.ven_mem_enabled      = ven_enabled;
    sv.ven_mem_enabled_priv = NULL;
    ven_on                  = 1;
    vgacore_write(0xa0020, 0xff, &sv);
    CHECK(sv.vram[0x20 << 2] == 0xff, "the card's memory enable decodes it");
    sv.ven_mem_enabled = NULL;
}

/* ---- ATI's Mach32: the 128 KB window and the memory boundary ---------- */

/* ATI3D bit 2: A0000h-BFFFFh is one window, the pages 128 KB (the card's cpu_bank). */
static uint32_t
bank128(svga_t *svga, uint32_t a, int write)
{
    (void) a;
    return (write ? svga->write_bank : svga->read_bank) << 1;
}

static uint32_t m32_bndry;

/* MEM_BNDRY: no byte at or above the boundary (vid_ati_mach8.c's mach_core_mem_map()). */
static uint32_t
bndry_map(uint32_t a, void *priv)
{
    const svga_t *svga = (const svga_t *) priv;

    a &= svga->decode_mask;
    return ((a >= m32_bndry) || (a >= svga->vram_max)) ? UINT32_MAX : a;
}

static void
test_mach32(void)
{
    vgacore_t *c;

    setup_vram = 1024 << 10;
    setup(VGACORE_PACKED_C4);
    setup_vram = 256 << 10;
    set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    c = CORE(&sv);

    /* GR06 maps 64 KB at A0000h: B0000h is not decoded until ATI3D bit 2. */
    CHECK(cpu_offset(&sv, 0xb1234, 1) < 0, "64 KB map: B1234h not decoded");
    c->ext.win_a0_128k = 1;
    c->cpu_bank        = bank128;
    vgacore_path_changed(&sv);
    sv.write_bank = sv.read_bank = 0;
    CHECK(cpu_offset(&sv, 0xb1234, 1) == 0x11234, "128 KB window: B1234h is offset 11234h (%x)", cpu_offset(&sv, 0xb1234, 1));
    vgacore_write(0xb1234, 0x5a, &sv);
    CHECK(sv.vram[0x11234] == 0x5a, "packed chain 4: byte 11234h");
    /* Page 1 is the second 128 KB. */
    sv.write_bank = sv.read_bank = 0x10000;
    vgacore_write(0xa0010, 0x6b, &sv);
    vgacore_writel(0xbfffc, 0x11223344, &sv);
    CHECK(sv.vram[0x20010] == 0x6b, "page 1: byte 20010h (%02x)", sv.vram[0x20010]);
    CHECK(*(uint32_t *) &sv.vram[0x3fffc] == 0x11223344, "page 1, the window's last doubleword: 3FFFCh");
    CHECK(vgacore_readl(0xbfffc, &sv) == 0x11223344 && vgacore_read(0xa0010, &sv) == 0x6b, "read back through page 1");
    /* Any map select: B8000h is offset 18000h too. */
    out(0x3ce, 0x06);
    out(0x3cf, 0x0d);
    CHECK(cpu_offset(&sv, 0xb8000, 0) == 0x18000 + 0x20000, "map 3, page 1: B8000h is 38000h (%x)", cpu_offset(&sv, 0xb8000, 0));
    out(0x3cf, 0x05);
    c->ext.win_a0_128k = 0;
    c->cpu_bank        = NULL;
    vgacore_path_changed(&sv);
    CHECK(cpu_offset(&sv, 0xb1234, 1) < 0, "off again: B1234h not decoded");

    /* MEM_BNDRY 2 (512 KB): the VGA reaches nothing from 512 KB on. */
    m32_bndry      = 512 << 10;
    c->ext.mem_map = bndry_map;
    vgacore_path_changed(&sv);
    sv.write_bank = sv.read_bank = 0x70000;
    vgacore_write(0xa0000, 0x77, &sv);
    CHECK(sv.vram[0x70000] == 0x77 && vgacore_read(0xa0000, &sv) == 0x77, "chain 4, page 7: below the boundary");
    sv.write_bank = sv.read_bank = 0x80000;
    sv.vram[0x80000] = 0x12;
    vgacore_write(0xa0000, 0x88, &sv);
    vgacore_writel(0xa0100, 0xdeadbeef, &sv);
    CHECK(sv.vram[0x80000] == 0x12 && *(uint32_t *) &sv.vram[0x80100] == 0, "chain 4, page 8: at the boundary, nothing written");
    CHECK(vgacore_read(0xa0000, &sv) == 0xff && vgacore_readl(0xa0100, &sv) == 0xffffffff, "... and FFh read");
    /* Planar: the boundary is a byte address, the plane offset times 4. */
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    c->ext.mem_map = bndry_map;
    vgacore_path_changed(&sv);
    sv.write_bank = sv.read_bank = 0x10000;
    vgacore_write(0xa0010, 0xff, &sv);
    CHECK(sv.vram[(0x10010 << 2) | 0] == 0xff && sv.vram[(0x10010 << 2) | 3] == 0xff, "planar, page 1: below 512 KB");
    sv.write_bank = sv.read_bank = 0x20000;
    vgacore_write(0xa0010, 0xff, &sv);
    CHECK(sv.vram[(0x20010 << 2) | 0] == 0x00, "planar, page 2: 512 KB on, nothing written");
    CHECK(vgacore_read(0xa0010, &sv) == 0xff, "... and the latches FFh");
    /* Boundary 0: the VGA reaches nothing at all. */
    m32_bndry     = 0;
    sv.write_bank = sv.read_bank = 0;
    sv.vram[0]    = 0x00;
    vgacore_write(0xa0000, 0xff, &sv);
    CHECK(sv.vram[0] == 0x00 && vgacore_read(0xa0000, &sv) == 0xff, "boundary 0: no memory");
    c->ext.mem_map = NULL;
    vgacore_path_changed(&sv);
}

/* ---- the SVGA extensions (vgacore_t.ext) ------------------------------ */

static int ext_what;

/* A wrong memory size: address bit 4 does not count, the top half is empty. */
static uint32_t
swapped_map(uint32_t a, void *priv)
{
    (void) priv;
    return (a & 0x80000) ? 0xffffffff : (a & ~0x10);
}

static int ext_arg;

static uint32_t fb_at;
static uint32_t fb_pitch;

static void
ext_hook(svga_t *svga)
{
    vgacore_t *c = CORE(svga);

    switch (ext_what) {
        case 1: /* 8 bytes a character, units of 8 bytes */
            c->ext.pix8        = 1;
            c->ext.start_shift = 1;
            c->ext.start_hi    = 0x10000;
            c->ext.row_mul     = 4;
            break;
        case 2: /* interlaced */
            c->ext.ilace = 1;
            break;
        case 3: /* 16 dots a character clock, planar */
            c->ext.hmul       = 2;
            c->ext.row_mul    = 4;
            c->ext.spare_disp = 1;
            break;
        case 4: /* packed 4-bit pixels */
            c->ext.hmul  = 2;
            c->ext.pix4p = 1;
            break;
        case 74: /* ... the high nibble first, as a DAC's 4-bit port has them */
            c->ext.hmul    = 2;
            c->ext.pix4p   = 2;
            c->ext.pan_off = 1;
            break;
        case 5: /* 4 colours */
            c->ext.hmul = 2;
            c->ext.pix2 = 1;
            break;
        case 6:
            c->ext.half_dots = 1;
            c->ext.chain4    = 1;
            c->ext.ma_mask   = 0xff;
            break;
        case 7: /* chain 4 writes a nibble: four pixels of two colours */
            c->ext.expand    = 1;
            c->ext.expand_fg = 0x0e;
            c->ext.expand_bg = 0x21;
            break;
        case 8:
            c->ext.spare_disp = 1;
            break;
        case 9: /* high colour DAC behind 8 bytes a character */
        case 10:
            c->ext.pix8    = 1;
            c->ext.hicolor = (ext_what == 9) ? 16 : 15;
            break;
        case 11: /* 24 bits, a dot a byte */
        case 12: /* ... through the palette */
            c->ext.pix8        = 1;
            c->ext.hicolor     = 24;
            c->ext.hicolor_lut = (ext_what == 12);
            c->ext.dot_skip    = 3;
            break;
        case 13: /* 24 bits, two dots a byte, 16 dots a character */
            c->ext.hmul     = 2;
            c->ext.hicolor  = 24;
            c->ext.dot_skip = 6;
            break;
        case 14: /* 16 bits, two dots a byte; AR13 in single pixels */
            c->ext.hicolor  = 16;
            c->ext.dot_skip = 2;
            c->ext.pan_lo   = 1;
            break;
        case 15: /* 4 colours: planes 0/2, then 1/3; CR13 bit 8 */
            c->ext.hmul   = 2;
            c->ext.pix2   = 2;
            c->ext.row_hi = 0x100;
            break;
        case 16: /* 256 colours, AR13 in single pixels */
            c->ext.pix8   = 1;
            c->ext.pan_lo = 1;
            break;
        case 17: /* Korean card: text read from two characters back */
            c->ext.start_add  = -2;
            c->ext.cursor_add = -2;
            break;
        case 18: /* AR14 over the DAC's high bits, with AR10 bit 7 */
        case 19:
            c->ext.col8_ar14 = 1;
            c->ext.pix8      = (ext_what == 19);
            break;
        case 20:
            c->ext.mem_map = swapped_map;
            break;
        case 21: /* 32 bits, a dot a byte */
        case 22: /* 24 bits, red first */
        case 23: /* ... through the palette */
            c->ext.pix8        = 1;
            c->ext.hicolor     = (ext_what == 21) ? 32 : 24;
            c->ext.hicolor_rgb = (ext_what != 21);
            c->ext.hicolor_lut = (ext_what == 23);
            c->ext.dot_skip    = (ext_what == 21) ? 4 : 3;
            break;
        case 24:
            c->line_render = vgacore_ksc5601_line;
            break;
        case 25: /* Western Digital's memory organizations */
            c->ext.mem_org = ext_arg;
            break;
        case 26:
            c->ext.ma_add = 0x3fffe;
            break;
        case 27: /* character widths */
            c->dots = ext_arg;
            break;
        case 28: /* underlines for odd colours, a font in plane 3, a steady cursor */
            c->ext.font_plane = 1;
            c->ext.font_sel   = 2;
            c->ext.ul_odd     = 1;
            c->ext.cur_steady = 1;
            break;
        case 29:
            c->ext.rows_x2   = 1;
            c->ext.no_border = 1;
            break;
        case 30:
            c->ext.sload_ma = 1;
            break;
        case 31: /* 24 bits: green, red, blue */
        case 32: /* ... through the palette */
            c->ext.pix8        = 1;
            c->ext.hicolor     = 24;
            c->ext.hicolor_rgb = 2;
            c->ext.hicolor_lut = (ext_what == 32);
            c->ext.dot_skip    = 3;
            break;
        case 33: /* Video Seven's memory organizations */
            c->ext.mem_org = VGACORE_ORG_V7;
            c->ext.org_v7  = ext_arg;
            break;
        case 34:
            c->ext.ma_wrap  = !ext_arg;
            c->ext.start_hi = 0x10000;
            c->ext.split_hi = 0x30000;
            break;
        case 35: /* characters of four dots, a byte each */
            c->dots     = 4;
            c->ext.pix8 = 2;
            if (ext_arg >= 2) {
                c->ext.hicolor  = (ext_arg & 1) ? 15 : 16;
                c->ext.dot_skip = 2;
            }
            break;
        case 36:
            c->ext.card_write = 1;
            break;
        case 37: /* text with a third byte, or an inverting cursor */
            c->ext.xattr   = (ext_arg == 2) ? 0 : (ext_arg + 1);
            c->ext.ol_row  = 3;
            c->ext.cur_xor = (ext_arg == 2);
            break;
        case 38:
            c->ext.font_hi = 0x10000;
            break;
        case 40: /* 2 colours at 16 dots an address, 45 addresses a row (Hercules graphics on a C&T card) */
            c->ext.pix2     = ext_arg;
            c->ext.row_step = 45;
            break;
        case 43: /* 256 colours, AR13 over eight pixels (the C&T 6554x) */
            c->ext.pix8   = 1;
            c->ext.pan_lo = 2;
            break;
        case 44: /* the picture starts a pixel late (the C&T 6554x's packed 16 colours) */
            c->ext.pan_add = 1;
            break;
        case 45: /* a pixel a dot, of 1 to 4 bytes: ext_arg the bits, 256 the palette, 512 red first, 1024 no panning,
                    2048 a border of its own */
            c->ext.pix8        = 3;
            c->ext.pan_lo      = 1;
            c->ext.hicolor     = ((ext_arg & 0xff) == 8) ? 0 : (ext_arg & 0xff);
            c->ext.hicolor_lut = !!(ext_arg & 256);
            c->ext.hicolor_rgb = !!(ext_arg & 512);
            c->ext.pan_off     = !!(ext_arg & 1024);
            c->ext.border_hi   = (ext_arg & 2048) ? 0x13344 : 0;
            break;
        case 75: /* a plain frame buffer of 320x200 pixels, ext_arg bits each */
            c->dots            = 8;
            c->dot_div         = 1;
            c->skew            = 0;
            c->htotal          = 50;
            c->hdispend        = 40;
            c->hblank_start    = 40;
            c->hblank_end      = 0;
            c->hblank_end_mask = 0xffff;
            c->vtotal          = 230;
            c->vdispend        = 200;
            c->vblank_start    = 199;
            c->vblank_end      = 229;
            c->vblank_end_mask = 0xffff;
            c->vsync_start     = 205;
            c->vsync_end       = 208 & 15;
            c->line_compare    = 0xffff;
            c->dscan           = 0;
            c->ext.spare_disp  = 1;
            c->ext.no_border   = 1;
            c->ext.fb          = (ext_arg == 4) ? 2 : 1;
            c->ext.pix8        = (ext_arg == 4) ? 0 : 3;
            c->ext.hicolor     = (ext_arg > 8) ? ext_arg : 0;
            c->ext.fb_start    = fb_at;
            c->ext.fb_step     = fb_pitch;
            break;
        case 46: /* 256 colours whatever GR05, AR10 and CR14 say; 1: every line twice; 2: one dot of two */
            c->ext.col8     = 1;
            c->ext.chain4   = 1;
            c->ext.vdouble  = ext_arg & 1;
            c->ext.dot_skip = (ext_arg & 2) ? 2 : 0;
            break;
        case 41: /* a font stored by row (the 82C452's extended text) */
            c->ext.font_rows = 1;
            break;
        case 42: /* a Hercules card's 64 KB */
            c->ext.win_b0_64k = ext_arg;
            break;
        case 39: /* the VRAM II's 256 colours: 8 bytes a character, counted in pairs of addresses */
            c->ext.mem_org = VGACORE_ORG_V7;
            c->ext.org_v7  = VGACORE_V7_EXT256 | VGACORE_V7_SEQ4 | VGACORE_V7_WORD8;
            c->ext.pix8    = 1;
            break;
        default:
            break;
    }
}

static vgacore_t *
ext_setup(int what, uint32_t flags, int mode13)
{
    vgacore_t *c;

    setup_vram = 1024 << 10;
    setup(flags);
    setup_vram = 256 << 10;
    c              = CORE(&sv);
    ext_what       = what;
    c->timing_hook = ext_hook;
    if (mode13)
        set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    else
        set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    for (int i = 0; i < 256; i++)
        set_dac(i, i & 0x3f, i >> 6, 0);
    return c;
}

static uint32_t
dac_px(int i)
{
    return makecol32(six_to_8[i & 0x3f], six_to_8[i >> 6], 0);
}

static void
test_ext(void)
{
    vgacore_t *c;
    int        ok;
    uint64_t   ticks;

    /* Packed chain 4: byte A at offset A / 4, shown there in doubleword mode. */
    c = ext_setup(0, VGACORE_PACKED_C4, 1);
    sv.write_bank = 0x10000;
    vgacore_write(0xa0005, 0x66, &sv);
    CHECK(sv.vram[0x10005] == 0x66, "packed chain 4 is linear: %02x", sv.vram[0x10005]);
    out(0x3d4, 0x0c);
    out(0x3d5, 0x40);
    run_frames(2);
    CHECK(px(c->act_x + 10, c->act_y) == dac_px(0x66), "packed chain 4 in mode 13h from counter 4000h");

    /* The Tandy VIS's 256 colours: mode 12h's registers, a byte two dots, and lines shown twice. */
    for (int k = 0; k < 4; k++) {
        const int vd  = k & 1;
        const int div = (k & 2) ? 2 : 1;

        ext_arg = k;
        c       = ext_setup(46, VGACORE_PACKED_C4, 0);
        in(0x3da);
        for (int i = 0; i < 16; i++) { /* the palette registers mode 13h has */
            out(0x3c0, i);
            out(0x3c0, i);
        }
        out(0x3c0, 0x20);
        for (uint32_t i = 0; i < 0x10000; i++)
            vgacore_write(0xa0000 + i, (uint8_t) ((i * 2654435761u) >> 23), &sv);
        run_frames(3);
        CHECK(sv.vram[5] == (uint8_t) ((5 * 2654435761u) >> 23), "ext.col8: packed");
        CHECK(c->act_w == (640 / div) && c->act_h == (480 << vd), "ext.col8 %d: %dx%d", k, c->act_w, c->act_h);
        ok = 1;
        for (int y = 0; y < 6; y++) {
            for (int x = 0; x < c->act_w; x++)
                ok &= px(c->act_x + x, c->act_y + y) == dac_px(sv.vram[(y >> vd) * 320 + ((x * div) >> 1)]);
        }
        CHECK(ok, "ext.col8 %d: the bytes in their places", k);
        sv.vram[0] ^= 0xff; /* a CPU write to a line that is skipped otherwise */
        vgacore_write(0xa0000, sv.vram[0], &sv);
        run_frames(1);
        CHECK(px(c->act_x, c->act_y + vd) == dac_px(sv.vram[0]), "ext.col8 %d: a write shows", k);
    }
    ext_arg = 0;

    /* Colour expansion: bit 3 is the left pixel, bits 7-4 do nothing. */
    c = ext_setup(7, VGACORE_PACKED_C4, 1);
    vgacore_write(0xa0008, 0xfa, &sv);
    CHECK((sv.vram[8] == 0x0e) && (sv.vram[9] == 0x21) && (sv.vram[10] == 0x0e) && (sv.vram[11] == 0x21) && !sv.vram[7] && !sv.vram[12],
          "expansion: %02x %02x %02x %02x", sv.vram[8], sv.vram[9], sv.vram[10], sv.vram[11]);

    /* Blanking that starts inside the display: clips it, but not with spare_disp. */
    for (int k = 0; k < 2; k++) {
        c = ext_setup(k ? 8 : 0, 0, 0);
        out(0x3d4, 0x11);
        out(0x3d5, 0x0c);
        out(0x3d4, 0x15);
        out(0x3d5, 0xdd);
        run_frames(2);
        CHECK(core_priv(c)->vvis[479] == k && core_priv(c)->vvis[0] == 1, "vertical blanking in the display, spare_disp %d: %d", k, core_priv(c)->vvis[479]);
        CHECK(core_priv(c)->vvis[477] == 1 && core_priv(c)->vvis[478] == k, "CR15 is the line minus 1, spare_disp %d: %d %d", k, core_priv(c)->vvis[477], core_priv(c)->vvis[478]);
    }

    /* 256 colours at a dot a pixel. */
    c = ext_setup(1, VGACORE_PACKED_C4, 0);
    for (int i = 0; i < 1280; i++)
        sv.vram[((0x10000 << 1) << 2) + i] = i * 7;
    run_frames(2);
    ok = 1;
    for (int i = 0; i < 640; i++)
        ok &= (px(c->act_x + i, c->act_y) == dac_px((i * 7) & 0xff)) && (px(c->act_x + i, c->act_y + 1) == dac_px(((i + 640) * 7) & 0xff));
    CHECK(c->act_w == 640 && c->act_h == 480, "pix8: %dx%d", c->act_w, c->act_h);
    CHECK(ok, "pix8: two lines of 640 bytes from the extended start address");
    in(0x3da);
    out(0x3c0, 0x33);
    out(0x3c0, 0x04);
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(14), "pix8: panning 4 is two pixels");
    /* A CPU write into a line's second address must not be skipped. */
    out(0x3c0, 0x33);
    out(0x3c0, 0x00);
    run_frames(2);
    sv.write_bank = 0x20000;
    out(0x3c4, 2);
    out(0x3c5, 0x01);
    vgacore_write(0xa0001, 0xa5, &sv);
    run_frames(1);
    CHECK(px(c->act_x + 4, c->act_y) == dac_px(0xa5), "pix8: a write to the second address shows");

    /* High colour: two bytes a pixel, low byte first, past the palette and mask. */
    for (int i = 0; i < 65536; i++) {
        hi_15[i] = 0x15000000 | i;
        hi_16[i] = 0x16000000 | i;
    }
    for (int k = 9; k <= 10; k++) {
        uint32_t tag = (k == 9) ? 0x16000000 : 0x15000000;

        c = ext_setup(k, VGACORE_PACKED_C4, 0);
        for (int i = 0; i < 1280; i++)
            sv.vram[i] = i * 7;
        out(0x3c6, 0x0f);
        run_frames(2);
        ok = 1;
        for (int i = 0; i < 320; i++)
            ok &= px(c->act_x + i, c->act_y) == (tag | ((i * 14) & 0xff) | (((i * 14 + 7) & 0xff) << 8));
        CHECK(c->act_w == 320 && c->act_h == 480, "high colour %d: %dx%d", k, c->act_w, c->act_h);
        CHECK(ok, "high colour %d: a line of pixels, first %08x", k, px(c->act_x, c->act_y));
        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, 0x04);
        run_frames(2);
        CHECK(px(c->act_x, c->act_y) == (tag | 14 | (21 << 8)), "high colour %d: panning 4 is one pixel, %08x", k, px(c->act_x, c->act_y));
        CHECK(px(c->act_x + 3, c->act_y) == (tag | 56 | (63 << 8)), "high colour %d: the panned pixel from the next character, %08x", k, px(c->act_x + 3, c->act_y));
    }
    /* Lines doubled: pixels stay doubled too (320x200). */
    c = ext_setup(9, VGACORE_PACKED_C4, 0);
    sv.vram[0] = 0x34;
    sv.vram[1] = 0x12;
    out(0x3d4, 0x09);
    out(0x3d5, 0x41);
    run_frames(2);
    CHECK(c->act_w == 640 && px(c->act_x, c->act_y) == 0x16001234 && px(c->act_x + 1, c->act_y) == 0x16001234, "high colour, doubled lines: %d wide", c->act_w);
    CHECK(px(c->act_x, c->act_y + 1) == 0x16001234, "high colour, doubled lines: row 1");

    /* 24 bits: three bytes a pixel, blue first, across the characters. */
    for (int k = 11; k <= 13; k++) {
        c = ext_setup(k, VGACORE_PACKED_C4, k == 13);
        for (int i = 0; i < 1280; i++)
            sv.vram[i] = i * 7 + (i >> 5);
        run_frames(2);
        ok = 1;
        for (int i = 0; i < c->act_w; i++) {
            const uint8_t *v = &sv.vram[i * 3];
            uint32_t       w = makecol32(v[2], v[1], v[0]);

            if (k == 12)
                w = (dac_px(v[2]) & 0xff0000) | (dac_px(v[1]) & 0xff00) | (dac_px(v[0]) & 0xff);
            ok &= px(c->act_x + i, c->act_y) == w;
        }
        CHECK(c->act_w == 213, "24-bit colour %d: %d wide", k, c->act_w);
        CHECK(ok, "24-bit colour %d: a line of pixels", k);
        /* Drawn in pieces, as catch-ups do, it is the same line. */
        {
            static uint32_t line[VGACORE_LINE_MAX];

            while (!c->line_active || (c->line_y < 0))
                run_lines(1);
            draw_chars(&sv, 0, c->htotal);
            memcpy(line, c->line_buf, sizeof(line));
            memset(c->line_buf, 0, sizeof(c->line_buf));
            for (int h = 0; h < c->htotal; h += 3)
                draw_chars(&sv, h, h + 3);
            CHECK(!memcmp(line, c->line_buf, c->vis_hchars * 8 * 4), "24-bit colour %d: drawn in pieces", k);
        }
    }
    /* 16 bits at two dots a byte: a pixel is four dots, shown as two. */
    c = ext_setup(14, VGACORE_PACKED_C4, 1);
    for (int i = 0; i < 1280; i++)
        sv.vram[i] = i * 7;
    run_frames(2);
    ok = 1;
    for (int i = 0; i < 160; i++)
        for (int j = 0; j < 2; j++)
            ok &= px(c->act_x + i * 2 + j, c->act_y) == (0x16000000u | ((i * 14) & 0xff) | (((i * 14 + 7) & 0xff) << 8));
    CHECK((c->act_w == 320) && ok, "16-bit colour at two dots a byte: %d wide", c->act_w);
    in(0x3da);
    out(0x3c0, 0x33);
    out(0x3c0, 0x02);
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == (0x16000000u | 14 | (21 << 8)), "... panned by a pixel, %08x", px(c->act_x, c->act_y));
    c = ext_setup(16, VGACORE_PACKED_C4, 0);
    for (int i = 0; i < 1280; i++)
        sv.vram[i] = i * 7;
    in(0x3da);
    out(0x3c0, 0x33);
    out(0x3c0, 0x03);
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(21), "panning in single pixels");
    c = ext_setup(43, VGACORE_PACKED_C4, 0);
    for (int i = 0; i < 1280; i++)
        sv.vram[i] = i * 7;
    for (int n = 0; n < 8; n++) {
        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, n);
        run_frames(2);
        CHECK(px(c->act_x, c->act_y) == dac_px((n * 7) & 0xff), "panning over eight pixels: %d", n);
    }
    c = ext_setup(44, VGACORE_PACKED_C4, 0);
    out(0x3ce, 5);
    out(0x3cf, 0x40);
    in(0x3da);
    out(0x3c0, 0x10);
    out(0x3c0, 0x01);
    for (int i = 0; i < 16; i++) {
        in(0x3da);
        out(0x3c0, i);
        out(0x3c0, i);
    }
    out(0x3c0, 0x20);
    for (int i = 0; i < 1280; i++)
        sv.vram[i] = i * 0x35 + 0x12;
    for (int n = 0; n < 8; n++) {
        uint32_t want[16];

        /* AR13 = n shows what n + 1 does without it. */
        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, n);
        run_frames(2);
        for (int i = 0; i < 16; i++)
            want[i] = px(c->act_x + i, c->act_y);
        ok = 1;
        for (int i = 0; i < 16; i++) {
            uint8_t b = sv.vram[(i + n + 1) >> 1];

            ok &= want[i] == dac_px(((i + n + 1) & 1) ? (b & 15) : (b >> 4));
        }
        CHECK(ok, "the picture starts a pixel late, panned by %d", n);
    }
    /* Standard panning (bits 1-2): high colour moves in whole pixels only,
       256 colours at two dots each in pixels. */
    c = ext_setup(9, VGACORE_PACKED_C4, 0);
    for (int i = 0; i < 1280; i++)
        sv.vram[i] = i * 7;
    run_frames(2);
    {
        uint32_t first = px(c->act_x, c->act_y);
        uint32_t next  = px(c->act_x + c->act_w / 320, c->act_y);

        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, 0x02);
        run_frames(2);
        CHECK((first != next) && (px(c->act_x, c->act_y) == first), "16-bit colour panned by half a pixel: %08x, %08x", px(c->act_x, c->act_y), first);
    }
    c = ext_setup(0, 0, 1);
    for (int i = 0; i < 1280; i++)
        sv.vram[i] = i * 7;
    in(0x3da);
    out(0x3c0, 0x33);
    out(0x3c0, 0x02);
    run_frames(2);
    CHECK((px(c->act_x, c->act_y) == dac_px(7)) && (px(c->act_x + 1, c->act_y) == dac_px(7)) && (px(c->act_x + 2, c->act_y) == dac_px(14)), "mode 13h panned by a pixel: %08x", px(c->act_x, c->act_y));
    /* 4 colours, the Trident way, and a ninth row bit. */
    c = ext_setup(15, 0, 0);
    sv.vram[0] = 0x80; /* plane 0: pixel 0, low bit */
    sv.vram[2] = 0x40; /* plane 2: pixel 1, high bit */
    sv.vram[1] = 0x20; /* plane 1: pixel 10, low bit */
    sv.vram[3] = 0x01; /* plane 3: pixel 15, high bit */
    sv.vram[((0x128 * 2) << 2) + 0] = 0x80;
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(1) && px(c->act_x + 1, c->act_y) == dac_px(4), "4 colours: pixels 0-7 from planes 0 and 2");
    CHECK(px(c->act_x + 10, c->act_y) == dac_px(1) && px(c->act_x + 8, c->act_y) == dac_px(0) && px(c->act_x + 15, c->act_y) == dac_px(4) && px(c->act_x + 2, c->act_y) == dac_px(0), "4 colours: pixels 8-15 from planes 1 and 3");
    CHECK(px(c->act_x, c->act_y + 1) == dac_px(1), "CR13's ninth bit");

    /* A DAC 8 bits wide. */
    c = ext_setup(1, VGACORE_PACKED_C4, 0);
    vgacore_set_ramdac_type(&sv, RAMDAC_8BIT);
    set_dac(0x55, 0xd2, 0xc3, 0xfe);
    CHECK(sv.pallook[0x55] == makecol32(0xd2, 0xc3, 0xfe), "8-bit DAC: %08x", sv.pallook[0x55]);
    vgacore_set_ramdac_type(&sv, RAMDAC_6BIT);
    CHECK(sv.pallook[0x55] == makecol32(six_to_8[0x12], six_to_8[0x03], six_to_8[0x3e]), "... back to 6 bits: %08x", sv.pallook[0x55]);

    /* Interlaced: 480 lines a field, 960 rows; a field draws every other one. */
    c = ext_setup(2, 0, 0);
    for (int y = 0; y < 960; y++)
        sv.vram[(y * 80) << 2] = (y & 1) ? 0x80 : 0x40; /* dot 0 on odd rows, dot 1 on even ones */
    run_frames(3);
    ok = 1;
    for (int y = 0; y < 960; y++)
        ok &= (px(c->act_x, c->act_y + y) == ((y & 1) ? dac_px(1) : dac_px(0))) && (px(c->act_x + 1, c->act_y + y) == ((y & 1) ? dac_px(0) : dac_px(1)));
    CHECK(c->act_h == 960 && mon.mon_interlace, "interlaced: %d rows", c->act_h);
    CHECK(ok, "interlaced: both fields' rows in place");
    {
        int drawn = 0;

        for (int l = 0; l < c->vtotal * 2; l++) {
            drawn += (c->line_y >= 0) && !core_priv(c)->line_skip;
            run_lines(1);
        }
        CHECK(drawn == 0, "interlaced: an unchanged picture is skipped in both fields (%d drawn)", drawn);
    }

    /* 16 dots a character clock. */
    c = ext_setup(0, 0, 0);
    ticks = c->char_ticks;
    c = ext_setup(3, 0, 0);
    for (int i = 0; i < 160; i++)
        sv.vram[(160 + i) << 2] = 0x80;
    run_frames(2);
    ok = 1;
    for (int i = 0; i < 160; i++)
        ok &= px(c->act_x + i * 8, c->act_y + 1) == dac_px(1);
    CHECK(c->act_w == 1280 && c->htotal == 200, "16 dots a character: %d wide, %d characters", c->act_w, c->htotal);
    CHECK(c->char_ticks == ticks, "... at the same dot clock");
    CHECK(ok, "16 dots a character: row 1 from 160 addresses on");

    /* Packed 4-bit pixels: the low nibble is the even pixel. */
    c = ext_setup(4, 0, 0);
    sv.vram[0] = 0x21;
    sv.vram[1] = 0x43;
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(0x01) && px(c->act_x + 1, c->act_y) == dac_px(0x20) &&
          px(c->act_x + 2, c->act_y) == dac_px(0x03) && px(c->act_x + 3, c->act_y) == dac_px(0x40), "packed 4-bit pixels");

    /* ... the high nibble first, both at DAC 0nh, and no panning: the fast path and the plain one. */
    for (int k = 0; k < 2; k++) {
        c = ext_setup(74, 0, 0);
        for (int i = 0; i < 1024; i++)
            sv.vram[i] = (uint8_t) (i * 37 + 5);
        if (k) {
            in(0x3da);
            out(0x3c0, 0x33);
            out(0x3c0, 0x03);
        }
        run_frames(2);
        ok = 1;
        for (int i = 0; i < 640; i++) {
            const uint8_t b = (uint8_t) ((i >> 1) * 37 + 5);

            ok &= px(c->act_x + i, c->act_y) == dac_px((i & 1) ? (b & 0x0f) : (b >> 4));
        }
        CHECK(ok, "packed 4-bit pixels, the high nibble first, AR13 %d", k ? 3 : 0);
    }

    /* 4 colours: even pixels in planes 2-3, odd ones in planes 0-1. */
    c = ext_setup(5, 0, 0);
    sv.vram[0] = 0x01; /* plane 0, column 7: pixel 15 */
    sv.vram[3] = 0x80; /* plane 3, column 0: pixel 0 */
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(2) && px(c->act_x + 1, c->act_y) == dac_px(0), "4 colours: pixel 0 from planes 2-3");
    CHECK(px(c->act_x + 15, c->act_y) == dac_px(1) && px(c->act_x + 14, c->act_y) == dac_px(0), "4 colours: pixel 15 from planes 0-1");

    /* Dots in pairs, forced chain 4, the counter's width. */
    c = ext_setup(6, VGACORE_PACKED_C4, 1);
    out(0x3c4, 4);
    out(0x3c5, 0x06);
    vgacore_write(0xa0005, 0x66, &sv);
    run_frames(2);
    CHECK(sv.vram[5] == 0x66, "chain 4 forced by the card");
    CHECK(c->act_w == 320 && px(c->act_x + 5, c->act_y) == dac_px(0x66), "half_dots: %d wide", c->act_w);
    CHECK(vgacore_char_addr(&sv, 0x105) == 5, "the address counter wraps at its width");
}

static dbcs_font_t ksc_rom[16384];
static dbcs_font_t ksc_user[192];
dbcs_font_t       *fontdatksc5601      = ksc_rom;
dbcs_font_t       *fontdatksc5601_user = ksc_user;

/* What the ET4000 and ATI 28800 need. */
static void
test_ext2(void)
{
    vgacore_t *c;
    int        ok;

    /* start_add and cursor_add count characters, after the latched address. */
    c = ext_setup(17, 0, 0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    out(0x3d4, 0x0d);
    out(0x3d5, 0x0a);
    out(0x3d4, 0x0f);
    out(0x3d5, 0x0c);
    run_frames(2);
    CHECK(vgacore_char_ma(&sv, 0) == 8 && vgacore_char_ma(&sv, 3) == 11, "start_add: from %u", vgacore_char_ma(&sv, 0));
    run_lines((c->vtotal - c->vc + 13) % c->vtotal + 1);
    while (!core_priv(c)->sx.cur_row)
        run_lines(1);
    CHECK(vgacore_char_cursor(&sv, 2) && !vgacore_char_cursor(&sv, 4), "cursor_add: the cursor is two characters back");

    /* AR14 instead of the DAC's bits 7-4, only while AR10 bit 7 is set. */
    for (int k = 18; k <= 19; k++) {
        c = ext_setup(k, VGACORE_PACKED_C4, k == 18);
        for (int i = 0; i < 64; i++)
            sv.vram[i] = 0x31 + i;
        in(0x3da);
        out(0x3c0, 0x34);
        out(0x3c0, 0x0a);
        run_frames(2);
        ok = 1;
        for (int i = 0; i < 64; i++)
            ok &= px(c->act_x + ((k == 18) ? (i * 2) : i), c->act_y) == dac_px(0x31 + i);
        CHECK(ok, "col8_ar14, pix8 %d: not without AR10 bit 7", k == 19);
        in(0x3da);
        out(0x3c0, 0x30);
        out(0x3c0, (k == 18) ? 0xc1 : 0x81);
        run_frames(2);
        ok = 1;
        for (int i = 0; i < 64; i++)
            ok &= px(c->act_x + ((k == 18) ? (i * 2) : i), c->act_y) == dac_px(0xa0 | ((0x31 + i) & 0x0f));
        CHECK(ok, "col8_ar14, pix8 %d: AR14 gives bits 7-4", k == 19);
    }

    /* A map of wrong memory settings, for bytes, words and the latches. */
    ext_setup(20, VGACORE_PACKED_C4, 1);
    vgacore_write(0xa0013, 0x5a, &sv);
    CHECK(sv.vram[0x03] == 0x5a && !sv.vram[0x13], "mem_map: written to the place it gives");
    CHECK(vgacore_read(0xa0003, &sv) == 0x5a && vgacore_read(0xa0013, &sv) == 0x5a, "mem_map: read at both");
    vgacore_writew(0xa0020, 0x2211, &sv);
    vgacore_writew(0xa0034, 0x4433, &sv);
    CHECK(sv.vram[0x20] == 0x11 && sv.vram[0x21] == 0x22 && sv.vram[0x24] == 0x33 && sv.vram[0x25] == 0x44 && !sv.vram[0x34], "mem_map: words");
    sv.write_bank = sv.read_bank = 0x80000;
    vgacore_write(0xa0003, 0x77, &sv);
    CHECK(sv.vram[0x03] == 0x5a && !sv.vram[0x80003] && vgacore_read(0xa0003, &sv) == 0xff, "mem_map: nothing there");
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    sv.write_bank = sv.read_bank = 0;
    for (int i = 0; i < 4; i++)
        sv.vram[i] = 0x10 + i;
    vgacore_read(0xa0004, &sv); /* bytes 10h-13h: 0-3 */
    CHECK(sv.latch.b[0] == 0x10 && sv.latch.b[3] == 0x13, "mem_map: the latches take each plane from its place");

    /* 32 bits a pixel, and red first. */
    c = ext_setup(21, VGACORE_PACKED_C4, 0);
    for (int i = 0; i < 640; i++)
        sv.vram[i] = i * 7;
    run_frames(2);
    ok = 1;
    for (int i = 0; i < 160; i++)
        ok &= px(c->act_x + i, c->act_y) == makecol32(sv.vram[i * 4 + 2], sv.vram[i * 4 + 1], sv.vram[i * 4]);
    CHECK(ok && (c->act_w == 160), "32 bits: the fourth byte does not show, %d wide", c->act_w);
    for (int k = 22; k <= 23; k++) {
        c = ext_setup(k, VGACORE_PACKED_C4, 0);
        for (int i = 0; i < 256; i++)
            set_dac(i, i >> 2, 63 - (i >> 2), i & 0x3f);
        for (int i = 0; i < 640; i++)
            sv.vram[i] = i * 7;
        run_frames(2);
        ok = 1;
        for (int i = 0; i < 213; i++) {
            uint8_t r = sv.vram[i * 3], g = sv.vram[i * 3 + 1], b = sv.vram[i * 3 + 2];

            if (k == 23) {
                r = six_to_8[r >> 2];
                g = six_to_8[63 - (g >> 2)];
                b = six_to_8[b & 0x3f];
            }
            ok &= (px(c->act_x + i, c->act_y) & 0xffffff) == (makecol32(r, g, b) & 0xffffff);
        }
        CHECK(ok, "24 bits, red first, palette %d", k == 23);
    }

    /* A pixel of 1 to 4 bytes on every dot: 80 characters are 640 pixels whatever their size,
       panned in pixels, at a start address, over a line of the memory's end, half dot clock too. */
    for (int k = 0; k < 10; k++) {
        static const int args[10] = { 8, 15, 16, 24, 32, 16 | 256, 24 | 512, 32 | 256, 24 | 1024, 32 | 2048 };
        const int        bits     = args[k] & 0xff;
        const int        bpp      = (bits + 7) / 8;

        ext_arg = args[k];
        c       = ext_setup(45, VGACORE_PACKED_C4, 0);
        for (int i = 0; i < 256; i++)
            set_dac(i, i >> 2, 63 - (i >> 2), i & 0x3f);
        for (uint32_t i = 0; i < sv.vram_max; i++)
            sv.vram[i] = ((i + k + 1) * 2654435761u) >> 21;
        for (int step = 0; step < 4; step++) {
            const uint32_t start = (step == 1) ? 0x3fd : ((step == 2) ? 0xffa1 : 0);
            const int      pan   = (args[k] & 1024) ? 0 : step;
            const int      div   = (step == 3) ? 2 : 1;

            out(0x3c4, 1);
            out(0x3c5, (div == 2) ? 0x09 : 0x01);
            out(0x3d4, 0x0c);
            out(0x3d5, start >> 8);
            out(0x3d4, 0x0d);
            out(0x3d5, start & 0xff);
            in(0x3da);
            out(0x3c0, 0x33);
            out(0x3c0, step);
            out(0x3c0, 0x31);
            out(0x3c0, 0x05);
            run_frames(3);
            ok = 1;
            for (int y = 0; y < 3; y++) {
                for (int i = 0; i < 640 * div; i++) {
                    const uint32_t at   = (start + (uint32_t) y * sv.crtc[0x13] * 2) * 4 + (uint32_t) (i / div + pan) * bpp;
                    const uint8_t *b    = &sv.vram[at & (sv.vram_max - 1)];
                    const uint16_t v    = b[0] | (b[1] << 8);
                    uint32_t       want;

                    if (bits == 8)
                        want = sv.pallook[b[0]];
                    else if (bits == 15)
                        want = video_15to32[v];
                    else if (args[k] == (16 | 256))
                        want = (sv.pallook[(v >> 8) & 0xf8] & 0xff0000) | (sv.pallook[(v >> 3) & 0xfc] & 0xff00) | (sv.pallook[(v << 3) & 0xf8] & 0xff);
                    else if (bits == 16)
                        want = video_16to32[v];
                    else if (args[k] & 256)
                        want = (sv.pallook[b[2]] & 0xff0000) | (sv.pallook[b[1]] & 0xff00) | (sv.pallook[b[0]] & 0xff);
                    else
                        want = (args[k] & 512) ? makecol32(b[0], b[1], b[2]) : makecol32(b[2], b[1], b[0]);
                    ok &= (px(c->act_x + i, c->act_y + y) & 0xffffff) == (want & 0xffffff);
                }
            }
            CHECK(ok && (c->act_w == 640 * div), "a pixel a dot, %d bits (%x), step %d, %d wide", bits, args[k], step, c->act_w);
        }
        if (args[k] & 2048)
            CHECK((px(0, c->act_y) & 0xffffff) == 0x334405, "its border, %06x", px(0, c->act_y));
        else if (bits >= 24)
            CHECK(px(0, c->act_y) != 0, "its border");
        CHECK(vgacore_vretrace(&sv) == !!(in(0x3da) & 8), "the retrace without a read of it");
    }
    ext_arg = 0;
}

static uint32_t
test_bank(svga_t *svga, uint32_t a, int write)
{
    (void) svga;
    return ((a & 0x8000) ? 0x20000 : 0x40000) + (write ? 0x1000 : 0);
}

static void
test_ext3(void)
{
    static const uint32_t size[5] = { 0, 1 << 16, 1 << 18, 1 << 19, 1 << 20 };
    static uint8_t        shadow[25];
    vgacore_t            *c;
    int                   ok;
    int                   ok2;

    /* What the CPU writes through chain 4 or odd/even, the address counter shows
       in the same order, over all the memory the organization has. */
    for (int org = VGACORE_ORG_IBM; org <= VGACORE_ORG_WD1M; org++) {
        ext_arg = org;
        ext_setup(25, 0, 1);
        ok = ok2 = 1;
        for (uint32_t off = 0; off < size[org]; off += 4)
            ok &= (org_chain4(CORE(&sv), off) == org_maddr(&sv, org, off >> 2)) && (org_chain4(CORE(&sv), off) == org_chain4(CORE(&sv), off | 3));
        CHECK(ok, "organization %d: chain 4 and doubleword mode agree", org);
        out(0x3d4, 0x14);
        out(0x3d5, 0x00);
        out(0x3d4, 0x17);
        out(0x3d5, 0xa3);
        out(0x3ce, 0x06);
        out(0x3cf, 0x03); /* 128 KB map: no page bit */
        for (uint32_t off = 0; off < (size[org] >> ((org == VGACORE_ORG_IBM) ? 0 : 1)); off += 2)
            ok2 &= org_oddeven(&sv, CORE(&sv), off) == org_maddr(&sv, org, off >> 1);
        CHECK(ok2, "organization %d: odd/even and word mode agree", org);
        if (org == VGACORE_ORG_WD512) {
            uint8_t sr4 = sv.seqregs[4];

            /* How the Paradise OEM BIOSes size memory: extended memory off, 64 KB up by the bank. */
            CORE(&sv)->ext.mem_org = org;
            /* PR16 bit 2: Misc Output bit 5 picks the page whatever the address. */
            CORE(&sv)->ext.oe_page = 1;
            sv.miscout |= 0x20;
            CHECK(org_oddeven(&sv, CORE(&sv), 0x10002) == 0x0002, "page bit 1: %x", org_oddeven(&sv, CORE(&sv), 0x10002));
            sv.miscout &= ~0x20;
            CHECK(org_oddeven(&sv, CORE(&sv), 0x00002) == 0x0003, "page bit 0: %x", org_oddeven(&sv, CORE(&sv), 0x00002));
            sv.miscout |= 0x20;
            CORE(&sv)->ext.oe_page = 0;
            sv.seqregs[4]          = 0x04;
            sv.gdcreg[6]           = 0x05;
            CHECK((cpu_plane_offset(&sv, 0x10000, 0) == 0x10000) && (cpu_plane_offset(&sv, 0xc000, 0) == 0), "banks without extended memory: %x %x", cpu_plane_offset(&sv, 0x10000, 0), cpu_plane_offset(&sv, 0xc000, 0));
            sv.seqregs[4]          = sr4;
        }
        CHECK(org_chain4(CORE(&sv), 0x10000) == ((org == VGACORE_ORG_IBM) ? 0u : ((org == VGACORE_ORG_WD1M) ? 0x10000u : 1u)), "organization %d: 64 KB up is %x",
              org, org_chain4(CORE(&sv), 0x10000));
    }

    /* ma_add wraps at 18 bits. */
    c = ext_setup(26, 0, 0);
    for (int i = 0; i < 8; i++)
        sv.vram[(0x3fffe << 2) + i] = 0xff;
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(0x3f) && px(c->act_x + 8, c->act_y) == dac_px(0x3f) && px(c->act_x + 16, c->act_y) == dac_px(0), "ma_add: the picture starts two characters back");

    /* Characters of 6 to 10 dots: the picture, its width and the line's length. */
    for (int w = 6; w <= 10; w++) {
        ext_arg = w;
        c       = ext_setup(27, 0, 0);
        set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, (w >= 9) ? 8 : 0); /* no panning */
        for (int i = 0; i < 80; i++) {
            sv.vram[i << 3]       = (i & 1) ? 0x41 : 0xc4;
            sv.vram[(i << 3) | 1] = 0x07;
        }
        sv.vram[((0x41 * 32) << 2) | 2] = 0x80;
        sv.vram[((0xc4 * 32) << 2) | 2] = 0xff;
        run_frames(2);
        CHECK(c->act_w == 80 * w, "%d dots: %d wide", w, c->act_w);
        ok = 1;
        for (int i = 2; i < 40; i += 2) {
            for (int d = 0; d < w; d++)
                ok &= px(c->act_x + i * w + d, c->act_y) == dac_px(0x07);
            for (int d = 0; d < w; d++)
                ok &= px(c->act_x + (i + 1) * w + d, c->act_y) == dac_px(d ? 0 : 0x07);
        }
        CHECK(ok, "%d dots: line graphics run through, letters have their gap", w);
        CHECK(llabs((long long) c->char_ticks - (long long) llround(sv.clock * w)) <= 1, "%d dots: character clock", w);
    }

    /* Western Digital's underlines and fonts. */
    c = ext_setup(28, 0, 0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    out(0x3d4, 0x14);
    out(0x3d5, 0x0c); /* underline on row 12 */
    for (int i = 0; i < 80; i++) {
        sv.vram[i << 3]       = 0x41;
        sv.vram[(i << 3) | 1] = (i & 1) ? 0x0e : 0x05;
    }
    sv.vram[((0x2000 + 0x41 * 32) << 2) | 3] = 0x80; /* bit 3 set: map A, plane 3 */
    sv.vram[((0x2000 + 0x41 * 32) << 2) | 2] = 0x40; /* clear: map B, plane 2 */
    run_frames(2);
    CHECK(px(c->act_x + 9, c->act_y) == dac_px(0x14) && px(c->act_x + 10, c->act_y) == dac_px(0), "font_plane: map A from plane 3, and bit 3 does not brighten: %08x", px(c->act_x + 9, c->act_y));
    CHECK(px(c->act_x, c->act_y) == dac_px(0) && px(c->act_x + 1, c->act_y) == dac_px(0x05), "font_plane: map B from plane 2");
    CHECK(px(c->act_x + 4, c->act_y + 12) == dac_px(0x05) && px(c->act_x + 13, c->act_y + 12) == dac_px(0) && px(c->act_x + 4, c->act_y + 11) == dac_px(0),
          "ul_odd: colour 5 is underlined, colour 6 is not");
    ok = 0;
    for (int i = 0; i < 40; i++) {
        run_frames(1);
        ok += px(c->act_x + 4, c->act_y + 13) == dac_px(0x05);
    }
    CHECK(ok == 40, "cur_steady: the cursor shows in %d frames of 40", ok);

    /* Doubled rows, and a black border whatever AR11 says. */
    c = ext_setup(29, 0, 0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    out(0x3d4, 0x09);
    out(0x3d5, 0x07);
    out(0x3d4, 0x0a);
    out(0x3d5, 0x20);
    in(0x3da);
    out(0x3c0, 0x31);
    out(0x3c0, 0x04);
    sv.vram[0]                          = 0x41;
    sv.vram[1]                          = 0x07;
    sv.vram[(80 << 3)]                  = 0x41;
    sv.vram[(80 << 3) | 1]              = 0x07;
    sv.vram[((0x41 * 32 + 15) << 2) | 2] = 0x80;
    run_frames(2);
    CHECK(px(c->act_x, c->act_y + 15) == dac_px(0x07) && px(c->act_x, c->act_y + 31) == dac_px(0x07) && px(c->act_x, c->act_y + 7) == dac_px(0), "rows_x2: 16 scanlines a row for CR09 = 7");
    CHECK(!(px(0, 0) & 0xffffff), "no_border: %08x", px(0, 0));

    /* SR01 bit 2: the counter moves every second character, or keeps to even ones. */
    for (int k = 0; k < 2; k++) {
        c = ext_setup(k ? 30 : 0, 0, 0);
        out(0x3c4, 1);
        out(0x3c5, 0x05);
        run_frames(2);
        CHECK(vgacore_char_ma(&sv, 4) == (k ? 2u : 4u) && vgacore_char_ma(&sv, 5) == (k ? 2u : 4u), "sload_ma %d: %u", k, vgacore_char_ma(&sv, 4));
    }

    /* ... with two bits a pixel the planes follow in turn: 16 pixels of an address. */
    c = ext_setup(30, 0, 0);
    out(0x3c4, 1);
    out(0x3c5, 0x05);
    out(0x3ce, 5);
    out(0x3cf, 0x20);
    in(0x3da);
    out(0x3c0, 0x32);
    out(0x3c0, 0x03);
    for (int i = 0; i < 64; i++)
        sv.vram[i] = i * 0x1d + 7;
    run_frames(2);
    ok = 1;
    for (int i = 0; i < 256; i++)
        ok &= px(c->act_x + i, c->act_y) == dac_px((sv.vram[i >> 2] >> (6 - ((i & 3) << 1))) & 3);
    CHECK(ok, "shift load, two bits a pixel");

    /* 24 bits: green, red, blue. */
    for (int k = 31; k <= 32; k++) {
        c = ext_setup(k, VGACORE_PACKED_C4, 0);
        for (int i = 0; i < 256; i++)
            set_dac(i, i >> 2, 63 - (i >> 2), i & 0x3f);
        for (int i = 0; i < 640; i++)
            sv.vram[i] = i * 7;
        run_frames(2);
        ok = 1;
        for (int i = 0; i < 213; i++) {
            uint8_t g = sv.vram[i * 3], r = sv.vram[i * 3 + 1], b = sv.vram[i * 3 + 2];

            if (k == 32) {
                r = six_to_8[r >> 2];
                g = six_to_8[63 - (g >> 2)];
                b = six_to_8[b & 0x3f];
            }
            ok &= (px(c->act_x + i, c->act_y) & 0xffffff) == (makecol32(r, g, b) & 0xffffff);
        }
        CHECK(ok, "24 bits, green first, palette %d", k == 32);
    }

    /* A card's bank function works in every map; the CRTC reads a shadow. */
    c           = ext_setup(0, VGACORE_PACKED_C4, 1);
    c->cpu_bank = test_bank;
    vgacore_write(0xa0000, 0x11, &sv);
    vgacore_write(0xa8000, 0x22, &sv);
    CHECK(sv.vram[0x41000] == 0x11 && sv.vram[0x29000] == 0x22, "cpu_bank: each half of the window");
    sv.vram[0x40003] = 0x33;
    CHECK(vgacore_read(0xa0003, &sv) == 0x33 && vgacore_cpu_offset(&sv, 0xa0003, 0) == 0x40003, "cpu_bank: reads");
    out(0x3ce, 0x06);
    out(0x3cf, 0x0d);
    CHECK(vgacore_cpu_offset(&sv, 0xb8000, 1) == 0x21000 && vgacore_cpu_offset(&sv, 0xa0000, 1) == -1, "cpu_bank: the B8000h map");
    c->cpu_bank = NULL;
    memcpy(shadow, mode12_crtc, 25);
    c->timing_regs = shadow;
    svga_t *s = &sv;
    vgacore_recalctimings(s);
    CHECK(c->vdispend == 480 && (sv.crtc[0x12] == 0x8f), "timing_regs: %d lines", c->vdispend);

    /* The entry points for a card's own handlers: as through the window, and a
       byte the card wrote itself is drawn. */
    c = ext_setup(0, VGACORE_PACKED_C4, 1);
    run_frames(2);
    vgacore_write_at(&sv, 0x123, 0x5a);
    vgacore_writew_at(&sv, 0x200, 0x2211);
    vgacore_writew_at(&sv, 0x303, 0x4433);
    CHECK(sv.vram[0x123] == 0x5a && sv.vram[0x200] == 0x11 && sv.vram[0x201] == 0x22 && sv.vram[0x303] == 0x33 && sv.vram[0x304] == 0x44, "write_at");
    CHECK(vgacore_read_at(&sv, 0x123) == 0x5a && vgacore_read_at(&sv, 0x304) == 0x44, "read_at");
    run_frames(1);
    CHECK(px(c->act_x + 2 * 0x123, c->act_y) == dac_px(0x5a), "write_at shows");
    sv.vram[0x10] = 0x77;
    vgacore_mark(&sv, 0x10);
    run_frames(1);
    CHECK(px(c->act_x + 0x20, c->act_y) == dac_px(0x77), "vgacore_mark: the line is drawn again");
}

static uint32_t
ksc_px(vgacore_t *c, int k, int row)
{
    uint32_t v = 0;

    for (int i = 0; i < 9; i++)
        v |= (uint32_t) (px(c->act_x + k * 9 + i, c->act_y + row) == dac_px(0x07)) << (8 - i);
    return v;
}

static void
ksc_put(int k, uint8_t chr, uint8_t attr)
{
    sv.vram[k << 3]       = chr; /* word mode: every other address */
    sv.vram[(k << 3) | 1] = attr;
}

/* Korean text (vid_vga_ksc5601.c). */
static void
test_ksc5601(void)
{
    vgacore_t *c = ext_setup(24, 0, 0);

    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    /* The cursor off. */
    out(0x3d4, 0x0a);
    out(0x3d5, 0x20);
    sv.ksc5601_udc_area_msb[0] = 0xc9;
    sv.ksc5601_udc_area_msb[1] = 0xfe;
    for (int r = 0; r < 32; r++) {
        ksc_rom[(0x30 << 7) | 0x21].chr[r]   = 0x40 + r;     /* B0A1h */
        ksc_rom[0x21].chr[r]                 = 0xc0 + r;     /* 80A1h */
        ksc_rom[(0x48 << 7) | 0x21].chr[r]   = 0x90 + r;     /* C8A1h */
        ksc_rom[(0x30 << 7) | 0x22].chr[r]   = 0x80 - r;     /* B0A2h */
        ksc_rom[(2 << 7) | (0x41 >> 1)].chr[r] = 0x11 + r;   /* 'A' of English font 2 (odd: rows 16-31) */
        ksc_user[0x22 - 0x20].chr[r]         = 0x05 + r;     /* C9A2h */
        ksc_user[96 + 0x22 - 0x20].chr[r]    = 0x25 + r;     /* FEA2h */
    }
    for (int r = 0; r < 16; r++)
        sv.vram[((0x41 * 32 + r) << 2) | 2] = 0xe1; /* the VGA font's 'A' */
    ksc_put(0, 0xb0, 0x07);
    ksc_put(1, 0xa1, 0x07);
    ksc_put(2, 0x41, 0x07);
    ksc_put(3, 0xc9, 0x07);
    ksc_put(4, 0xa2, 0x07);
    ksc_put(5, 0xfe, 0x07);
    ksc_put(6, 0xa2, 0x07);
    ksc_put(7, 0xb0, 0x07); /* no second byte: the VGA font's */
    ksc_put(8, 0x41, 0x07);
    ksc_put(79, 0xb0, 0x07); /* nor at the end of the line */
    ksc_put(80, 0xa1, 0x07);
    run_frames(3);
    CHECK(ksc_px(c, 0, 3) == (0x43 << 1) && ksc_px(c, 1, 3) == (0x53 << 1), "Hangul: %03x %03x", ksc_px(c, 0, 3), ksc_px(c, 1, 3));
    CHECK(ksc_px(c, 2, 3) == (0xe1 << 1), "Latin stays the VGA font's: %03x", ksc_px(c, 2, 3));
    CHECK(ksc_px(c, 3, 2) == 0x00f && ksc_px(c, 4, 2) == 0x02f, "user characters of C9h, the ninth dot as for C0h-DFh");
    CHECK(ksc_px(c, 5, 2) == (0x27 << 1) && ksc_px(c, 6, 2) == (0x37 << 1), "user characters of FEh");
    CHECK(!ksc_px(c, 7, 3) && ksc_px(c, 8, 3) == (0xe1 << 1), "a first byte alone");
    CHECK(!ksc_px(c, 79, 3), "a first byte in the last column");

    /* Each half has its own attribute. */
    ksc_put(0, 0xb0, 0x70);
    run_frames(1);
    CHECK(ksc_px(c, 0, 3) == (0x1ff ^ (0x43 << 1)) && ksc_px(c, 1, 3) == (0x53 << 1), "attributes of the halves");
    ksc_put(0, 0xb0, 0x07);

    /* The hardware cursor covers both. */
    out(0x3d4, 0x0a);
    out(0x3d5, 0x0d);
    out(0x3d4, 0x0f);
    out(0x3d5, 0x00);
    while (!c->cursor_blink_on)
        run_frames(1);
    run_frames(1);
    CHECK(ksc_px(c, 0, 13) == 0x1ff && ksc_px(c, 1, 13) == 0x1ff && ksc_px(c, 0, 12) == (0x4c << 1), "the cursor: %03x %03x", ksc_px(c, 0, 13), ksc_px(c, 1, 13));
    out(0x3d4, 0x0a);
    out(0x3d5, 0x20);

    /* The second byte's bit 7 comes from the card's mask. */
    sv.ksc5601_sbyte_mask = 0x80;
    ksc_put(7, 0xc9, 0x07);
    ksc_put(8, 0x21, 0x07);
    vgacore_invalidate(&sv);
    run_frames(1);
    CHECK(ksc_px(c, 7, 3) == 0x1ff, "a second byte without bit 7: solid, %03x", ksc_px(c, 7, 3));
    sv.ksc5601_sbyte_mask = 0;

    /* Johab cards' swapped rows, and the English fonts of the ROM. */
    sv.ksc5601_swap_mode         = 1;
    sv.ksc5601_english_font_type = 0x102;
    vgacore_invalidate(&sv);
    run_frames(1);
    CHECK(ksc_px(c, 0, 3) == (0xc3 << 1), "swap mode: B0h is 80h: %03x", ksc_px(c, 0, 3));
    ksc_put(0, 0x98, 0x07);
    run_frames(1);
    CHECK(ksc_px(c, 0, 3) == (0x93 << 1), "swap mode: 98h is C8h: %03x", ksc_px(c, 0, 3));
    CHECK(ksc_px(c, 2, 3) == (0x24 << 1), "the ROM's English font: %03x", ksc_px(c, 2, 3));

    /* Graphics are left alone. */
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    memset(sv.vram, 0, 4096);
    sv.vram[0] = 0xb0;
    sv.vram[4] = 0xa1;
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(1) && px(c->act_x + 1, c->act_y) == dac_px(0), "no text in graphics");
}

/* ---- the write path against a plain model ----------------------------- */

/* What one CPU byte does, plane by plane, as the manuals tell it: the core
   works on the four planes at once and has short cuts. */
static void
model_write_byte(uint8_t *vram, uint32_t off, uint8_t val)
{
    vgacore_t     *c      = CORE(&sv);
    const uint8_t *gr     = sv.gdcreg;
    uint8_t        planes = sv.seqregs[2] & 0x0f;
    int            ega    = IS_EGA(c);
    int            op     = (gr[0x03] >> 3) & 3;
    int            rot    = gr[0x03] & 7;
    uint32_t       poff;

    if (!ega && ((sv.seqregs[4] & 0x08) || c->ext.chain4)) {
        if (!c->ext.expand)
            planes &= 1 << (off & 3);
        poff = chain4_offset(&sv, off);
    } else {
        if (!(sv.seqregs[4] & 0x04))
            planes &= (off & 1) ? 0x0a : 0x05;
        poff = cpu_plane_offset(&sv, off, 0);
    }
    if (ega && ((poff & 0xffff) > plane_mask(&sv)))
        return;
    poff &= plane_mask(&sv);

    for (int i = 0; i < 4; i++) {
        uint8_t l  = sv.latch.b[i];
        uint8_t r  = (uint8_t) ((val >> rot) | (val << (8 - rot)));
        uint8_t sr = (gr[0x00] & (1 << i)) ? 0xff : 0x00;
        uint8_t m  = gr[0x08];
        uint8_t d;

        if (!(planes & (1 << i)))
            continue;
        switch (gr[0x05] & 3) {
            case 0:
                d = (gr[0x01] & (1 << i)) ? sr : r;
                break;
            case 1:
                d = l;
                break;
            case 2:
                d = (val & (1 << i)) ? 0xff : 0x00;
                break;
            default:
                d = ega ? r : sr;
                if (!ega)
                    m &= r;
                break;
        }
        if ((gr[0x05] & 3) == 1)
            m = 0xff;
        else if (op == 1)
            d &= l;
        else if (op == 2)
            d |= l;
        else if (op == 3)
            d ^= l;
        if (c->ext.expand) {
            d = (val & (8 >> i)) ? c->ext.expand_fg : c->ext.expand_bg;
            m = 0xff;
        }
        vram[(poff << 2) | i] = (d & m) | (l & ~m);
    }
}

static uint32_t rnd_x = 0x2545f491;

static uint32_t
rnd(void)
{
    rnd_x ^= rnd_x << 13;
    rnd_x ^= rnd_x >> 17;
    rnd_x ^= rnd_x << 5;
    return rnd_x;
}

static void
test_write_model(void)
{
    static const uint32_t kinds[4] = { 0, VGACORE_EGA, VGACORE_PACKED_C4, 0 };
    static const uint32_t sizes[4] = { 256 << 10, 64 << 10, 1024 << 10, 1024 << 10 };

    for (int k = 0; k < 4; k++) {
        uint8_t *ref;
        int      bad     = 0;
        int      skipped = 0;
        int      plain   = 0;

        setup_vram = sizes[k];
        setup(kinds[k]);
        setup_vram = 256 << 10;
        ref        = malloc(sv.vram_max);
        for (uint32_t i = 0; i < sv.vram_max; i++)
            sv.vram[i] = rnd();
        memcpy(ref, sv.vram, sv.vram_max);

        for (int n = 0; (n < 60000) && !bad; n++) {
            vgacore_t      *c = CORE(&sv);
            uint32_t        addr;
            uint32_t        val  = rnd();
            int             word = rnd() & 3; /* the last byte: a byte, a word, a doubleword */
            int             touched = 0;

            if (word == 2)
                word = 3;

            if (!(n & 7)) {
                int simple = rnd() & 1; /* half of them as programs mostly leave the registers */

                sv.miscout    = 0x02 | (rnd() & 0x20);
                sv.seqregs[2] = simple ? 0x0f : rnd();
                sv.seqregs[4] = rnd() & 0x0e;
                for (int i = 0; i < 9; i++)
                    sv.gdcreg[i] = simple ? 0 : rnd();
                sv.gdcreg[5] = simple ? 0 : (rnd() & 0x03);
                sv.gdcreg[6] = rnd() & 0x0f;
                if (simple || !(rnd() & 3))
                    sv.gdcreg[8] = 0xff;
                /* One register short of plain: what a short cut must look at. */
                if (simple && (rnd() & 1)) {
                    static const uint8_t one[6] = { 0, 1, 3, 5, 8, 2 };
                    int                  i      = one[rnd() % 6];

                    if (i == 2)
                        sv.seqregs[2] = rnd();
                    else
                        sv.gdcreg[i] = (i == 5) ? (rnd() & 0x03) : (i == 3) ? ((rnd() & 1) ? (rnd() & 0x07) : (rnd() & 0x18)) : rnd();
                    sv.gdcreg[0] = rnd();
                }
                c->ext.chain4    = !(rnd() & 7);
                c->ext.expand    = !IS_EGA(c) && (c->ext.chain4 || (sv.seqregs[4] & 8)) && !(rnd() & 3);
                c->ext.expand_fg = rnd();
                c->ext.expand_bg = rnd();
                vgacore_path_changed(&sv);
                sv.latch.d[0]    = rnd();
                sv.write_bank    = (k >= 2) ? ((rnd() & 15) << 16) : 0;
                plain += simple;
            }
            addr = 0xa0000 + (rnd() & 0x1ffff);
            if (!(rnd() & 7))
                addr = ((const uint32_t[]) { 0xaffff, 0xa7fff, 0xb7fff, 0xbffff, 0xb0000, 0xb8000, 0xa0000, 0xafffe })[rnd() & 7];
            /* A word's two bytes are two writes, each where it decodes. */
            for (int i = 0; i <= word; i++) {
                int32_t off = cpu_offset(&sv, addr + i, 1);

                /* A bank past the memory reaches nothing (path_build()'s olimit). */
                if ((off >= 0) && past_mem(&sv, cpu_path(&sv, c), sv.write_bank, off))
                    off = -1;
                if (off >= 0) {
                    model_write_byte(ref, off, val >> (i * 8));
                    touched = 1;
                }
            }
            if (word == 3)
                vgacore_writel(addr, val, &sv);
            else if (word)
                vgacore_writew(addr, val, &sv);
            else
                vgacore_write(addr, val, &sv);
            /* A doubleword read is four byte reads, and leaves the last one's latches. */
            if (word == 3) {
                uint32_t got = vgacore_readl(addr, &sv);
                uint32_t lat = sv.latch.d[0];
                uint32_t exp = 0;

                for (int i = 0; i < 4; i++)
                    exp |= (uint32_t) vgacore_read(addr + i, &sv) << (i * 8);
                if ((got != exp) || (lat != sv.latch.d[0])) {
                    printf("kind %d: doubleword read at %05x: %08x, not %08x; latches %08x, not %08x\n", k, addr, got, exp, lat, sv.latch.d[0]);
                    bad = 1;
                }
            }
            /* The same at a memory offset (a linear window). */
            if (!(n & 15)) {
                uint32_t off = rnd() & (sv.vram_max - 1) & ((rnd() & 3) ? ~3u : ~0u);
                uint32_t got;
                uint32_t exp = 0;

                if (off > (sv.vram_max - 4))
                    off = sv.vram_max - 4;
                for (int i = 0; i < 4; i++)
                    model_write_byte(ref, off + i, val >> (i * 8));
                vgacore_writel_at(&sv, off, val);
                got = vgacore_readl_at(&sv, off);
                for (int i = 0; i < 4; i++)
                    exp |= (uint32_t) vgacore_read_at(&sv, off + i) << (i * 8);
                if (got != exp) {
                    printf("kind %d: doubleword read at offset %05x: %08x, not %08x\n", k, off, got, exp);
                    bad = 1;
                }
            }

            if (((n & 7) == 7) && memcmp(ref, sv.vram, sv.vram_max)) {
                for (uint32_t i = 0; i < sv.vram_max; i++)
                    if (ref[i] != sv.vram[i]) {
                        printf("kind %d: write %d at %05x = %08x: byte %05x is %02x, not %02x (gr %02x %02x %02x %02x %02x %02x %02x %02x %02x sr %02x %02x)\n",
                               k, word, addr, val, i, sv.vram[i], ref[i], sv.gdcreg[0], sv.gdcreg[1], sv.gdcreg[2], sv.gdcreg[3], sv.gdcreg[4],
                               sv.gdcreg[5], sv.gdcreg[6], sv.gdcreg[7], sv.gdcreg[8], sv.seqregs[2], sv.seqregs[4]);
                        break;
                    }
                bad = 1;
            }
            if (!touched)
                skipped++;
        }
        CHECK(!bad, "kind %d: writes as the model's", k);
        CHECK((skipped > 1000) && (plain > 1000), "kind %d: %d writes outside the window, %d plain register sets", k, skipped, plain);
        free(ref);
    }
}

/* The short cuts of the drawing against the long way round, which keep_idx
   takes: the same frame and the same last attribute output. */
static void
test_draw_shortcuts(void)
{
    static uint32_t want[640 * 480 * 2];
    int             used[FAST_NIB + 1] = { 0 }; /* every kind fast_kind() gives */
    int             hi[4] = { 0, 0, 0, 0 };
    int             bad     = 0;

    rnd_x = 0x2545f491; /* the same cases whatever ran before: all the short cuts are met */
    for (int n = 0; (n < 480) && !bad; n++) {
        vgacore_t *c;
        /* Planar, pix8 and mode 13h, then the high colour cases. */
        static const uint8_t whats[13] = { 0, 1, 0, 9, 10, 11, 12, 13, 14, 21, 22, 23, 35 };
        int        what  = (n < 120) ? (n % 3) : (3 + rnd() % 10);
        int        last[8];
        int        w;
        int        h;

        ext_arg = n % 4; /* 35: 256 colours or high colour */
        c = ext_setup(whats[what], (n & 8) ? VGACORE_PACKED_C4 : 0, (what == 2) || (whats[what] == 13) || (whats[what] == 14));
        for (uint32_t i = 0; i < sv.vram_max; i++)
            sv.vram[i] = rnd();
        sv.dac_mask = (n & 4) ? 0xff : rnd();
        if (n & 16) { /* another palette */
            for (int i = 0; i < 16; i++)
                sv.attrregs[i] = rnd() & 0x3f;
        }
        if (n & 32)
            sv.attrregs[0x12] = rnd() & 0x0f;
        if (n & 64)
            sv.attrregs[0x10] |= 0x08; /* attribute blink */
        sv.attrregs[0x13] = (n & 1) ? 0 : (rnd() & 7);
        sv.crtc[0x17]     = (n % 5) ? sv.crtc[0x17] : (sv.crtc[0x17] ^ (rnd() & 0x43));
        sv.seqregs[1]     = (n % 7) ? sv.seqregs[1] : (sv.seqregs[1] ^ 0x08); /* dots doubled */
        vgacore_recalctimings(&sv);
        w = (c->act_w > 640) ? 640 : c->act_w;
        h = (c->act_h > 480) ? 480 : c->act_h;
        for (int k = 0; (k < 2) && !bad; k++) {
            c->keep_idx = !k;
            memset(pix, 0, 2048 * 2048 * 4);
            core_priv(c)->reg_gen++;
            c->frame = 0; /* the same blink phase */
            run_frames(1);
            core_priv(c)->reg_gen++;
            run_frames(1);
            for (int y = 0; (y < h) && !bad; y++)
                for (int x = 0; x < w; x++) {
                    if (!k)
                        want[y * 640 + x] = px(c->act_x + x, c->act_y + y);
                    else if (want[y * 640 + x] != px(c->act_x + x, c->act_y + y)) {
                        printf("case %d: %d,%d is %08x, not %08x\n", n, x, y, px(c->act_x + x, c->act_y + y), want[y * 640 + x]);
                        bad = 1;
                        break;
                    }
                }
            /* The attribute output Input Status 1 shows after some character
               of a displayed line. */
            run_lines(20);
            for (int i = 0; i < 8; i++) {
                int h1 = c->skew + 3 + i * 5;

                draw_chars(&sv, 0, h1);
                if (!k)
                    last[i] = core_priv(c)->last_idx;
                else
                    CHECK(last[i] == core_priv(c)->last_idx, "case %d: output after character %d is %02x, not %02x", n, h1, core_priv(c)->last_idx, last[i]);
            }
            if (k) {
                int kind = fast_kind(&sv, c, core_priv(c), c->line_pan & 7, NULL);

                used[kind]++;
                if (kind == FAST_HI)
                    hi[(c->dot_div == 2) | (c->ext.pix8 ? 2 : 0)]++;
            }
        }
    }
    CHECK(!bad, "the drawing's short cuts");
    CHECK(used[FAST_PIX8] && used[FAST_PIX4] && used[FAST_COL8] && used[FAST_PLANAR], "short cuts taken: %d %d %d %d", used[FAST_PIX8], used[FAST_PIX4], used[FAST_COL8], used[FAST_PLANAR]);
    CHECK(hi[0] && hi[1] && hi[2] && hi[3], "... in high colour: %d %d, 8 bytes a character %d %d", hi[0], hi[1], hi[2], hi[3]);
}

/* A write marks the block of memory it went to, and has a line that shows
   the block drawn. */
static void
test_write_marks(void)
{
    for (int word = 0; word < 2; word++) {
        vgacore_priv_t *p;
        int             want;

        setup(0);
        set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
        p = core_priv(CORE(&sv));
        run_frames(2);
        memset(p->bucket_gen, 0, sizeof(p->bucket_gen));
        for (int n = 0; n < 2000; n++) {
            uint32_t off = rnd() & 0xfffe;
            int      b   = (chain4_offset(&sv, off) & plane_mask(&sv)) >> p->bucket_shift;

            want         = 0;
            for (int i = 0; i < line_rec(CORE(&sv))->ranges; i++)
                want |= (b >= line_rec(CORE(&sv))->lo[i]) && (b <= line_rec(CORE(&sv))->hi[i]);
            p->line_skip = 1;
            p->bucket_gen[b] = 0;
            if (word)
                vgacore_writew(0xa0000 + off, 0x1234, &sv);
            else
                vgacore_write(0xa0000 + off, 0x12, &sv);
            if ((p->bucket_gen[b] != p->line_ctr) || (p->line_skip != !want)) {
                CHECK(0, "word %d: write at %04x, block %d: gen %d, skip %d", word, off, b, (int) p->bucket_gen[b], p->line_skip);
                break;
            }
        }
        CHECK(1, "marks");
    }
}

/* vga_window (cpu.h): what compiled code does with a write to A0000-AFFFF
   while vgacore_window_set() lets it, against the handlers, in random states
   of the registers that matter. Memory, block marks and cycles must be the
   same; the font marks may cover more, and the current line must be drawn. */
/* A card's drawing thread marks its writes while the CPU's register writes run
   recalctimings: the size of the memory blocks must never change under it (it
   was counted up from 0 in place, and a mark in between wrote far past
   bucket_gen[]). */
static atomic_int marks_stop;
static atomic_int marks_seen;

static void *
marks_thread(void *arg)
{
    const vgacore_priv_t *p      = arg;
    const volatile int   *bucket = &p->bucket_shift;
    const volatile int   *font   = &p->font_shift;
    const int             b      = *bucket;
    const int             f      = *font;
    int                   bad    = 0;

    atomic_store(&marks_seen, 1);
    while (!atomic_load_explicit(&marks_stop, memory_order_relaxed))
        bad += (*bucket != b) || (*font != f);
    return (void *) (intptr_t) bad;
}

static void
test_marks_and_recalc(void)
{
    vgacore_priv_t *p;
    pthread_t       th;
    void           *bad = NULL;

    setup_vram = 4 << 20;
    setup(0);
    setup_vram = 256 << 10;
    p          = core_priv(CORE(&sv));
    CHECK((((sv.vram_max >> 2) - 1) >> p->bucket_shift) == (VC_BUCKETS - 1), "blocks of %d", 1 << p->bucket_shift);
    atomic_store(&marks_stop, 0);
    atomic_store(&marks_seen, 0);
    if (pthread_create(&th, NULL, marks_thread, p)) {
        CHECK(0, "no thread");
        return;
    }
    while (!atomic_load(&marks_seen))
        ;
    for (int i = 0; i < 200000; i++)
        vgacore_recalctimings(&sv);
    atomic_store(&marks_stop, 1);
    pthread_join(th, &bad);
    CHECK(!bad, "the blocks' size changed under a drawing thread %d times", (int) (intptr_t) bad);
}

static void
test_window(void)
{
    static const uint32_t sizes[3] = { 64 << 10, 256 << 10, 1024 << 10 };
    static uint8_t        before[1024 << 10];
    static uint8_t        want[1024 << 10];
    static uint64_t       marks[VC_BUCKETS];
    static uint64_t       want_marks[VC_BUCKETS];
    static uint64_t       fonts[VC_FONT];
    static uint64_t       want_fonts[VC_FONT];
    mem_mapping_t         map       = { .write_b = vgacore_write, .write_w = vgacore_writew, .write_l = vgacore_writel, .priv = &sv };
    int                   opened[4] = { 0 };

    for (int n = 0; n < 6000; n++) {
        const uint32_t  flags = ((n % 7) == 6) ? VGACORE_EGA : (((n % 3) == 1) ? VGACORE_PACKED_C4 : 0);
        vgacore_priv_t *p;
        uint8_t        *v;
        int             ok = 1;

        setup_vram = sizes[(n / 3) % 3];
        setup(flags);
        if (n & 1)
            set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
        else
            set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
        sv.timing.write_b = 3;
        sv.timing.write_w = 5;
        sv.timing.write_l = 9;
        /* A few of the registers as a program might have them */
        for (int k = rnd() % 3; k > 0; k--) {
            switch (rnd() % 8) {
                case 0:
                    sv.gdcreg[1] = rnd() & 0x0f;
                    break;
                case 1:
                    sv.gdcreg[3] = rnd() & 0x1f;
                    break;
                case 2:
                    sv.gdcreg[5] = (sv.gdcreg[5] & ~3) | (rnd() & 3);
                    break;
                case 3:
                    sv.gdcreg[6] = rnd() & 0x0f;
                    break;
                case 4:
                    sv.gdcreg[8] = rnd();
                    break;
                case 5:
                    sv.seqregs[4] = rnd() & 0x0e;
                    break;
                case 6:
                    sv.miscout ^= 0x02;
                    break;
                default:
                    sv.write_bank = (rnd() % 20) << ((rnd() & 1) ? 16 : 12);
                    break;
            }
        }
        if (rnd() % 4)
            sv.seqregs[2] = (rnd() & 1) ? 0x0f : (1 << (rnd() & 3));
        else
            sv.seqregs[2] = rnd() & 0x0f;

        p = core_priv(CORE(&sv));
        v = sv.vram;
        for (uint32_t i = 0; i < setup_vram; i++)
            v[i] = i * 7;
        run_lines(3);
        p->line_skip = 1;
        vga_window_drop();
        vgacore_window_set(&map);
        if (!vga_window.len) {
            CHECK(p->line_skip == 1, "a window not taken changes nothing");
            continue;
        }
        CHECK(p->line_skip == 0, "the current line is drawn");
        opened[(vga_window.spread == 0) ? 0 : (vga_window.turn ? 1 : 2)]++;
        for (int i = 0; (i < 12) && ok; i++) {
            const int      size = 1 << (rnd() % 3);
            const uint32_t val  = rnd();
            const uint32_t off  = (rnd() & 0xffff) & ~(size - 1);
            uint32_t       at   = vga_window.base + off + (3 * (off & vga_window.spread)) + ((off >> 12) & vga_window.turn);
            int            cost;

            memcpy(before, v, setup_vram);
            memcpy(marks, p->bucket_gen, sizeof(marks));
            memcpy(fonts, p->font_gen, sizeof(fonts));
            cycles = 1000;
            if (size == 1)
                vgacore_write(0xa0000 + off, val, &sv);
            else if (size == 2)
                vgacore_writew(0xa0000 + off, val, &sv);
            else
                vgacore_writel(0xa0000 + off, val, &sv);
            cost = 1000 - cycles;
            memcpy(want, v, setup_vram);
            memcpy(want_marks, p->bucket_gen, sizeof(marks));
            memcpy(want_fonts, p->font_gen, sizeof(fonts));
            memcpy(v, before, setup_vram);
            memcpy(p->bucket_gen, marks, sizeof(marks));
            memcpy(p->font_gen, fonts, sizeof(fonts));

            vga_window.marks[at >> vga_window.shift] = vga_window.mark;
            for (int b = 0; b < size; b++)
                vga_window.vram[at + (b * ((vga_window.spread & 1) ? 4 : 1))] = val >> (b << 3);
            ok = (cost == vga_window.charge[size >> 1]) && !memcmp(want, v, setup_vram) && !memcmp(want_marks, p->bucket_gen, sizeof(marks)) &&
                 !memcmp(want_fonts, p->font_gen, sizeof(fonts));
            CHECK(ok, "state %d: %d bytes at %04x, place %x: cost %d for %d", n, size, off, at, vga_window.charge[size >> 1], cost);
        }
    }
    vga_window_drop();
    setup_vram = 256 << 10;
    CHECK(opened[0] && opened[1] && opened[2], "each kind of window came up: packed %d, IBM's chain 4 %d, one plane %d", opened[0], opened[1], opened[2]);
}

/* ---- Video Seven's, Headland's and NCR's parts -------------------------- */

static int      ptr_calls[2];
static int      ptr_at = -1; /* the display line the test's pointer is on */
static int      cw_calls;
static uint32_t cw_off;
static uint32_t cw_poff;
static uint32_t mr_poff;

/* A pointer of one line: dots 2 to 5 of character 1, the second half of them the inverse. */
static int
ptr_hook(svga_t *svga, int line, int draw)
{
    vgacore_t *c = CORE(svga);

    ptr_calls[draw]++;
    if (!draw) {
        c->keep_idx = (line == ptr_at);
        return c->keep_idx;
    }
    for (int i = 0; i < 4; i++) {
        uint32_t *o = vgacore_char_cell(svga, 1) + 2 + i;

        *o = vgacore_idx_rgb(svga, (i < 2) ? 0x2a : (c->line_idx[o - c->line_buf] ^ 0x3f));
    }
    return 1;
}

static void
cw_hook(svga_t *svga, uint32_t off, uint32_t poff, uint8_t planes, uint8_t val)
{
    cw_calls++;
    cw_off  = off;
    cw_poff = poff;
    for (int i = 0; i < 4; i++) {
        if (planes & (1 << i))
            svga->vram[(poff << 2) | i] = ~val;
    }
}

static void
mr_hook(svga_t *svga, uint32_t poff)
{
    (void) svga;
    mr_poff = poff;
}

/* The offsets a Video Seven card's cpu_bank makes of linear address a: bits 16 and 17 of
   it come down, 18 and 19 are the bank; the other way for odd/even's one bit. */
static void
test_ext4(void)
{
    vgacore_t *c;
    int        ok;
    int        ok2;
    uint8_t   *seen;
    uint32_t   n;

    /* What chain 4 stores is shown in order, in IBM's way, with the next two bits, and
       sequentially (in byte mode), over the four banks. */
    for (int k = 0; k < 3; k++) {
        static const int org[3] = { 0, VGACORE_V7_EXT256, VGACORE_V7_EXT256 | VGACORE_V7_SEQ4 };

        ext_arg = org[k];
        c       = ext_setup(33, 0, 1);
        if (k == 2) {
            out(0x3d4, 0x14);
            out(0x3d5, 0x00);
            out(0x3d4, 0x17);
            out(0x3d5, 0xe3);
        }
        seen = calloc(1 << 18, 1);
        ok = ok2 = 1;
        n        = 0;
        for (uint32_t off = 0; off < (1 << 20); off += 4) {
            uint32_t poff = org_chain4(c, off);
            uint32_t ma;

            if (!k && (off & 0x30000)) /* 64 KB a bank: bits 16 and 17 have no place */
                continue;
            /* The scan: 64 K doublewords in the bank, k 2 in pieces of 16 K. */
            ma = (k == 2) ? (((off >> 2) & 0x3fff) | ((off >> 2) & 0xc000) | ((off >> 2) & 0x30000)) : (((off >> 2) & 0xffff) | ((off >> 2) & 0x30000));
            ok &= poff == crtc_maddr(&sv, c, ma, 0);
            if (seen[poff & 0x3ffff]++)
                ok2 = 0;
            n++;
        }
        free(seen);
        CHECK(ok, "V7 chain 4, %d: shown where it was stored", k);
        CHECK(ok2, "V7 chain 4, %d: %u places, each once", k, n);
        CHECK(vgacore_chain4_addr(&sv, 0x40002) == ((0x10000 << 2) | 2), "V7 chain 4, %d: bank 1 at %x", k, vgacore_chain4_addr(&sv, 0x40002));
    }

    /* Odd/even, IBM's way and sequentially. */
    for (int k = 0; k < 2; k++) {
        ext_arg = k ? VGACORE_V7_SEQ2 : 0;
        c       = ext_setup(33, 0, 0);
        if (!k) {
            out(0x3d4, 0x17);
            out(0x3d5, 0xa3); /* word mode, MA15 */
        }
        ok = 1;
        for (uint32_t off = 0; off < 0x20000; off += 2) {
            uint32_t cpu = (off & 0xfffe) | (off & 0x10000);

            ok &= org_oddeven(&sv, c, cpu) == crtc_maddr(&sv, c, off >> 1, 0);
        }
        CHECK(ok, "V7 odd/even, %d: shown where it was stored", k);
        CHECK(org_oddeven(&sv, c, 0x80000) == 0x20000, "V7 odd/even, %d: bank 2 at %x", k, org_oddeven(&sv, c, 0x80000));
    }

    /* Planar: 64 KB a bank, or 128 KB. */
    ext_arg = 0;
    c       = ext_setup(33, 0, 0);
    CHECK(cpu_plane_offset(&sv, 0x41234, 0) == 0x11234, "V7 planar: bank 1 at %x", cpu_plane_offset(&sv, 0x41234, 0));
    CHECK(cpu_plane_offset(&sv, 0x11234, 0) == 0x01234, "V7 planar: A16 drops, %x", cpu_plane_offset(&sv, 0x11234, 0));
    ext_arg = VGACORE_V7_LIN128;
    c       = ext_setup(33, 0, 0);
    CHECK(cpu_plane_offset(&sv, 0x11234, 0) == 0x11234, "V7 planar, 128 KB: %x", cpu_plane_offset(&sv, 0x11234, 0));

    /* A 16-bit address counter stays in its 64 K, in the bank the start address names;
       the line compare goes to another. One of 18 bits goes on into the next bank. */
    for (int k = 0; k < 2; k++) {
        ext_arg = k;
        c       = ext_setup(34, 0, 0);
        out(0x3d4, 0x0c);
        out(0x3d5, 0xff);
        out(0x3d4, 0x0d);
        out(0x3d5, 0xfe);
        out(0x3d4, 0x18);
        out(0x3d5, 99);
        out(0x3d4, 0x07);
        out(0x3d5, 0x2e);
        out(0x3d4, 0x09);
        out(0x3d5, 0x00);
        for (int i = 0; i < 4; i++) {
            sv.vram[(0x1ffff << 2) | i] = 0xff;
            sv.vram[(0x10000 << 2) | i] = (i == 1) ? 0xff : 0;
            sv.vram[(0x20000 << 2) | i] = (i == 2) ? 0xff : 0;
            sv.vram[(0x30000 << 2) | i] = (i == 0) ? 0xff : 0;
            sv.vram[i]                  = (i == 3) ? 0xff : 0;
        }
        run_frames(2);
        CHECK((px(c->act_x + 8, c->act_y) == dac_px(0x3f)) && (px(c->act_x + 16, c->act_y) == dac_px(k ? 0x04 : 0x02)),
              "ma_wrap %d: %06x then %06x", !k, px(c->act_x + 8, c->act_y), px(c->act_x + 16, c->act_y));
        CHECK(px(c->act_x, c->act_y + 100) == dac_px(0x01), "split_hi: %06x", px(c->act_x, c->act_y + 100));
    }

    /* Characters of four dots, a byte a dot: straight, panned, and as high colour. */
    for (int k = 0; k < 6; k++) {
        int pan = (k == 1) || (k >= 4);

        ext_arg = k;
        c       = ext_setup(35, VGACORE_PACKED_C4, 0);
        out(0x3d4, 0x13);
        out(0x3d5, 0x28);
        for (int i = 0; i < 1024; i++)
            sv.vram[i] = rnd();
        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, pan ? 4 : 0);
        run_frames(2);
        ok = 1;
        for (int i = 0; i < ((k >= 2) ? 156 : 316); i++) {
            uint32_t at = (i << 1) + (pan ? 2 : 0);
            uint16_t w  = sv.vram[at] | (sv.vram[at + 1] << 8);

            ok &= px(c->act_x + i, c->act_y) == ((k >= 2) ? ((k & 1) ? video_15to32[w] : video_16to32[w]) : dac_px(sv.vram[i + (pan ? 2 : 0)]));
        }
        CHECK(ok && (c->act_w == ((k >= 2) ? 160 : 320)), "four dots a character, case %d, %d wide", k, c->act_w);
    }

    c = ext_setup(39, 0, 0);
    out(0x3d4, 0x13);
    out(0x3d5, 0x28);
    out(0x3d4, 0x17);
    out(0x3d5, 0xa3);
    out(0x3d4, 0x09);
    out(0x3d5, 0x40);
    for (uint32_t i = 0; i < 640 * 480; i++)
        sv.vram[i] = rnd();
    run_frames(2);
    ok = 1;
    for (int y = 0; y < c->act_h; y += 9) {
        for (int x = 0; x < 640; x++)
            ok &= px(c->act_x + x, c->act_y + y) == dac_px(sv.vram[y * 640 + x]);
    }
    CHECK(ok && (c->act_h >= 400), "8-bit pixels counted in words, %d lines", c->act_h);

    /* The CPU's writes through the card, and the address its latches came from. */
    c            = ext_setup(36, 0, 0);
    c->mem_write = cw_hook;
    c->mem_read  = mr_hook;
    cw_calls     = 0;
    out(0x3c4, 2);
    out(0x3c5, 5);
    vgacore_writew(0xa1234, 0x5aa5, &sv);
    CHECK((cw_calls == 2) && (cw_off == 0x1235) && (cw_poff == 0x1235), "card_write: %d calls, %x, %x", cw_calls, cw_off, cw_poff);
    CHECK((sv.vram[0x1234 << 2] == 0x5a) && !sv.vram[(0x1234 << 2) | 1] && (sv.vram[(0x1235 << 2) | 2] == 0xa5), "card_write: only its planes");
    out(0x3c5, 0x0f);
    vgacore_write(0xa2000, 0x0f, &sv); /* nothing else between the CPU and the memory */
    CHECK((cw_calls == 3) && (sv.vram[0x2000 << 2] == 0xf0), "card_write: a plain write too");
    vgacore_writew(0xa2002, 0x0ff0, &sv);
    CHECK((cw_calls == 5) && (sv.vram[0x2002 << 2] == 0x0f) && (sv.vram[0x2003 << 2] == 0xf0), "card_write: a plain word too");
    vgacore_read(0xa4321, &sv);
    CHECK(mr_poff == 0x4321, "mem_read: %x", mr_poff);

    /* The pointer's line is drawn each time, the one it left once more; the others are skipped. */
    c          = ext_setup(0, 0, 0);
    c->pointer = ptr_hook;
    for (int i = 0; i < 320 * 480; i++)
        sv.vram[i] = rnd();
    ptr_at = 100;
    vgacore_invalidate(&sv);
    run_frames(3);
    memset(ptr_calls, 0, sizeof(ptr_calls));
    run_frames(1);
    CHECK((ptr_calls[0] >= 480) && (ptr_calls[1] >= 1) && (ptr_calls[1] <= 2), "pointer: asked %d times, drawn %d", ptr_calls[0], ptr_calls[1]);
    {
        uint32_t pl = vram_planes(&sv, 100 * 80 + 1);
        int      i4 = 0;

        for (int p = 0; p < 4; p++)
            i4 |= ((pl >> (p * 8 + 3)) & 1) << p; /* dot 4 */
        CHECK(px(c->act_x + 10, c->act_y + 100) == dac_px(0x2a), "pointer: its colour, %06x", px(c->act_x + 10, c->act_y + 100));
        CHECK(px(c->act_x + 12, c->act_y + 100) == dac_px(sv.attrregs[i4] ^ 0x3f), "pointer: the inverse of index %02x", sv.attrregs[i4]);
        ptr_at = 300;
        run_frames(1);
        CHECK(px(c->act_x + 12, c->act_y + 100) == dac_px(sv.attrregs[i4]), "pointer: the line it left is drawn again");
        CHECK(px(c->act_x + 10, c->act_y + 300) == dac_px(0x2a), "pointer: on its new line");
        ptr_at = -1;
        run_frames(1);
        pl = vram_planes(&sv, 300 * 80 + 1);
        i4 = 0;
        for (int p = 0; p < 4; p++)
            i4 |= ((pl >> (p * 8 + 5)) & 1) << p; /* dot 2 */
        CHECK(px(c->act_x + 10, c->act_y + 300) == dac_px(sv.attrregs[i4]), "pointer: off");
    }

    /* Text: the third byte of a character, the inverting cursor. */
    for (int k = 0; k < 3; k++) {
        static const uint8_t lit[6] = { 0x00, 0x80, 0x40, 0x20, 0x10, 0x81 };

        ext_arg = k;
        c       = ext_setup(37, 0, 0);
        set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
        in(0x3da);
        out(0x3c0, 0x33);
        out(0x3c0, 8);
        out(0x3d4, 0x14);
        out(0x3d5, 12);
        out(0x3d4, 0x0a);
        out(0x3d5, (k == 2) ? 5 : 0x20);
        for (int i = 0; i < 6; i++) {
            sv.vram[i << 3]       = 0x41;
            sv.vram[(i << 3) | 1] = 0x07;
            sv.vram[(i << 3) | 3] = (k == 2) ? 0 : lit[i];
        }
        for (int r = 0; r < 16; r++)
            sv.vram[((0x41 * 32 + r) << 2) | 2] = 0x3c;
        run_frames(2);
        ok = 1;
        for (int i = 0; i < 6; i++) {
            for (int r = 0; r < 16; r++) {
                for (int d = 0; d < 8; d++) {
                    int on = (0x3c >> (7 - d)) & 1;

                    if (!k && (r == 12))
                        on |= (lit[i] >> (7 - d)) & 1;
                    if (k == 1) {
                        if (((lit[i] & 0x80) && (r == 12)) || ((lit[i] & 0x20) && (r == 3)))
                            on = 1;
                        else if (lit[i] & 0x40)
                            on = !on;
                    }
                    if ((k == 2) && !i && (r >= 5) && (r <= 14) && c->cursor_blink_on)
                        on = !on;
                    if ((k == 1) && (lit[i] & 0x10)) /* blinks */
                        continue;
                    ok &= px(c->act_x + i * 9 + d, c->act_y + r) == dac_px(on ? 7 : 0);
                }
            }
        }
        CHECK(ok, "text variant %d", k);
    }

    /* Both character maps in another 64 K, and no pointer over a screen turned off. */
    c = ext_setup(38, 0, 0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    out(0x3c4, 3);
    out(0x3c5, 0x04); /* map A 1, map B 0 */
    sv.vram[0] = sv.vram[8]                       = 0x41;
    sv.vram[1]                                    = 0x07;
    sv.vram[9]                                    = 0x0f;
    sv.vram[((0x10000 + 0x41 * 32) << 2) | 2]     = 0x80;
    sv.vram[((0x14000 + 0x41 * 32) << 2) | 2]     = 0x40;
    in(0x3da);
    out(0x3c0, 0x33);
    out(0x3c0, 8);
    out(0x3d4, 0x0a);
    out(0x3d5, 0x20);
    run_frames(2);
    CHECK((px(c->act_x, c->act_y) == dac_px(7)) && (px(c->act_x + 10, c->act_y) == dac_px(0x3f)), "font_hi: %06x %06x",
          px(c->act_x, c->act_y), px(c->act_x + 10, c->act_y));
    c          = ext_setup(0, 0, 0);
    c->pointer = ptr_hook;
    ptr_at     = 10;
    out(0x3c4, 1);
    out(0x3c5, 0x21);
    ptr_calls[1] = 0;
    run_frames(2);
    CHECK(!ptr_calls[1], "pointer: not over a blanked screen");
    ptr_at = -1;
}

/* What the Chips & Technologies cards need of the core. */
static void
test_ct(void)
{
    vgacore_t *c;

    for (ext_arg = 3; ext_arg <= 4; ext_arg++) {
        int fg = (ext_arg == 3) ? 1 : 7;

        c = ext_setup(40, 0, 0);
        out(0x3d4, 0x17);
        out(0x3d5, 0xa3); /* word mode */
        sv.vram[0]                 = 0x80; /* address 0: plane 0, dots 0-7; plane 1, 8-15 */
        sv.vram[1]                 = 0x41;
        sv.vram[2]                 = 0xff; /* planes 2 and 3 (the font) show nowhere */
        sv.vram[3]                 = 0xff;
        sv.vram[(2 << 2) | 0]      = 0x01; /* the next address, dot 23 */
        sv.vram[((45 * 2) << 2)]   = 0x80; /* the next row */
        run_frames(2);
        CHECK(px(c->act_x, c->act_y) == dac_px(fg) && px(c->act_x + 1, c->act_y) == dac_px(0), "2 colours, %d: plane 0 first, colour %08x", ext_arg, px(c->act_x, c->act_y));
        CHECK(px(c->act_x + 8, c->act_y) == dac_px(0) && px(c->act_x + 9, c->act_y) == dac_px(fg) && px(c->act_x + 15, c->act_y) == dac_px(fg), "2 colours, %d: then plane 1", ext_arg);
        CHECK(px(c->act_x + 16, c->act_y) == dac_px(0) && px(c->act_x + 23, c->act_y) == dac_px(fg), "2 colours, %d: 16 dots an address", ext_arg);
        CHECK(px(c->act_x, c->act_y + 1) == dac_px(fg) && px(c->act_x + 16, c->act_y + 1) == dac_px(0), "2 colours, %d: a row of 45 addresses", ext_arg);
        /* A write into a picture that stands still shows. */
        vgacore_write(0xa0000, 0x00, &sv);
        sv.vram[0] = 0x80;
        run_frames(2);
        vgacore_write(0xa0000, 0x7f, &sv);
        run_frames(2);
        CHECK(px(c->act_x, c->act_y) == dac_px(0) && px(c->act_x + 1, c->act_y) == dac_px(fg), "2 colours, %d: a later write is drawn", ext_arg);
    }

    c = ext_setup(41, 0, 0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    for (int i = 0; i < 80; i++) {
        sv.vram[i << 3]       = 0x41;
        sv.vram[(i << 3) | 1] = (i & 1) ? 0x0e : 0x05;
    }
    sv.vram[((0 * 256 + 0x41) << 2) | 2] = 0x80;
    sv.vram[((3 * 256 + 0x41) << 2) | 2] = 0x40;
    run_frames(2);
    CHECK(px(c->act_x, c->act_y) == dac_px(0x05) && px(c->act_x + 1, c->act_y) == dac_px(0), "font_rows: row 0 at byte 41h: %08x", px(c->act_x, c->act_y));
    CHECK(px(c->act_x, c->act_y + 3) == dac_px(0) && px(c->act_x + 1, c->act_y + 3) == dac_px(0x05), "font_rows: row 3 at 341h");
    CHECK(px(c->act_x + 9, c->act_y) != dac_px(0), "font_rows: one map for both halves of the colours");

    /* The window at B0000h is 32 KB, or 64 KB with both pages of a Hercules card. */
    for (ext_arg = 0; ext_arg < 2; ext_arg++) {
        ext_setup(42, 0, 0);
        out(0x3ce, 0x06);
        out(0x3cf, 0x08); /* B0000h, no odd/even */
        out(0x3c4, 0x02);
        out(0x3c5, 0x0f);
        sv.vram[0x8010 << 2] = 0x11;
        sv.vram[0x10 << 2]   = 0x11;
        vgacore_write(0xb0010, 0x77, &sv);
        vgacore_write(0xb8010, 0x88, &sv);
        CHECK(sv.vram[0x10 << 2] == 0x77, "B0000h window %d: the first page takes writes", ext_arg);
        CHECK(sv.vram[0x8010 << 2] == (ext_arg ? 0x88 : 0x11), "B0000h window %d: the second page: %02x", ext_arg, sv.vram[0x8010 << 2]);
        vgacore_writew(0xb8010, 0x9999, &sv);
        CHECK(sv.vram[0x8010 << 2] == (ext_arg ? 0x99 : 0x11), "B0000h window %d: the second page, words", ext_arg);
        CHECK((vgacore_read(0xb8010, &sv) == 0x99) == ext_arg, "B0000h window %d: the second page read", ext_arg);
    }
}

/* A CRTC with all registers 0 makes hundreds of thousands of frames a second:
   at most 500 are shown; every frame of a real mode is. */
static void
test_frame_limit(void)
{
    static const uint8_t zero[25] = { 0 };
    uint64_t             t;
    int                  b;

    setup(0);
    set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
    run_frames(2);
    b = blits;
    run_lines(CORE(&sv)->vtotal * 20);
    CHECK((blits - b) == 20, "mode 13h: %d of 20 frames shown", blits - b);

    out(0x3d4, 0x11);
    out(0x3d5, 0x00); /* CR00-CR07 unlocked */
    set_mode(0x01, mode13_seq, zero, mode13_attr, mode13_gc);
    run_lines(1000);
    CHECK(CORE(&sv)->vtotal < 8, "CRTC 0: %d lines a frame", CORE(&sv)->vtotal);
    t = CORE(&sv)->line_start_full;
    b = blits;
    run_lines(40000);
    t = (CORE(&sv)->line_start_full - t) / TIMER_USEC;
    CHECK((blits - b) <= (int) (t / 2000 + 1), "CRTC 0: %d frames shown in %d us", blits - b, (int) t);
    CHECK((blits - b) >= (int) (t / 4000), "CRTC 0: only %d frames shown in %d us", blits - b, (int) t);
}

/* Random register and memory traffic, the same with lines skipped as unchanged
   and with every line drawn (BEIGE_VGA_NO_SKIP): the pictures must be the same
   at every step, whatever the registers, a card's extensions and the place on
   the line the changes come at. */
static uint32_t trf_x;
static int      rnd_ext[26];

static uint32_t
trf(void)
{
    trf_x ^= trf_x << 13;
    trf_x ^= trf_x >> 17;
    trf_x ^= trf_x << 5;
    return trf_x;
}

static void
rnd_hook(svga_t *svga)
{
    vgacore_t *c = CORE(svga);
    const int *x = rnd_ext;

    c->ext.pix8       = x[0];
    c->ext.hicolor    = x[1];
    c->ext.mem_org    = x[2];
    c->ext.org_v7     = x[3];
    c->ext.ma_wrap    = x[4];
    c->ext.ma_mask    = x[5] ? 0x3ffff : 0xffffffff;
    c->ext.xattr      = x[6];
    c->ext.ol_row     = x[7];
    c->ext.cur_steady = x[8];
    c->ext.cur_xor    = x[9];
    c->ext.font_plane = x[10];
    c->ext.font_sel   = x[11];
    c->ext.rows_x2    = x[12];
    c->ext.no_border  = x[13];
    c->ext.pix4p      = x[14];
    c->ext.pix2       = x[15];
    c->ext.start_hi   = x[16] << 16;
    c->ext.cursor_hi  = x[16] << 16;
    c->ext.ilace      = x[17];
    c->ext.oe_page    = x[18];
    c->ext.row_step   = x[19];
    c->ext.font_rows  = x[20];
    c->ext.pan_lo     = x[21];
    c->ext.pan_add    = x[22];
    if (x[0] == 2)
        c->dots = 4;
}

static void
rnd_new_ext(void)
{
    static const int depth[5] = { 0, 15, 16, 24, 32 };
    int             *x        = rnd_ext;

    memset(rnd_ext, 0, sizeof(rnd_ext));
    switch (trf() % 5) {
        case 0:
            x[0] = 1 + (trf() % 3);
            x[1] = depth[trf() % 5];
            break;
        case 1:
            x[14] = 1 + (trf() & 1);
            break;
        case 2:
            x[15] = 1 + (trf() & 3);
            break;
        default:
            break;
    }
    x[2] = trf() % 6;
    x[3] = (x[2] == 5) ? (int) (trf() & 0x0f) : 0;
    x[4] = trf() & 1;
    x[5] = trf() & 1;
    x[6] = (trf() & 3) ? 0 : (int) (trf() % 3);
    x[7] = trf() & 31;
    for (int i = 8; i < 14; i++)
        x[i] = (trf() & 3) ? 0 : (int) (trf() & ((i == 10) ? 3 : ((i == 11) ? 7 : 1)));
    x[16] = trf() & 3;
    x[17] = !(trf() & 3);
    x[18] = trf() & 1;
    x[19] = (trf() & 3) ? 0 : (int) (trf() % 100);
    x[20] = !(trf() & 3);
    x[21] = (trf() & 3) ? 0 : (int) (trf() % 3);
    x[22] = !(trf() & 3);
}

/* One round; a hash of the picture after each step in hash[]. */
static void
rnd_round(int round, uint64_t *hash, int steps)
{
    static const uint8_t crtcs[8] = { 10, 11, 12, 13, 14, 15, 15, 19 };
    static const uint8_t geo[6]   = { 8, 9, 0x14, 0x17, 0x18, 7 };
    int                  kind;
    uint32_t             near;

    trf_x      = 0x9e3779b9u * (uint32_t) (round + 1);
    kind       = trf() % 3; /* VGA, EGA, a card */
    setup_vram = ((kind == 2) ? 512 : 256) << 10;
    setup((kind == 1) ? VGACORE_EGA : 0);
    for (int i = 0; i < 256; i++)
        sv.pallook[i] = trf() & 0xffffff;
    for (uint32_t i = 0; i < sv.vram_max; i += 4) {
        uint32_t v = trf();
        memcpy(&sv.vram[i], &v, 4);
    }
    memset(rnd_ext, 0, sizeof(rnd_ext));
    if (kind == 2) {
        CORE(&sv)->timing_hook = rnd_hook;
        rnd_new_ext();
    }
    switch (trf() % 3) {
        case 0:
            set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
            break;
        case 1:
            set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
            break;
        default:
            set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
            break;
    }
    vgacore_recalctimings(&sv);
    run_frames(2);
    near = trf() & 0x7fff;

    for (int s = 0; s < steps; s++) {
        uint64_t h   = 14695981039346656037ULL;
        int      ops = trf() % ((trf() & 3) ? 4 : 40);

        if (trf() & 1)
            tsc += (line_time(CORE(&sv)) >> 32) * (trf() & 255) / 300;
        for (int k = 0; k < ops; k++) {
            uint32_t t    = trf() % 100;
            uint32_t win  = sv.gdcreg[6] & 0x0c;
            uint32_t a    = ((win == 0x0c) ? 0xb8000 : ((win == 8) ? 0xb0000 : 0xa0000)) + ((near + (trf() & 0x3ff)) & 0x7fff);
            int      crt  = (sv.miscout & 1) ? 0x3d4 : 0x3b4;
            int      i;

            if (t < 25)
                vgacore_write(a, trf(), &sv);
            else if (t < 50)
                ((trf() & 1) ? (void) vgacore_writel(a, trf(), &sv) : vgacore_writew(a, trf(), &sv));
            else if (t < 55)
                (void) ((trf() & 1) ? vgacore_readl(a, &sv) : vgacore_readw(a, &sv));
            else if (t < 62) {
                i = trf() % 5;
                out(0x3ce, i);
                out(0x3cf, trf());
            } else if (t < 66) {
                out(0x3c4, 2);
                out(0x3c5, trf());
            } else if (t < 78) {
                i = crtcs[trf() & 7];
                out(crt, i);
                out(crt + 1, (i == 14) ? 0 : ((i < 12) ? (trf() & 0x1f) : trf()));
            } else if (t < 82) {
                i = geo[trf() % 6];
                out(crt, i);
                out(crt + 1, sv.crtc[i] ^ (1 << (trf() & 7)));
            } else if (t < 86) {
                in(crt + 6);
                out(0x3c0, trf() % 21);
                out(0x3c0, trf() & 0x3f);
                out(0x3c0, 0x20);
            } else if (t < 89)
                set_dac(trf() & 255, trf(), trf(), trf());
            else if (t < 92) {
                out(0x3c4, 1);
                out(0x3c5, sv.seqregs[1] ^ (1 << (trf() % 6)));
            } else if (t < 94)
                out(0x3c2, sv.miscout ^ (1 << (trf() & 7)) ^ 0);
            else if ((t < 96) && (kind == 2)) {
                vgacore_catch_up(&sv);
                rnd_new_ext();
                vgacore_recalctimings(&sv);
            } else
                in(crt + 6);
        }
        run_lines((trf() & 3) ? (trf() % 12) : (trf() % 1200));
        for (int i = 0; i < (900 * 2048); i++)
            h = (h ^ pix[i]) * 0x100000001b3ULL;
        hash[s] = h;
    }
}

#define RND_ROUNDS 24
#define RND_STEPS  30

static void
test_random(void)
{
    static uint64_t want[RND_STEPS];
    static uint64_t got[RND_STEPS];

    for (int r = 0; r < RND_ROUNDS; r++) {
        int bad = -1;

        putenv("BEIGE_VGA_NO_SKIP=1");
        rnd_round(r, want, RND_STEPS);
        putenv("BEIGE_VGA_NO_SKIP=");
        rnd_round(r, got, RND_STEPS);
        for (int s = 0; (s < RND_STEPS) && (bad < 0); s++) {
            if (want[s] != got[s])
                bad = s;
        }
        CHECK(bad < 0, "random traffic, round %d: skipping lines changes the picture at step %d", r, bad);
    }
    setup_vram = 256 << 10;
}

/* Registers changed in the middle of a line. */
static void
test_mid_line(void)
{
    uint64_t t;
    int      y;

    /* A line about to be skipped as unchanged, and a card recalculating its
       timings half way: the rest of the line is drawn the new way. */
    memset(rnd_ext, 0, sizeof(rnd_ext));
    setup(0);
    CORE(&sv)->timing_hook = rnd_hook;
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    set_dac(0x3f, 10, 20, 30);
    set_dac(0xff, 40, 50, 60);
    memset(sv.vram, 0xff, sv.vram_max);
    run_frames(3);
    while (CORE(&sv)->vc != 100)
        run_lines(1);
    y = CORE(&sv)->line_y;
    t = line_time(CORE(&sv)) >> 32;
    tsc += t / 2;
    rnd_ext[0] = 1; /* 256 colours: FFh, not 0Fh */
    vgacore_recalctimings(&sv);
    run_lines(1);
    CHECK(pix[(y * 2048) + CORE(&sv)->act_x + 600] == sv.pallook[0xff], "mid-line recalculation: the skipped line shows %08x, not %08x",
          pix[(y * 2048) + CORE(&sv)->act_x + 600], sv.pallook[0xff]);

    /* From 8 to 9 dots a character half way: black in the gap, not an earlier line. */
    setup(0);
    set_mode(0xe3, mode12_seq, mode12_crtc, mode12_attr, mode12_gc);
    memset(sv.vram, 0xff, sv.vram_max);
    vgacore_invalidate(&sv);
    run_frames(2);
    while (CORE(&sv)->vc != 100)
        run_lines(1);
    y = CORE(&sv)->line_y;
    tsc += t / 4;
    out(0x3c4, 1);
    out(0x3c5, sv.seqregs[1] & ~1);
    {
        int d   = CORE(&sv)->drawn_chars;
        int col = (d - CORE(&sv)->vis_hstart + CORE(&sv)->htotal) % CORE(&sv)->htotal;

        run_lines(1);
        CHECK((d > 4) && (d < 70), "mid-line width change: at character %d", d);
        CHECK(pix[(y * 2048) + (col * 9) - 1] == 0, "mid-line width change: the gap shows %08x", pix[(y * 2048) + (col * 9) - 1]);
        CHECK(pix[(y * 2048) + (col * 9)] != 0, "mid-line width change: nothing after the gap");
    }
}

/* Preferences > Cores, and the environment variable over it. */
/* What panning shows of the character after the last, and blanked characters
   when the layout changes within a line. */
static void
test_line_ends(void)
{
    vgacore_t *c;
    uint32_t   on;
    int        y;
    int        hs;

    setup(0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
    c = CORE(&sv);
    set_dac(0x07, 42, 42, 42);
    for (int i = 0; i < 200; i++)
        vgacore_write(0xb8001 + i * 2, 0x07, &sv);
    in(0x3da);
    out(0x3c0, 0x33);
    out(0x3c0, 0x03);
    out(0x3d4, 0x0f);
    out(0x3d5, 80);
    while (!c->cursor_blink_on)
        run_frames(1);
    run_frames(2);
    y  = c->act_y + 13;
    on = px(c->act_x + 719, y);
    while (c->cursor_blink_on)
        run_frames(1);
    run_frames(1);
    CHECK((on == makecol32(170, 170, 170)) && (px(c->act_x + 719, y) == makecol32(0, 0, 0)),
          "the cursor blinks in the character panned in: %06x %06x", on, px(c->act_x + 719, y));
    while (!c->cursor_blink_on)
        run_frames(1);
    run_frames(2);
    out(0x3d4, 0x0f);
    out(0x3d5, 160);
    run_frames(1);
    CHECK(px(c->act_x + 719, y) == makecol32(0, 0, 0), "... and leaves it");

    out(0x3d4, 0x11);
    out(0x3d5, 0x0e);
    out(0x3d4, 0x00);
    out(0x3d5, 0x5c);
    run_frames(1);
    hs = c->vis_hstart;
    run_lines((c->vtotal - c->vc + 20) % c->vtotal);
    for (int i = 0; i < 2000; i++)
        c->line_buf[i] = 0x123456;
    tsc = (uint64_t) ((c->line_start_full + (uint128_t) (line_time(c) * 3 / 4)) >> 32);
    out(0x3c4, 0x01);
    out(0x3c5, 0x08);
    CHECK((hs > 0) && (c->drawn_chars > hs) && !c->line_buf[(97 - hs) * 9] && !c->line_buf[97 * 9 - 1],
          "blanked characters (%d) are black after a change of clock: %06x", hs, c->line_buf[(97 - hs) * 9]);
}

/* What a frame buffer shows at x, y. */
static uint32_t
fb_px(int bits, uint32_t start, int x, int y)
{
    uint32_t a = start + (uint32_t) y * fb_pitch;
    uint32_t v;

    if (bits == 4) {
        const uint8_t *b = &sv.vram[a + (x >> 3) * 4];

        v = 0;
        for (int p = 0; p < 4; p++)
            v |= ((b[p] >> (7 - (x & 7))) & 1) << p;
        return dac_px(sv.attrregs[v]);
    }
    a += x * ((bits + 7) >> 3);
    memcpy(&v, &sv.vram[a], 4);
    return (bits == 8) ? dac_px(v & 0xff) : ((bits <= 16) ? ((bits == 15) ? video_15to32 : video_16to32)[v & 0xffff] : (v & 0xffffff));
}

static int
fb_shown(const vgacore_t *c, int bits, uint32_t start)
{
    for (int y = 0; y < 200; y++) {
        for (int x = 0; x < 320; x++) {
            if (px(c->act_x + x, c->act_y + y) != fb_px(bits, start, x, y))
                return 0;
        }
    }
    return 1;
}

static void
test_frame_buffer(void)
{
    static const int kinds[] = { 4, 8, 15, 16, 24, 32 };

    for (int k = 0; k < 6; k++) {
        const int  bits = kinds[k];
        const int  n    = (bits + 7) >> 3;
        vgacore_t *c;
        uint32_t   a;

        ext_arg  = bits;
        fb_pitch = (bits == 4) ? (41 * 4) : (323 * n);
        fb_at    = (bits == 4) ? 8 : (3 * n);
        c        = ext_setup(75, VGACORE_PACKED_C4, 0);
        for (uint32_t i = 0; i < sv.vram_max; i++)
            sv.vram[i] = (uint8_t) ((i * 2654435761u) >> 23);
        in(0x3da);
        for (int i = 0; i < 16; i++) {
            out(0x3c0, i);
            out(0x3c0, i);
        }
        out(0x3c0, 0x20);
        vgacore_invalidate(&sv);
        run_frames(3);
        CHECK(c->act_w == 320 && c->act_h == 200, "frame buffer %d: %dx%d", bits, c->act_w, c->act_h);
        CHECK(fb_shown(c, bits, fb_at), "frame buffer %d: the bytes in their places", bits);

        /* The CRTC's, sequencer's and graphics controller's modes don't matter. */
        out(0x3d4, 0x11);
        out(0x3d5, 0x0e);
        for (int i = 0; i < 0x19; i++) {
            if (i == 0x11)
                continue;
            out(0x3d4, i);
            out(0x3d5, (uint8_t) (0x5d * i + 0x24));
        }
        out(0x3c4, 4);
        out(0x3c5, 2);
        out(0x3ce, 5);
        out(0x3cf, 0x23);
        out(0x3ce, 6);
        out(0x3cf, 4);
        in(0x3da);
        out(0x3c0, 0x30);
        out(0x3c0, 0x09); /* no blink either */
        for (int f = 0; f < 2; f++) {
            blink_frame(!f);
            CHECK(c->act_w == 320 && c->act_h == 200 && fb_shown(c, bits, fb_at), "frame buffer %d: not by the VGA's registers", bits);
        }
        run_frames(1);

        /* A write, marked, shows the next frame. */
        a = fb_at + fb_pitch * 100 + ((bits == 4) ? 80 : (20 * n));
        sv.vram[a] ^= 0xff;
        vgacore_mark(&sv, a);
        run_frames(1);
        CHECK(fb_shown(c, bits, fb_at), "frame buffer %d: a write shows", bits);

        /* A new start waits for the retrace. */
        a = fb_at + fb_pitch * 7 + ((bits == 4) ? 4 : n);
        run_lines((c->vtotal - c->vc + 60) % c->vtotal);
        c->ext.fb_start = a;
        run_lines(c->vdispend - c->vc);
        CHECK(fb_shown(c, bits, fb_at), "frame buffer %d: the old start to the end of the frame", bits);
        fb_at = a;
        run_frames(2);
        CHECK(fb_shown(c, bits, fb_at), "frame buffer %d: then the new one", bits);
        out(0x3c4, 1);
        out(0x3c5, sv.seqregs[1] | 0x20);
        run_frames(2);
        CHECK(px(c->act_x + 5, c->act_y + 5) == 0 && px(c->act_x + 200, c->act_y + 99) == 0, "frame buffer %d: the screen off", bits);
    }
    ext_arg = 0;
}

static void
test_core_choice(void)
{
    putenv("BEIGE_VGA_LEGACY_CORE=");
    vga_legacy_core = 0;
    CHECK(!vgacore_legacy_forced(), "core choice: the new one by default");
    vga_legacy_core = 1;
    CHECK(vgacore_legacy_forced(), "core choice: the preference picks the old one");
    putenv("BEIGE_VGA_LEGACY_CORE=0");
    CHECK(!vgacore_legacy_forced(), "core choice: the variable set to 0 wins over the preference");
    vga_legacy_core = 0;
    putenv("BEIGE_VGA_LEGACY_CORE=1");
    CHECK(vgacore_legacy_forced(), "core choice: the variable set to 1 picks the old one");
    putenv("BEIGE_VGA_LEGACY_CORE=");
}

/* A card's 320 pixels on 400 lines or more, or 400 on 600 scanned twice: out twice as wide, the pointer too. */
static struct {
    int chars, lines, twice, pix8, hicolor, hmul, skip;
} wide_mode;

static void
wide_mode_hook(svga_t *svga)
{
    vgacore_t *c = CORE(svga);

    c->htotal       = wide_mode.chars * 5 / 4;
    c->hdispend     = wide_mode.chars;
    c->hblank_start = wide_mode.chars + 1;
    c->hblank_end   = (c->htotal - 2) & c->hblank_end_mask;
    c->vdispend     = wide_mode.lines;
    c->vtotal       = wide_mode.lines + 40;
    c->vsync_start  = wide_mode.lines + 10;
    c->vblank_start = wide_mode.lines;
    c->vblank_end   = (wide_mode.lines + 38) & c->vblank_end_mask;
    c->dscan        = wide_mode.twice;
    c->ext.pix8     = wide_mode.pix8;
    c->ext.hicolor  = wide_mode.hicolor;
    c->ext.hmul     = wide_mode.hmul;
    c->ext.dot_skip = wide_mode.skip;
}

static int
wide_mode_pointer(svga_t *svga, int line, int draw)
{
    const vgacore_t *c = CORE(svga);

    if (line != 100)
        return 0;
    if (draw) {
        uint32_t *o = vgacore_char_cell(svga, 80 / (c->dots * c->dot_div));

        if (o != NULL)
            *o = 0x123456; /* dot 80 */
    }
    return 1;
}

static void
test_wide_lowres(void)
{
    static const struct {
        const char *what;
        int         chars, lines, twice, pix8, hicolor, hmul, skip;
        int         w, shown;
    } m[] = {
        { "320x480, 8 bpp", 40, 480, 1, 1, 0, 1, 0, 320, 640 },
        { "320x400, 8 bpp, 16 pixels a character", 20, 400, 1, 1, 0, 2, 0, 320, 640 },
        { "320x480, 16 bpp", 40, 480, 1, 3, 16, 1, 0, 320, 640 },
        { "320x480, 16 bpp, a byte a dot", 80, 480, 1, 1, 16, 1, 2, 320, 640 },
        { "320x480, 24 bpp, not scanned twice", 40, 480, 0, 3, 24, 1, 0, 320, 640 },
        { "400x600, 8 bpp, scanned twice", 50, 600, 1, 1, 0, 1, 0, 400, 800 },
        { "400x600, 8 bpp, not scanned twice", 50, 600, 0, 1, 0, 1, 0, 400, 400 },
        { "320x384, 8 bpp", 40, 384, 1, 1, 0, 1, 0, 320, 320 },
        { "640x480, 8 bpp", 80, 480, 0, 1, 0, 1, 0, 640, 640 },
        { "512x480, 8 bpp", 64, 480, 0, 1, 0, 1, 0, 512, 512 },
        { "320x480, 16 colours", 40, 480, 1, 0, 0, 1, 0, 320, 320 },
    };
    static uint32_t one[1024 * 2];

    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        vgacore_t *c = ext_setup(0, 0, 0);
        uint64_t   line;
        int        at;

        wide_mode.chars   = m[i].chars;
        wide_mode.lines   = m[i].lines;
        wide_mode.twice   = m[i].twice;
        wide_mode.pix8    = m[i].pix8;
        wide_mode.hicolor = m[i].hicolor;
        wide_mode.hmul    = m[i].hmul;
        wide_mode.skip    = m[i].skip;
        c->timing_hook    = wide_mode_hook;
        c->pointer        = wide_mode_pointer;
        for (uint32_t k = 0; k < sv.vram_max; k++)
            sv.vram[k] = (uint8_t) ((k * 2654435761u) >> 24);

        disable_doubling = 1;
        vgacore_recalctimings(&sv);
        vgacore_invalidate(&sv);
        run_frames(2);
        line = c->char_ticks * c->htotal;
        CHECK((c->act_w == m[i].w) && (mon.mon_xsize == m[i].w) && (mon.mon_ysize == m[i].lines), "%s, doubling off: %d, %dx%d", m[i].what,
              c->act_w, mon.mon_xsize, mon.mon_ysize);
        for (int x = 0; x < m[i].w; x++) {
            one[x]        = px(c->act_x + x, c->act_y + 100);
            one[1024 + x] = px(c->act_x + x, c->act_y + 51);
        }
        at = 80 / (m[i].skip ? m[i].skip : 1);
        CHECK(one[at] == 0x123456, "%s: the pointer: %06x", m[i].what, one[at]);

        disable_doubling = 0;
        vgacore_recalctimings(&sv);
        vgacore_invalidate(&sv);
        run_frames(2);
        CHECK((mon.mon_xsize == m[i].shown) && (mon.mon_ysize == m[i].lines), "%s: %dx%d", m[i].what, mon.mon_xsize, mon.mon_ysize);
        CHECK(mon.mon_overscan_x == ((c->out_w - m[i].w) * (m[i].shown / m[i].w)), "%s: a border of %d", m[i].what, mon.mon_overscan_x);
        CHECK(line == (c->char_ticks * c->htotal), "%s: the line's time changed", m[i].what);
        if (mon.mon_xsize == m[i].shown) {
            const int n   = m[i].shown / m[i].w;
            int       bad = 0;

            for (int x = 0; x < m[i].shown; x++) {
                bad += pix[(c->act_y + 100) * 2048 + c->act_x * n + x] != one[x / n];
                bad += pix[(c->act_y + 51) * 2048 + c->act_x * n + x] != one[1024 + x / n];
            }
            CHECK(!bad, "%s: %d pixels wrong", m[i].what, bad);
        }
    }
}

int
main(void)
{
    test_frame_limit();
    test_write_model();
    test_write_marks();
    test_marks_and_recalc();
    test_window();
    test_draw_shortcuts();
    test_ext();
    test_ext2();
    test_ext3();
    test_ext4();
    test_wide_lowres();
    test_ct();
    test_ksc5601();
    test_dac_ports();
    test_mode3_geometry();
    test_mode3_text();
    test_ninth_dot();
    test_cursor();
    test_write_modes();
    test_mode12_pixels();
    test_mode13();
    test_ibm_vga();
    test_line_compare();
    test_status_and_irq();
    test_underline();
    test_overscan_colour();
    test_preset_row_scan();
    test_retrace_end();
    test_catch_up();
    test_ega_mode10();
    test_ega_lightpen();
    test_ega_mode10_64k();
    test_ega_status_lines();
    test_ega_attr_3c1();
    test_attr_past_14();
    test_ega_absent_memory();
    test_line_skip();
    test_graphics_blink();
    test_mid_line();
    test_line_ends();
    test_frame_buffer();
    test_random();
    test_core_choice();
    test_card_hooks();
    test_bad_clock();
    test_svga_banks();
    test_mach32();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
