/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the GeForce 256's (NV10 Celsius) raster state, drawn
 *          through the class's methods and read back from video memory
 *          against what OpenGL specifies: polygon modes with edge flags,
 *          polygon offset, the blend equations and the constant colour,
 *          the eight clip windows, a colour key on each texture unit, a
 *          texture in system memory changed after a notify, and fog and
 *          colours under perspective.
 *
 *          The 3D code is included as C; nv10_celsius.c and nv10_xf.c are
 *          linked. Everything runs twice: each vertex at once, and through
 *          the T&L queue.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/nv/nv4/subsystems/nv4_pgraph_3d.c"

#define VRAM_SIZE (1 << 20)

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        uint32_t a_ = (a), b_ = (b);                                                               \
        if (a_ != b_) {                                                                            \
            fprintf(stderr, "%s:%d: %s = %08x, expected %08x\n", __FILE__, __LINE__, #a, a_, b_); \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static int failures;

/* What the 3D code reaches outside itself: DMA object 1 is VRAM from 0, 2
   is system memory (sysmem); no threads, no GPU lane. */
static uint32_t sysmem[1024];
uint64_t tsc;
double   cpuclock = 1.0;
uint32_t mem_size;
uint8_t *ram;

void
pclog(const char *fmt, ...)
{
    (void) fmt;
}

int
agpgart_resolve(uint32_t addr, uint32_t *ram_addr)
{
    (void) addr;
    (void) ram_addr;
    return 0;
}

uint8_t
mem_readb_phys(uint32_t addr)
{
    (void) addr;
    return 0;
}

uint16_t
mem_readw_phys(uint32_t addr)
{
    (void) addr;
    return 0;
}

uint32_t
mem_readl_phys(uint32_t addr)
{
    return sysmem[(addr >> 2) & 1023];
}

/* the DMA debug log (NV10_DMA_DEBUG) is not part of these tests */
void
nv4_dma_note(nv4_t *nv4, const char *use, uint32_t inst)
{
    (void) nv4;
    (void) use;
    (void) inst;
}

int
nv4_dma_translate(nv4_t *nv4, uint32_t inst, uint32_t offset, int write, uint32_t *addr, int *target)
{
    (void) nv4;
    (void) write;
    *addr   = offset;
    *target = (inst == 2) ? 2 : 0;
    return NV4_DMA_OK;
}

uint32_t
nv4_dma_limit(nv4_t *nv4, uint32_t inst)
{
    (void) nv4;
    (void) inst;
    return 0xffffffff;
}

uint32_t
nv4_dma_page_left(nv4_t *nv4, uint32_t inst, uint32_t offset)
{
    (void) nv4;
    (void) inst;
    (void) offset;
    return 0x1000;
}


void
nv4_pgraph_2d_flush_run(nv4_t *nv4)
{
    (void) nv4;
}

void
nv4_pgraph_set_grobj(nv4_t *nv4, int word, int shift, int bits, uint32_t val)
{
    (void) nv4;
    (void) word;
    (void) shift;
    (void) bits;
    (void) val;
}

uint32_t
nv4_ramin_read32(nv4_t *nv4, uint32_t off)
{
    (void) nv4;
    (void) off;
    return 0;
}

struct nv4_gpu_s *
nv4_gpu_init(nv4_t *nv4)
{
    (void) nv4;
    return NULL;
}

int
nv4_gpu_shade(struct nv4_gpu_s *g, nv4_t *nv4, const nv4_3d_batch_t *b)
{
    (void) g;
    (void) nv4;
    (void) b;
    return 0;
}

void
nv4_gpu_close(struct nv4_gpu_s *g)
{
    (void) g;
}

void
nv4_gpu_wait(struct nv4_gpu_s *g, nv4_t *nv4)
{
    (void) g;
    (void) nv4;
}

int
nv4_gpu_pending_overlaps(struct nv4_gpu_s *g, uint32_t lo, uint32_t hi)
{
    (void) g;
    (void) lo;
    (void) hi;
    return 0;
}

void
nv4_gpu_counts(struct nv4_gpu_s *g, uint64_t *batches, uint64_t *fallbacks)
{
    (void) g;
    *batches = *fallbacks = 0;
}

/* no GPU lane here: no copy taken */
int
nv4_gpu_copy(struct nv4_gpu_s *g, nv4_t *nv4, uint32_t src, uint32_t dst, uint32_t spitch, uint32_t dpitch,
             uint32_t len, uint32_t rows)
{
    (void) g;
    (void) nv4;
    (void) src;
    (void) dst;
    (void) spitch;
    (void) dpitch;
    (void) len;
    (void) rows;
    return 0;
}

thread_t *
thread_create_named(void (*thread_func)(void *param), void *param, const char *name)
{
    (void) thread_func;
    (void) param;
    (void) name;
    return NULL;
}

int
thread_wait(thread_t *arg)
{
    (void) arg;
    return 0;
}

event_t *
thread_create_event(void)
{
    return NULL;
}

void
thread_set_event(event_t *arg)
{
    (void) arg;
}

void
thread_reset_event(event_t *arg)
{
    (void) arg;
}

int
thread_wait_event(event_t *arg, int timeout)
{
    (void) arg;
    (void) timeout;
    return 0;
}

void
thread_destroy_event(event_t *arg)
{
    (void) arg;
}


int
nv4_dma_read_page(nv4_t *nv4, uint32_t inst, uint32_t offset, uint8_t *buf, uint32_t len)
{
    (void) nv4;
    (void) inst;
    (void) offset;
    memset(buf, 0, len);
    return NV4_DMA_OK;
}

/* ------------------------------------------------------------------ */
#define COL_BASE 0x10000
#define Z_BASE   0x20000
#define TEX0     0x30000
#define TEX1     0x31000
#define W        128
#define H        64
#define PITCH    512

static nv4_t *nv4;

static void
M(uint32_t m, uint32_t d)
{
    /* as nv4_pgraph_method does */
    if (!nv10_tl_keeps(nv4, 0x56, 0, m))
        nv10_tl_drain(nv4);
    nv10_celsius_method(nv4, 0, m, d);
}

static void
MF(uint32_t m, float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    M(m, u);
}

/* A8R8G8B8 128 x 64 with a 24-bit depth buffer, vertices passed through,
   the primary colour drawn */
static void
setup(void)
{
    nv10_tl_drain(nv4);
    nv4_3d_flush(nv4);
    nv10_celsius_reset(nv4);
    M(0x184, 1);
    M(0x188, 1);
    M(0x194, 1);
    M(0x198, 1);
    M(0x200, W << 16);
    M(0x204, H << 16);
    M(0x208, 0x108);
    M(0x20c, PITCH | (PITCH << 16));
    M(0x210, COL_BASE);
    M(0x214, Z_BASE);
    M(0x284, 1u << 28);
    M(0x288, 0x04);       /* RGB: D, the primary colour */
    M(0x28c, 0x14 << 8);  /* alpha: its alpha */
    M(0x358, 0x01010101);
    M(0x37c, 0x1d01);
    M(0x380, 8);          /* lines and points one pixel wide */
    M(0x3ec, 8);
    M(0x3a0, 0x900);      /* clockwise is front */
    M(0x38c, 0x1b02);
    M(0x390, 0x1b02);
    M(0x3e8, 1);
    memset(nv4->svga.vram, 0, VRAM_SIZE);
}

static void
V(float x, float y, float z)
{
    MF(0xc18, x);
    MF(0xc1c, y);
    MF(0xc20, z);
    MF(0xc24, 1.0f);
}

/* A8R8G8B8 */
static void
colour(uint32_t c)
{
    M(0xc6c, (c & 0xff00ff00) | ((c >> 16) & 0xff) | ((c & 0xff) << 16));
}

static void
begin(int prim)
{
    M(0xdfc, prim);
}

static void
end(void)
{
    M(0xdfc, 0);
    nv4_3d_flush(nv4);
}

/* clockwise on screen */
static void
quad(float x0, float y0, float x1, float y1, float z)
{
    begin(8);
    V(x0, y0, z);
    V(x1, y0, z);
    V(x1, y1, z);
    V(x0, y1, z);
    end();
}

static uint32_t
px(int x, int y)
{
    uint32_t v;

    memcpy(&v, nv4->svga.vram + COL_BASE + y * PITCH + x * 4, 4);
    return v;
}

static uint32_t
depth(int x, int y)
{
    uint32_t v;

    memcpy(&v, nv4->svga.vram + Z_BASE + y * PITCH + x * 4, 4);
    return v >> 8;
}

static int
drawn(void)
{
    int n = 0;

    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            n += px(x, y) != 0;
    return n;
}

/* ------------------------------------------------------------------ */
static void
test_modes(void)
{
    static const float p5[5][2] = { { 60, 5 }, { 100, 20 }, { 90, 55 }, { 30, 55 }, { 20, 20 } };

    setup();
    colour(0xffffffff);
    quad(10, 10, 50, 40, 0.5f);
    CHECK_EQ(drawn(), 40 * 30);

    /* lines: the four sides, not the diagonal, nothing inside */
    setup();
    colour(0xffffffff);
    M(0x38c, 0x1b01);
    M(0x390, 0x1b01);
    quad(10, 10, 50, 40, 0.5f);
    CHECK(px(30, 10) && px(30, 40) && px(10, 25) && px(50, 25));
    for (int y = 11; y < 40; y++)
        for (int x = 11; x < 50; x++)
            if (px(x, y)) {
                fprintf(stderr, "line mode: %d,%d inside the quad is drawn\n", x, y);
                failures++;
                y = 40;
                break;
            }

    /* an edge flag off leaves the side starting there out */
    setup();
    colour(0xffffffff);
    M(0x38c, 0x1b01);
    begin(8);
    V(10, 10, 0.5f);
    M(0xcec, 0);
    V(50, 10, 0.5f);
    M(0xcec, 1);
    V(50, 40, 0.5f);
    V(10, 40, 0.5f);
    end();
    CHECK(px(30, 10) && px(30, 40) && px(10, 25) && !px(50, 25));

    /* points: the four corners */
    setup();
    colour(0xffffffff);
    M(0x38c, 0x1b00);
    quad(10, 10, 50, 40, 0.5f);
    CHECK_EQ(drawn(), 4);
    CHECK(px(10, 10) && px(50, 10) && px(50, 40) && px(10, 40));

    /* a polygon of five: every side with the closing one, no inner edge;
       five points; each once (added up) */
    setup();
    colour(0xff101010);
    M(0x38c, 0x1b01);
    M(0x304, 1);
    M(0x344, 1);
    M(0x348, 1);
    begin(10);
    for (int i = 0; i < 5; i++)
        V(p5[i][0], p5[i][1], 0.5f);
    end();
    for (int i = 0; i < 5; i++) {
        int n = 0;
        int x = (int) ((p5[i][0] + p5[(i + 1) % 5][0]) / 2), y = (int) ((p5[i][1] + p5[(i + 1) % 5][1]) / 2);

        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                n += (px(x + dx, y + dy) & 0xffffff) != 0;
                CHECK((px(x + dx, y + dy) & 0xff) <= 0x10);
            }
        if (!n) {
            fprintf(stderr, "line mode: side %d of the polygon is missing\n", i);
            failures++;
        }
    }
    CHECK(!px(60, 30) && !px(75, 30) && !px(50, 40));
    setup();
    colour(0xff101010);
    M(0x38c, 0x1b00);
    M(0x304, 1);
    M(0x344, 1);
    M(0x348, 1);
    begin(10);
    for (int i = 0; i < 5; i++)
        V(p5[i][0], p5[i][1], 0.5f);
    end();
    CHECK_EQ(drawn(), 5);
    for (int i = 0; i < 5; i++)
        CHECK_EQ(px((int) p5[i][0], (int) p5[i][1]) & 0xffffff, 0x101010);

    /* the back face's mode, and the face from FRONT_FACE */
    setup();
    colour(0xffffffff);
    M(0x390, 0x1b01);
    quad(10, 10, 50, 40, 0.5f);
    CHECK(px(30, 25));
    setup();
    colour(0xffffffff);
    M(0x390, 0x1b01);
    M(0x3a0, 0x901);
    quad(10, 10, 50, 40, 0.5f);
    CHECK(!px(30, 25) && px(30, 10));
    /* culled faces draw no lines */
    for (int f = 0; f < 3; f++) {
        setup();
        colour(0xffffffff);
        M(0x38c, 0x1b01);
        M(0x308, 1);
        M(0x39c, (f == 0) ? 0x404 : ((f == 1) ? 0x405 : 0x408));
        quad(10, 10, 50, 40, 0.5f);
        CHECK((drawn() != 0) == (f == 1));
    }
    /* FRONT_AND_BACK culls filled faces too */
    setup();
    colour(0xffffffff);
    M(0x308, 1);
    M(0x39c, 0x408);
    quad(10, 10, 50, 40, 0.5f);
    CHECK_EQ(drawn(), 0);

    /* clipped (z past 1 on the right): what is left keeps its sides */
    setup();
    colour(0xffffffff);
    M(0x38c, 0x1b01);
    begin(8);
    V(10, 10, 0.0f);
    V(90, 10, 2.0f);
    V(90, 40, 2.0f);
    V(10, 40, 0.0f);
    end();
    CHECK(px(30, 10) && px(30, 40) && px(10, 25) && !px(70, 10) && !px(70, 40) && !px(90, 25) && !px(30, 25));
}

/* ------------------------------------------------------------------ */
static uint32_t
offset_depth(uint32_t enable, uint32_t mode, float factor, float units, int slope, int x, int y)
{
    setup();
    M(0x30c, 1);
    M(0x354, 0x207);
    M(0x35c, 1);
    M(0x38c, mode);
    if (enable)
        M(enable, 1);
    MF(0x384, factor);
    MF(0x388, units);
    colour(0xffffffff);
    /* depth 0.25 + x / 512 - y / 1024 */
    begin(8);
    V(8, 8, slope ? 0.25f + 8 / 512.0f - 8 / 1024.0f : 0.5f);
    V(104, 8, slope ? 0.25f + 104 / 512.0f - 8 / 1024.0f : 0.5f);
    V(104, 56, slope ? 0.25f + 104 / 512.0f - 56 / 1024.0f : 0.5f);
    V(8, 56, slope ? 0.25f + 8 / 512.0f - 56 / 1024.0f : 0.5f);
    end();
    return depth(x, y);
}

static void
check_offset(const char *what, uint32_t got, uint32_t base, double want)
{
    double d = (double) got - (double) base;

    if (fabs(d - want) > 4.0) {
        fprintf(stderr, "polygon offset, %s: moved by %.0f, expected %.0f\n", what, d, want);
        failures++;
    }
}

static void
test_offset(void)
{
    const double slope = 16777215.0 / 512.0; /* the larger of the two slopes */
    uint32_t     flat  = offset_depth(0, 0x1b02, 3.0f, 100.0f, 0, 40, 30);
    uint32_t     tilt  = offset_depth(0, 0x1b02, 3.0f, 100.0f, 1, 40, 30);
    uint32_t     side  = offset_depth(0, 0x1b01, 3.0f, 100.0f, 1, 40, 8);
    uint32_t     dot   = offset_depth(0, 0x1b00, 3.0f, 100.0f, 1, 8, 8);

    check_offset("disabled", flat, 8388607, 0);
    check_offset("units", offset_depth(0x338, 0x1b02, 0, 100, 0, 40, 30), flat, 100);
    check_offset("units, negative", offset_depth(0x338, 0x1b02, 0, -100, 0, 40, 30), flat, -100);
    check_offset("factor on a flat polygon", offset_depth(0x338, 0x1b02, 3, 0, 0, 40, 30), flat, 0);
    check_offset("factor", offset_depth(0x338, 0x1b02, 3, 0, 1, 40, 30), tilt, 3 * slope);
    check_offset("factor and units", offset_depth(0x338, 0x1b02, -2, 500, 1, 40, 30), tilt, -2 * slope + 500);
    check_offset("line enable, filled", offset_depth(0x334, 0x1b02, 3, 100, 1, 40, 30), tilt, 0);
    check_offset("line enable, lines", offset_depth(0x334, 0x1b01, 3, 100, 1, 40, 8), side, 3 * slope + 100);
    check_offset("fill enable, lines", offset_depth(0x338, 0x1b01, 3, 100, 1, 40, 8), side, 0);
    check_offset("point enable, points", offset_depth(0x330, 0x1b00, 3, 100, 1, 8, 8), dot, 3 * slope + 100);

    /* a 16-bit depth buffer's unit is 1 / 65535 */
    for (int on = 0; on < 2; on++) {
        static uint16_t z[2];

        setup();
        M(0x208, 0x103);
        M(0x30c, 1);
        M(0x354, 0x207);
        M(0x35c, 1);
        M(0x338, on);
        MF(0x388, 20.0f);
        quad(8, 8, 40, 40, 0.5f);
        memcpy(&z[on], nv4->svga.vram + Z_BASE + 20 * PITCH + 20 * 2, 2);
        if (on && (abs((int) z[1] - (int) z[0] - 20) > 1)) {
            fprintf(stderr, "polygon offset, 16-bit: %04x to %04x, expected 20 more\n", z[0], z[1]);
            failures++;
        }
    }
}

/* ------------------------------------------------------------------ */
static double
gl_factor(uint32_t f, double s, double d, double sa, double da, double k, double ka, int alpha)
{
    switch (f) {
        case 0x0000: return 0;
        case 0x0001: return 1;
        case 0x0300: return s;
        case 0x0301: return 1 - s;
        case 0x0302: return sa;
        case 0x0303: return 1 - sa;
        case 0x0304: return da;
        case 0x0305: return 1 - da;
        case 0x0306: return d;
        case 0x0307: return 1 - d;
        case 0x0308: return alpha ? 1 : ((sa < 1 - da) ? sa : 1 - da);
        case 0x8001: return k;
        case 0x8002: return 1 - k;
        case 0x8003: return ka;
        default:     return 1 - ka; /* 8004h */
    }
}

static uint32_t
next_rnd(void)
{
    static uint32_t r = 12345;

    r = r * 1664525u + 1013904223u;
    return r ^ (r >> 13);
}

static void
test_blend(void)
{
    static const uint32_t eqs[6]  = { 0x8006, 0x800a, 0x800b, 0x8007, 0x8008, 0 };
    static const uint32_t fac[15] = { 0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305,
                                      0x306, 0x307, 0x308, 0x8001, 0x8002, 0x8003, 0x8004 };
    int                   bad     = 0;

    setup();
    M(0x304, 1);
    for (int e = 0; e < 6; e++)
        for (int sf = 0; sf < 15; sf++)
            for (int df = 0; df < 15; df++) {
                uint32_t s = next_rnd();
                uint32_t d = next_rnd();
                uint32_t k = next_rnd();
                uint32_t got;

                nv4_3d_flush(nv4);
                memcpy(nv4->svga.vram + COL_BASE + 20 * PITCH + 20 * 4, &d, 4);
                M(0x344, fac[sf]);
                M(0x348, fac[df]);
                M(0x34c, k);
                M(0x350, eqs[e]);
                colour(s);
                quad(20, 20, 21, 21, 0.5f);
                got = px(20, 20);
                for (int ch = 0; ch < 32; ch += 8) {
                    double S = ((s >> ch) & 255) / 255.0, D = ((d >> ch) & 255) / 255.0, K = ((k >> ch) & 255) / 255.0;
                    double SA = (s >> 24) / 255.0, DA = (d >> 24) / 255.0, KA = (k >> 24) / 255.0;
                    double a = S * gl_factor(fac[sf], S, D, SA, DA, K, KA, ch == 24);
                    double b = D * gl_factor(fac[df], S, D, SA, DA, K, KA, ch == 24);
                    double r;

                    switch (eqs[e]) {
                        case 0x800a: r = a - b; break;
                        case 0x800b: r = b - a; break;
                        case 0x8007: r = (S < D) ? S : D; break;
                        case 0x8008: r = (S > D) ? S : D; break;
                        default:     r = a + b; break;
                    }
                    r = ((r < 0) ? 0 : ((r > 1) ? 1 : r)) * 255.0;
                    /* each product is rounded to 8 bits */
                    if ((fabs(r - (double) ((got >> ch) & 255)) > 1.01) && (bad++ < 5))
                        fprintf(stderr, "blend eq %x factors %x/%x: s %08x d %08x k %08x gives %08x, bits %d expected %.1f\n",
                                eqs[e], fac[sf], fac[df], s, d, k, got, ch, r);
                }
            }
    failures += bad;
}

/* ------------------------------------------------------------------ */
/* Random windows, overlapping, over an additive quad: a pixel in their
   union (or outside all of them) is drawn exactly once */
static void
test_windows(void)
{
    uint32_t rnd = 99;
    int      bad = 0;

    for (int t = 0; t < 120; t++) {
        int  win[8][4];
        int  excl = t & 1, n = 1 + (t / 2) % 8;
        char in;

        setup();
        M(0x304, 1);
        M(0x344, 1);
        M(0x348, 1);
        M(0x2b4, excl);
        for (int i = 0; i < n; i++) {
            for (int k = 0; k < 4; k++) {
                rnd = rnd * 1664525u + 1013904223u;
                win[i][k] = (int) ((rnd >> 12) % ((k & 1) ? H : W));
            }
            if (win[i][0] > win[i][2]) {
                int s = win[i][0];

                win[i][0] = win[i][2];
                win[i][2] = s;
            }
            if (win[i][1] > win[i][3]) {
                int s = win[i][1];

                win[i][1] = win[i][3];
                win[i][3] = s;
            }
            /* (the write sets the windows after it as well) */
            M(0x2c0 + i * 4, ((uint32_t) (win[i][2] + 2048) << 16) | (uint32_t) (win[i][0] + 2048));
            M(0x2e0 + i * 4, ((uint32_t) (win[i][3] + 2048) << 16) | (uint32_t) (win[i][1] + 2048));
        }
        colour(0x10101010);
        quad(3, 2, 120, 61, 0.5f);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                in = 0;
                for (int i = 0; i < n; i++)
                    in |= (x >= win[i][0]) && (x <= win[i][2]) && (y >= win[i][1]) && (y <= win[i][3]);
                in = (in != excl) && (x >= 3) && (x < 120) && (y >= 2) && (y < 61);
                if ((px(x, y) != (in ? 0x10101010u : 0)) && (bad++ < 5))
                    fprintf(stderr, "%d windows%s: pixel %d,%d is %08x\n", n, excl ? ", exclusive" : "", x, y, px(x, y));
            }
    }
    failures += bad;
    /* no window ever set: everything is drawn, in both modes */
    for (int excl = 0; excl < 2; excl++) {
        setup();
        M(0x2b4, excl);
        colour(0xffffffff);
        quad(0, 0, W, H, 0.5f);
        CHECK_EQ(drawn(), W * H);
    }
}

/* ------------------------------------------------------------------ */
/* Unit 0's key takes the left half out, unit 1's the top half */
static void
test_keys(void)
{
    for (int two = 0; two < 2; two++) {
        setup();
        for (int i = 0; i < 4; i++) {
            uint32_t a = (i & 1) ? 0xff00ff00 : 0xffff00ff, b = (i & 2) ? 0xff0000ff : 0xff123456;

            memcpy(nv4->svga.vram + TEX0 + i * 4, &a, 4);
            memcpy(nv4->svga.vram + TEX1 + i * 4, &b, 4);
        }
        for (int u = 0; u < 2; u++) {
            M(0x218 + u * 4, u ? TEX1 : TEX0);
            M(0x220 + u * 4, 1 | (6 << 7) | (1 << 12) | (1 << 16) | (1 << 20) | (3u << 24) | (3u << 28));
            M(0x228 + u * 4, (1u << 30) | (15 << 14) | ((!u || two) ? 3 : 0));
            M(0x248 + u * 4, (1u << 28) | (1u << 24));
        }
        M(0x2ac, 0xffff00ff);
        M(0x2b0, 0xff123456);
        colour(0xffffffff);
        begin(8);
        for (int i = 0; i < 4; i++) {
            int r = (i == 1) || (i == 2), d = i >= 2;

            MF(0xc90, (float) r);
            MF(0xc94, (float) d);
            MF(0xcb8, (float) r);
            MF(0xcbc, (float) d);
            V(r ? 40 : 0, d ? 40 : 0, 0.5f);
        }
        end();
        CHECK(!px(10, 10) && !px(10, 30) && px(30, 30));
        CHECK((px(30, 10) != 0) == !two);
    }
}

/* A texture in system memory: drawn (perhaps still in the T&L queue),
   then the notify, then the driver reuses the memory */
static void
test_notify(void)
{
    setup();
    M(0x184, 2);
    M(0x288, 0x08); /* RGB: texture 0 */
    M(0x218, 0);
    M(0x220, 1 | (6 << 7) | (1 << 12) | (3u << 24) | (3u << 28));
    M(0x228, (1u << 30) | (15 << 14));
    M(0x248, (1u << 28) | (1u << 24));
    sysmem[0] = 0xff336699;
    colour(0xffffffff);
    begin(8);
    V(0, 0, 0.5f);
    V(40, 0, 0.5f);
    V(40, 40, 0.5f);
    V(0, 40, 0.5f);
    nv4_3d_notify(nv4);
    sysmem[0] = 0xffcc0011;
    end();
    CHECK_EQ(px(10, 10), 0xff336699);
}

/* Fog and both colours from full at the left to none at the right of a
   quad whose 1/w goes from 1 to <qr>: each pixel has the value of its
   own place on the surface, not of its place on the screen */
static void
test_perspective(void)
{
    /* the final combiner's RGB: the fog factor times the primary
       colour (white), the primary, the secondary colour */
    static const uint32_t f0[3] = { (0x13u << 24) | (0x04u << 16), 0x04, 0x05 };
    static const float    qr[3] = { 1.0f, 0.25f, 0.1f };

    for (int what = 0; what < 3; what++)
        for (int i = 0; i < 3; i++) {
            setup();
            M(0xd04, 0x42); /* positions of four floats: 1/w is given */
            M(0x288, f0[what]);
            M(0xd3c, 0x12);  /* and a fog factor */
            begin(8);
            for (int k = 0; k < 4; k++) {
                int right = (k == 1) || (k == 2);

                colour((right && (what == 1)) ? 0xff000000 : 0xffffffff);
                for (int n = 0; n < 3; n++)
                    MF(0xc80 + n * 4, (right && (what == 2)) ? 0.0f : 1.0f);
                MF(0xce0, (right && (what == 0)) ? 0.0f : 1.0f);
                MF(0xc18, right ? W : 0.0f);
                MF(0xc1c, (k >= 2) ? H : 0.0f);
                MF(0xc20, 0.5f);
                MF(0xc24, right ? qr[i] : 1.0f);
            }
            end();
            for (int x = 4; x < W; x += 8) {
                float t    = (float) x / W; /* sampled at whole coordinates */
                float want = 255.0f * (1.0f - t) / (1.0f - t + t * qr[i]);
                int   got  = (int) (px(x, H / 2) & 0xff);

                if (fabsf((float) got - want) > 2.0f) {
                    fprintf(stderr, "perspective %d, right 1/w %.2f, x %d: %d, expected %.0f\n", what, qr[i], x, got, want);
                    failures++;
                }
            }
        }
}

int
main(void)
{
    static monitor_t mon;

    nv4                      = calloc(1, sizeof(nv4_t));
    nv4->chip                = NV4_CHIP_NV10;
    nv4->vram_size           = VRAM_SIZE;
    nv4->vram_mask           = VRAM_SIZE - 1;
    nv4->svga.vram           = calloc(1, VRAM_SIZE);
    nv4->svga.changedvram    = calloc(1, VRAM_SIZE >> 12);
    nv4->svga.monitor        = &mon;
    nv4->cel                 = calloc(NV4_CHANNELS, sizeof(nv10_cel_t));
    mon.mon_changeframecount = 2;
    nv4_3d_init(nv4);
    for (int queue = 0; queue < 2; queue++) {
        /* (no thread runs here: the queue's vertices are done at the drain) */
        putenv(queue ? "NV10_TL_THREADS=1" : "NV10_TL_THREADS=0");
        test_modes();
        test_offset();
        test_blend();
        test_windows();
        test_keys();
        test_notify();
        test_perspective();
        CHECK(!queue == !nv4->tlq);
        if (failures) {
            fprintf(stderr, "%d failures (%s)\n", failures, queue ? "T&L queue" : "vertex by vertex");
            return 1;
        }
    }
    printf("NV10 raster tests passed\n");
    return 0;
}
