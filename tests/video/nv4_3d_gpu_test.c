/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the RIVA TNT's GPU lane (nv4_pgraph_3d_gpu.c) against
 *          the CPU: every batch is shaded by the lane and again by the
 *          CPU (NV4_3D_VERIFY), and no byte may differ -- a batch of
 *          states running different kernel variants, ROP fills joining
 *          a batch, a swizzled target (rows that alias: one
 *          workgroup in order), and the GeForce 256's texture types
 *          (RECT, DXT1/3/5 with mips, cube maps under perspective,
 *          point and bilinear, mixed with swizzled textures in one
 *          batch). Skipped without a Vulkan device.
 *
 *          The 3D code is included as C, as in nv4_3d_swizzle_test.c,
 *          whose stand-ins for the rest of the card this repeats; the
 *          lane and nv_gpu_vk.c are linked as they are.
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

#include "../../src/video/nv/nv4/subsystems/nv4_pgraph_3d.c"

#define VRAM_SIZE (1 << 20)
#define COL_BASE  0x10000
#define Z_BASE    0x20000

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

static int failures;

/* What the 3D code reaches outside itself: nothing here textures,
   threads or uses the GPU lane. */
uint64_t tsc;
double   cpuclock = 1.0;
uint32_t mem_size;
uint8_t *ram;

/* the lane's and the verifier's lines, for a failure's story */
void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (!getenv("NV4_TEST_LOG") && !strstr(fmt, "verify: flush"))
        return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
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

/* ROP3 from its truth table */
static uint32_t
nv4_rop3_ref(uint8_t rop, uint32_t p, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    for (int b = 0; b < 32; b++) {
        int i = (((p >> b) & 1) << 2) | (((s >> b) & 1) << 1) | ((d >> b) & 1);

        r |= (uint32_t) ((rop >> i) & 1) << b;
    }
    return r;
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
    (void) addr;
    return 0;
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
    (void) write;
    if (inst != 1 || offset > nv4->vram_mask)
        return !NV4_DMA_OK;
    *addr   = offset;
    *target = 0; /* VRAM */
    return NV4_DMA_OK;
}

uint32_t
nv4_dma_page_left(nv4_t *nv4, uint32_t inst, uint32_t offset)
{
    (void) nv4;
    (void) inst;
    (void) offset;
    return 0x1000 - (offset & 0xfff);
}


/* the NV10 render target's DMA objects: VRAM */
uint32_t
nv4_dma_limit(nv4_t *nv4, uint32_t inst)
{
    (void) inst;
    return nv4->vram_mask;
}

void
nv4_pgraph_2d_flush_run(nv4_t *nv4)
{
    (void) nv4;
}

/* the NV10 T&L queue (nv10_celsius.c): these tests queue no vertices */
void
nv10_tl_drain(nv4_t *nv4)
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

/* textures here are never in system memory */
void
dma_bm_read(uint32_t phys_addr, uint8_t *data, uint32_t total_size, int transfer_size)
{
    (void) phys_addr;
    (void) transfer_size;
    memset(data, 0, total_size);
}

/* nv_gpu_vk.c's telemetry file (NV_GPU_TELEMETRY, never set here) */
char usr_path[1024];

FILE *
plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

void
path_append_filename(char *dest, const char *s1, const char *s2)
{
    sprintf(dest, "%s/%s", s1, s2);
}

/* the lane's variant compiler runs at once: every variant is ready */
thread_t *
thread_create_named(void (*thread_func)(void *param), void *param, const char *name)
{
    (void) name;
    thread_func(param);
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

/* ------------------------------------------------------------------ */
/* ------------------------------------------------------------------ */
static nv4_t    *nv4;
static monitor_t mon;

/* the GPU lane is there (a Vulkan device); else every test is skipped */
static int
card_new(void)
{
    nv4                      = calloc(1, sizeof(nv4_t));
    nv4->vram_size           = VRAM_SIZE;
    nv4->vram_mask           = VRAM_SIZE - 1;
    nv4->svga.vram           = calloc(1, VRAM_SIZE + 4096); /* as svga_init: the lane moves it */
    nv4->svga.changedvram    = calloc(1, VRAM_SIZE >> 12);
    nv4->svga.monitor        = &mon;
    nv4->render_threads      = 1;
    nv4->gpu_raster          = 1;
    mon.mon_changeframecount = 2;
    nv4_3d_init(nv4);
    return nv4->batch3d->gpu != NULL;
}

static void
card_free(void)
{
    nv4_3d_close(nv4);
    free(nv4->svga.vram);
    free(nv4->svga.changedvram);
    free(nv4);
}

/* After a flush: every flush verified and none differed; the GPU took
   <batches> batches more than before and left none to the CPU */
static uint64_t seen_batches;

static void
check_gpu(uint64_t batches, const char *what)
{
    uint64_t n, f;

    nv4_gpu_counts(nv4->batch3d->gpu, &n, &f);
    if (nv4->batch3d->vbad || f || (n - seen_batches != batches)) {
        fprintf(stderr, "  %s: %u of %u flushes differ, GPU took %llu (want %llu), left %llu\n", what, nv4->batch3d->vbad,
                nv4->batch3d->vflushes, (unsigned long long) (n - seen_batches), (unsigned long long) batches,
                (unsigned long long) f);
        failures++;
    }
    seen_batches = n;
}

/* The 3D surfaces as 0x53 leaves them: color A8R8G8B8 at COL_BASE,
   depth at Z_BASE (64 KB limits each); swizzled 2^wl by 2^hl, or rows
   of <pitch> (64 pixels by 32 rows). The user clip is the surface. */
static void
surfaces(int swz, int wl, int hl, uint32_t pitch, int zeta)
{
    NV4_GR(nv4, NV4_PGRAPH_SURFACE)         = swz ? 2 : 1;
    NV4_GR(nv4, NV4_PGRAPH_BSWIZZLE2)       = ((uint32_t) hl << 24) | ((uint32_t) wl << 16);
    NV4_GR(nv4, NV4_PGRAPH_BPIXEL)          = 0xc << 8;
    NV4_GR(nv4, NV4_PGRAPH_BBASE + 2 * 4)   = COL_BASE;
    NV4_GR(nv4, NV4_PGRAPH_BOFFSET + 2 * 4) = 0;
    NV4_GR(nv4, NV4_PGRAPH_BPITCH + 2 * 4)  = pitch;
    NV4_GR(nv4, NV4_PGRAPH_BLIMIT + 2 * 4)  = 0xffff;
    NV4_GR(nv4, NV4_PGRAPH_BBASE + 3 * 4)   = Z_BASE;
    NV4_GR(nv4, NV4_PGRAPH_BOFFSET + 3 * 4) = 0;
    NV4_GR(nv4, NV4_PGRAPH_BPITCH + 3 * 4)  = swz ? 0 : pitch;
    NV4_GR(nv4, NV4_PGRAPH_BLIMIT + 3 * 4)  = zeta ? 0xffff : 0x80000000;
    NV4_GR(nv4, NV4_PGRAPH_UCLIP_MIN)       = 0;
    NV4_GR(nv4, NV4_PGRAPH_UCLIP_MIN + 4)   = 0;
    NV4_GR(nv4, NV4_PGRAPH_UCLIP_MAX)       = swz ? (1u << wl) : 64;
    NV4_GR(nv4, NV4_PGRAPH_UCLIP_MAX + 4)   = swz ? (1u << hl) : 32;
    nv4_3d_flush(nv4);
}

static uint32_t
fbits(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

static void
mthd(uint32_t m, uint32_t d)
{
    CHECK(nv4_pgraph_3d_method(nv4, 0, 0x54, m, d) == NV4_GR_OK);
}

/* DX5 state, untextured: depth test LESS with writes when <zbuf>,
   alpha blending (source alpha, inverse source alpha) when <blend> */
static void
dx5_state(int zbuf, int blend)
{
    mthd(0x308, 0);
    mthd(0x310, blend ? ((1u << 20) | (5u << 24) | (6u << 28)) : 0);
    mthd(0x314, zbuf ? ((0x3fu << 24) | (2u << 16) | (1u << 14)) : 0);
}

static void
vertex(int i, float x, float y, float z, uint32_t color)
{
    uint32_t m = 0x400 + i * 0x20;

    mthd(m + 0x00, fbits(x));
    mthd(m + 0x04, fbits(y));
    mthd(m + 0x08, fbits(z));
    mthd(m + 0x0c, fbits(1.0f));
    mthd(m + 0x10, color);
    mthd(m + 0x14, 0);
}

/* A triangle, colors per vertex */
static void
tri(float x0, float y0, float x1, float y1, float x2, float y2, float z, uint32_t c0, uint32_t c1, uint32_t c2)
{
    vertex(0, x0, y0, z, c0);
    vertex(1, x1, y1, z + 0.1f, c1);
    vertex(2, x2, y2, z - 0.1f, c2);
    mthd(0x600, 0x000210);
}

/* A scene starts on known bytes, with nothing in the batch */
static void
fill_vram(void)
{
    nv4_3d_flush(nv4);
    nv4_gpu_wait(nv4->batch3d->gpu, nv4);
    for (uint32_t a = 0; a < 0x40000; a++)
        nv4->svga.vram[a] = (uint8_t) ((a * 0x9e3779b1u) >> 24);
}

/* Overlapping triangles under four states (depth, blending, both,
   neither): runs of different kernel variants in one batch */
static void
test_variants(void)
{
    fill_vram();
    surfaces(0, 0, 0, 256, 1);
    for (int i = 0; i < 6; i++) {
        float o = (float) i * 3.0f;

        dx5_state(1, 0);
        tri(1 + o, 1, 60, 5 + o, 10, 30, 0.3f + 0.05f * i, 0xff102030, 0xff405060, 0xff708090);
        dx5_state(0, 1);
        tri(2, 2 + o, 63, 10, 20 + o, 31, 0.5f, 0x80ff0000, 0x4000ff00, 0xc00000ff);
        dx5_state(1, 1);
        tri(0, 31, 40 + o, 0, 63, 20, 0.4f, 0x60abcdef, 0xa0123456, 0x20fedcba);
        dx5_state(0, 0);
        tri(5, 5, 30, 8 + o, 8, 25, 0.2f, 0xff00ffff, 0xffff00ff, 0xffffff00);
    }
    nv4_3d_flush(nv4);
    check_gpu(1, "variants");
}

/* ROP fills joining a batch that draws into their rows, under ROPs
   with and without the destination, a mono pattern and a transparent
   color: the GPU's (d & A) | (~d & B) */
static void
test_ropfill(void)
{
    static const uint8_t rops[] = { 0x55, 0x5a, 0x66, 0xa0, 0x96, 0xf0, 0x1d };

    fill_vram();
    surfaces(0, 0, 0, 256, 0);
    dx5_state(0, 0);
    tri(0, 0, 64, 0, 0, 32, 0.5f, 0xff112233, 0xff445566, 0xff778899);
    for (unsigned i = 0; i < sizeof(rops); i++) {
        uint32_t r[7];
        uint32_t s = 0x13579bdf * (i + 1), p0 = 0x00ff00ff ^ i, p1 = 0xff00ff00 ^ (i << 8);

        r[0] = nv4_rop3_ref(rops[i], p0, s, 0xffffffffu);
        r[1] = nv4_rop3_ref(rops[i], p0, s, 0);
        r[2] = nv4_rop3_ref(rops[i], p1, s, 0xffffffffu);
        r[3] = nv4_rop3_ref(rops[i], p1, s, 0);
        r[4] = 0x8142a5c3 ^ i;
        r[5] = 0x3cf00f96;
        r[6] = NV4_ROPFILL_PAT | (i % 3) | ((i & 1) ? NV4_ROPFILL_SKIP0 : 0);
        CHECK(nv4_3d_fill_rop(nv4, COL_BASE, 256, COL_BASE + 0xffff, 4, (int) i, (int) i * 2, 40 + (int) i, 20 + (int) i,
                              r));
    }
    nv4_3d_flush(nv4);
    check_gpu(1, "ROP fills");
}

/* A swizzled target with depth: rows alias, so the GPU takes the batch
   as one workgroup in order */
static void
test_serial(void)
{
    fill_vram();
    surfaces(1, 5, 4, 0, 1);
    for (int i = 0; i < 5; i++) {
        dx5_state(1, i & 1);
        tri(0, (float) i, 32, 3.0f * i, 4.0f * i, 16, 0.2f + 0.1f * i, 0xa0ff8000, 0x6000ff80, 0xff8000ff);
    }
    nv4_3d_flush(nv4);
    check_gpu(1, "swizzled target");
}

/* Screamer 4x4 draws with adjacent depth/color surfaces. These batches
   must use the parallel kernel. */
static void
test_adjacent_depth(void)
{
    fill_vram();
    surfaces(0, 0, 0, 256, 1);
    NV4_GR(nv4, NV4_PGRAPH_BBASE + 3 * 4) = COL_BASE - 32 * 256;
    dx5_state(1, 1);
    tri(0, 0, 64, 4, 20, 32, 0.3f, 0x80102030, 0x80405060, 0x80708090);
    CHECK(!nv4->batch3d->serial);
    CHECK(nv4->batch3d->nregions == 2);
    nv4_3d_flush(nv4);
    check_gpu(1, "adjacent depth");
}

/* A screen-to-screen copy behind a batch still in flight. The lane
   queues it on the GPU behind the batch (nv4_gpu_copy): nothing is left
   for the CPU, and the bytes are there once the vertical blank waits.
   With NV4_GPU_NO_COPY (cpu = 1) it waits for the next flush on the CPU
   (copy.pending) instead. */
static void
test_deferred_gpu_copy(int cpu)
{
    const char *what = cpu ? "deferred copy (CPU)" : "deferred copy (GPU)";

    fill_vram();
    surfaces(0, 0, 0, 256, 0);
    dx5_state(0, 0);
    nv4->batch3d->verify = 0; /* leave the submission in flight */
    tri(0, 0, 64, 0, 0, 32, 0.5f, 0xff112233, 0xff445566, 0xff778899);
    memset(nv4->svga.vram + 0x40000, 0, 8192);
    CHECK(nv4_3d_copy(nv4, COL_BASE, 0x40000, 256, 256, 256, 32));
    CHECK(nv4->batch3d->copy.pending == cpu);
    nv4_3d_vblank(nv4, 0x40000, 0x41fff);
    CHECK(!nv4->batch3d->copy.pending);
    CHECK(!memcmp(nv4->svga.vram + COL_BASE, nv4->svga.vram + 0x40000, 8192));
    check_gpu(1, what);
    nv4->batch3d->verify = 1;
}

/* Reuse staged texture bytes, then change them between batches. The
   verifier compares every textured batch with the CPU renderer. */
static void
test_texture_cache(void)
{
    fill_vram();
    surfaces(0, 0, 0, 256, 0);
    NV4_GR(nv4, NV4_PGRAPH_CTX_SWITCH3) = 1;
    for (int pass = 0; pass < 4; pass++) {
        if (pass == 0 || pass == 2)
            memset(nv4->svga.vram + 0x30000, pass ? 0x69 : 0x35, 4096);
        dx5_state(0, 0);
        mthd(0x304, 0x30000);
        mthd(0x308, (7u << 8) | (1u << 12) | (5u << 16) | (5u << 20));
        mthd(0x310, 7);
        tri(0, 0, 64, 0, 0, 32, 0.5f, 0xffffffff, 0xffffffff, 0xffffffff);
        nv4_3d_flush(nv4);
        check_gpu(1, "texture cache");
    }
    NV4_GR(nv4, NV4_PGRAPH_CTX_SWITCH3) = 0;
}

/* Decal mask and modulate mask take the texel where its mask bit is set. A Y8 texture has none: all
   of it is drawn, dark texels too (NVIDIA's OpenGL driver 21.83 with GLQuake's light maps) */
static void
test_mask_modes(void)
{
    static const struct {
        int      fmt;
        int      bytes; /* a texel's */
        uint32_t tex;
        int      mode;
        uint32_t want;  /* over a diffuse color of ff00ff80h */
    } c[] = {
        { 1, 1, 0x40, 5, 0xff404040 },
        { 1, 1, 0xc0, 5, 0xffc0c0c0 },
        { 1, 1, 0x40, 6, 0xff004020 },
        { 2, 2, 0x7fff, 5, 0xff00ff80 },
        { 2, 2, 0xffff, 5, 0xffffffff },
        { 2, 2, 0x7c00, 6, 0xff00ff80 },
    };

    for (size_t i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        uint32_t got;

        fill_vram();
        surfaces(0, 0, 0, 256, 0);
        NV4_GR(nv4, NV4_PGRAPH_CTX_SWITCH3) = 1;
        for (int a = 0; a < 4096; a++)
            nv4->svga.vram[0x30000 + a] = (uint8_t) (c[i].tex >> ((a & (c[i].bytes - 1)) * 8));
        dx5_state(0, 0);
        mthd(0x304, 0x30000);
        mthd(0x308, 1u | ((uint32_t) c[i].fmt << 8) | (1u << 12) | (5u << 16) | (5u << 20) | (1u << 24) | (1u << 28));
        mthd(0x30c, (1u << 28) | (1u << 24));
        mthd(0x310, (uint32_t) c[i].mode);
        tri(0, 0, 64, 0, 0, 32, 0.5f, 0xff00ff80, 0xff00ff80, 0xff00ff80);
        nv4_3d_flush(nv4);
        check_gpu(1, "mask modes");
        nv4_gpu_wait(nv4->batch3d->gpu, nv4);
        memcpy(&got, nv4->svga.vram + COL_BASE + 5 * 256 + 5 * 4, 4);
        if (got != c[i].want) {
            fprintf(stderr, "  mask modes, case %d: %08x, want %08x\n", (int) i, got, c[i].want);
            failures++;
        }
    }
    NV4_GR(nv4, NV4_PGRAPH_CTX_SWITCH3) = 0;
}

/* pseudo-random texture bytes from <lo> to <hi> (exclusive) */
static void
tex_bytes(uint32_t lo, uint32_t hi, uint32_t seed)
{
    uint32_t x = seed * 2654435761u + 1;

    for (uint32_t a = lo; a < hi; a++) {
        x                  = x * 1664525u + 1013904223u;
        nv4->svga.vram[a] = (uint8_t) (x >> 24);
    }
}

/* The TNT's minify codes: 4 bilinear in the nearest level, 5 point samples of two levels (as in
   envytools). A 2x2 texture, left black, right white, and a white 1x1 level; then the same texture
   without its second level. Drawn on the lane too, which the verifier compares. */
static uint32_t
min_sample_lod(int code, int levels, float u, int bias, float lod)
{
    nv4_3d_tcache_t tc = NV4_TCACHE_INIT;
    nv4_3d_tex_t    t;
    int             killed = 0;

    nv4_3d_tex_setup(nv4, &t, 1u | (2u << 6) | (7u << 8) | ((uint32_t) levels << 12) | (1u << 16) | (1u << 20) | (1u << 24) | (1u << 28),
                     (2u << 28) | ((uint32_t) code << 24) | ((uint32_t) bias << 16), 0x30000, 0);
    return nv4_sample(nv4, &t, &tc, u, 0.25f, lod, 0, &killed) & 0xff;
}

static uint32_t
min_sample(int code, int levels, float u)
{
    return min_sample_lod(code, levels, u, 0, 0.25f);
}

static void
test_min_filters(void)
{
    static const uint32_t tex[5] = { 0xff000000, 0xffffffff, 0xff000000, 0xffffffff, 0xffffffff };
    uint32_t              c;

    fill_vram();
    surfaces(0, 0, 0, 256, 0);
    NV4_GR(nv4, NV4_PGRAPH_CTX_SWITCH3) = 1;
    memcpy(nv4->svga.vram + 0x30000, tex, sizeof(tex));
    c = min_sample(4, 2, 0.25f);
    CHECK(c == 0x00);
    c = min_sample(4, 2, 0.5f);
    CHECK((c >= 0x7e) && (c <= 0x80));
    c = min_sample(5, 2, 0.25f);
    CHECK((c >= 0x3e) && (c <= 0x40));
    c = min_sample(4, 1, 0.5f);
    CHECK((c >= 0x7e) && (c <= 0x80));
    c = min_sample(5, 1, 0.45f);
    CHECK(c == 0x00);
    /* one level: the whole part of the level of detail and its bias. The drivers' half a level (04h)
       makes that the nearest one */
    for (int code = 3; code <= 4; code++) {
        CHECK(min_sample_lod(code, 2, 0.25f, 0, 0.9f) == 0x00);
        CHECK(min_sample_lod(code, 2, 0.25f, 0, 1.1f) == 0xff);
        CHECK(min_sample_lod(code, 2, 0.25f, 4, 0.4f) == 0x00);
        CHECK(min_sample_lod(code, 2, 0.25f, 4, 0.6f) == 0xff);
    }
    tex_bytes(0x30000, 0x30000 + 0x1800, 5);
    for (int i = 0; i < 12; i++) {
        dx5_state(0, 0);
        mthd(0x304, 0x30000);
        mthd(0x308, 1u | (2u << 6) | (7u << 8) | ((i >= 6 ? 1u : 6u) << 12) | (5u << 16) | (5u << 20) | (1u << 24) | (1u << 28));
        mthd(0x30c, (2u << 28) | ((uint32_t) (1 + (i % 6)) << 24) | ((uint32_t) 6 << 16));
        mthd(0x310, 7);
        tri((float) i * 5, 0, 64, 2, (float) i * 5, 32, 0.5f, 0xffffffff, 0xffffffff, 0xffffffff);
    }
    nv4_3d_flush(nv4);
    check_gpu(1, "minify filters");
    /* and with the drivers' bias, at levels of detail from 0.1 to 1.2 */
    for (int i = 0; i < 24; i++) {
        dx5_state(0, 0);
        mthd(0x304, 0x30000);
        mthd(0x308, 1u | (2u << 6) | (7u << 8) | (6u << 12) | (5u << 16) | (5u << 20) | (1u << 24) | (1u << 28));
        mthd(0x30c, (2u << 28) | ((uint32_t) (3 + (i & 1)) << 24) | (4u << 16));
        mthd(0x310, 7);
        tri((float) i * 5, 0, 64, 2, (float) i * 5, 32, 0.5f, 0xffffffff, 0xffffffff, 0xffffffff);
    }
    nv4_3d_flush(nv4);
    check_gpu(1, "one mip level, half a level of bias");
    NV4_GR(nv4, NV4_PGRAPH_CTX_SWITCH3) = 0;
}

/* ---- GeForce 256 (NV10 Celsius) textures on the lane: RECT, DXT and
   cube maps, alone and with swizzled textures in one batch ---- */

static nv10_cel_t *cel;
static int         cel_states; /* states drawn by the NV10 tests */

#define CW(m, v) (cel->r[(m) >> 2] = (v))

/* Celsius texture formats (TEX_FORMAT 11:7) */
#define NV10_A8R8G8B8 6
#define NV10_R5G6B5   5
#define NV10_A4R4G4B4 4
#define NV10_DXT1     0x0c
#define NV10_DXT3     0x0e
#define NV10_DXT5     0x0f

/* the render target: A8R8G8B8 128 x 64 at COL_BASE (pitch 512), depth
   at Z_BASE when <zeta>; register combiners giving
   primary * tex0 + (1 - primary) * tex1 in RGB and tex0.a * tex1.a in
   alpha (one general stage writes the alpha product to spare0) */
static void
cel_setup(int zeta)
{
    memset(cel->r, 0, sizeof(cel->r));
    CW(0x184, 1); /* DMA_TEX0/1: the identity window */
    CW(0x188, 1);
    CW(0x194, 1); /* DMA_COLOR, DMA_ZETA */
    CW(0x198, zeta ? 1 : 0);
    CW(0x200, 128u << 16);
    CW(0x204, 64u << 16);
    CW(0x208, 0x108); /* pitch layout, A8R8G8B8 */
    CW(0x20c, 512 | (512u << 16));
    CW(0x210, COL_BASE);
    CW(0x214, Z_BASE);
    CW(0x260, (0x18u << 24) | (0x19u << 16)); /* stage 0 alpha: tex0.a * tex1.a */
    CW(0x278, 12u << 4);                       /* AB to spare0 alpha */
    CW(0x284, 1u << 28);                       /* one general stage */
    CW(0x288, (0x04u << 24) | (0x08u << 16) | (0x09u << 8));
    CW(0x28c, 0x1cu << 8);                     /* alpha: spare0 */
    CW(0x358, 0x01010101);
    CW(0x37c, 0x1d01);
    if (zeta) {
        CW(0x30c, 1);
        CW(0x354, 0x203); /* LEQUAL */
        CW(0x35c, 1);
    }
    cel->state = -1;
}

/* NV_TEX format word: format, levels, log2 size, wraps; cube bit 2 */
static uint32_t
tfmt(int f10, int cube, int levels, int wl, int hl, int wu, int wv)
{
    return 1 | (cube ? 4u : 0) | ((uint32_t) f10 << 7) | ((uint32_t) levels << 12) | ((uint32_t) wl << 16)
        | ((uint32_t) hl << 20) | ((uint32_t) wu << 24) | ((uint32_t) wv << 28);
}

/* texture unit n: format word, offset, GL-order filters (min 1-6, mag
   1-2), RECT pitch and size; off when fmt is 0 */
static void
cel_tex(int n, uint32_t fmt, uint32_t off, int min, int mag, uint32_t pitch, int rw, int rh)
{
    CW(0x218 + n * 4, off);
    CW(0x220 + n * 4, fmt);
    CW(0x228 + n * 4, fmt ? ((1u << 30) | (15u << 14)) : 0); /* MIPMAP_MAX_LOD 15 */
    CW(0x230 + n * 4, pitch << 16);
    CW(0x240 + n * 4, ((uint32_t) rw << 16) | (uint32_t) rh);
    CW(0x248 + n * 4, ((uint32_t) mag << 28) | ((uint32_t) min << 24));
    cel->state = -1;
}

typedef struct {
    float x, y, z, rhw;
    float s[2], t[2], r[2];
    uint32_t color;
} cv_t;

static void
cel_tri(const cv_t *a, const cv_t *b, const cv_t *c)
{
    nv4_d3d_vtx_t v[3];
    const cv_t   *in[3] = { a, b, c };

    memset(v, 0, sizeof(v));
    for (int i = 0; i < 3; i++) {
        v[i].sx       = in[i]->x;
        v[i].sy       = in[i]->y;
        v[i].sz       = in[i]->z;
        v[i].rhw      = in[i]->rhw;
        v[i].color    = in[i]->color;
        v[i].specular = 0xff000000;
        for (int u = 0; u < 2; u++) {
            v[i].tu[u] = in[i]->s[u];
            v[i].tv[u] = in[i]->t[u];
            v[i].tr[u] = in[i]->r[u];
        }
    }
    nv4_3d_cel_triangle(nv4, 0, cel, &v[0], &v[1], &v[2]);
    if (cel->state >= 0)
        cel_states++;
}

/* A perspective quad over x0,y0-x1,y1 (two triangles): rhw from <q0>
   at the left to <q1> at the right, both units' s,t from s0,t0 to
   s1,t1 (unit 1's mirrored), r per corner from <r> */
static void
cel_quad(float x0, float y0, float x1, float y1, float q0, float q1, float s0, float t0, float s1, float t1,
         const float r[4], uint32_t c0, uint32_t c1)
{
    cv_t v[4];

    for (int i = 0; i < 4; i++) {
        int   right = (i == 1) || (i == 2);
        int   down  = (i >= 2);
        float q     = right ? q1 : q0;

        memset(&v[i], 0, sizeof(v[i]));
        v[i].x     = right ? x1 : x0;
        v[i].y     = down ? y1 : y0;
        v[i].z     = 0.25f + 0.1f * (float) i;
        v[i].rhw   = q;
        v[i].s[0]  = right ? s1 : s0;
        v[i].t[0]  = down ? t1 : t0;
        v[i].s[1]  = right ? s0 : s1;
        v[i].t[1]  = down ? t0 : t1;
        v[i].r[0]  = r ? r[i] : 0.0f;
        v[i].r[1]  = r ? -r[3 - i] : 0.0f;
        v[i].color = (i & 1) ? c1 : c0;
    }
    cel_tri(&v[0], &v[1], &v[2]);
    cel_tri(&v[0], &v[2], &v[3]);
}

/* the batch's pixels went through the lane, as the CPU draws them */
static void
cel_flush(const char *what)
{
    nv4_3d_flush(nv4);
    check_gpu(1, what);
}

/* RECT (10h-13h: A1R5G5B5, R5G6B5, A8R8G8B8, I8) of odd sizes and odd
   pitches, coordinates in texels past every edge (clamped), point and
   bilinear; a swizzled texture on the other unit in half of them */
static void
test_nv10_rect(void)
{
    static const int sizes[4][2] = { { 13, 7 }, { 37, 5 }, { 5, 29 }, { 1, 3 } };
    static const int bpp[4]      = { 2, 2, 4, 1 };
    int              k           = 0;

    fill_vram();
    tex_bytes(0x40000, 0xc0000, 1);
    cel_setup(0);
    for (int f = 0; f < 4; f++)
        for (int sz = 0; sz < 4; sz++) {
            int      rw = sizes[sz][0], rh = sizes[sz][1];
            uint32_t pitch = (uint32_t) (rw * bpp[f]) + 2 * (uint32_t) sz + 1; /* odd, past the row */
            uint32_t off   = 0x40000 + (uint32_t) k * 0x1000 + (uint32_t) sz;

            for (int lin = 0; lin < 2; lin++, k++) {
                float x = (float) ((k % 8) * 16), y = (float) ((k / 8) * 16);

                cel_tex(0, tfmt(0x10 + f, 0, 1, 0, 0, 1, 1), off, lin ? 2 : 1, lin ? 2 : 1, pitch, rw, rh);
                if (k & 1)
                    cel_tex(1, tfmt(NV10_A8R8G8B8, 0, 1, 3, 3, 1, 2), 0x60000 + (uint32_t) k * 256, 1, 1, 0, 0, 0);
                else
                    cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
                /* a colour key on unit 0 in a quarter of them: its first
                   texel, which the clamped coordinates repeat */
                CW(0x2ac, 0);
                if ((k & 3) == 3) {
                    uint32_t key = 0;

                    memcpy(&key, &nv4->svga.vram[off], bpp[f]);
                    CW(0x228, cel->r[0x228 >> 2] | 3);
                    CW(0x2ac, key);
                }
                cel_quad(x, y, x + 16, y + 16, 1.0f, 0.4f, -2.3f, -1.7f, (float) rw + 3.1f, (float) rh + 2.6f, NULL,
                         0xff808080, 0xff20e040);
            }
        }
    cel_flush("NV10 RECT");
}

/* DXT1/3/5 with their mip chains, square and not, under every filter
   and the wraps, minified through the levels by perspective; texture 1
   a swizzled one or another DXT; one DXT1 of three-colour blocks only
   (index 3: transparent black) */
static void
test_nv10_dxt(void)
{
    static const int kinds[3] = { NV10_DXT1, NV10_DXT3, NV10_DXT5 };
    static const int mins[6]  = { 1, 2, 3, 4, 5, 6 };
    int              k        = 0;

    fill_vram();
    tex_bytes(0x40000, 0xc0000, 2);
    /* 0x80000: DXT1 64x64 + mips of three-colour blocks, every index
       used (index 3 transparent) */
    for (uint32_t a = 0x80000; a < 0x80000 + 0x1000; a += 8) {
        uint8_t *b = nv4->svga.vram + a;

        if (b[0] | (b[1] << 8)) /* colour0 <= colour1 */
            b[0] = 0, b[1] = 0;
        b[4] |= 0xc0; /* texel 3 index 3 */
    }
    cel_setup(1);
    for (int d = 0; d < 3; d++)
        for (int sq = 0; sq < 2; sq++)
            for (int m = 0; m < 6; m++, k++) {
                int      wl = sq ? 6 : 5, hl = sq ? 6 : 3;
                uint32_t off = 0x40000 + (uint32_t) k * 0x2000;
                float    x = (float) ((k % 9) * 14), y = (float) ((k / 9) * 14);

                cel_tex(0, tfmt(kinds[d], 0, 15, wl, hl, 1 + (k % 4), 1 + ((k / 4) % 4)), off, mins[m], 1 + (m & 1), 0,
                        0, 0);
                if (k % 3 == 0)
                    cel_tex(1, tfmt(NV10_DXT1, 0, 15, 6, 6, 1, 1), 0x80000, 6, 2, 0, 0, 0);
                else if (k % 3 == 1)
                    cel_tex(1, tfmt(NV10_R5G6B5, 0, 15, 4, 5, 2, 1), 0xa0000 + (uint32_t) k * 64, mins[5 - m], 2, 0, 0,
                            0);
                else
                    cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
                cel_quad(x, y, x + 14, y + 14, 1.3f, 0.15f, -0.6f, -0.35f, 2.7f + 0.3f * (float) m, 3.9f, NULL,
                         0xffc04080, 0xff3070f0);
            }
    cel_flush("NV10 DXT");
    /* the three-colour DXT1 alone, magnified and minified */
    for (int m = 0; m < 6; m++) {
        cel_tex(0, tfmt(NV10_DXT1, 0, 15, 6, 6, 1, 1), 0x80000, mins[m], 1 + (m & 1), 0, 0, 0);
        cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
        cel_quad((float) (m * 20), 0, (float) (m * 20 + 20), 64, 2.0f, 0.1f, 0.1f, 0.05f, 1.4f, 6.0f, NULL, 0xffffffff,
                 0xff808080);
    }
    cel_flush("NV10 DXT1 transparent");
}

/* Every kind in one batch, interleaved with plain swizzled textures
   (other kernel variants): RECT, swizzled, DXT, swizzled, again and again */
static void
test_nv10_mixed(void)
{
    fill_vram();
    tex_bytes(0x40000, 0xc0000, 4);
    cel_setup(1);
    for (int i = 0; i < 8; i++) {
        float x = (float) (i * 16);

        cel_tex(0, tfmt(0x12, 0, 1, 0, 0, 1, 1), 0x40001 + (uint32_t) i * 0x800, 2, 2, 63, 11, 9);
        cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
        cel_quad(x, 0, x + 16, 16, 1.0f, 0.5f, -1.0f, -1.0f, 12.0f, 10.0f, NULL, 0xffffffff, 0xff000000);
        cel_tex(0, tfmt(NV10_A8R8G8B8, 0, 15, 4, 4, 1, 1), 0x50000 + (uint32_t) i * 0x800, 6, 2, 0, 0, 0);
        cel_quad(x, 16, x + 16, 32, 1.0f, 0.3f, 0.0f, 0.0f, 3.0f, 2.0f, NULL, 0xff102030, 0xffa0b0c0);
        cel_tex(1, tfmt(NV10_DXT3, 0, 15, 5, 4, 2, 1), 0x60000 + (uint32_t) i * 0x800, 4 + (i & 1), 2, 0, 0, 0);
        cel_quad(x, 32, x + 16, 48, 0.8f, 0.2f, -0.5f, 0.2f, 2.0f, 3.0f, NULL, 0xff00ff00, 0xffff00ff);
        cel_tex(0, tfmt(NV10_DXT5, 0, 15, 3, 5, 4, 2), 0x70000 + (uint32_t) i * 0x800, 6 - (i & 2), 2, 0, 0, 0);
        cel_quad(x, 48, x + 16, 64, 1.4f, 0.3f, -0.6f, 0.5f, 0.9f, -0.7f, NULL, 0xff8080ff, 0xffff8080);
        /* and a TNT-style swizzled-only state */
        cel_tex(0, tfmt(NV10_A8R8G8B8, 0, 1, 3, 3, 1, 1), 0x90000, 1, 1, 0, 0, 0);
        cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
        cel_quad(x + 3, 3, x + 13, 61, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, NULL, 0xff445566, 0xff665544);
    }
    cel_flush("NV10 mixed");
}

/* Cube maps (A8R8G8B8 32x32, R5G6B5 16x16, DXT1 and DXT5 16x16, full
   mip chains) under perspective, the direction sweeping across faces,
   on either unit, point and bilinear, with mips and without */
static void
test_nv10_cube(void)
{
    static const int   fm[4][2]   = { { NV10_A8R8G8B8, 5 }, { NV10_R5G6B5, 4 }, { NV10_DXT1, 4 }, { NV10_DXT5, 4 } };
    static const int   filt[5][2] = { { 1, 1 }, { 2, 2 }, { 3, 1 }, { 6, 2 }, { 4, 2 } };
    static const float dirs[4][3][4] = {
        /* s, t, r per corner (times q in the setup) */
        { { 1.0f, 0.9f, -0.8f, 0.7f }, { 0.2f, -0.6f, 1.0f, 0.9f }, { -0.5f, 0.8f, 0.6f, -1.0f } },
        { { -1.0f, -0.2f, 0.3f, 0.1f }, { 0.4f, 1.0f, -1.0f, 0.2f }, { 0.9f, -0.3f, 0.2f, 1.0f } },
        { { 0.05f, 0.1f, -0.1f, 0.02f }, { 0.08f, -0.03f, 0.1f, 0.1f }, { 1.0f, 1.0f, 1.0f, 1.0f } },
        { { 3.0f, -2.0f, 0.5f, -0.4f }, { -0.5f, 2.5f, 3.0f, -2.0f }, { -1.0f, 0.5f, -3.0f, 2.0f } },
    };
    int k = 0;

    fill_vram();
    tex_bytes(0x40000, 0xc0000, 3);
    cel_setup(1);
    for (int f = 0; f < 4; f++)
        for (int fl = 0; fl < 5; fl++)
            for (int unit = 0; unit < 2; unit++, k++) {
                uint32_t     off = 0x40000 + (uint32_t) k * 0x4000;
                float        x = (float) ((k % 8) * 16), y = (float) ((k / 8) * 13);
                cv_t         v[4];

                cel_tex(unit, tfmt(fm[f][0], 1, 15, fm[f][1], fm[f][1], 3, 3), off, filt[fl][0], filt[fl][1], 0, 0, 0);
                if (k & 2)
                    cel_tex(unit ^ 1, tfmt(NV10_A4R4G4B4, 0, 15, 4, 4, 2, 1), 0xb0000 + (uint32_t) k * 32, 6, 2, 0, 0,
                            0);
                else
                    cel_tex(unit ^ 1, 0, 0, 0, 0, 0, 0, 0);
                /* the corners' directions (s, t, r) */
                for (int i = 0; i < 4; i++) {
                    float q = (i & 1) ? 0.25f : 1.2f;

                    memset(&v[i], 0, sizeof(v[i]));
                    v[i].x           = x + (((i == 1) || (i == 2)) ? 16.0f : 0.0f);
                    v[i].y           = y + ((i >= 2) ? 13.0f : 0.0f);
                    v[i].z           = 0.5f;
                    v[i].rhw         = q;
                    v[i].s[unit]     = dirs[k % 4][0][i];
                    v[i].t[unit]     = dirs[k % 4][1][i];
                    v[i].r[unit]     = dirs[k % 4][2][i];
                    v[i].s[unit ^ 1] = 0.3f * (float) i - 0.2f;
                    v[i].t[unit ^ 1] = 1.1f - 0.4f * (float) i;
                    v[i].color       = 0xff000000 | (0x40302010u * (uint32_t) (i + 1));
                }
                cel_tri(&v[0], &v[1], &v[2]);
                cel_tri(&v[0], &v[2], &v[3]);
            }
    cel_flush("NV10 cube maps");
    /* both units cube maps, one big perspective quad */
    cel_tex(0, tfmt(NV10_A8R8G8B8, 1, 15, 5, 5, 3, 3), 0x40000, 6, 2, 0, 0, 0);
    cel_tex(1, tfmt(NV10_DXT5, 1, 15, 4, 4, 3, 3), 0x60000, 3, 1, 0, 0, 0);
    {
        static const float rr[4] = { 1.0f, -0.5f, -1.0f, 0.5f };

        cel_quad(0, 0, 128, 64, 1.5f, 0.2f, -1.0f, -0.8f, 1.0f, 0.9f, rr, 0xff806040, 0xff4080c0);
    }
    cel_flush("NV10 two cube maps");
}

/* Cube maps in one batch with RECT, DXT and swizzled textures, the
   direction on unit 0 and unit 1 by turns */
static void
test_nv10_cube_mixed(void)
{
    static const float rr[4] = { 0.7f, -0.9f, 0.4f, 1.0f };

    fill_vram();
    tex_bytes(0x40000, 0xc0000, 5);
    cel_setup(1);
    for (int i = 0; i < 8; i++) {
        float x = (float) (i * 16);

        cel_tex(0, tfmt(0x11, 0, 1, 0, 0, 1, 1), 0x40003 + (uint32_t) i * 0x800, 2, 1 + (i & 1), 51, 23, 9);
        cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
        cel_quad(x, 0, x + 16, 16, 1.0f, 0.5f, -1.0f, -1.0f, 25.0f, 10.0f, NULL, 0xffffffff, 0xff000000);
        cel_tex(i & 1, tfmt(NV10_R5G6B5, 1, 15, 3, 3, 3, 3), 0x70000 + (uint32_t) i * 0x800, 6 - (i & 2), 2, 0, 0, 0);
        cel_tex((i & 1) ^ 1, tfmt(NV10_DXT1, 0, 15, 4, 4, 1, 2), 0x80000 + (uint32_t) i * 0x400, 3, 1, 0, 0, 0);
        cel_quad(x, 16, x + 16, 40, 1.4f, 0.3f, -0.6f, 0.5f, 0.9f, -0.7f, rr, 0xff8080ff, 0xffff8080);
        cel_tex(0, tfmt(NV10_A8R8G8B8, 0, 15, 4, 4, 1, 1), 0x50000 + (uint32_t) i * 0x800, 6, 2, 0, 0, 0);
        cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
        cel_quad(x, 40, x + 16, 64, 1.0f, 0.3f, 0.0f, 0.0f, 3.0f, 2.0f, NULL, 0xff102030, 0xffa0b0c0);
    }
    cel_flush("NV10 cube maps mixed");
}

/* INDEX8: swizzled 8-bit indices with their mip chains through two
   palettes (PALETTE_OFFSET 250h/254h), on either unit, under every
   filter, mixed with ordinary swizzled textures in one batch */
#define NV10_INDEX8 0x0b

static void
test_nv10_index8(void)
{
    static const int mins[6] = { 1, 2, 3, 4, 5, 6 };
    int              k       = 0;

    fill_vram();
    tex_bytes(0x40000, 0xa0000, 3); /* indices, other textures */
    tex_bytes(0xa0000, 0xa0800, 4); /* two palettes of 256 words */
    cel_setup(1);
    for (int unit = 0; unit < 2; unit++)
        for (int sq = 0; sq < 2; sq++)
            for (int m = 0; m < 6; m++, k++) {
                int      wl = sq ? 6 : 5, hl = sq ? 6 : 3;
                uint32_t off = 0x40000 + (uint32_t) k * 0x2000;
                float    x = (float) ((k % 8) * 16), y = (float) ((k / 8) * 16);

                cel_tex(unit, tfmt(NV10_INDEX8, 0, 15, wl, hl, 1 + (k % 4), 1 + ((k / 4) % 4)), off, mins[m],
                        1 + (m & 1), 0, 0, 0);
                CW(0x250 + unit * 4, 0xa0000 + (uint32_t) (k & 1) * 0x400);
                if (k % 3 == 0)
                    cel_tex(!unit, tfmt(NV10_A8R8G8B8, 0, 1, 3, 3, 1, 2), 0x9a000 + (uint32_t) k * 256, 1, 2, 0, 0,
                            0);
                else
                    cel_tex(!unit, 0, 0, 0, 0, 0, 0, 0);
                cel_quad(x, y, x + 16, y + 16, 1.2f, 0.2f, -0.4f, -0.3f, 2.3f + 0.4f * (float) m, 3.1f, NULL,
                         0xffc0a060, 0xff4080f0);
            }
    cel_flush("NV10 INDEX8");
    /* paletted and ordinary textures interleaved, the palettes switching */
    for (int r = 0; r < 8; r++) {
        float x = (float) (r * 16);

        cel_tex(0, tfmt(NV10_INDEX8, 0, 1, 5, 5, 1, 1), 0x40000 + (uint32_t) r * 0x400, 1 + (r & 1), 2, 0, 0, 0);
        CW(0x250, 0xa0000 + (uint32_t) (r & 1) * 0x400);
        cel_tex(1, 0, 0, 0, 0, 0, 0, 0);
        cel_quad(x, 0, x + 16, 20, 1.0f, 0.3f, 0.0f, 0.0f, 2.0f, 2.0f, NULL, 0xffffffff, 0xff808080);
        cel_tex(0, tfmt(NV10_R5G6B5, 0, 1, 4, 4, 1, 1), 0x60000 + (uint32_t) r * 0x200, 1, 2, 0, 0, 0);
        cel_quad(x, 20, x + 16, 40, 1.0f, 0.3f, 0.0f, 0.0f, 2.0f, 2.0f, NULL, 0xffffffff, 0xff808080);
    }
    cel_flush("NV10 INDEX8 mixed");
}

/* W-buffering (290h bit 16): the depth is 1/q per pixel, the vertices'
   1/w already scaled so it runs 0-1 over the buffer (nv10_celsius.c
   to_window). Interpenetrating perspective quads with depth LEQUAL on
   the lane and the CPU; then a flat quad at 1/w = 4 (w 0.25) leaves
   0.25 x (2^24 - 1) in the depth buffer's bits 31:8. */
static void
test_nv10_wbuf(void)
{
    uint32_t z;

    fill_vram();
    cel_setup(1);
    CW(0x290, 0x10000);
    for (int i = 0; i < 6; i++) {
        float o = (float) i * 9.0f;

        cel_quad(2 + o, 2, 70 + o, 60, 1.3f + 0.2f * (float) i, 1.05f, 0, 0, 1, 1, NULL, 0xff2040c0 + (uint32_t) i,
                 0xffc04020);
        cel_quad(5, 1 + o * 0.5f, 120, 40 + o * 0.5f, 1.02f, 1.6f - 0.1f * (float) i, 0, 0, 1, 1, NULL, 0xff40c040,
                 0xff808000 + (uint32_t) i);
    }
    cel_flush("NV10 W-buffer");

    fill_vram();
    cel_setup(1);
    CW(0x290, 0x10000);
    CW(0x354, 0x207); /* ALWAYS */
    cel_quad(0, 0, 16, 16, 4.0f, 4.0f, 0, 0, 1, 1, NULL, 0xffffffff, 0xffffffff);
    cel_flush("NV10 W-buffer value");
    nv4_gpu_wait(nv4->batch3d->gpu, nv4);
    memcpy(&z, nv4->svga.vram + Z_BASE + 5 * 512 + 5 * 4, 4);
    if ((z >> 8) != (uint32_t) (0.25f * 16777215.0f)) {
        fprintf(stderr, "  NV10 W-buffer value: depth %06x, want %06x\n", z >> 8, (uint32_t) (0.25f * 16777215.0f));
        failures++;
    }
}

/* Every blend equation with constant-colour factors, over each other;
   overlapping clip windows, inclusive and exclusive; a different colour
   key on each unit */
static void
test_nv10_raster(void)
{
    static const uint32_t eqs[5] = { 0x8006, 0x800a, 0x800b, 0x8007, 0x8008 };
    static const uint32_t fac[6] = { 0x8001, 0x8002, 0x8003, 0x8004, 0x302, 1 };

    fill_vram();
    cel_setup(0);
    CW(0x288, 0x04); /* the primary colour, its alpha */
    CW(0x28c, 0x14 << 8);
    CW(0x304, 1);
    for (int i = 0; i < 30; i++) {
        CW(0x350, eqs[i % 5]);
        CW(0x344, fac[i % 6]);
        CW(0x348, fac[(i / 5 + i) % 6]);
        CW(0x34c, 0x80402010u * (uint32_t) (i * 2 + 1));
        cel->state = -1;
        cel_quad((float) (i * 3), (float) i, (float) (i * 3 + 40), (float) (i + 34), 1.0f, 0.7f, 0, 0, 1, 1, NULL,
                 0x9f3377bbu * (uint32_t) (i * 2 + 1), 0x40e09020);
    }
    cel_flush("NV10 blend equations");

    fill_vram();
    cel_setup(0);
    CW(0x288, 0x04);
    CW(0x304, 1);
    CW(0x344, 1);
    CW(0x348, 1);
    for (int excl = 0; excl < 2; excl++) {
        CW(0x2b4, excl);
        for (int i = 0; i < 8; i++) {
            uint32_t x0 = 2048 + 5 + (uint32_t) i * 11, y0 = 2048 + (uint32_t) ((i * 23) % 40);

            CW(0x2c0 + i * 4, ((x0 + 25) << 16) | x0);
            CW(0x2e0 + i * 4, ((y0 + 17) << 16) | y0);
        }
        cel->state = -1;
        cel_quad(0, 0, 128, 64, 1.0f, 1.0f, 0, 0, 1, 1, NULL, 0x20202020, 0x10203040);
    }
    cel_flush("NV10 clip windows");

    fill_vram();
    cel_setup(0);
    for (uint32_t a = 0; a < 256; a += 4) {
        uint32_t t0 = (a & 4) ? 0xff112233 : 0xffff00ff, t1 = (a & 8) ? 0x80445566 : 0xff00ff00;

        memcpy(nv4->svga.vram + 0x40000 + a, &t0, 4);
        memcpy(nv4->svga.vram + 0x41000 + a, &t1, 4);
    }
    cel_tex(0, tfmt(NV10_A8R8G8B8, 0, 1, 3, 3, 1, 1), 0x40000, 1, 1, 0, 0, 0);
    cel_tex(1, tfmt(NV10_A8R8G8B8, 0, 1, 3, 3, 1, 1), 0x41000, 1, 1, 0, 0, 0);
    CW(0x228, cel->r[0x228 >> 2] | 3);
    CW(0x22c, cel->r[0x22c >> 2] | 3);
    CW(0x2ac, 0xffff00ff);
    CW(0x2b0, 0xff00ff00);
    cel_quad(0, 0, 128, 64, 1.0f, 0.6f, 0, 0, 2, 2, NULL, 0xff808080, 0xffc0c0c0);
    cel_flush("NV10 two colour keys");
}

/* Fog and both colours under perspective (the CPU and the lane must
   divide alike), next to triangles that stay linear: one 1/w for all, and
   a 1/w of 0 */
static void
test_nv10_perspective(void)
{
    static const float q[6][3] = { { 1.0f, 0.1f, 0.4f },  { 0.02f, 3.0f, 0.7f }, { 0.5f, 0.5f, 0.5f },
                                   { 0.0f, 1.0f, 0.3f }, { 1e-6f, 1e-3f, 1.0f }, { 40.0f, 7.0f, 0.9f } };

    fill_vram();
    for (int f0 = 0; f0 < 3; f0++) {
        cel_setup(0);
        CW(0x288, (f0 == 0) ? 0x13040300u : ((f0 == 1) ? 0x04u : 0x05u)); /* fog over the primary; primary; secondary */
        CW(0x28c, 0x14 << 8);
        CW(0x2a8, 0xff30a0e0);
        cel->state = -1;
        for (int i = 0; i < 12; i++) {
            nv4_d3d_vtx_t v[3];

            memset(v, 0, sizeof(v));
            for (int k = 0; k < 3; k++) {
                v[k].sx       = (float) ((i * 9 + f0 * 5 + (k == 1) * 70 + (k == 2) * 20) % 127) + 0.3f;
                v[k].sy       = (float) (i * 2 + (k == 2) * 38) + 0.6f;
                v[k].sz       = 0.5f;
                v[k].rhw      = q[i % 6][k];
                v[k].color    = 0x9e3779b9u * (uint32_t) (i * 3 + k + 1);
                v[k].specular = 0x7f4a7c15u * (uint32_t) (i * 3 + k + 5);
            }
            nv4_3d_cel_triangle(nv4, 0, cel, &v[0], &v[1], &v[2]);
            cel_states++;
        }
        cel_flush("NV10 fog and colours under perspective");
    }
}

/* The TNT's two triangle classes: colours, highlights and fog under
   perspective, as test_nv10_perspective has them for the GeForce */
static void
test_perspective(void)
{
    static const float q[6][3] = { { 1.0f, 0.1f, 0.4f },  { 0.02f, 3.0f, 0.7f }, { 0.5f, 0.5f, 0.5f },
                                   { 0.0f, 1.0f, 0.3f }, { 1e-6f, 1e-3f, 1.0f }, { 40.0f, 7.0f, 0.9f } };

    for (int cls = 0x54; cls <= 0x55; cls++) {
        int      dx6 = cls == 0x55;
        uint32_t vt  = 0x400, size = dx6 ? 0x28 : 0x20;

        fill_vram();
        surfaces(0, 0, 0, 256, 0);
        for (int i = 0; i < 24; i++) {
            uint32_t bl = (1u << 8) | ((i & 1) << 12) | (((i >> 1) & 1) << 16);

            if (dx6) {
                CHECK(nv4_pgraph_3d_method(nv4, 0, cls, 0x308, 0) == NV4_GR_OK);
                CHECK(nv4_pgraph_3d_method(nv4, 0, cls, 0x30c, 0) == NV4_GR_OK);
                CHECK(nv4_pgraph_3d_method(nv4, 0, cls, 0x338, bl) == NV4_GR_OK);
                CHECK(nv4_pgraph_3d_method(nv4, 0, cls, 0x33c, 0xfu << 26) == NV4_GR_OK);
            } else {
                mthd(0x308, 0);
                mthd(0x310, bl);
                mthd(0x314, 0);
                mthd(0x318, 0x30a0e0);
            }
            for (int k = 0; k < 3; k++) {
                uint32_t v[6];

                v[0] = fbits((float) ((i * 9 + (k == 1) * 60 + (k == 2) * 20) % 63) + 0.3f);
                v[1] = fbits((float) (i / 2 + (k == 2) * 19) + 0.6f);
                v[2] = fbits(0.5f);
                v[3] = fbits(q[i % 6][k]);
                v[4] = 0x9e3779b9u * (uint32_t) (i * 3 + k + 1);
                v[5] = 0x7f4a7c15u * (uint32_t) (i * 3 + k + 5);
                for (int n = 0; n < 6; n++)
                    CHECK(nv4_pgraph_3d_method(nv4, 0, cls, vt + (uint32_t) k * size + (uint32_t) n * 4, v[n]) == NV4_GR_OK);
            }
            CHECK(nv4_pgraph_3d_method(nv4, 0, cls, dx6 ? 0x540 : 0x600, 0x210) == NV4_GR_OK);
        }
        if (cls == 0x54) { /* some of them must take the divided path */
            int n = 0;

            for (int i = 0; i < nv4->batch3d->ntris; i++)
                n += nv4->batch3d->tris[i].cpersp;
            CHECK(n > 0);
        }
        nv4_3d_flush(nv4);
        check_gpu(1, dx6 ? "DX6 colours under perspective" : "DX5 colours under perspective");
    }
}

static void
test_nv10(void)
{
    cel = calloc(1, sizeof(*cel));
    test_nv10_rect();
    test_nv10_dxt();
    test_nv10_mixed();
    test_nv10_cube();
    test_nv10_cube_mixed();
    test_nv10_index8();
    test_nv10_wbuf();
    test_nv10_raster();
    test_nv10_perspective();
    printf("NV10 textures on the lane: %d triangles' states drawn\n", cel_states);
    free(cel);
}

int
main(void)
{
    putenv("NV4_3D_VERIFY=1");
    putenv("NV4_GPU_RUN_MIN=1"); /* a run per state change: several variants in a batch */
    /* one card for every scene: the variants compile once */
    if (!card_new()) {
        printf("no Vulkan device: GPU tests skipped\n");
        card_free();
        return 0;
    }
    test_variants();
    test_ropfill();
    test_serial();
    test_adjacent_depth();
    test_texture_cache();
    test_min_filters();
    test_mask_modes();
    test_perspective();
    test_deferred_gpu_copy(0);
    test_nv10();
    card_free();
    /* the CPU's deferred copy, on a card whose lane copies nothing */
    putenv("NV4_GPU_NO_COPY=1");
    seen_batches = 0;
    if (card_new())
        test_deferred_gpu_copy(1);
    card_free();
    if (failures)
        fprintf(stderr, "%d failure(s)\n", failures);
    else
        printf("nv4 3D GPU tests passed\n");
    return failures != 0;
}
