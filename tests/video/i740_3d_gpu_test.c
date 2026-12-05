/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the Intel 740's GPU lane (vid_intel_i740_3d.c with
 *          I740_GPU_HAVE_VULKAN) against its CPU rasteriser: random
 *          scenes -- every texture format, tiled and linear, mip maps
 *          and every filter, wrap modes, colour key, Z, alpha test,
 *          blending, fog, specular, culling -- run through
 *            1. the lane with I740_3D_VERIFY (every batch shaded by the
 *               GPU and again by the CPU: no byte may differ),
 *            2. the lane alone (asynchronous, CPU accesses in between),
 *            3. the CPU engine drawing each triangle at once (with the
 *               lane's log2),
 *          and the three local memories must end the same. Textures sit
 *          in "system memory" (AGP), some pages reached through
 *          agpgart_bus_ptr and some only byte by byte; some are changed
 *          between draws, and some sit in local memory (the CPU
 *          fallback). Skipped without a Vulkan device. First, on the CPU
 *          alone: a mesh covers every pixel exactly once (mesh_coverage).
 *
 *          The rasteriser is included as C so the test sees its engine;
 *          vid_intel_i740_vk.c is linked as it is.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_intel_i740_3d.c"

#define VRAM_SIZE (2u << 20)
#define SYS_BASE  0x02000000u
#define SYS_SIZE  (16u << 20)
#define DST       0x010000u
#define DST2      0x0a0000u
#define ZBUF      0x130000u
#define LTEX      0x1c0000u /* a texture in local memory */
#define W         256
#define H         256

char usr_path[1024];

static int      failures;
static uint8_t *sys;
static uint8_t *sys0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* What the rasteriser and vid_intel_i740_vk.c reach outside themselves. */
void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (!getenv("I740_TEST_LOG") && !strstr(fmt, "differ") && !strstr(fmt, "i740 GPU: 3D"))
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

uint8_t
mem_readb_phys(uint32_t addr)
{
    if ((addr >= SYS_BASE) && (addr < (SYS_BASE + SYS_SIZE)))
        return sys[addr - SYS_BASE];
    return 0xff;
}

uint16_t
mem_readw_phys(uint32_t addr)
{
    return mem_readb_phys(addr) | (mem_readb_phys(addr + 1) << 8);
}

/* Every other 4 KB page is "not RAM the aperture maps": the copy then
   reads it byte by byte. */
const uint8_t *
agpgart_bus_ptr(uint32_t addr, uint32_t len)
{
    if ((addr < SYS_BASE) || ((addr + len) > (SYS_BASE + SYS_SIZE)) || ((addr ^ (addr + len - 1)) & ~0xfffu))
        return NULL;
    if ((addr >> 12) & 1)
        return NULL;
    return sys + (addr - SYS_BASE);
}

static void
mark(void *priv, uint32_t addr)
{
    (void) priv;
    (void) addr;
}

static uint32_t rng;

static uint32_t
rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static float
frnd(float lo, float hi)
{
    return lo + (hi - lo) * (float) (rnd() & 0xffffff) / 16777216.0f;
}

/* Texture formats: palettized 1/2/4/8 bits, 1555, 565, 4444, UYVY, YUY2. */
static const uint32_t fmts[] = { 0x00000, 0x10000, 0x20000, 0x30000, 0x40000, 0x48000 | 0x40000, 0x50000 | 0x40000,
                                 0x58000 | 0x40000, 0x60000 | 0x40000 };

/* A random draw state; its texture levels packed at sys_at. */
static int big; /* large mip-mapped textures: the batch's copy fills up */

static void
make_state(i740_3d_t *s, uint32_t *sys_at, int local_tex)
{
    const uint32_t fmt = big ? (0x48000 | 0x40000 | 0x100 | (5u << 23)) : (fmts[rnd() % 9] | ((rnd() & 1) ? 0x100 : 0) | (5u << 23));
    const int      lw  = big ? (9 + rnd() % 2) : (2 + rnd() % 6);
    const int      lh  = big ? (9 + rnd() % 2) : (2 + rnd() % 6);
    const int      mip = big ? 1 : (rnd() % 3);
    int            nl  = mip ? (1 + ((lw > lh) ? lw : lh)) : 1;
    uint32_t       at  = local_tex ? LTEX : *sys_at;

    memset(s, 0, sizeof(*s));
    s->dst_addr  = (rnd() & 3) ? DST : DST2;
    s->dst_desc  = ((W / 4) - 1) | (((H / 4) - 1) << 9) | ((uint32_t) (W * 2 / 8) << 17);
    s->z_addr    = ZBUF;
    s->z_pitch   = W * 2 / 8;
    s->fog_color = rnd() & 0xffffff;
    for (int i = 0; i < 256; i++)
        s->pal[i] = rnd();
    s->state[0x03] = (rnd() % 3) ? 1 : 0;
    s->state[0x04] = rnd() & 1;
    s->state[0x18] = 1 + rnd() % 8;
    s->state[0x0d] = (rnd() % 4) ? 1 : 0;
    s->state[0x1c] = rnd() & 1;
    s->state[0x06] = !(rnd() % 3);
    s->state[0x15] = 1 + rnd() % 13;
    s->state[0x16] = 1 + rnd() % 13;
    s->state[0x05] = !(rnd() % 4);
    s->state[0x1a] = 1 + rnd() % 8;
    s->state[0x19] = rnd() & 0xff;
    s->state[0x07] = !(rnd() % 4);
    s->state[0x08] = !(rnd() % 4);
    s->state[0x12] = rnd() % 6;
    s->state[0x17] = rnd() % 4;
    s->state[0x22] = !(rnd() % 4);
    s->state[0x10] = mip ? (3 + rnd() % 4) : (1 + rnd() % 2);
    s->state[0x11] = 1 + rnd() % 2;
    s->state[0x0e] = 1 + rnd() % 4;
    s->state[0x0f] = 1 + rnd() % 4;
    s->state[0x13] = (uint32_t) (int16_t) (-16 + (int) (rnd() % 33) - 16);
    s->tex[0]      = nl;
    s->tex[1]      = fmt;
    s->tex[2]      = lw | (lh << 16);
    for (int l = 0; l < nl && l < 12; l++) {
        i740_dec_t d;

        s->tex[3 + l] = at;
        i740_3d_decode(s, &d);
        at += (tex_level_len(&d, l) + 7) & ~7u;
    }
    /* the colour key: a value the texture has (raw texel or palette entry) */
    s->ckey = (fmt & 0x40000) ? (local_tex ? 0 : mem_readw_phys(s->tex[3])) : s->pal[rnd() & 1];
    if (!local_tex)
        *sys_at = (at + 0xfff) & ~0xfffu;
}

static void
vertex(i740_vtx_t *v, int textured)
{
    v->x = frnd(-20.0f, (float) W + 20.0f);
    v->y = frnd(-20.0f, (float) H + 20.0f);
    if (!(rnd() % 4)) { /* on the pixel grid: edges and the top-left rule */
        v->x = (float) (int) v->x;
        v->y = (float) (int) v->y;
    }
    v->z = frnd(-0.1f, 1.1f);
    v->w = textured ? frnd(0.05f, 1.0f) : 1.0f;
    for (int c = 0; c < 4; c++) {
        v->c[c] = (float) (rnd() & 0xff);
        v->s[c] = (float) (rnd() & 0xff);
    }
    v->u = frnd(-1.5f, 2.5f);
    v->v = frnd(-1.5f, 2.5f);
}

/* One scene on an engine: everything from the seed, so every engine gets
   the same. Returns its pixel count. */
static uint64_t
scene(i740_3d_eng_t *pe, uint8_t *vram, uint32_t seed, int states, int tris)
{
    uint64_t  npix   = 0;
    uint32_t  sys_at = SYS_BASE;
    i740_3d_t s;

    rng = seed;
    memcpy(sys, sys0, SYS_SIZE);
    for (uint32_t i = 0; i < VRAM_SIZE; i++)
        vram[i] = (uint8_t) (i * 7 + (i >> 9));
    for (int k = 0; k < states; k++) {
        make_state(&s, &sys_at, !big && !(rnd() % 8));
        if (big)
            s.state[0x0d] = 1;
        if (sys_at > (SYS_BASE + SYS_SIZE - (3u << 20)))
            sys_at = SYS_BASE;
        for (int t = 0; t < tris; t++) {
            i740_vtx_t v[3];

            for (int i = 0; i < 3; i++)
                vertex(&v[i], s.state[0x0d]);
            if (!(rnd() % 3)) { /* small ones too */
                for (int i = 1; i < 3; i++) {
                    v[i].x = v[0].x + frnd(-12.0f, 12.0f);
                    v[i].y = v[0].y + frnd(-12.0f, 12.0f);
                }
            }
            npix += i740_3d_draw(pe, &s, &v[0], &v[1], &v[2]);
            switch (rnd() % 64) {
                case 0: /* the parser stops */
                    i740_3d_idle(pe);
                    break;
                case 1: { /* the guest changes a texture, the engine is told */
                    const uint32_t a = s.tex[3];

                    i740_3d_idle(pe);
                    if (a >= SYS_BASE)
                        for (int i = 0; i < 64; i++)
                            sys[(a - SYS_BASE + i) & (SYS_SIZE - 1)] ^= 0x5a;
                    break;
                }
                case 2: { /* the CPU reads and writes the colour buffer */
                    const uint32_t a = DST + (rnd() % (W * H)) * 2;

                    I740_3D_TOUCH(pe, a, a + 64);
                    for (int i = 0; i < 64; i++)
                        vram[a + i] ^= 0xa5;
                    break;
                }
                case 3: /* a BLT */
                    i740_3d_sync(pe);
                    i740_3d_mem_written(pe);
                    break;
                default:
                    break;
            }
        }
    }
    i740_3d_sync(pe);
    return npix;
}

static i740_3d_eng_t *
engine(uint8_t *vram, int gpu, int verify)
{
#ifdef _WIN32
    _putenv(verify ? "I740_3D_VERIFY=1" : "I740_3D_VERIFY=0");
#else
    setenv("I740_3D_VERIFY", verify ? "1" : "0", 1);
#endif
    return i740_3d_eng_init(vram, VRAM_SIZE, mark, NULL, gpu);
}

static void
compare(const uint8_t *a, const uint8_t *b, const char *what)
{
    uint32_t bad = 0, first = 0;

    for (uint32_t i = 0; i < VRAM_SIZE; i++)
        if (a[i] != b[i]) {
            if (!bad)
                first = i;
            bad++;
        }
    if (bad)
        fprintf(stderr, "%s: %u bytes differ, first at %06X (%02X, %02X)\n", what, bad, first, a[first], b[first]);
    CHECK(bad == 0);
}

/* Coverage is watertight: a mesh covers every pixel inside it exactly once.
   3DMark 99 draws its bump-mapping test and title screens as screen-space
   grids with vertices on whole pixels; deciding inside on 1 - b0 - b1 left
   pixels on shared edges out of both triangles (black lines, a "stipple").
   Both a grid like that and a jittered one, each cell split either way. */
static void
mesh_coverage(int jitter)
{
    enum { GW = 30, GH = 26, MW = 800, MH = 600 };
    static uint8_t cnt[MH][MW];
    static float   px[GH + 1][GW + 1], py[GH + 1][GW + 1];
    i740_dec_t     d;
    uint32_t       holes = 0, twice = 0;

    memset(&d, 0, sizeof(d));
    d.cw = MW;
    d.ch = MH;
    memset(cnt, 0, sizeof(cnt));
    for (int j = 0; j <= GH; j++)
        for (int i = 0; i <= GW; i++) {
            px[j][i] = 12.0f + 25.0f * i + ((jitter && i && (i < GW)) ? (float) (rnd() % 1000) / 97.0f - 5.0f : 0.0f);
            py[j][i] = 19.0f + 20.0f * j + ((jitter && j && (j < GH)) ? (float) (rnd() % 1000) / 131.0f - 3.8f : 0.0f);
        }
    for (int j = 0; j < GH; j++)
        for (int i = 0; i < GW; i++) {
            i740_vtx_t v[4];
            int        k[2][3];

            memset(v, 0, sizeof(v));
            v[0].x = px[j][i], v[0].y = py[j][i];
            v[1].x = px[j][i + 1], v[1].y = py[j][i + 1];
            v[2].x = px[j + 1][i + 1], v[2].y = py[j + 1][i + 1];
            v[3].x = px[j + 1][i], v[3].y = py[j + 1][i];
            if ((i + j) & 1) {
                int a[2][3] = { { 0, 1, 2 }, { 2, 3, 0 } };
                memcpy(k, a, sizeof(k));
            } else {
                int a[2][3] = { { 0, 1, 3 }, { 3, 2, 1 } };
                memcpy(k, a, sizeof(k));
            }
            for (int t = 0; t < 2; t++) {
                i740_tri_t tri;

                if (!i740_3d_setup(&d, &v[k[t][0]], &v[k[t][1]], &v[k[t][2]], &tri))
                    continue;
                for (int y = tri.miny; y <= tri.maxy; y++)
                    for (int x = tri.minx; x <= tri.maxx; x++) {
                        float b0, b1, b2;

                        if (i740_3d_cover(&tri, x, y, &b0, &b1, &b2))
                            cnt[y][x]++;
                    }
            }
        }
    /* Inside the mesh's outer border (its edges are straight). */
    for (int y = 19; y < 19 + 20 * GH; y++)
        for (int x = 12; x < 12 + 25 * GW; x++) {
            holes += !cnt[y][x];
            twice += cnt[y][x] > 1;
        }
    printf("i740 coverage (%s grid): %u pixels missed, %u drawn twice\n", jitter ? "jittered" : "3DMark", holes, twice);
    CHECK(holes == 0);
    CHECK(twice == 0);
}

int
main(void)
{
    uint8_t       *vg  = (uint8_t *) malloc(VRAM_SIZE);
    uint8_t       *vv  = (uint8_t *) malloc(VRAM_SIZE);
    uint8_t       *vc  = (uint8_t *) malloc(VRAM_SIZE);
    i740_3d_eng_t *gv, *gg, *cc;
    i740_eng_t    *ev, *eg, *ec;
    uint32_t       seed;

    sys  = (uint8_t *) malloc(SYS_SIZE);
    sys0 = (uint8_t *) malloc(SYS_SIZE);
    rng  = 0x1740;
    for (uint32_t i = 0; i < SYS_SIZE; i++)
        sys0[i] = (uint8_t) rnd();
    mesh_coverage(0);
    mesh_coverage(1);

    gv = engine(vv, 1, 1);
    if (!i740_3d_gpu_on(gv)) {
        printf("i740 GPU lane: no Vulkan device, skipped\n");
        i740_3d_eng_close(gv);
        return failures ? 1 : 0;
    }
    gg = engine(vg, 1, 0);
    cc = engine(vc, 0, 0);
    CHECK(i740_3d_gpu_on(gg));
    ev = (i740_eng_t *) gv;
    eg = (i740_eng_t *) gg;
    ec = (i740_eng_t *) cc;
    ec->det = 1; /* the lane's log2, so the three can agree */

    for (seed = 1; seed <= 32; seed++) {
        char           what[64];

        big = seed > 24;
        const int      states = 4 + (int) (seed % 5) * 6;
        const int      tris   = 6 + (int) (seed % 4) * 20;
        const uint64_t p0     = scene(gv, vv, seed * 2654435761u, states, tris);
        const uint64_t p1     = scene(gg, vg, seed * 2654435761u, states, tris);
        const uint64_t p2     = scene(cc, vc, seed * 2654435761u, states, tris);

        CHECK(p0 == p2);
        CHECK(p1 == p2);
        sprintf(what, "seed %u: verified lane vs CPU", seed);
        compare(vv, vc, what);
        sprintf(what, "seed %u: lane vs CPU", seed);
        compare(vg, vc, what);
    }
    printf("i740 GPU lane: %u batches verified, %u differed, %u texture copies differed; fallbacks:", ev->v_flushes, ev->v_bad,
           ev->v_cap_bad);
    for (int i = 0; i < FB_COUNT; i++)
        printf(" %llu", (unsigned long long) ev->fb[i]);
    printf("\n");
    CHECK(ev->v_flushes > 0);
    CHECK(ev->v_bad == 0);
    CHECK(ev->v_cap_bad == 0);
    CHECK(ev->fb[FB_TEXLOCAL] > 0);
    (void) eg;

    i740_3d_eng_close(gv);
    i740_3d_eng_close(gg);
    i740_3d_eng_close(cc);
    if (failures)
        printf("i740 GPU lane: %d failures\n", failures);
    else
        printf("i740 GPU lane: all passed\n");
    return failures ? 1 : 0;
}
