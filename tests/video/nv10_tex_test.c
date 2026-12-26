/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the GeForce 256's (NV10 Celsius) texture types: the
 *          DXT1/3/5 block decoder against hand-worked blocks, and RECT
 *          (linear, any size), DXT and cube-map textures set up from the
 *          Celsius texture methods and sampled from video memory.
 *
 *          The 3D code is included as C.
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

/* What the 3D code reaches outside itself: textures are read from VRAM
   through an identity DMA window; no threads, no GPU lane. */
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
    (void) nv4;
    (void) inst;
    (void) write;
    /* the texture DMA object is VRAM from 0 */
    *addr   = offset;
    *target = 0;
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

/* the NV10 T&L queue (nv10_celsius.c): this test queues no vertices */
void
nv10_tl_drain(nv4_t *nv4)
{
    (void) nv4;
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


/* ------------------------------------------------------------------ */
static nv4_t     *nv4;
static nv10_cel_t cel;

static void
put32(uint32_t a, uint32_t v)
{
    memcpy(nv4->svga.vram + a, &v, 4);
}

static void
put16(uint32_t a, uint16_t v)
{
    memcpy(nv4->svga.vram + a, &v, 2);
}

#define CW(m, v) (cel.r[(m) >> 2] = (v))

/* texture unit 0 from its methods: format word <fmt> (DMA0 added),
   enabled, filters min/mag */
static void
tex_setup(nv4_3d_tex_t *t, uint32_t fmt, uint32_t off, int min, int mag)
{
    CW(0x184, 0x1234); /* DMA_TEX0 */
    CW(0x218, off);
    CW(0x220, fmt | 1);
    CW(0x228, (1u << 30) | (15u << 14)); /* enabled, MIPMAP_MAX_LOD 15 */
    CW(0x248, ((uint32_t) mag << 28) | ((uint32_t) min << 24));
    nv10_cel_tex(nv4, &cel, 0, t);
}

static uint32_t
sample(const nv4_3d_tex_t *t, float u, float v, float lod)
{
    nv4_3d_tcache_t tc = NV4_TCACHE_INIT;

    return nv4_sample(nv4, t, &tc, u, v, lod, 0, NULL);
}

static void
test_dxt_decode(void)
{
    uint8_t  b[16];
    uint32_t o[16];

    /* DXT1, colour0 > colour1: red, blue, 2/3 red + 1/3 blue, 1/3 red +
       2/3 blue; texel i has index i & 3 */
    memset(b, 0, sizeof(b));
    b[0] = 0x00, b[1] = 0xf8; /* F800h red */
    b[2] = 0x1f, b[3] = 0x00; /* 001Fh blue */
    b[4] = b[5] = b[6] = b[7] = 0xe4;
    nv10_dxt_decode(1, b, o);
    CHECK_EQ(o[0], 0xffff0000);
    CHECK_EQ(o[1], 0xff0000ff);
    CHECK_EQ(o[2], 0xffaa0055);
    CHECK_EQ(o[3], 0xff5500aa);
    CHECK_EQ(o[15], 0xff5500aa);

    /* DXT1, colour0 <= colour1: three colours, index 3 transparent black */
    b[0] = 0x1f, b[1] = 0x00;
    b[2] = 0x00, b[3] = 0xf8;
    nv10_dxt_decode(1, b, o);
    CHECK_EQ(o[0], 0xff0000ff);
    CHECK_EQ(o[1], 0xffff0000);
    CHECK_EQ(o[2], 0xff7f007f);
    CHECK_EQ(o[3], 0x00000000);

    /* DXT3: explicit 4-bit alpha, texel i alpha i; four colours even with
       colour0 <= colour1 */
    for (int i = 0; i < 8; i++)
        b[i] = (uint8_t) ((2 * i) | ((2 * i + 1) << 4));
    b[8] = 0x1f, b[9] = 0x00;
    b[10] = 0x00, b[11] = 0xf8;
    b[12] = b[13] = b[14] = b[15] = 0xe4;
    nv10_dxt_decode(3, b, o);
    for (int i = 0; i < 16; i++)
        CHECK_EQ(o[i] >> 24, (uint32_t) i * 0x11);
    CHECK_EQ(o[2] & 0xffffff, 0x5500aa);
    CHECK_EQ(o[3] & 0xffffff, 0xaa0055);

    /* DXT5, alpha0 > alpha1: eight steps; texel i has index i & 7 */
    {
        static const uint32_t a8[8] = { 255, 0, 218, 182, 145, 109, 72, 36 };
        static const uint32_t a6[8] = { 0, 255, 51, 102, 153, 204, 0, 255 };
        uint64_t              ab    = 0;

        for (int i = 0; i < 16; i++)
            ab |= (uint64_t) (i & 7) << (3 * i);
        b[0] = 255, b[1] = 0;
        for (int i = 0; i < 6; i++)
            b[2 + i] = (uint8_t) (ab >> (8 * i));
        nv10_dxt_decode(5, b, o);
        for (int i = 0; i < 16; i++)
            CHECK_EQ(o[i] >> 24, a8[i & 7]);
        /* alpha0 <= alpha1: six steps, then 0 and 255 */
        b[0] = 0, b[1] = 255;
        nv10_dxt_decode(5, b, o);
        for (int i = 0; i < 16; i++)
            CHECK_EQ(o[i] >> 24, a6[i & 7]);
    }
}

/* A8R8G8B8_RECT (12h), 3 x 5 texels, pitch 16: texel x,y = FF0000yxh;
   coordinates in texels, clamped */
static void
test_rect(void)
{
    nv4_3d_tex_t t;

    memset(nv4->svga.vram, 0, VRAM_SIZE);
    for (int y = 0; y < 5; y++)
        for (int x = 0; x < 3; x++)
            put32(0x1000 + y * 16 + x * 4, 0xff000000 | (y << 8) | x);
    CW(0x230, 16 << 16);
    CW(0x240, (3 << 16) | 5);
    tex_setup(&t, (0x12 << 7) | (3u << 24) | (3u << 28) | 0x1000 | 0x50, 0x1000, 1, 1);
    CHECK(t.on && (t.layout == 1) && (t.rw == 3) && (t.rh == 5) && (t.pitch == 16));
    CHECK_EQ(t.size, 16 * 4 + 12);
    CHECK_EQ(sample(&t, 1.5f, 2.5f, 0.0f), 0xff000201);
    CHECK_EQ(sample(&t, 2.9f, 4.9f, 0.0f), 0xff000402);
    CHECK_EQ(sample(&t, 7.0f, -3.0f, 0.0f), 0xff000002); /* clamped */
    /* bilinear: on a texel centre, and half way down between rows 1 and 2 */
    tex_setup(&t, (0x12 << 7) | (3u << 24) | (3u << 28) | 0x1000 | 0x50, 0x1000, 2, 2);
    CHECK_EQ(sample(&t, 1.5f, 0.5f, 0.0f), 0xff000001);
    CHECK_EQ(sample(&t, 2.5f, 2.0f, 0.0f), 0xff000102);

    /* R5G6B5_RECT (11h), 6 x 3, pitch 32 */
    put16(0x2000 + 2 * 32 + 2 * 1, 0xf800);
    CW(0x230, 32 << 16);
    CW(0x240, (6 << 16) | 3);
    tex_setup(&t, (0x11 << 7) | (3u << 24) | (3u << 28) | 0x1000 | 0x50, 0x2000, 1, 1);
    CHECK(t.on && (t.bpp == 2));
    CHECK_EQ(sample(&t, 1.2f, 2.7f, 0.0f), 0xffff0000);
    CHECK_EQ(sample(&t, 0.2f, 2.7f, 0.0f), 0xff000000);
}

/* INDEX8 (0Bh) 4x4, swizzled: each index through the palette at
   PALETTE_OFFSET (A8R8G8B8 words; bit 0 picks the DMA object) */
static void
test_index8(void)
{
    nv4_3d_tex_t t;
    uint32_t     fmt = (0x0bu << 7) | 0x1000 | (2u << 16) | (2u << 20) | (1u << 24) | (1u << 28);

    memset(nv4->svga.vram, 0, VRAM_SIZE);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            nv4->svga.vram[0x3000 + nv4_swizzle(x, y, 2, 2)] = (uint8_t) (y * 4 + x) * 13;
    for (int i = 0; i < 256; i++)
        put32(0x4000 + i * 4, ((uint32_t) (255 - i) << 24) | ((uint32_t) i * 0x010203u & 0xffffff));
    CW(0x250, 0x4000);
    tex_setup(&t, fmt, 0x3000, 1, 1);
    CHECK(t.on && t.pal && (t.bpp == 1) && (t.fmt == 6) && (t.size == 16));
    CHECK_EQ(t.pal_off, 0x4000);
    CHECK_EQ(t.pal_dma, 0x1234);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            uint32_t i = (uint32_t) ((y * 4 + x) * 13) & 0xff;

            CHECK_EQ(sample(&t, ((float) x + 0.5f) / 4.0f, ((float) y + 0.5f) / 4.0f, 0.0f),
                     ((255 - i) << 24) | ((i * 0x010203u) & 0xffffff));
        }
    /* bit 0: the palette through DMA_TEX1 (188h); the low six bits are
       not part of the offset */
    CW(0x188, 0x5678);
    CW(0x250, 0x4000 | 0x3f);
    tex_setup(&t, fmt, 0x3000, 1, 1);
    CHECK_EQ(t.pal_dma, 0x5678);
    CHECK_EQ(t.pal_off, 0x4000);
}

/* DXT1 8x8 with its mip chain (levels 32, 8, 8, 8 bytes); DXT5 16x16 */
static void
test_dxt_tex(void)
{
    nv4_3d_tex_t t;
    uint8_t      blk[8] = { 0x00, 0xf8, 0x1f, 0x00, 0, 0, 0, 0 }; /* all colour0: red */

    memset(nv4->svga.vram, 0, VRAM_SIZE);
    /* level 0: block (1,1) red, the others black */
    memcpy(nv4->svga.vram + 0x4000 + 3 * 8, blk, 8);
    /* level 1 (4x4, one block): blue */
    blk[0] = 0x1f, blk[1] = 0x00, blk[2] = 0x00, blk[3] = 0x00;
    memcpy(nv4->svga.vram + 0x4000 + 32, blk, 8);
    tex_setup(&t, (0x0c << 7) | (3u << 16) | (3u << 20) | (1u << 24) | (1u << 28) | 0x4000 | 0x50, 0x4000, 3, 1);
    CHECK(t.on && (t.layout == 2) && (t.dxt == 1) && (t.levels == 4));
    CHECK_EQ(t.level_off[1], 32);
    CHECK_EQ(t.level_off[2], 40);
    CHECK_EQ(t.level_off[3], 48);
    CHECK_EQ(t.size, 56);
    CHECK_EQ(sample(&t, 5.5f / 8, 6.5f / 8, 0.0f), 0xffff0000);
    CHECK_EQ(sample(&t, 1.5f / 8, 6.5f / 8, 0.0f), 0xff000000);
    CHECK_EQ(sample(&t, 5.5f / 8 + 1.0f, 6.5f / 8 - 1.0f, 0.0f), 0xffff0000); /* repeat */
    CHECK_EQ(sample(&t, 0.3f, 0.3f, 0.9f), 0xff0000ff); /* level 1 */

    /* DXT5 16x16, one level: block (3,2) green with alpha 80h, the rest 0 */
    {
        uint8_t b5[16] = { 0x80, 0x80, 0, 0, 0, 0, 0, 0, 0xe0, 0x07, 0xe0, 0x07, 0, 0, 0, 0 };

        memcpy(nv4->svga.vram + 0x5000 + (2 * 4 + 3) * 16, b5, 16);
        tex_setup(&t, (0x0f << 7) | (4u << 16) | (4u << 20) | (1u << 24) | (1u << 28) | 0x1000 | 0x50, 0x5000, 1, 1);
        CHECK(t.on && (t.dxt == 5) && (t.size == 256));
        CHECK_EQ(sample(&t, 13.5f / 16, 9.5f / 16, 0.0f), 0x8000ff00);
        CHECK_EQ(sample(&t, 9.5f / 16, 9.5f / 16, 0.0f), 0x00000000);
    }
}

/* TEX_ENABLE's MIPMAP_MIN_LOD (29:26) / MAX_LOD (17:14): an A8R8G8B8 8x8
   with four levels (0, 256, 320, 336), level l filled with FF0000F0h + l.
   21.83's OpenGL ICD sets min = max = n for GL_TEXTURE_BASE_LEVEL =
   GL_TEXTURE_MAX_LEVEL = n; its D3D sets max = levels - 1. */
static void
test_lod_clamp(void)
{
    static const uint32_t off[4] = { 0, 256, 320, 336 };
    static const int      sz[4]  = { 64, 16, 4, 1 };
    uint32_t              fmt    = (6u << 7) | (4u << 12) | (3u << 16) | (3u << 20) | (1u << 24) | (1u << 28);
    nv4_3d_tex_t          t;

    memset(nv4->svga.vram, 0, VRAM_SIZE);
    for (int l = 0; l < 4; l++)
        for (int i = 0; i < sz[l]; i++)
            put32(0x6000 + off[l] + i * 4, 0xff0000f0 + l);
    tex_setup(&t, fmt, 0x6000, 3, 1);
    CHECK_EQ(t.levels, 4);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 0.0f), 0xff0000f0);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 2.1f), 0xff0000f2);
    /* the chip rounds to the nearest level (the TNT leaves that to the driver's bias) */
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 0.4f), 0xff0000f0);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 0.6f), 0xff0000f1);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 1.4f), 0xff0000f1);

    /* min = max = 2: level 2 whatever the LOD */
    CW(0x228, (1u << 30) | (2u << 26) | (2u << 14));
    nv10_cel_tex(nv4, &cel, 0, &t);
    CHECK(t.levels == 1 && t.wlog == 1 && t.hlog == 1 && t.offset == 0x6000 + 320 && t.size == 20);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, -1.0f), 0xff0000f2);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 0.0f), 0xff0000f2);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 3.0f), 0xff0000f2);

    /* min 1, max 2: levels 1 and 2 */
    CW(0x228, (1u << 30) | (1u << 26) | (2u << 14));
    nv10_cel_tex(nv4, &cel, 0, &t);
    CHECK(t.levels == 2 && t.wlog == 2 && t.offset == 0x6000 + 256 && t.level_off[1] == 64);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, -2.0f), 0xff0000f1);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 1.0f), 0xff0000f2);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 6.0f), 0xff0000f2);

    /* max 0: level 0 only */
    CW(0x228, 1u << 30);
    nv10_cel_tex(nv4, &cel, 0, &t);
    CHECK(t.levels == 1 && t.wlog == 3 && t.offset == 0x6000);
    CHECK_EQ(sample(&t, 0.3f, 0.6f, 3.0f), 0xff0000f0);
    CW(0x228, (1u << 30) | (15u << 14));
}

/* Face selection and coordinates; an A8R8G8B8 4x4 cube map, one level
   (64 bytes, faces 128 bytes apart), face f filled with FF0000F0h + f */
static void
test_cube(void)
{
    static const float dir[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0.1f, 0, 1 }, { 0, 0, -1 } };
    nv4_3d_tex_t       t;
    nv4_3d_tri_t       tri;
    float              at[AT_COUNT];
    float              s, tt;

    CHECK_EQ(nv10_cube_face(1.0f, 0.2f, -0.3f), 0);
    CHECK_EQ(nv10_cube_face(-1.0f, 0.2f, 0.1f), 1);
    CHECK_EQ(nv10_cube_face(0.1f, 1.0f, 0.3f), 2);
    CHECK_EQ(nv10_cube_face(0.1f, -1.0f, 0.3f), 3);
    CHECK_EQ(nv10_cube_face(0.1f, 0.2f, 1.0f), 4);
    CHECK_EQ(nv10_cube_face(0.1f, 0.2f, -1.0f), 5);
    nv10_cube_st(0, 1.0f, 0.5f, -0.5f, &s, &tt);
    CHECK((s == 0.75f) && (tt == 0.25f));
    nv10_cube_st(2, 0.5f, 1.0f, 0.5f, &s, &tt);
    CHECK((s == 0.75f) && (tt == 0.75f));
    nv10_cube_st(5, 0.5f, -0.5f, -2.0f, &s, &tt);
    CHECK((s == 0.375f) && (tt == 0.625f));

    memset(nv4->svga.vram, 0, VRAM_SIZE);
    for (int f = 0; f < 6; f++)
        for (int i = 0; i < 16; i++)
            put32(0x8000 + f * 128 + i * 4, 0xff0000f0 + f);
    /* face 4 (+Z): texel (3, 0), swizzled index 5, marked */
    put32(0x8000 + 4 * 128 + 5 * 4, 0xff123456);
    tex_setup(&t, 4 | (6 << 7) | (2u << 16) | (2u << 20) | (3u << 24) | (3u << 28) | 0x1000 | 0x50, 0x8000, 1, 1);
    CHECK(t.on && t.cube && (t.face_size == 128));
    CHECK_EQ(t.size, 128 * 5 + 64);
    memset(&tri, 0, sizeof(tri));
    memset(at, 0, sizeof(at));
    for (int f = 0; f < 6; f++) {
        nv4_3d_tcache_t tc = NV4_TCACHE_INIT;

        /* times q = 2: the direction needs no divide */
        at[AT_U0]  = 2.0f * dir[f][0];
        at[AT_V0]  = 2.0f * dir[f][1];
        at[AT_RT0] = 2.0f * dir[f][2];
        CHECK_EQ(nv10_sample_cube(nv4, &t, &tc, &tri, at, 0), 0xff0000f0 + f);
    }
    /* +Z, s = 0.95, t = 0.05: texel (3, 0) */
    {
        nv4_3d_tcache_t tc = NV4_TCACHE_INIT;

        at[AT_U0]  = 0.9f;
        at[AT_V0]  = 0.9f;
        at[AT_RT0] = 1.0f;
        CHECK_EQ(nv10_sample_cube(nv4, &t, &tc, &tri, at, 0), 0xff123456);
    }
}

/* The clip and the colour key of a draw state, from the words NVIDIA's
   drivers write */
static void
test_state(void)
{
    nv4_3d_batch_t *b   = nv4->batch3d;
    nv10_cel_t     *cel = calloc(1, sizeof(*cel));
    nv4_3d_state_t *s;
    int             i;

#undef CW
#define CW(m, v) (cel->r[(m) >> 2] = (v))
/* a clip window's method sets the windows after it too */
#define CWIN(m, v)                 \
    for (int k = 0; k < 8; k++)    \
    CW((m) + k * 4, (v))
    CW(0x184, 1);
    CW(0x188, 1);
    CW(0x194, 1);
    CW(0x200, 256u << 16);
    CW(0x204, 256u << 16);
    CW(0x208, 0x103);
    CW(0x20c, 0x02000200);
    /* 71.84's DirectDraw fill: no bottom edge (bit 27 of 2E0h clear) */
    CWIN(0x2c0, 0x08ff0800);
    CWIN(0x2e0, 0x00000800);
    i = nv10_cel_make_state(nv4, b, cel);
    CHECK(i >= 0);
    s = &b->states[i];
    CHECK((s->cx0 == 0) && (s->cx1 == 256) && (s->cy0 == 0) && (s->cy1 == 256));
    /* an enabled edge still clips */
    CWIN(0x2e0, 0x08630810);
    s = &b->states[nv10_cel_make_state(nv4, b, cel)];
    CHECK((s->cy0 == 16) && (s->cy1 == 100));
    /* 71.89's OpenGL in Windows 2000: 200h and 204h 0, the clip window set */
    CW(0x200, 0);
    CW(0x204, 0);
    CW(0x20c, 0x06000600);
    CWIN(0x2c0, 0x0a070800);
    CWIN(0x2e0, 0x08ff0800);
    s = &b->states[nv10_cel_make_state(nv4, b, cel)];
    CHECK((s->cx0 == 0) && (s->cx1 == 520) && (s->cy0 == 0) && (s->cy1 == 256));
    CHECK(!s->tex[0].ckey && !s->tex[1].ckey);
    /* 53.04's Direct3D colour key on unit 0, then on unit 1 */
    CW(0x220, 1 | (5 << 7) | 0x1000 | (6u << 16) | (6u << 20) | (1u << 24) | (1u << 28));
    CW(0x224, 1 | (5 << 7) | 0x1000 | (6u << 16) | (6u << 20) | (1u << 24) | (1u << 28));
    CW(0x228, 0x40000003);
    CW(0x22c, 0x40000000);
    CW(0x2ac, 0xf81f);
    CW(0x2b0, 0x1234);
    s = &b->states[nv10_cel_make_state(nv4, b, cel)];
    CHECK(s->tex[0].ckey && !s->tex[1].ckey);
    CHECK_EQ(s->color_key[0], 0xf81f);
    CW(0x228, 0x40000000);
    CW(0x22c, 0x40000003);
    s = &b->states[nv10_cel_make_state(nv4, b, cel)];
    CHECK(!s->tex[0].ckey && s->tex[1].ckey);
    CHECK_EQ(s->color_key[1], 0x1234);
#undef CW
    free(cel);
}

int
main(void)
{
    static monitor_t mon;

    nv4                      = calloc(1, sizeof(nv4_t));
    nv4->vram_size           = VRAM_SIZE;
    nv4->vram_mask           = VRAM_SIZE - 1;
    nv4->svga.vram           = calloc(1, VRAM_SIZE);
    nv4->svga.changedvram    = calloc(1, VRAM_SIZE >> 12);
    nv4->svga.monitor        = &mon;
    mon.mon_changeframecount = 2;

    test_dxt_decode();
    test_rect();
    test_dxt_tex();
    test_lod_clamp();
    test_cube();
    test_index8();
    nv4_3d_init(nv4);
    test_state();
    nv4_3d_close(nv4);

    free(nv4->svga.vram);
    free(nv4->svga.changedvram);
    free(nv4);
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    printf("NV10 texture tests passed\n");
    return 0;
}
