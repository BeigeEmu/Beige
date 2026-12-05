/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the NV1's GPU lane (nv1_gpu.c, batches made in
 *          nv1_engine.c) against the CPU renderer: the same methods --
 *          TRI (TRIANGLE, TRIMESH, CTRIANGLE), TEXLIN, TEXQUAD and the
 *          BETA texture classes, with RECTs and BLITs between them --
 *          drawn once with the lane off (each pixel as its method
 *          arrives) and once with it on (batched, drawn by the kernel),
 *          from the same VRAM, at 8, 16 and 32 bpp, single and double
 *          buffered, with random operations, ROPs, patterns, chroma and
 *          plane masks, clip rectangles, dithering and blending changing
 *          between primitives. No byte may differ, NV1_GPU_VERIFY's
 *          comparison of every batch must find nothing, and batches must
 *          really have gone to the GPU. A canvas wider than its row
 *          (aliasing pixels) must fall back to the CPU and still match.
 *          Skipped without a Vulkan device.
 *
 *          The engine is included as C; the lane and nv_gpu_vk.c are
 *          linked as they are.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/nv/nv1/nv1_engine.c"
#include <beige/plat_unused.h>

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

static int failures;
static int verify_lines;

/* ---- what the engine reaches outside itself ---- */
void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (strstr(fmt, "verify: flush"))
        verify_lines++;
    if (!getenv("NV1_TEST_LOG") && !strstr(fmt, "verify: flush"))
        return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void
pclog_ex(const char *fmt, va_list ap)
{
    if (getenv("NV1_TEST_LOG"))
        vfprintf(stderr, fmt, ap);
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

void
nv1_raise(UNUSED(nv1_t *nv1), UNUSED(uint32_t intr_reg), UNUSED(uint32_t bits))
{
}

uint32_t
nv1_ramin_to_vram(const nv1_t *nv1, uint32_t addr)
{
    return (nv1->vram_size - 4 - (addr & ~3u)) | (addr & 3);
}

uint64_t
nv1_ptimer_ns(UNUSED(nv1_t *nv1))
{
    return 0;
}

void
mem_writeb_phys(UNUSED(uint32_t addr), UNUSED(uint8_t val))
{
}

uint8_t
mem_readb_phys(UNUSED(uint32_t addr))
{
    return 0;
}

char usr_path[1024];

FILE *
plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

void
path_append_filename(char *dest, const char *s1, const char *s2)
{
    sprintf(dest, "%s%s", s1, s2);
}

/* ---- a card ---- */
#define VRAM (4u << 20)

static monitor_t mon;
static uint32_t  rng = 1;

static uint32_t
rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

/* the card's registers cleared and its VRAM filled from the seed */
static void
card_reset(nv1_t *nv1, uint32_t cfg0, uint32_t seed)
{
    memset(nv1->r_pgraph, 0, sizeof(nv1->r_pgraph));
    memset(&nv1->eng, 0, sizeof(nv1->eng));
    nv1->r_pfb[0x200 >> 2] = cfg0;
    rng                    = seed;
    for (uint32_t i = 0; i < VRAM; i++)
        nv1->svga.vram[i] = rnd() >> 24;
    PG(PGRAPH_CANVAS_MIN) = 0;
    PG(PGRAPH_CANVAS_MAX) = (1023u << 16) | 2047u;
}

static nv1_t *
card_new(void)
{
    nv1_t *nv1 = calloc(1, sizeof(nv1_t));

    nv1->vram_size        = VRAM;
    nv1->svga.vram        = malloc(VRAM);
    nv1->svga.changedvram = calloc(VRAM >> 12, 1);
    nv1->svga.monitor     = &mon;
    return nv1;
}

static void
card_free(nv1_t *nv1)
{
    nv1_batch_close(nv1);
    free(nv1->svga.vram);
    free(nv1->svga.changedvram);
    free(nv1);
}

/* a method through the class's direct window */
static void
mthd(nv1_t *nv1, int cls, uint32_t m, uint32_t d)
{
    nv1_pgraph_direct(nv1, ((0x40u + cls) << 16) | m, d);
}

static uint32_t
xy(int x, int y)
{
    return ((uint32_t) (uint16_t) y << 16) | (uint16_t) x;
}

/* random drawing state: operation, colour format, buffers, ROP, pattern,
   chroma, plane, beta, clip rectangles, canvas configuration */
static void
random_state(nv1_t *nv1, int db)
{
    static const int ops[] = { 0x00, 0x01, 0x05, 0x08, 0x09, 0x0d, 0x0f, 0x10, 0x12, 0x15, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c };
    uint32_t         o     = ops[rnd() % 16];
    uint32_t         fmt   = rnd() % 5;

    if (db)
        fmt += 5 * (rnd() % 3);
    o |= fmt << 9;
    if (rnd() & 1)
        o |= 0x20; /* chroma */
    if (!(rnd() % 4))
        o |= 0x40; /* plane */
    if (rnd() & 1)
        o |= 0x2000; /* alpha */
    PG(PGRAPH_CTX_SWITCH)  = o;
    PG(PGRAPH_ROP)         = rnd() & 0xff;
    PG(PGRAPH_PAT_SHAPE)   = rnd() & 3;
    PG(PGRAPH_PAT_BITMAP(0)) = rnd();
    PG(PGRAPH_PAT_BITMAP(1)) = rnd();
    PG(PGRAPH_PAT_RGB(0))  = rnd() & 0x3fffffff;
    PG(PGRAPH_PAT_RGB(1))  = rnd() & 0x3fffffff;
    PG(PGRAPH_PAT_A(0))    = (rnd() & 1) ? 0xff : (rnd() & 0xff);
    PG(PGRAPH_PAT_A(1))    = rnd() & 0xff;
    PG(PGRAPH_CHROMA)      = rnd() & 0x7fffffff;
    PG(PGRAPH_PLANE)       = rnd() & 0x7fffffff;
    PG(PGRAPH_BETA)        = (rnd() & 0xff) << 23;
    PG(PGRAPH_DEBUG_A)     = rnd() & 0x10100000;
    PG(PGRAPH_CANVAS_CFG)  = rnd() & 0x00111011;
    PG(PGRAPH_CLIPRECT_CFG) = (rnd() % 3) ? 0 : (rnd() & 0x13);
    PG(PGRAPH_CLIPRECT_MIN(0)) = xy(rnd() % 200, rnd() % 150);
    PG(PGRAPH_CLIPRECT_MAX(0)) = xy(200 + rnd() % 400, 150 + rnd() % 300);
    PG(PGRAPH_CLIPRECT_MIN(1)) = xy(rnd() % 300, rnd() % 200);
    PG(PGRAPH_CLIPRECT_MAX(1)) = xy(300 + rnd() % 300, 200 + rnd() % 250);
}

static int
coord(int max)
{
    return (int) (rnd() % (max + 80)) - 40;
}

/* a workload, from the seed, the same whether the lane is on or not */
static void
workload(nv1_t *nv1, uint32_t seed, int w, int h, int db, int nprims)
{
    rng = seed;
    for (int n = 0; n < nprims; n++) {
        uint32_t k = rnd() % 16;
        if (!(n % 4))
            random_state(nv1, db);
        if (k < 5) {
            mthd(nv1, CLS_TRI, 0x304, rnd());
            mthd(nv1, CLS_TRI, 0x310, xy(coord(w), coord(h)));
            mthd(nv1, CLS_TRI, 0x314, xy(coord(w), coord(h)));
            mthd(nv1, CLS_TRI, 0x318, xy(coord(w), coord(h)));
        } else if (k < 7) {
            /* a strip */
            mthd(nv1, CLS_TRI, 0x304, rnd());
            int x = coord(w), y = coord(h);
            for (int i = 0; i < 8; i++)
                mthd(nv1, CLS_TRI, 0x400, xy(x + (int) (rnd() % 60) - 30, y + i * 12 + (int) (rnd() % 8)));
        } else if (k < 8) {
            mthd(nv1, CLS_TRI, 0x500, rnd());
            for (int i = 1; i < 4; i++)
                mthd(nv1, CLS_TRI, 0x500 + 4 * i, xy(coord(w), coord(h)));
        } else if (k < 14) {
            static const int cls[4] = { CLS_TEXLIN, CLS_TEXQUAD, CLS_TEXLINBETA, CLS_TEXQUADBETA };
            int              c      = cls[rnd() % 4];
            int              quad   = (c == CLS_TEXQUAD || c == CLS_TEXQUADBETA);
            int              sl = 1 + rnd() % 4, tl = 1 + rnd() % 4;
            int              x0 = coord(w), y0 = coord(h), sw = 8 + rnd() % 120, sh = 8 + rnd() % 120;
            int              nv = quad ? 9 : 4;
            mthd(nv1, c, 0x304, (tl << 4) | sl);
            for (int i = 0; i < nv; i++) {
                int sx = quad ? (i % 3) : (i & 1), sy = quad ? (i / 3) : (i >> 1), d = quad ? 2 : 1;
                mthd(nv1, c, 0x310 + 4 * i, xy(x0 + sx * sw / d + (int) (rnd() % 21) - 10, y0 + sy * sh / d + (int) (rnd() % 21) - 10));
                mthd(nv1, c, 0x350 + 4 * i, rnd() & 0x000f000f);
            }
            for (int i = 0; i < 5; i++)
                mthd(nv1, c, 0x380 + 4 * i, rnd());
            for (int i = 0; i < (1 << (sl + tl)); i++)
                mthd(nv1, c, 0x400, rnd());
        } else if (k < 15) {
            mthd(nv1, CLS_RECT, 0x304, rnd());
            mthd(nv1, CLS_RECT, 0x400, xy(coord(w), coord(h)));
            mthd(nv1, CLS_RECT, 0x404, xy(rnd() % 64, rnd() % 64));
        } else {
            mthd(nv1, CLS_BLIT, 0x300, xy(rnd() % (w / 2), rnd() % (h / 2)));
            mthd(nv1, CLS_BLIT, 0x304, xy(rnd() % (w / 2), rnd() % (h / 2)));
            mthd(nv1, CLS_BLIT, 0x308, xy(1 + rnd() % 100, 1 + rnd() % 100));
        }
    }
}

/* Two cards: the lane off and on. The lane is opened once: unloading the
   Vulkan loader and opening it again can crash in a driver's threads. */
static nv1_t *cpu_card, *gpu_card;

static void
run_case(const char *name, uint32_t cfg0, int w, int h, uint32_t seed, int nprims, int expect_gpu)
{
    int          db = (cfg0 >> 12) & 1;
    int          bad = 0, first = -1;
    nv1_batch_t *b = gpu_card->batch;
    uint64_t     f0 = b->flushes, g0 = b->gpu_flushes, c0 = b->cpu_flushes, a0 = b->alias, v0 = b->v_bad;

    card_reset(cpu_card, cfg0, seed);
    card_reset(gpu_card, cfg0, seed);
    /* the canvas is the screen (the aliasing case draws past its rows) */
    for (int k = 0; k < 2; k++) {
        nv1_t *c = k ? gpu_card : cpu_card;
        c->r_pgraph[(PGRAPH_CANVAS_MAX - 0x400000) >> 2] = expect_gpu ? (((uint32_t) (h - 1) << 16) | (uint32_t) (w - 1))
                                                                      : ((1023u << 16) | 2047u);
    }
    workload(cpu_card, seed * 7 + 1, w, h, db, nprims);
    workload(gpu_card, seed * 7 + 1, w, h, db, nprims);
    nv1_batch_flush(gpu_card);
    for (uint32_t i = 0; i < VRAM; i++)
        if (cpu_card->svga.vram[i] != gpu_card->svga.vram[i]) {
            if (first < 0)
                first = i;
            bad++;
        }
    printf("%-22s %4llu batches, %4llu on the GPU, %3llu on the CPU (%llu aliasing): %s\n", name,
           (unsigned long long) (b->flushes - f0), (unsigned long long) (b->gpu_flushes - g0),
           (unsigned long long) (b->cpu_flushes - c0), (unsigned long long) (b->alias - a0), bad ? "DIFFERS" : "same bytes");
    if (bad)
        fprintf(stderr, "  %d bytes differ, first at %06X (CPU %02X, GPU %02X)\n", bad, first, cpu_card->svga.vram[first],
                gpu_card->svga.vram[first]);
    CHECK(!bad);
    CHECK(b->v_bad == v0);
    if (expect_gpu)
        CHECK(b->gpu_flushes > g0);
    else
        CHECK(b->alias > a0);
}

int
main(void)
{
#ifdef _WIN32
    _putenv("NV1_GPU_VERIFY=1");
#else
    setenv("NV1_GPU_VERIFY", "1", 1);
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    cpu_card = card_new();
    gpu_card = card_new();
    nv1_batch_init(gpu_card);
    if (!gpu_card->batch) {
        printf("NV1 GPU test: no Vulkan device, skipped\n");
        return 0;
    }
    /* PFB CONFIG_0: 9:8 depth (1 8 bpp, 2 16, 3 32), 6:4 width (0 = 576,
       1 = 640, 2 = 800, 3 = 1024), 12 double buffer */
    run_case("640x480x8", 0x0110, 640, 480, 11, 600, 1);
    run_case("640x480x16", 0x0210, 640, 480, 12, 600, 1);
    run_case("640x480x32", 0x0310, 640, 480, 13, 600, 1);
    run_case("800x600x16 double", 0x1220, 800, 600, 14, 600, 1);
    run_case("1024x768x16", 0x0230, 1024, 768, 15, 400, 1);
    run_case("640x480x32 double", 0x1310, 640, 480, 16, 400, 1);
    run_case("1024x768x8 double", 0x1130, 1024, 768, 17, 400, 1);
    /* 576 wide, drawn up to 2047: pixels past the row alias */
    run_case("576 wide, aliasing", 0x0200, 2000, 400, 18, 200, 0);
    card_free(cpu_card);
    card_free(gpu_card);
    printf("NV1 GPU test: %d failure(s), %d verify mismatch line(s)\n", failures, verify_lines);
    return failures || verify_lines;
}
