/*
 * Beige    The Matrox G200's 3D pixels, and a stand-in for its WARP triangle setup
 *          (see vid_mga_g200_3d.h).
 *
 *          What the setup does was read from the logs of Matrox's Windows 9x drivers 4.33 and
 *          5.55 (BEIGE_MGA_WARP_LOG) and from what the programs write to the drawing engine.
 */
#include <stddef.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#else
#    include <unistd.h>
#endif

#include <beige/vid_mga_g200_3d.h>

/* DWGCTL */
#define ATYPE(c)       (((c) >> 4) & 7)
#define ATYPE_ZI       3
#define ZMODE(c)       (((c) >> 8) & 7)
#define OP_TEXTURE     6

/* MACCESS */
#define MA_ZW32        (1u << 3)
#define MA_FOGEN       (1u << 26)

/* TEXCTL */
#define TC_TPITCHLIN   (1u << 8)
#define TC_NPCEN       (1u << 21)
#define TC_OWALPHA     (1u << 22)
#define TC_AZEROEXTEND (1u << 23)
#define TC_DECALCKEY   (1u << 24)
#define TC_TAKEY       (1u << 25)
#define TC_TAMASK      (1u << 26)
#define TC_CLAMPV      (1u << 27)
#define TC_CLAMPU      (1u << 28)
#define TC_TMODULATE   (1u << 29)
#define TC_STRANS      (1u << 30)
#define TC_ITRANS      (1u << 31)

/* TEXCTL2 */
#define TC2_DECALBLEND  (1u << 0)
#define TC2_IDECAL      (1u << 1)
#define TC2_DECALDIS    (1u << 2)
#define TC2_CKSTRANSDIS (1u << 4)
#define TC2_BORDEREN    (1u << 5)
#define TC2_SPECEN      (1u << 6)

/* TEXFILTER */
#define TF_NRST        0
#define TF_BILIN       2
#define TF_CNST        3
#define TF_MM1S        8  /* the nearest texel of the nearest map */
#define TF_MM2S        9  /* the nearest texel of two maps */
#define TF_MM4S        10 /* bilinear in the nearest map */
#define TF_MM8S        12 /* bilinear in two maps */
#define TF_AVGSTRIDE   (1u << 19)
#define TF_FILTERALPHA (1u << 20)

/* ALPHACTRL */
#define AC_ASTIPPLE    (1u << 11)
#define AC_ATEN        (1u << 12)

/* what .color_ops asks for beyond the texel or the shaded colour itself */
#define CO_SPECULAR    1
#define CO_FOG         2
#define CO_TEST        4
#define CO_BLEND       8
#define CO_STIPPLE     16

enum { TW4 = 0, TW8 = 1, TW15 = 2, TW16 = 3, TW12 = 4, TW32 = 6, TW422 = 10 };

#ifndef MIN
#    define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef MAX
#    define MAX(a, b) (((a) > (b)) ? (a) : (b))
#endif

#define BATCH G200_3D_BATCH
#define ROOM  G200_3D_ROOM

/* the texels of a batch */
typedef struct {
    int32_t r[ROOM], g[ROOM], b[ROOM], a[ROOM];
} col_t;

/* what the registers say of the map each pixel of a batch takes */
typedef struct {
    float    scale[ROOM];
    uint32_t org[ROOM], sysmem[ROOM];
    int32_t  pitch[ROOM], mask_w[ROOM], mask_h[ROOM];
    int      sys; /* some are in system memory */
} texmap_t;

static uint16_t log2_tab[1024]; /* log2 of 1 to 2, in 1/512 */

static const uint8_t bayer[4][4] = {
    { 0, 8, 2, 10 },
    { 12, 4, 14, 6 },
    { 3, 11, 1, 9 },
    { 15, 7, 13, 5 }
};

static inline int
div255(int v)
{
    v += 128;
    return (v + (v >> 8)) >> 8;
}

static inline int
clamp255(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

/* A value with 15 bits of fraction as a byte. */
static inline int
ival(int32_t v)
{
    return clamp255(v >> 15);
}

void
g200_3d_flush(g200_3d_t *g)
{
    g->flushes++;
}

void
g200_3d_share(g200_3d_t *to, const g200_3d_t *g)
{
    memcpy(to, g, offsetof(g200_3d_t, row0));
}

/* Whether two pieces of card memory have nothing in common. */
static int
apart(uint64_t a, uint64_t a_len, uint64_t b, uint64_t b_len)
{
    return ((a + a_len) <= b) || ((b + b_len) <= a);
}

/* Whether rows' colours, their Z and the textures lie apart, so that no row reads or writes
   what another one draws. */
static int
rows_apart(const g200_3d_t *g, int row0, int row1)
{
    const uint64_t size   = (uint64_t) g->vram_mask + 1;
    const uint64_t first  = g->org + ((uint64_t) row0 * g->pitch);
    const uint64_t pixels = (uint64_t) (row1 - row0) * g->pitch;
    const uint64_t c      = first * g->bpp;
    const uint64_t c_len  = pixels * g->bpp;
    const uint64_t z      = g->zorg + (first * g->zbytes);
    const uint64_t z_len  = pixels * g->zbytes;
    const int      has_z  = (ZMODE(g->dwgctl) > 1) || (ATYPE(g->dwgctl) == ATYPE_ZI);

    if (((c + c_len) > size) || (has_z && (((z + z_len) > size) || !apart(c, c_len, z, z_len))))
        return 0;
    for (int i = 0; g->tex && (i <= g->maps); i++) {
        const uint64_t t     = g->texorg[i] & ~0x1fu;
        const uint64_t t_len = (uint64_t) MAX(g->tex_pitch >> i, 1) * ((g->mask_h >> i) + 1) * ((g->fmt == TW32) ? 4 : 2);

        if (g->texorg[i] & 1) /* in system memory */
            continue;
        if (((t + t_len) > size) || !apart(c, c_len, t, t_len) || (has_z && !apart(z, z_len, t, t_len)))
            return 0;
    }
    return 1;
}

int64_t
g200_3d_area(const g200_3d_t *g, const g200_3d_vertex_t *v, int triangles, int *row0, int *row1)
{
    double sum    = 0.0;
    float  right  = 0.0f;
    float  top    = 32768.0f;
    float  bottom = 0.0f;

    for (int i = 0; i < triangles; i++, v += 3) {
        sum += fabs(((double) v[1].x - v[0].x) * ((double) v[2].y - v[0].y) - ((double) v[2].x - v[0].x) * ((double) v[1].y - v[0].y));
        for (int k = 0; k < 3; k++) {
            right  = (v[k].x > right) ? v[k].x : right;
            top    = (v[k].y < top) ? v[k].y : top;
            bottom = (v[k].y > bottom) ? v[k].y : bottom;
        }
    }
    *row0 = (top > 0.0f) ? (int) top : 0;
    *row1 = (bottom < 32768.0f) ? ((int) bottom + 2) : 32770;
    if (g->pitch && (g->ybot >= g->org) && (((g->ybot - g->org) / g->pitch) < (uint32_t) *row1)) /* the clip rectangle's end */
        *row1 = (int) ((g->ybot - g->org) / g->pitch) + 1;
    if (!(MIN(right, (float) g->cxright + 1.0f) <= (float) g->pitch))
        return -1;
    if ((*row1 > *row0) && !rows_apart(g, *row0, *row1))
        return -1;
    return (sum < 1e12) ? (int64_t) (sum * 0.5) : 0;
}

int64_t
g200_3d_time(const g200_3d_t *g, int64_t pixels, int triangles)
{
    const int64_t draw  = (pixels * g->pixel_ns) >> 4;
    const int64_t setup = (int64_t) triangles * 667; /* WARP sets up 1.5 million a second */

    return MAX(draw, setup);
}

int
g200_3d_host_threads(void)
{
#ifdef _WIN32
    SYSTEM_INFO si;

    GetSystemInfo(&si);
    return (int) si.dwNumberOfProcessors;
#else
    return (int) sysconf(_SC_NPROCESSORS_ONLN);
#endif
}

int
g200_3d_begin(g200_3d_t *g)
{
    const uint32_t ac  = g->alphactrl;
    const int      min = g->texfilter & 0xf;
    const int      mag = (g->texfilter >> 4) & 0xf;

    if (!log2_tab[1023]) {
        for (int i = 0; i < 1024; i++)
            log2_tab[i] = (uint16_t) (log2(1.0 + i / 1024.0) * 512.0);
    }

    g->ready = 0;
    switch (g->maccess & 3) {
        case 1:
            g->bpp = 2;
            break;
        case 2:
            g->bpp = 4;
            break;
        default: /* 3D needs 16 or 32 bits a pixel */
            return 0;
    }
    g->zbytes = (g->maccess & MA_ZW32) ? 4 : 2;
    g->tex    = (g->dwgctl & 0xf) == OP_TEXTURE;

    g->color_ops = 0;
    if (g->texctl2 & TC2_SPECEN)
        g->color_ops |= CO_SPECULAR;
    if (g->maccess & MA_FOGEN)
        g->color_ops |= CO_FOG;
    if ((ac >> 13) & 7)
        g->color_ops |= CO_TEST;
    if (ac & AC_ASTIPPLE)
        g->color_ops |= CO_STIPPLE;
    else if ((ac & 0xff) != 0x01)
        g->color_ops |= CO_BLEND;

    if (g->tex) {
        g->fmt = g->texctl & 0xf;
        switch (g->fmt) {
            case TW4:
            case TW8:
            case TW15:
            case TW16:
            case TW12:
            case TW32:
            case TW422:
                break;
            default:
                return 0;
        }
        if (g->texctl & TC_TPITCHLIN) {
            g->tex_pitch = (g->texctl >> 9) & 0x7ff;
            if (!g->tex_pitch)
                g->tex_pitch = 2048;
        } else
            g->tex_pitch = 8 << ((g->texctl >> 16) & 7);

        g->maps = (min >= TF_MM1S) ? ((g->texfilter >> 29) & 7) : 0;
        if (g->maps > 4)
            g->maps = 4;
        g->bilinear_mag = mag;
        g->need_lod     = (min != mag);
        g->fthres       = (float) ((g->texfilter >> 21) & 0xff) / 16.0f;

        /* A key that no texel can match is off: TEXTRANS = 0000FFFFh, and for the alpha a
           mask of 0 with a key of 1. */
        g->key_color = !((g->textrans & 0xffff) & ~(g->textrans >> 16));
        if ((g->fmt == TW32) && ((g->textranshigh & 0xffff) & ~(g->textranshigh >> 16)))
            g->key_color = 0;
        g->key_alpha = ((g->fmt == TW15) || (g->fmt == TW12) || (g->fmt == TW32)) && ((g->texctl & (TC_TAKEY | TC_TAMASK)) != TC_TAKEY);
    }

    /* The chip draws a pixel a clock, some 100 million a second, if its memory (800 MB/s)
       can follow: Z read and written, colour read (to blend) and written, a texel. Two maps
       take two clocks. */
    {
        const int bytes = ((ZMODE(g->dwgctl) > 1) ? g->zbytes : 0) + ((ATYPE(g->dwgctl) == ATYPE_ZI) ? g->zbytes : 0)
            + ((g->color_ops & CO_BLEND) ? (g->bpp * 2) : g->bpp) + (g->tex ? ((g->fmt == TW32) ? 4 : 2) : 0);
        const int two   = g->tex && ((min == TF_MM2S) || ((min >= TF_MM8S) && (min <= 15)));

        g->pixel_ns = MAX(two ? 320 : 160, bytes * 20);
    }
    g->row0  = 0;
    g->row1  = 0x7fffffff;
    g->ready = 1;
    return 1;
}

/* ---- texels ---------------------------------------------------------- */

/* The bytes at an address: in the frame buffer, or in system memory through a small cache,
   as each access there is a bus access. */
static inline const uint8_t *
tex_ptr(g200_3d_t *g, int sysmem, uint32_t addr)
{
    if (!sysmem)
        return &g->vram[addr & g->vram_mask];
    {
        const uint32_t base = addr & ~(uint32_t) (G200_3D_LINE - 1);
        const uint32_t idx  = (base / G200_3D_LINE) % G200_3D_LINES;

        if (g->line_flushes != g->flushes) {
            memset(g->line_tag, 0, sizeof(g->line_tag));
            g->line_flushes = g->flushes;
        }

        if (g->line_tag[idx] != base + 1) {
            g->read(base, g->line[idx], G200_3D_LINE);
            g->line_tag[idx] = base + 1;
        }
        return &g->line[idx][addr & (G200_3D_LINE - 1)];
    }
}

/* The texel (s, t) of a map, as stored; it is in the map. */
static inline uint32_t
texel_raw(g200_3d_t *g, int map, int s, int t)
{
    const uint32_t org   = g->texorg[map];
    int            pitch = g->tex_pitch >> map;
    uint32_t       n;
    const uint8_t *p;

    if (pitch < 1)
        pitch = 1;
    n = (uint32_t) t * pitch + s;
    switch (g->fmt) {
        case TW4:
            p = tex_ptr(g, org & 1, (org & ~0x1fu) + (n >> 1));
            return (n & 1) ? (*p >> 4) : (*p & 0xf);
        case TW8:
            return *tex_ptr(g, org & 1, (org & ~0x1fu) + n);
        case TW32:
            p = tex_ptr(g, org & 1, (org & ~0x1fu) + n * 4);
            return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
        case TW422: /* Y0 Cb Y1 Cr: this texel's Y, Cb, Cr */
            p = tex_ptr(g, org & 1, (org & ~0x1fu) + (n & ~1u) * 2);
            return p[(n & 1) << 1] | (p[1] << 8) | (p[3] << 16);
        default:
            p = tex_ptr(g, org & 1, (org & ~0x1fu) + n * 2);
            return p[0] | (p[1] << 8);
    }
}

/* Repeats or clamps a coordinate. 1: outside the texture, where the border colour goes. */
static inline int
tex_wrap(int *i, int mask, int clamp, int border)
{
    if (!clamp) {
        *i &= mask;
        return 0;
    }
    if (*i < 0) {
        *i = 0;
        return border;
    }
    if (*i > mask) {
        *i = mask;
        return border;
    }
    return 0;
}

/* log2(step) / 2 in 1/1024: how many maps down a pixel that covers <step> texels (squared)
   fits a texel. */
static inline int
lod_of(float step)
{
    uint32_t v;

    if (!(step > 1.0f))
        return 0;
    if (step > 1e9f)
        step = 1e9f;
    memcpy(&v, &step, 4);
    return (int) (((v >> 23) - 127) * 512) + log2_tab[(v >> 13) & 0x3ff];
}

static inline int
ifloor(float f)
{
    const int i = (int) f;

    return i - (f < (float) i);
}

/* Colour and alpha keying look at the texel the point is in, unfiltered. */
static void
tex_keys(g200_3d_t *g, float u, float v, int *ctransp, int *atransp)
{
    int      s = ifloor(u);
    int      t = ifloor(v);
    uint32_t raw;

    *ctransp = *atransp = 0;
    if (tex_wrap(&s, g->mask_w, !!(g->texctl & TC_CLAMPU), !!(g->texctl2 & TC2_BORDEREN))
        | tex_wrap(&t, g->mask_h, !!(g->texctl & TC_CLAMPV), !!(g->texctl2 & TC2_BORDEREN)))
        return;
    raw = texel_raw(g, 0, s, t);

    if (g->key_color) {
        *ctransp = ((raw & (g->textrans >> 16)) == (g->textrans & 0xffff));
        if (g->fmt == TW32)
            *ctransp &= (((raw >> 16) & (g->textranshigh >> 16)) == (g->textranshigh & 0xffff));
    }
    if (g->key_alpha) {
        const int bits = (g->fmt == TW15) ? 1 : ((g->fmt == TW12) ? 4 : 8);
        const int all  = (g->texctl & TC_AZEROEXTEND) ? 1 : ((1 << bits) - 1);
        const int a    = (g->fmt == TW32) ? (int) (raw >> 24) : ((g->fmt == TW12) ? (int) (raw >> 12) : (int) (raw >> 15));

        *atransp = ((a & ((g->texctl & TC_TAMASK) ? all : 0)) == ((g->texctl & TC_TAKEY) ? all : 0));
    }
}

/* ---- pixels ---------------------------------------------------------- */

/* Screen door instead of blending: whether the pixel is drawn. */
static inline int
stipple(uint32_t ac, int a, int x, int y)
{
    const int level = bayer[y & 3][x & 3] * 16 + 8;

    switch (ac & 0xff) {
        case 0x10: /* ZERO, ONE */
            return 0;
        case 0x54: /* SRC_ALPHA, ONE_MINUS_SRC_ALPHA */
            return a >= level;
        case 0x45:
            return (255 - a) >= level;
        default:
            return 1;
    }
}

/* ---- triangle setup -------------------------------------------------- */

static inline int64_t
to_fixed(double v, double lim)
{
    if (!(v > -lim))
        return (int64_t) -lim;
    if (v > lim)
        return (int64_t) lim;
    return (int64_t) floor(v + 0.5);
}

/* The same for up to 1e9, in 32 bits. */
static inline int32_t
to_fixed32(double v)
{
    double  l = (v > -1e9) ? v : -1e9;
    int32_t i;

    l = ((l > 1e9) ? 1e9 : l) + 0.5;
    i = (int32_t) l;
    return i - (l < (double) i);
}

static inline int
iceil(double v)
{
    const int i = (int) v;

    return i + (v > (double) i);
}

/* ---- the loops ------------------------------------------------------- */

#define KERNEL(name) name##_any
#define KERNEL_TARGET
#include "vid_mga_g200_3d_kernel.h"
#undef KERNEL
#undef KERNEL_TARGET

#if defined(__GNUC__) && defined(__x86_64__)
#    define HAVE_AVX2 1
#    define KERNEL(name)  name##_avx2
#    define KERNEL_TARGET __attribute__((target("avx2")))
#    include "vid_mga_g200_3d_kernel.h"
#    undef KERNEL
#    undef KERNEL_TARGET
#endif

int g200_3d_no_avx2;

static inline int
use_avx2(void)
{
#ifdef HAVE_AVX2
    return !g200_3d_no_avx2 && __builtin_cpu_supports("avx2");
#else
    return 0;
#endif
}

void
g200_3d_span(g200_3d_t *g, const g200_3d_span_t *s)
{
#ifdef HAVE_AVX2
    if (use_avx2()) {
        span_avx2(g, s);
        return;
    }
#endif
    span_any(g, s);
}

int
g200_3d_triangle(g200_3d_t *g, const g200_3d_vertex_t v[3])
{
#ifdef HAVE_AVX2
    if (use_avx2())
        return triangle_avx2(g, v);
#endif
    return triangle_any(g, v);
}
