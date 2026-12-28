/*
 * Beige: the Oak Warp 5's 3D engine (vid_oak_spitfire_3d.c) on its own.
 *
 * The edge list is what Oak's Windows driver of February 1998 makes for a
 * 640x480 window with one triangle, (100,50) (300,60) (150,200). The records
 * are made here, so that the picture is known.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include "vid_oak_spitfire.h"

#define VRAM   0x400000
#define TARGET 0x000000
#define PITCH  1280
#define EDGES  0x264400
#define TABLE  0x260000
#define CACHE  0x260400
#define TEX    0x300000

static uint8_t    host[0x20000]; /* system memory: records at 1000h, edges at 10000h */
static spitfire_t spf;
static int        failed;
static int        irqs;
static struct {
    pc_timer_t *t;
    void (*cb)(void *);
    void *p;
    int   on;
} timers[2];
static int num_timers;

static int released;

void     spitfire_log(int lvl, const char *fmt, ...) { (void) lvl; (void) fmt; }
void     spitfire_mark(spitfire_t *s, uint32_t a, int len) { (void) s; (void) a; (void) len; }
void     spitfire_update_irq(spitfire_t *s) { irqs += !!spitfire_3d_irq(s); }
void     spitfire_cop_release(spitfire_t *s) { released += !spitfire_3d_waiting(s); }
uint32_t plat_get_ticks(void) { return 0; }
void
dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int size)
{
    (void) size;
    for (uint32_t i = 0; i < n; i++)
        d[i] = (a + i < sizeof(host)) ? host[a + i] : 0xff;
}
/* No threads: the caller finds all the strips left to do. */
thread_t *thread_create_named(void (*f)(void *), void *p, const char *n) { (void) f; (void) n; free(p); return NULL; }
int       thread_wait(thread_t *t) { (void) t; return 0; }
event_t  *thread_create_event(void) { return NULL; }
void      thread_set_event(event_t *e) { (void) e; }
void      thread_reset_event(event_t *e) { (void) e; }
int       thread_wait_event(event_t *e, int t) { (void) e; (void) t; return 0; }
void      thread_destroy_event(event_t *e) { (void) e; }

void
timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start)
{
    (void) start;
    timers[num_timers].t    = t;
    timers[num_timers].cb   = cb;
    timers[num_timers++].p  = p;
}
void
timer_on_auto(pc_timer_t *t, double us)
{
    (void) us;
    for (int i = 0; i < num_timers; i++)
        if (timers[i].t == t)
            timers[i].on = 1;
}
void
timer_disable(pc_timer_t *t)
{
    for (int i = 0; i < num_timers; i++)
        if (timers[i].t == t)
            timers[i].on = 0;
}

static void
run_timers(void)
{
    for (int i = 0; i < num_timers; i++) {
        if (timers[i].on) {
            timers[i].on = 0;
            timers[i].cb(timers[i].p);
        }
    }
}

static void
check(const char *what, long got, long want)
{
    if (got != want) {
        printf("FAIL %s: %lx, not %lx\n", what, got, want);
        failed = 1;
    }
}

static void
wr(uint32_t a, uint32_t v)
{
    spitfire_3d_write(&spf, a, v, 0xffffffff);
}

static void
put32(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

static uint32_t
flt(float f)
{
    uint32_t v;

    memcpy(&v, &f, 4);
    return v & 0xffffff00;
}

static uint16_t
at(int x, int y)
{
    const uint8_t *p = &spf.svga.vram[TARGET + y * PITCH + x * 2];

    return p[0] | (p[1] << 8);
}

/* A flat polygon at one depth; the caller adds to it. */
static void
record(int n, float w, int r, int g, int b, uint32_t mode, uint8_t mask, uint32_t *out)
{
    uint32_t v[16] = { 0 };

    v[0]  = flt(w) | mask;
    v[1]  = (uint32_t) (r * 2) << 22;
    v[7]  = (uint32_t) (g * 2) << 22;
    v[12] = (uint32_t) (b * 2) << 22;
    v[5]  = mode | (6 << 19);
    if (out)
        memcpy(out, v, 64);
    for (int i = 0; i < 16; i++)
        put32(&host[n * 64 + i * 4], v[i]);
}

static void
store(int n, const uint32_t *v)
{
    for (int i = 0; i < 16; i++)
        put32(&host[n * 64 + i * 4], v[i]);
}

/* The driver's bytes: the window (polygon 2), the triangle (3). */
static const uint8_t window_edges[36] = {
    0x02, 0x00, 0x00, 0x04, 0x4f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x80, 0x4f, 0x3b, 0x00, 0x00, 0x01, 0x80,
    0x00, 0x00, 0x00, 0x3b, 0x00, 0x40, 0x00, 0x00, 0xff, 0x7f, 0x00, 0x00, 0x00, 0x40, 0xff, 0x7f, 0x00, 0x00
};
static const uint8_t tri_edges[28] = {
    0x03, 0x00, 0x00, 0x03, 0x0c, 0x06, 0x57, 0x2e, 0xd7, 0x7f, 0x9c, 0xf9, 0x25, 0x07,
    0x71, 0xfe, 0x6d, 0xa2, 0xaa, 0xa8, 0x12, 0x18, 0x2d, 0x0f, 0x86, 0xd7, 0x6e, 0x79
};

static uint32_t list_len;

static void
list_begin(void)
{
    memset(&host[0x10000], 0, 0x1000);
    memcpy(&host[0x10000], window_edges, sizeof(window_edges));
    list_len = sizeof(window_edges);
}

static void
list_add(const uint8_t *d, int n, int number)
{
    memcpy(&host[0x10000 + list_len], d, n);
    host[0x10000 + list_len] = number;
    list_len += n;
}

static void
load(void)
{
    const uint32_t len = (list_len + 4 + 7) & ~7;

    wr(0xfc0, 0x10000);
    wr(0xfc4, EDGES);
    wr(0xfc8, len);
    wr(0x100, len | 0x8000);
    check("buffer 0 is busy", spitfire_3d_read(&spf, 0x118), 0x10);
    run_timers();
    check("scanner's end", spitfire_3d_read(&spf, 0x114) & 0x41, 0x41);
    check("both buffers free", spitfire_3d_read(&spf, 0x118), 0x11);
    wr(0x110, 0x103);
    wr(0x110, 0x102);
    check("scanner's end cleared", spitfire_3d_read(&spf, 0x114) & 1, 0);
    wr(0x114, 0x42);
}

static void
draw(void)
{
    load();
    wr(0x124, 0x11);
    wr(0x124, 0x10);
    check("not finished at once", spitfire_3d_read(&spf, 0x114) & 2, 0);
    run_timers();
    check("picture finished", spitfire_3d_read(&spf, 0x114) & 2, 2);
}

/* The parts of the pixel's area inside the triangle, by sampling. */
static double
area(int px, int py)
{
    static const double v[3][2] = { { 100, 50 }, { 300, 60 }, { 150, 200 } };
    int                 in      = 0;

    for (int i = 0; i < 256; i++) {
        const double x  = px + ((i & 15) + 0.5) / 16;
        const double y  = py + ((i >> 4) + 0.5) / 16;
        int          ok = 1;

        for (int k = 0; k < 3; k++) {
            const double *a = v[k];
            const double *b = v[(k + 1) % 3];

            if ((b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]) < 0)
                ok = 0;
        }
        in += ok;
    }
    return in / 256.0;
}

static void
setup(void)
{
    static const uint32_t init[][2] = {
        { 0x000, EDGES & 0xffff }, { 0x004, EDGES >> 16 }, { 0x040, TABLE & 0xffff }, { 0x044, TABLE >> 16 },
        { 0x048, CACHE & 0xffff }, { 0x04c, CACHE >> 16 }, { 0x070, TARGET }, { 0x074, 0 }, { 0x108, 0x56ff },
        { 0x124, 0x10 }, { 0x180, 0 }, { 0x184, 0 }, { 0x188, 479 }, { 0x18c, 639 }, { 0x190, 0x05 },
        { 0x194, PITCH }
    };

    spf.chip       = SPITFIRE_64317;
    spf.vram_size  = VRAM;
    spf.svga.vram  = calloc(1, VRAM);
    spf.regs[0x04] = 0x20;
    spitfire_3d_init(&spf);
    for (size_t i = 0; i < sizeof(init) / sizeof(init[0]); i++)
        wr(init[i][0], init[i][1]);
    /* page 0 of the records is at 1000h in system memory */
    put32(&spf.svga.vram[TABLE], 0x1000);
}

#define FLAT  0x15000000 /* colour only, compared by depth */
#define FLATN 0x05000000 /* ... not compared */

int
main(void)
{
    unsigned kept;
    uint32_t v[16];
    double   worst = 0.0;

    setup();

    /* 1. The triangle on the background: coverage. */
#define REC(n) ((n) + 0x1000 / 64)
    record(REC(2), 1e-6f, 0, 0, 0, FLAT, 0xff, NULL);
    record(REC(3), 0.5f, 255, 255, 255, FLAT, 0xff, NULL);
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    draw();
    for (int y = 0; y < 480; y++) {
        for (int x = 0; x < 640; x++) {
            const double got = ((at(x, y) >> 5) & 63) / 63.0;
            const double d   = fabs(got - area(x, y));

            if (d > worst)
                worst = d;
            if ((d > 0.26) && !failed) {
                printf("FAIL cover at %d,%d: %.3f, not %.3f\n", x, y, got, area(x, y));
                failed = 1;
            }
        }
    }
    printf("largest error in coverage: %.3f of a pixel\n", worst);
    check("a pixel inside", at(170, 100), 0xffff);
    check("interrupts seen", irqs > 0, 1);

    /* 2. Depth: the nearer one shows, whatever the order. */
    record(REC(2), 1e-6f, 0, 0, 255, FLAT, 0xff, NULL);
    record(REC(3), 0.5f, 255, 0, 0, FLAT, 0xff, NULL);
    record(REC(4), 0.25f, 0, 255, 0, FLAT, 0xff, NULL);
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    list_add(tri_edges, sizeof(tri_edges), 4);
    draw();
    check("nearer first", at(170, 100), 0xf800);
    check("background", at(20, 400), 0x001f);
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 4);
    list_add(tri_edges, sizeof(tri_edges), 3);
    draw();
    check("nearer last", at(170, 100), 0xf800);
    record(REC(4), 0.25f, 0, 255, 0, FLATN, 0xff, NULL);
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    list_add(tri_edges, sizeof(tri_edges), 4);
    draw();
    check("without depth the last one shows", at(170, 100), 0x07e0);

    /* 3. A half transparent one, drawn before what it covers. */
    record(REC(3), 0.5f, 255, 0, 0, FLAT | 0x08000000, 0x2b, NULL);
    record(REC(4), 0.25f, 0, 255, 0, FLAT, 0xff, NULL);
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    list_add(tri_edges, sizeof(tri_edges), 4);
    draw();
    check("half and half", at(170, 100), (16 << 11) | (32 << 5));

    /* 4. Colour planes: red = x, green = y; the constant wraps below 0. */
    record(REC(3), 0.5f, 0, 0, 0, FLAT, 0xff, v);
    v[1] = ((uint32_t) (-20 * 2) << 22);
    v[5] |= 2048;                          /* red X: one level a pixel */
    v[7] = 2048;                           /* green Y */
    store(REC(3), v);
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    draw();
    check("red and green planes", at(170, 100), (18 << 11) | (25 << 5));

    /* 5. A texture: 32x32 texels, 4 texels a pixel cell of 1:1, format 2. */
    record(REC(3), 65536.0f, 255, 255, 255, 0x12000000, 0xff, v);
    v[2] |= 2 | (0 << 3);
    v[4] = (TEX >> 8) << 16;
    v[11] = flt(65536.0f / 32) | 0x55;     /* u: one texel a pixel */
    v[8]  = flt(65536.0f / 32);
    v[1] |= 3 << 19;
    store(REC(3), v);
    memset(&spf.svga.vram[TEX], 0, 0x800);
    memset(&spf.svga.vram[TEX + 0x300], 0x88, 0x100);
    /* texel (10, 4) of pixel (170, 100): block 0, x 10 = 1010b, y 4 = 100b */
    spf.svga.vram[TEX + 0x400 + (2 | (2 << 3) | (2 << 5))] = 0xff;
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    draw();
    check("the white texel", at(170, 100), 0xffff);
    check("its neighbours", at(169, 100) | at(171, 100) | at(170, 99) | at(170, 101), 0x0000);

    /* 6. Texture transparency, format 7: the texel is clear, the rest is not. */
    v[2] = (v[2] & ~7u) | 7 | 0x40;
    v[14] = 0xff;
    v[15] = 0x80;
    store(REC(3), v);
    memset(&spf.svga.vram[TEX + 0x400], 0xff, 0x400);
    spf.svga.vram[TEX + 0x400 + (2 | (2 << 3) | (2 << 5))] = 0x1f;
    draw();
    check("a hole", at(170, 100), 0x001f);
    check("no hole", at(171, 100), 0xffff);

    /* 7. Texture DMA through a list of pages, the first with an offset. */
    put32(&host[0x18000], 0x19ffe);
    put32(&host[0x18004], 0x1b000);
    host[0x19ffe] = 1;
    host[0x19fff] = 2;
    host[0x1b000] = 3;
    wr(0xfec, 0x18000);
    wr(0xff0, 0x380000);
    wr(0xff4, 3);
    wr(0xff8, 1);
    check("DMA over", spitfire_3d_read(&spf, 0xff8), 0);
    check("DMA data", spf.svga.vram[0x380000] | (spf.svga.vram[0x380001] << 8) | (spf.svga.vram[0x380002] << 16), 0x030201);

    /* 8. The list in two blocks, split between a polygon's header and its edges;
       the second comes through the other buffer. */
    memset(&spf.svga.vram[TEX + 0x400], 0x80, 0x400);
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    wr(0x08, (EDGES + 0x1000) & 0xffff);
    wr(0x0c, (EDGES + 0x1000) >> 16);
    wr(0xfc0, 0x10000);
    wr(0xfc4, EDGES);
    wr(0xfc8, 40);
    wr(0x100, 0x8000 | 40);
    run_timers();
    check("ready for more", spitfire_3d_read(&spf, 0x114) & 0x101, 0x100);
    wr(0x114, 0x100);
    wr(0xfc0, 0x10000 + 40);
    wr(0xfc4, EDGES + 0x1000);
    wr(0xfc8, 32);
    wr(0x104, 0x8000 | 32);
    check("buffer 1 is busy", spitfire_3d_read(&spf, 0x118), 0x01);
    check("nothing to wait for yet", spitfire_3d_waiting(&spf), 0);
    run_timers();
    check("the end, and ready", spitfire_3d_read(&spf, 0x114) & 0x181, 0x181);
    check("copies wait", spitfire_3d_waiting(&spf), 1);
    released = 0;
    v[2] = (v[2] & ~0x47u) | 2;
    store(REC(3), v);
    wr(0x124, 0x11);
    wr(0x124, 0x10);
    run_timers();
    check("drawn from two blocks", at(171, 100), 0x8410);
    check("copies go on", (spitfire_3d_waiting(&spf) << 4) | released, 1);

    /* 9. The window: 180h is its top and 184h its left side. */
    v[2] = (v[2] & ~0x47u) | 7;
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    v[5] = (v[5] & ~(7u << 24)) | (5u << 24);
    store(REC(3), v);
    for (int i = 0; i < 640 * 480; i++)
        memcpy(&spf.svga.vram[TARGET + i * 2], "\x34\x12", 2);
    wr(0x180, 100);
    wr(0x184, 160);
    draw();
    check("above the window", at(171, 99), 0x1234);
    check("left of the window", at(159, 110), 0x1234);
    check("window, top line", at(171, 100) != 0x1234, 1);
    check("window, left side", at(160, 110) != 0x1234, 1);
    wr(0x180, 0);
    wr(0x184, 0);
    draw();
    kept = at(171, 100);

    /* A page flip starts the picture by itself while ER33h bit 5 is clear. */
    list_begin();
    list_add(tri_edges, sizeof(tri_edges), 3);
    load();
    memset(&spf.svga.vram[TARGET], 0, 640 * 480 * 2);
    spf.regs[0x33] = 0x20;
    spitfire_3d_flip_asked(&spf);
    spitfire_3d_flipped(&spf);
    check("not by a flip", at(171, 100), 0);
    spf.regs[0x33] = 0x00;
    spitfire_3d_flip_asked(&spf);
    /* the next picture's list, without the triangle, comes before the flip */
    list_begin();
    load();
    check("not before the flip", at(171, 100), 0);
    spitfire_3d_flipped(&spf);
    check("by a flip", at(171, 100), kept);
    run_timers();
    check("the end of it", spitfire_3d_read(&spf, 0x114) & 2, 2);
    wr(0x114, 2);
    spitfire_3d_flip_asked(&spf);
    spitfire_3d_flipped(&spf);
    check("the next one", at(171, 100) != kept, 1);
    run_timers();
    wr(0x114, 2);
    spf.regs[0x33] = 0x20;
    list_add(tri_edges, sizeof(tri_edges), 3);
    draw();

    /* 10. An empty list ends at once and draws nothing. Its end mark is a header
       without edges; the driver leaves a polygon number in it at times. */
    memset(&host[0x10000], 0, 8);
    host[0x10000] = 0x37;
    host[0x10001] = 0x02;
    wr(0xfc0, 0x10000);
    wr(0xfc4, EDGES);
    wr(0xfc8, 8);
    wr(0x100, 0x8008);
    run_timers();
    check("empty list ends", spitfire_3d_read(&spf, 0x114) & 1, 1);
    wr(0x124, 0x11);
    run_timers();
    check("picture kept", at(171, 100), kept);

    spitfire_3d_close(&spf);
    printf("%s\n", failed ? "FAILED" : "all passed");
    return failed;
}
