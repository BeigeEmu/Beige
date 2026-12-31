/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the Number Nine Imagine 128's GPU lane
 *          (vid_n9_i128_3d.c, "Draw 3D on the host GPU (Vulkan)")
 *          against the CPU: the same random TRIAN_3D commands go to a
 *          context drawing at once on the CPU and to one batching for
 *          the GPU, and the frame buffers must end up the same, byte
 *          for byte. The states vary in depth (8/16/32 bpp), Z, blending,
 *          fog, texture formats with and without mipmaps, perspective,
 *          clipping, ROPs and masks; triangles also draw into textures
 *          the batch reads (a conflict flush) and the frame buffer is
 *          read between commands (n9_3d_touch). Both Series 3 and
 *          Series 4 are run. Every GPU flush is also checked by the
 *          lane's own N9_3D_VERIFY compare. Skipped without a Vulkan
 *          device.
 *
 *          The 3D code is included as C; vid_n9_i128_vk.c is linked as it
 *          is. Argument: rounds (20). For finding a failure: N9_TEST_EVERY=n
 *          flushes every n triangles (and prints a differing batch's
 *          triangles), N9_TEST_RAW=1 turns the lane's verifier off and
 *          compares each such flush with the CPU context itself (the
 *          differing bytes and the spans over them), N9_TEST_NOSELF /
 *          N9_TEST_NOTOUCH / N9_TEST_STFLUSH leave out drawing into
 *          textures, host accesses, or batches spanning states;
 *          N9_TEST_LOG=1 shows the lane's log.
 *
 * Authors: Claude (Anthropic) for the Beige project.
 *
 *          Copyright 2026 The Beige authors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_n9_i128_3d.c"

#define VRAM_SIZE (4 << 20)
#define COL_BASE  0x000000
#define Z_BASE    0x100000
#define TEX_BASE  0x200000
#define PAL_BASE  0x3f0000

static int failures;

int n9_do_log;

void
n9_log(const char *fmt, ...)
{
    (void) fmt;
}

void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (!getenv("N9_TEST_LOG") && !strstr(fmt, "differ"))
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

/* what vid_n9_i128_vk.c reaches outside itself (its pipeline cache file) */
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

/* xorshift, so runs repeat */
static uint32_t rs = 0x12345678;

static uint32_t
rnd(void)
{
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return rs;
}

static float
frnd(float lo, float hi)
{
    return lo + (hi - lo) * (float) (rnd() & 0xffffff) / 16777216.0f;
}

static uint32_t
fb(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

static uint32_t  regs[0x400 / 4];
static uint8_t  *vcpu, *vgpu;
static n9_3d_ctx_t ccpu, cgpu;

static void
wr(uint32_t off, uint32_t v)
{
    regs[off >> 2] = v;
}

static const uint8_t tsizes[] = { 0x10, 0x11, 0x12, 0x13, 0x14, 0x0c, 0x0d, 0x1a, 0x0f, 0x1c, 0x1d, 0x1e,
                                  0x08, 0x0e, 0x20, 0x21, 0x24, 0x25, 0x28, 0x29, 0x2a, 0x2c, 0x2d, 0x30 };

/* A random drawing state. self: the texture is the colour buffer. */
static void
random_state(int type, int self)
{
    int      bsel  = rnd() % 3; /* 8, 16, 32 bpp */
    int      bpp   = (bsel == 0) ? 1 : ((bsel == 1) ? 2 : 4);
    uint32_t dptch = 512;
    uint32_t c3d, tc, tsize;
    int      lw2 = 2 + rnd() % 6, lh2 = 2 + rnd() % 6;

    if (bsel == 1 && (rnd() & 1))
        bsel = 3; /* the other 16-bit layout */
    wr(DE_BUF_CTRL, ((uint32_t) bsel << 24) | ((rnd() & 1) ? 0 : ((rnd() & 3) << 26)));
    wr(DE_DORG, COL_BASE);
    wr(DE_DPTCH, dptch * bpp);
    wr(DE_ZORG, Z_BASE);
    wr(DE_ZPTCH, dptch * ((bpp == 4) ? 4 : 2));
    wr(DE_SORG, 0);
    wr(DE_CMD_PAT, 0);
    wr(DE_CMD_STY, 1);
    wr(DE_CMD_ROP, (rnd() & 3) ? 0x0c : (rnd() & 0x0f));
    wr(DE_MASK, (rnd() & 3) ? 0xffffffff : rnd());
    wr(DE_CMD_CLP, rnd() & 3);
    wr(DE_CLPTL, ((uint32_t) (rnd() % 64) << 16) | (rnd() % 64));
    wr(DE_CLPBR, ((uint32_t) (150 + rnd() % 200) << 16) | (150 + rnd() % 200));
    wr(DE_FORE, rnd());
    wr(DE_BACK, rnd());
    wr(DE_FOG_COL, rnd());
    wr(DE_ALPHA, rnd());
    wr(DE_ACNTRL, rnd());
    wr(DE_GLBLENDC, rnd());
    wr(DE_KEY3D_LO, rnd());
    wr(DE_KEY3D_HI, rnd());
    wr(DE_TBORD, rnd());
    wr(DE_HITH, fb(frnd(-0.5f, 0.3f)));
    wr(DE_YON, fb(frnd(0.6f, 2.0f)));

    /* every bit but the area pattern's; culling only now and then */
    c3d = rnd();
    if (rnd() & 3)
        c3d &= ~0x800000;
    wr(DE_3DCNTRL, c3d);

    tsize = tsizes[rnd() % sizeof(tsizes)];
    if (type == N9_T2R)
        tsize &= 0x1f;
    tc = (rnd() & 0x00000ffe) | 1 | ((uint32_t) lw2 << 16) | ((uint32_t) lh2 << 20) | (tsize << 24) | (rnd() & 0x80000000);
    if (rnd() % 5 == 0)
        tc &= ~1; /* untextured */
    wr(DE_TEXCNTRL, tc);
    wr(DE_TPTCH, 0);
    wr(DE_SPTCH, 0);
    for (int i = 0; i < 10; i++) {
        uint32_t org = TEX_BASE + (rnd() % 0x1000) * 0x100;

        if (self)
            org = COL_BASE + (rnd() % 64) * 0x400;
        wr(((type == N9_T2R4) ? DE_LOD0_T2R4 : DE_LOD0_T2R) + i * 4, org);
    }
    wr(DE_TPAL_ORG, PAL_BASE + (rnd() % 16) * 0x400);
}

static void
random_tri(void)
{
    uint32_t cm = (rnd() & 1) ? 0xffffffff : 0xff1e1e1e; /* colours below a 5-bit format's highest step */

    for (int v = 0; v < 3; v++) {
        int   cp = 1 + v * 8;
        float x  = frnd(-30.0f, 360.0f), y = frnd(-30.0f, 360.0f);

        if (rnd() & 1) {
            x = (float) (int) x; /* on the pixel grid: the edge rules */
            y = (float) (int) y;
        }
        wr(DE_CP0 + cp * 4, fb(x));
        wr(DE_CP0 + (cp + 1) * 4, fb(y));
        wr(DE_CP0 + (cp + 2) * 4, fb(frnd(-0.1f, 1.1f)));
        wr(DE_CP0 + (cp + 3) * 4, fb(frnd(0.05f, 3.0f)));
        wr(DE_CP0 + (cp + 4) * 4, rnd() & cm);
        wr(DE_CP0 + (cp + 5) * 4, rnd() & cm);
        wr(DE_CP0 + (cp + 6) * 4, fb(frnd(-2.0f, 3.0f)));
        wr(DE_CP0 + (cp + 7) * 4, fb(frnd(-2.0f, 3.0f)));
    }
}

static void
trian_both(void)
{
    memcpy(cgpu.dregs, regs, sizeof(regs));
    memcpy(ccpu.dregs, regs, sizeof(regs));
    n9_3d_trian(&ccpu);
    n9_3d_trian(&cgpu);
}

static uint32_t cdregs[0x400 / 4], gdregs[0x400 / 4];

static void
ctx_init(n9_3d_ctx_t *c, uint32_t *dregs, uint8_t *vram, uint8_t *changed, int type)
{
    memset(c, 0, sizeof(*c));
    c->type        = type;
    c->dregs       = dregs;
    c->vram        = vram;
    c->vram_size   = VRAM_SIZE;
    c->vram_mask   = VRAM_SIZE - 1;
    c->changedvram = changed;
    c->framecount  = 2;
}

static int
compare(const char *what)
{
    size_t bad = 0, first = 0;

    for (size_t i = 0; i < VRAM_SIZE; i++)
        if (ccpu.vram[i] != cgpu.vram[i]) {
            if (!bad)
                first = i;
            bad++;
        }
    if (bad) {
        fprintf(stderr, "  %s: %u bytes differ, first at %06X (CPU %02X, GPU %02X)\n", what, (unsigned) bad, (unsigned) first,
                ccpu.vram[first], cgpu.vram[first]);
        failures++;
    }
    return !bad;
}

/* <n> rounds of <per> triangles, a new state every few; returns 0 when
   there is no GPU */
static int
run(int type, int auth, int rounds, int per, uint32_t seed)
{
    const char *name = (type == N9_T2R4) ? "Series 4" : (auth ? "Series 3, authentic" : "Series 3");
    uint8_t *ch1 = calloc(1, VRAM_SIZE >> 12), *ch2 = calloc(1, VRAM_SIZE >> 12);
    char     what[64];

    rs   = seed;
    vcpu = malloc(VRAM_SIZE);
    vgpu = malloc(VRAM_SIZE + 4096); /* as svga_init: the lane moves it */
    for (size_t i = 0; i < VRAM_SIZE; i++)
        vcpu[i] = (uint8_t) rnd();
    memcpy(vgpu, vcpu, VRAM_SIZE);
    ctx_init(&ccpu, cdregs, vcpu, ch1, type);
    ctx_init(&cgpu, gdregs, vgpu, ch2, type);
    ccpu.authentic = cgpu.authentic = auth;
    if (!n9_3d_gpu_open(&cgpu, 1, &vgpu, VRAM_SIZE + 4096)) {
        free(vcpu);
        free(vgpu);
        free(ch1);
        free(ch2);
        return 0;
    }
    cgpu.vram = vgpu;
    cgpu.b->verify = !getenv("N9_TEST_RAW");
    memset(regs, 0, sizeof(regs));
    for (int r = 0; r < rounds; r++) {
        for (int t = 0; t < per; t++) {
            if (getenv("N9_TEST_STFLUSH") && !(t % 7))
                n9_3d_flush(&cgpu, 1);
            if (!(t % 7))
                random_state(type, getenv("N9_TEST_NOSELF") ? 0 : ((rnd() % 10) == 0));
            random_tri();
            trian_both();
            if (getenv("N9_TEST_EVERY")) {
                static uint32_t hist[64][0x400 / 4];
                static int      nh;
                uint64_t        before = cgpu.b->v_bad;

                if (nh < 64)
                    memcpy(hist[nh++], regs, sizeof(regs));
                if (nh >= atoi(getenv("N9_TEST_EVERY"))) {
                    static n9_span_t sp[N9B_SPANS];
                    static n9_3d_t   st[N9B_STATES];
                    static int       tst[N9B_TRIS];
                    int              nsp = cgpu.b->nsp;

                    memcpy(sp, cgpu.b->sp, sizeof(n9_span_t) * nsp);
                    memcpy(st, cgpu.b->st, sizeof(n9_3d_t) * cgpu.b->nst);
                    memcpy(tst, cgpu.b->tri_st, sizeof(int) * cgpu.b->ntri);
                    n9_3d_flush(&cgpu, 1);
                    if (!cgpu.b->verify) {
                        int shown = 0;

                        for (uint32_t a = 0; a < VRAM_SIZE; a++) {
                            if (ccpu.vram[a] == cgpu.vram[a])
                                continue;
                            if (shown++ < 6) {
                                fprintf(stderr, "  %06X CPU %02X GPU %02X:", a, ccpu.vram[a], cgpu.vram[a]);
                                for (int i = 0; i < nsp; i++) {
                                    const n9_3d_t *s = &st[tst[sp[i].tri & (N9B_TRIS - 1)]];
                                    uint32_t       ca = s->dorg + sp[i].y * s->dptch;
                                    uint32_t       za = s->zorg + sp[i].y * s->zptch;

                                    if ((a >= ca + sp[i].xl * s->bpp) && (a < ca + (sp[i].xr + 1) * s->bpp))
                                        fprintf(stderr, " C tri %d st %d (x %d y %d)", sp[i].tri, tst[sp[i].tri & (N9B_TRIS - 1)], (a - ca) / s->bpp, sp[i].y);
                                    if ((s->c3d & 1) && (a >= za + sp[i].xl * s->zbytes) && (a < za + (sp[i].xr + 1) * s->zbytes))
                                        fprintf(stderr, " Z tri %d st %d (x %d y %d)", sp[i].tri, tst[sp[i].tri & (N9B_TRIS - 1)], (a - za) / s->zbytes, sp[i].y);
                                }
                                fprintf(stderr, "\n");
                            }
                        }
                        if (shown) {
                            fprintf(stderr, "  %d bytes differ, %d states\n", shown, tst[cgpu.b->ntri ? 0 : 0] + 1);
                            cgpu.b->v_bad++;
                            memcpy(cgpu.vram, ccpu.vram, VRAM_SIZE);
                        }
                    }
                    if ((cgpu.b->v_bad != before) && (cgpu.b->v_bad < 4)) {
                        for (int h = 0; h < nh; h++) {
                            uint32_t *g = hist[h];

                            fprintf(stderr, "   tri %d: BUF %08X 3D %08X TEX %08X AC %08X ROP %X MASK %08X CLP %X ALPHA %08X FOG %08X GLB %08X TL %08X BR %08X\n", h,
                                    g[DE_BUF_CTRL >> 2], g[DE_3DCNTRL >> 2], g[DE_TEXCNTRL >> 2], g[DE_ACNTRL >> 2],
                                    g[DE_CMD_ROP >> 2], g[DE_MASK >> 2], g[DE_CMD_CLP >> 2],
                                    g[DE_ALPHA >> 2], g[DE_FOG_COL >> 2], g[DE_GLBLENDC >> 2], g[DE_CLPTL >> 2], g[DE_CLPBR >> 2]);
                            for (int v = 0; v < 3; v++)
                                fprintf(stderr, "    v%d %.9g %.9g z %.9g w %.9g c %08X s %08X uv %.9g %.9g\n", v, n9_f(g[(DE_CP0 >> 2) + 1 + v * 8]),
                                        n9_f(g[(DE_CP0 >> 2) + 2 + v * 8]), n9_f(g[(DE_CP0 >> 2) + 3 + v * 8]),
                                        n9_f(g[(DE_CP0 >> 2) + 4 + v * 8]), g[(DE_CP0 >> 2) + 5 + v * 8], g[(DE_CP0 >> 2) + 6 + v * 8],
                                        n9_f(g[(DE_CP0 >> 2) + 7 + v * 8]), n9_f(g[(DE_CP0 >> 2) + 8 + v * 8]));
                        }
                    }
                    nh = 0;
                }
            }
            if (!getenv("N9_TEST_NOTOUCH") && ((rnd() % 50) == 0)) {
                /* the host reads or writes the frame buffer between commands */
                uint32_t a = rnd() % (VRAM_SIZE - 256);
                int      w = rnd() & 1;

                n9_3d_touch(&cgpu, a, 256, w);
                if (w)
                    for (int i = 0; i < 256; i++)
                        ccpu.vram[a + i] = cgpu.vram[a + i] = (uint8_t) rnd();
            }
        }
        n9_3d_flush(&cgpu, (r & 1));
        n9_3d_flush(&cgpu, 1);
        snprintf(what, sizeof(what), "%s round %d", name, r);
        if (!compare(what))
            break;
    }
    if (cgpu.b->v_bad) {
        fprintf(stderr, "  %s: %llu of %llu verified flushes differ\n", name,
                (unsigned long long) cgpu.b->v_bad, (unsigned long long) cgpu.b->v_flushes);
        failures++;
    }
    printf("%s: %llu GPU batches, %llu on the CPU, %llu triangles batched, %llu at once on the CPU, %llu flushes verified\n",
           name, (unsigned long long) cgpu.b->batches,
           (unsigned long long) cgpu.b->cpu_batches, (unsigned long long) cgpu.b->tris, (unsigned long long) cgpu.b->cpu_tris,
           (unsigned long long) cgpu.b->v_flushes);
    if (!cgpu.b->batches) {
        fprintf(stderr, "  the GPU took no batch\n");
        failures++;
    }
    n9_3d_gpu_close(&cgpu);
    free(vcpu);
    free(vgpu);
    free(ch1);
    free(ch2);
    return 1;
}

/* Beige: the Series 3's colours as Windows 2000's OpenGL driver gives them: BUF_CTRL SSIZE 565, so FORE is a 565 pixel
   and the vertex colours run to 31, 63, 31; without Gouraud shading FORE's colour. On the CPU, no Vulkan needed. */
static void
test_colours(void)
{
    static const float xy[3][2] = { { 0.0f, 0.0f }, { 40.0f, 0.0f }, { 0.0f, 40.0f } };
    static const struct {
        uint32_t    c3d, buf, col, want;
        const char *what;
    } t[] = {
        { 0x00000940, 0x0fc00000, 0x001e3e0f, 0x7ae7, "flat, 565" },
        { 0x01000940, 0x0fc00000, 0x001e3e0f, 0xf7cf, "shaded, 565 units" },
        { 0x01000940, 0x0bc00000, 0x00f0f878, 0xf7cf, "shaded, 8888" },
    };
    static uint32_t     r[0x400 / 4];
    static uint8_t      vram[0x10000];
    static n9_3d_ctx_t  c;

    c.type      = N9_T2R;
    c.dregs     = r;
    c.vram      = vram;
    c.vram_mask = sizeof(vram) - 1;
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        uint32_t got;

        memset(vram, 0, sizeof(vram));
        memset(r, 0, sizeof(r));
        r[DE_CMD_ROP >> 2]  = 0x0c;
        r[DE_MASK >> 2]     = 0xffffffff;
        r[DE_DPTCH >> 2]    = 0x100;
        r[DE_FORE >> 2]     = 0x7ae7;
        r[DE_BUF_CTRL >> 2] = t[i].buf;
        r[DE_3DCNTRL >> 2]  = t[i].c3d;
        for (int v = 0; v < 3; v++) {
            const float    f[4] = { xy[v][0], xy[v][1], 1.0f, 1.0f };
            const uint32_t cp   = (DE_CP0 >> 2) + 1 + v * 8;

            memcpy(&r[cp], f, sizeof(f));
            r[cp + 4] = t[i].col;
        }
        n9_3d_trian(&c);
        got = vram[0x408] | (vram[0x409] << 8);
        if (got != t[i].want) {
            printf("FAIL colours, %s: %04X, not %04X\n", t[i].what, got, t[i].want);
            failures++;
        }
    }
}

/* What enters the card's divider: 16 significant bits. */
static double
cut16(double v)
{
    uint64_t i;

    memcpy(&i, &v, 8);
    i &= ~((1ULL << 37) - 1);
    memcpy(&v, &i, 8);
    return v;
}

static void
expect(const char *what, uint32_t got, uint32_t want)
{
    if (got != want) {
        printf("FAIL authentic, %s: %08X, not %08X\n", what, got, want);
        failures++;
    }
}

/* Beige: authentic rendering. The integer coordinates against the same rules in binary64, then single pixels worked out
   by hand. On the CPU, no Vulkan needed. */
static void
test_authentic(void)
{
    static uint32_t    r[0x400 / 4];
    static uint8_t     vram[0x20000];
    static n9_3d_ctx_t c;

    for (int i = 0; i < 2000000; i++) {
        uint32_t uw  = rnd() >> (rnd() & 31), w = (rnd() & 0xffffff) >> (rnd() % 24);
        int      sh  = (int) (rnd() % 13) - 4;
        double   q   = w ? cut16(65536.0 / cut16((double) w)) : 0.0;
        double   u   = cut16((double) uw) / 32768.0 * q;
        uint64_t ref = (uint64_t) floor(u * ldexp(1.0, sh));
        /* close to zero the result is shifted by 32 too few */
        int      stray = (u < 0.0625) && (u > 0.0) && (uw >= 16) && ((ilogb(cut16((double) uw)) + ilogb(q)) <= 9);
        uint64_t got = n9_auth_coord(uw, w, 1, sh);
        int64_t  aff = (int64_t) n9_auth_coord(uw, w, 0, sh);

        if (stray)
            ref = (uint64_t) floor((double) (uint32_t) (uint64_t) (u * 68719476736.0) * 0.0625 * ldexp(1.0, sh));
        if ((got != ref) || (aff != (int64_t) floor((double) (int32_t) uw / 32768.0 * ldexp(1.0, sh)))) {
            printf("FAIL authentic, coordinate %08X / %06X * 2^%d: %llX, not %llX\n", uw, w, sh, (unsigned long long) got,
                   (unsigned long long) ref);
            failures++;
            break;
        }
    }

    c.type      = N9_T2R;
    c.dregs     = r;
    c.vram      = vram;
    c.vram_mask = sizeof(vram) - 1;
    for (int auth = 0; auth < 2; auth++) {
        static const float xy[3][2] = { { 0.0f, 0.0f }, { 40.0f, 0.0f }, { 0.0f, 40.0f } };
        uint32_t           px[12];

        c.authentic = auth;
        for (int t = 0; t < 12; t++) {
            /* 0 white x white, 1 dither 565, 2 dither 1555, 3 bilinear 1555 alpha, 4 modulation, 5 32 bpp blend, 6 decal
               with alpha 0, 7 the highest step of a 5-bit colour, 8 and 9 a clear
               texel in full fog under an alpha test at 16 and 32 bpp, 10 fogged alpha at 1555, 11 the same with AMSK */
            const int      d32 = (t == 3) || (t == 5) || (t == 6) || (t == 9);
            const uint32_t fmt = d32 ? 2 : (((t == 2) || (t >= 10)) ? 1 : 3);

            memset(vram, 0, sizeof(vram));
            memset(r, 0, sizeof(r));
            r[DE_CMD_ROP >> 2]  = 0x0c;
            r[DE_MASK >> 2]     = 0xffffffff;
            r[DE_DPTCH >> 2]    = 0x100;
            r[DE_BUF_CTRL >> 2] = (fmt << 24) | (((t == 7) ? 1u : 2u) << 26);
            r[DE_3DCNTRL >> 2]  = 0x01000940;
            r[DE_LOD0_T2R >> 2] = 0x10000;
            r[DE_SPTCH >> 2]    = 8;
            for (int v = 0; v < 3; v++) {
                const float    f[4] = { xy[v][0], xy[v][1], 1.0f, 1.0f };
                const uint32_t cp   = (DE_CP0 >> 2) + 1 + v * 8;

                memcpy(&r[cp], f, sizeof(f));
                r[cp + 4] = (t == 7) ? (v == 1 ? 0xff00001f : 0xff1f1f1f) : ((t == 0) ? 0xffffffff : 0xff808080);
            }
            if (t == 0) { /* source times destination */
                r[DE_ACNTRL >> 2] = 0x402;
                memset(vram, 0xff, 0x8000);
            }
            if ((t == 1) || (t == 2))
                r[DE_3DCNTRL >> 2] |= 0x30000;
            if (t >= 8) { /* greater than 1, opaque white fog */
                r[DE_3DCNTRL >> 2] |= 0x8000000;
                r[DE_ACNTRL >> 2]  = 0xd0000;
                r[DE_ALPHA >> 2]   = 0x10000;
                r[DE_FOG_COL >> 2] = 0xffffffff;
            }
            if (t >= 10) {
                r[DE_3DCNTRL >> 2] |= (t == 11) ? 0x4000000 : 0;
                r[DE_ACNTRL >> 2]  = 0;
                r[DE_FOG_COL >> 2] = 0x00ffffff;
            }
            if ((t == 3) || (t == 4) || (t == 6) || (t == 8) || (t == 9)) {
                /* 4x4, 1555, all white and opaque (6, 8, 9: clear) */
                r[DE_TEXCNTRL >> 2] = 0x11220001 | ((t == 4) ? 0x20 : 0);
                if (t == 6)
                    r[DE_ACNTRL >> 2] = 0x4000000;
                for (int i = 0; i < 16; i++)
                    n9_px_write(&c, 0x10000 + i * 2, ((t == 6) || (t >= 8)) ? 0x7fff : 0xffff, 2);
            }
            if (t == 5) { /* half and half by the constant alpha */
                r[DE_ACNTRL >> 2] = 0x554;
                r[DE_ALPHA >> 2]  = 0x80;
                for (int i = 0; i < 0x2000; i++)
                    n9_px_write(&c, i * 4, 0x40404040, 4);
            }
            n9_3d_trian(&c);
            px[t] = d32 ? n9_px_read(&c, 4 * 0x100 + 4 * 4, 4) : n9_px_read(&c, 5 * 0x100 + 4 * 2, 2);
            if ((t == 1) || (t == 2)) {
                /* 80h: rows 0-3, columns 0-3; every other column of the matrix is lost */
                for (int y = 0; (y < 4) && auth; y++)
                    for (int x = 0; x < 4; x++) {
                        const uint32_t th = n9_bayer8[y][(x * 2) & 7];
                        const uint32_t rb = (0x8000 + (th << 5)) >> 11;
                        const uint32_t g  = (t == 1) ? ((0x8000 + (th << 5)) >> 10) : ((0x8000 + (th << 4)) >> 11);

                        expect("dither", n9_px_read(&c, y * 0x100 + x * 2, 2),
                               (t == 1) ? ((rb << 11) | (g << 5) | rb) : (0x8000 | (rb << 10) | (g << 5) | rb));
                    }
            }
        }
        if (auth) {
            expect("white x white at 565", px[0], (2 << 11) | (13 << 5) | 2);
            expect("1555 texel at 32 bpp", px[3], 0x80f8f8f8);
            expect("modulation", px[4], 0x7bef);
            expect("32 bpp blend", px[5], 0x9d5e5e5e);
            expect("decal, alpha 0", px[6], 0);
            expect("1555 vertex colours", px[7], 0xdeff);
        } else {
            expect("off: white x white at 565", px[0], 0xffff);
            expect("off: 1555 texel at 32 bpp", px[3], 0xffffffff);
        }
        /* the alpha test comes before the fog, which takes alpha along at every depth but with AMSK */
        expect("fogged hole at 16 bpp", px[8], 0);
        expect("fogged hole at 32 bpp", px[9], 0);
        expect("fogged alpha at 1555", px[10], 0x7fff);
        expect("AMSK at 1555", px[11], 0xffff);
    }
}

int
main(int argc, char **argv)
{
    int rounds = (argc > 1) ? atoi(argv[1]) : 20;

    test_colours();
    test_authentic();

    if (!run(N9_T2R4, 0, rounds, 300, 0x12345678)) {
        printf("no Vulkan device: skipped\n");
        return failures ? 1 : 0;
    }
    run(N9_T2R, 0, rounds, 300, 0x9abcdef1);
    run(N9_T2R, 1, rounds, 300, 0x9abcdef1);
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
