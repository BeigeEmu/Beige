/*
 * Beige    The Matrox G200's 3D pixels, and a stand-in for its WARP triangle setup
 *          (see vid_mga_g200_3d.h).
 *
 *          What the setup does was read from the logs of Matrox's Windows 9x drivers 4.33 and
 *          5.55 (BEIGE_MGA_WARP_LOG) and from what the programs write to the drawing engine.
 */
#include <math.h>
#include <stdint.h>
#include <string.h>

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

typedef struct {
    int c[4]; /* red, green, blue, alpha */
} col_t;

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
    memset(g->line_tag, 0, sizeof(g->line_tag));
}

int
g200_3d_begin(g200_3d_t *g)
{
    const uint32_t ac  = g->alphactrl;
    const int      min = g->texfilter & 0xf;
    const int      mag = (g->texfilter >> 4) & 0xf;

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
    g->ready = 1;
    return 1;
}

/* ---- texels ---------------------------------------------------------- */

/* The bytes at <off> in the map whose origin is <org>: the frame buffer, or system memory
   (bit 0) through a small cache, as each access there is a bus access. */
static inline const uint8_t *
tex_ptr(g200_3d_t *g, uint32_t org, uint32_t off)
{
    const uint32_t addr = (org & ~0x1fu) + off;

    if (!(org & 1))
        return &g->vram[addr & g->vram_mask];
    {
        const uint32_t base = addr & ~(uint32_t) (G200_3D_LINE - 1);
        const uint32_t idx  = (base / G200_3D_LINE) % G200_3D_LINES;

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
            p = tex_ptr(g, org, n >> 1);
            return (n & 1) ? (*p >> 4) : (*p & 0xf);
        case TW8:
            return *tex_ptr(g, org, n);
        case TW32:
            p = tex_ptr(g, org, n * 4);
            return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
        case TW422: /* Y0 Cb Y1 Cr: this texel's Y, Cb, Cr */
            p = tex_ptr(g, org, (n & ~1u) * 2);
            return p[(n & 1) << 1] | (p[1] << 8) | (p[3] << 16);
        default:
            p = tex_ptr(g, org, n * 2);
            return p[0] | (p[1] << 8);
    }
}

static inline void
texel_rgba(const g200_3d_t *g, uint32_t v, col_t *c)
{
    switch (g->fmt) {
        case TW4:
        case TW8:
            {
                const uint8_t *l = &g->lut[((g->fmt == TW4) ? (v | (g->texctl & 0xf0)) : v) * 3];

                c->c[0] = l[0];
                c->c[1] = l[1];
                c->c[2] = l[2];
                c->c[3] = 255;
            }
            break;
        case TW15:
            c->c[0] = ((v >> 7) & 0xf8) | ((v >> 12) & 7);
            c->c[1] = ((v >> 2) & 0xf8) | ((v >> 7) & 7);
            c->c[2] = ((v << 3) & 0xf8) | ((v >> 2) & 7);
            c->c[3] = (v & 0x8000) ? 255 : 0;
            break;
        case TW16:
            c->c[0] = ((v >> 8) & 0xf8) | (v >> 13);
            c->c[1] = ((v >> 3) & 0xfc) | ((v >> 9) & 3);
            c->c[2] = ((v << 3) & 0xf8) | ((v >> 2) & 7);
            c->c[3] = 255;
            break;
        case TW12:
            c->c[0] = ((v >> 8) & 0xf) * 17;
            c->c[1] = ((v >> 4) & 0xf) * 17;
            c->c[2] = (v & 0xf) * 17;
            c->c[3] = (v >> 12) * 17;
            break;
        case TW32:
            c->c[0] = (v >> 16) & 0xff;
            c->c[1] = (v >> 8) & 0xff;
            c->c[2] = v & 0xff;
            c->c[3] = v >> 24;
            break;
        default: /* TW422: video, 16-235 */
            {
                const int y  = 298 * ((int) (v & 0xff) - 16);
                const int cb = (int) ((v >> 8) & 0xff) - 128;
                const int cr = (int) ((v >> 16) & 0xff) - 128;

                c->c[0] = clamp255((y + 409 * cr + 128) >> 8);
                c->c[1] = clamp255((y - 100 * cb - 208 * cr + 128) >> 8);
                c->c[2] = clamp255((y + 516 * cb + 128) >> 8);
                c->c[3] = 255;
            }
            break;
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

static inline void
tex_at(g200_3d_t *g, int map, int s, int t, col_t *c)
{
    const int border = !!(g->texctl2 & TC2_BORDEREN);
    const int out    = tex_wrap(&s, g->mask_w >> map, !!(g->texctl & TC_CLAMPU), border)
        | tex_wrap(&t, g->mask_h >> map, !!(g->texctl & TC_CLAMPV), border);

    if (out) {
        c->c[0] = (g->texbordercol >> 16) & 0xff;
        c->c[1] = (g->texbordercol >> 8) & 0xff;
        c->c[2] = g->texbordercol & 0xff;
        c->c[3] = g->texbordercol >> 24;
    } else
        texel_rgba(g, texel_raw(g, map, s, t), c);
}

static inline int
ifloor(float f)
{
    const int i = (int) f;

    return i - (f < (float) i);
}

static void
tex_nearest(g200_3d_t *g, int map, float u, float v, col_t *c)
{
    const float scale = 1.0f / (float) (1 << map);

    tex_at(g, map, ifloor(u * scale), ifloor(v * scale), c);
}

static void
tex_bilinear(g200_3d_t *g, int map, float u, float v, int cnst, col_t *c)
{
    const float scale = 1.0f / (float) (1 << map);
    const float fu    = u * scale - 0.5f;
    const float fv    = v * scale - 0.5f;
    const int   s     = ifloor(fu);
    const int   t     = ifloor(fv);
    const int   ws    = cnst ? 64 : (int) ((fu - (float) s) * 256.0f);
    const int   wt    = cnst ? 64 : (int) ((fv - (float) t) * 256.0f);
    const int   n     = (g->texfilter & TF_FILTERALPHA) ? 4 : 3;
    col_t       q[4];

    tex_at(g, map, s, t, &q[0]);
    tex_at(g, map, s + 1, t, &q[1]);
    tex_at(g, map, s, t + 1, &q[2]);
    tex_at(g, map, s + 1, t + 1, &q[3]);
    for (int i = 0; i < n; i++) {
        const int top = q[0].c[i] * (256 - ws) + q[1].c[i] * ws;
        const int bot = q[2].c[i] * (256 - ws) + q[3].c[i] * ws;

        c->c[i] = (top * (256 - wt) + bot * wt + 32768) >> 16;
    }
    if (n == 3) /* the alpha of the texel the point is in */
        c->c[3] = q[(ws >= 128) | ((wt >= 128) << 1)].c[3];
}

/* The filtered texel at (u, v), in texels of map 0, where a pixel covers <step> (squared). */
static void
tex_sample(g200_3d_t *g, float u, float v, float step, col_t *c)
{
    int   mode = g->bilinear_mag;
    int   map  = 0;
    int   map2 = 0;
    int   frac = 0;
    col_t c2;

    if (g->need_lod && (step > g->fthres))
        mode = g->texfilter & 0xf;

    if (mode >= TF_MM1S) {
        /* the map where a pixel covers a texel: log2(step) / 2 */
        float lod = (step > 1.0f) ? (0.5f * log2f(step)) : 0.0f;

        if (lod > (float) g->maps)
            lod = (float) g->maps;
        if ((mode == TF_MM2S) || (mode >= TF_MM8S)) {
            map  = (int) lod;
            frac = (int) ((lod - (float) map) * 256.0f);
            map2 = (map < g->maps) ? (map + 1) : map;
        } else
            map = (int) (lod + 0.5f);
    }

    switch (mode) {
        case TF_BILIN:
        case TF_CNST:
        case TF_MM4S:
        case TF_MM8S:
            tex_bilinear(g, map, u, v, mode == TF_CNST, c);
            if (frac)
                tex_bilinear(g, map2, u, v, 0, &c2);
            break;
        default:
            tex_nearest(g, map, u, v, c);
            if (frac)
                tex_nearest(g, map2, u, v, &c2);
            break;
    }
    if (frac) {
        for (int i = 0; i < 4; i++)
            c->c[i] = (c->c[i] * (256 - frac) + c2.c[i] * frac + 128) >> 8;
    }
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

static inline int
compare(uint32_t a, uint32_t b, int mode)
{
    switch (mode) {
        case 2:
            return a == b;
        case 3:
            return a != b;
        case 4:
            return a < b;
        case 5:
            return a <= b;
        case 6:
            return a > b;
        case 7:
            return a >= b;
        default:
            return 1;
    }
}

static inline uint32_t
z_now(const g200_3d_t *g, int64_t z)
{
    const int64_t max = (g->zbytes == 4) ? 0xffffffffll : 0xffffll;

    if (z < 0)
        return 0;
    z >>= 24;
    return (uint32_t) ((z > max) ? max : z);
}

static inline int
blend_factor(int f, int other, int sa, int da, int src)
{
    switch (f) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2: /* the other side's colour */
            return other;
        case 3:
            return 255 - other;
        case 4:
            return sa;
        case 5:
            return 255 - sa;
        case 6:
            return da;
        case 7:
            return 255 - da;
        case 8:
            if (src)
                return (sa < (255 - da)) ? sa : (255 - da);
            return 0;
        default:
            return src ? 255 : 0;
    }
}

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

void
g200_3d_span(g200_3d_t *g, const g200_3d_span_t *s)
{
    const uint32_t ac      = g->alphactrl;
    const int      zmode   = ZMODE(g->dwgctl);
    const int      zwrite  = (ATYPE(g->dwgctl) == ATYPE_ZI);
    const int      dit555  = g->dither & 2;
    const int      bop     = (g->dwgctl >> 16) & 0xf; /* the raster operation, on shaded pixels, too */
    const int      dy      = s->y & 1;
    const uint32_t zrow    = s->lin * g->zbytes + g->zorg;
    const int      atref   = (ac >> 16) & 0xff;
    const int      atmode  = (ac >> 13) & 7;
    int            x0      = s->x0;
    int            x1      = s->x1;
    int            drawn   = 0;
    int64_t        z;
    int32_t        c[8];
    double         st0, st1, st2;

    if (!g->ready)
        return;
    if (x0 < g->cxleft)
        x0 = g->cxleft;
    if (x1 > g->cxright + 1)
        x1 = g->cxright + 1;
    if ((x0 >= x1) || (s->lin < g->ytop) || (s->lin > g->ybot))
        return;

    {
        const int skip = x0 - s->x0;

        z = s->z + s->dz * skip;
        for (int i = 0; i < 8; i++)
            c[i] = (int32_t) (s->c[i] + (int64_t) s->dc[i] * skip);
        st0 = s->st[0] + s->dx[0] * skip;
        st1 = s->st[1] + s->dx[1] * skip;
        st2 = s->st[2] + s->dx[2] * skip;
    }

    for (int x = x0; x < x1; x++) {
        uint8_t *zp   = &g->vram[(zrow + (uint32_t) x * g->zbytes) & g->vram_mask & ~(uint32_t) (g->zbytes - 1)];
        uint8_t *dp   = &g->vram[((s->lin + x) * g->bpp) & g->vram_mask];
        uint32_t znew = z_now(g, z);
        uint32_t old  = 0;
        uint32_t pix;
        uint32_t ow;
        int      a;
        col_t    p;

        if (!g->trans[(s->y & 3) * 4 + (x & 3)])
            goto next;
        if (zmode) {
            uint32_t zold;

            if (g->zbytes == 4)
                memcpy(&zold, zp, 4);
            else
                zold = zp[0] | (zp[1] << 8);
            if (!compare(znew, zold, zmode))
                goto next;
        }

        p.c[0] = ival(c[0]);
        p.c[1] = ival(c[1]);
        p.c[2] = ival(c[2]);
        a      = ival(c[3]);

        if (g->tex) {
            const double w    = (st2 > 0.0) ? (1.0 / st2) : 0.0;
            float        u    = (float) (st0 * w);
            float        v    = (float) (st1 * w);
            float        step = 0.0f;
            int          ct   = 0;
            int          at   = 0;
            int          tr;
            col_t        t;

            if (!((u > -1e8f) && (u < 1e8f)))
                u = 0.0f;
            if (!((v > -1e8f) && (v < 1e8f)))
                v = 0.0f;
            if (g->need_lod) {
                const float fw = (float) w;
                const float ux = ((float) s->dx[0] - u * (float) s->dx[2]) * fw;
                const float vx = ((float) s->dx[1] - v * (float) s->dx[2]) * fw;
                const float uy = ((float) s->dy[0] - u * (float) s->dy[2]) * fw;
                const float vy = ((float) s->dy[1] - v * (float) s->dy[2]) * fw;
                const float sx = ux * ux + vx * vx;
                const float sy = uy * uy + vy * vy;

                step = (g->texfilter & TF_AVGSTRIDE) ? ((sx + sy) * 0.5f) : ((sx > sy) ? sx : sy);
            }
            tex_sample(g, u, v, step, &t);
            if (g->key_color || g->key_alpha)
                tex_keys(g, u, v, &ct, &at);

            tr = (g->texctl & TC_DECALCKEY) ? ct : at;
            if (!(g->texctl & TC_DECALCKEY) && ct && !(g->texctl2 & TC2_CKSTRANSDIS))
                goto next;
            if ((g->texctl & TC_STRANS) && (tr != !!(g->texctl & TC_ITRANS)))
                goto next;
            if (ct && (g->texctl & TC_OWALPHA))
                t.c[3] = 0;
            if ((ac & AC_ATEN) && !compare(t.c[3], atref, atmode))
                goto next;

            if (g->texctl & TC_TMODULATE) {
                for (int i = 0; i < 3; i++)
                    p.c[i] = div255(p.c[i] * t.c[i]);
            } else if (g->texctl2 & TC2_DECALBLEND) { /* before DECALDIS: Matrox's OpenGL sets both for GL_DECAL */
                const int ta = (g->texctl2 & TC2_IDECAL) ? (255 - t.c[3]) : t.c[3];

                for (int i = 0; i < 3; i++)
                    p.c[i] = div255(t.c[i] * ta + p.c[i] * (255 - ta));
            } else if (g->texctl2 & TC2_DECALDIS) {
                p.c[0] = t.c[0];
                p.c[1] = t.c[1];
                p.c[2] = t.c[2];
            } else if (!(tr ^ !!(g->texctl2 & TC2_IDECAL))) {
                p.c[0] = t.c[0];
                p.c[1] = t.c[1];
                p.c[2] = t.c[2];
            }

            switch ((ac >> 24) & 3) {
                case 0:
                    a = t.c[3];
                    break;
                case 2:
                    a = div255(a * t.c[3]);
                    break;
                case 3:
                    if (tr)
                        a = 0;
                    break;
                default:
                    break;
            }
        }

        if (g->color_ops) {
            if (g->color_ops & CO_SPECULAR) {
                for (int i = 0; i < 3; i++)
                    p.c[i] = clamp255(p.c[i] + ival(c[5 + i]));
            }
            if (g->color_ops & CO_FOG) {
                const int f = ival(c[4]);

                for (int i = 0; i < 3; i++)
                    p.c[i] = div255(p.c[i] * f + (int) ((g->fogcol >> (16 - 8 * i)) & 0xff) * (255 - f));
            }
            if ((g->color_ops & CO_TEST) && !compare(a, atref, atmode))
                goto next;
            if ((g->color_ops & CO_STIPPLE) && !stipple(ac, a, x, s->y))
                goto next;
        }

        if (g->bpp == 4)
            memcpy(&old, dp, 4);
        else
            old = dp[0] | (dp[1] << 8);

        {
            int da = 255;

            if (g->bpp == 4)
                da = old >> 24;
            else if (dit555)
                da = (old & 0x8000) ? 255 : 0;

            if (g->color_ops & CO_BLEND) {
                int d[3];

                if (g->bpp == 4) {
                    d[0] = (old >> 16) & 0xff;
                    d[1] = (old >> 8) & 0xff;
                    d[2] = old & 0xff;
                } else if (dit555) {
                    d[0] = ((old >> 7) & 0xf8) | ((old >> 12) & 7);
                    d[1] = ((old >> 2) & 0xf8) | ((old >> 7) & 7);
                    d[2] = ((old << 3) & 0xf8) | ((old >> 2) & 7);
                } else {
                    d[0] = ((old >> 8) & 0xf8) | (old >> 13);
                    d[1] = ((old >> 3) & 0xfc) | ((old >> 9) & 3);
                    d[2] = ((old << 3) & 0xf8) | ((old >> 2) & 7);
                }
                for (int i = 0; i < 3; i++)
                    p.c[i] = clamp255(div255(p.c[i] * blend_factor(ac & 0xf, d[i], a, da, 1)
                                             + d[i] * blend_factor((ac >> 4) & 0xf, p.c[i], a, da, 0)));
            }

            switch ((ac >> 8) & 3) { /* the alpha that goes in the frame buffer */
                case 1:
                    break;
                case 2:
                    a = 255 - div255((255 - a) * (255 - da));
                    break;
                default:
                    a = g->fcol >> 24;
                    break;
            }
        }

        if (g->bpp == 4)
            pix = ((uint32_t) a << 24) | (p.c[0] << 16) | (p.c[1] << 8) | p.c[2];
        else {
            const int dx = x & 1;

            switch (g->dither) {
                case 1: /* 5:6:5 */
                    pix = (p.c[2] >> 3) | ((p.c[1] >> 2) << 5) | ((p.c[0] >> 3) << 11);
                    break;
                case 2: /* 5:5:5, dithered */
                    pix = g->dither5[p.c[2]][dy][dx] | (g->dither5[p.c[1]][dy][dx] << 5) | (g->dither5[p.c[0]][dy][dx] << 10) | ((a & 0x80) << 8);
                    break;
                case 3:
                    pix = (p.c[2] >> 3) | ((p.c[1] >> 3) << 5) | ((p.c[0] >> 3) << 10) | ((a & 0x80) << 8);
                    break;
                default:
                    pix = g->dither5[p.c[2]][dy][dx] | (g->dither6[p.c[1]][dy][dx] << 5) | (g->dither5[p.c[0]][dy][dx] << 11);
                    break;
            }
        }
        if (bop != 0xc)
            pix = ((bop & 8) ? (pix & old) : 0) | ((bop & 4) ? (pix & ~old) : 0) | ((bop & 2) ? (~pix & old) : 0) | ((bop & 1) ? (~pix & ~old) : 0);
        ow = (pix & g->plnwt) | (old & ~g->plnwt);
        if (g->bpp == 4)
            memcpy(dp, &ow, 4);
        else {
            dp[0] = ow & 0xff;
            dp[1] = (ow >> 8) & 0xff;
        }
        drawn = 1;

        if (zwrite) {
            if (g->zbytes == 4)
                memcpy(zp, &znew, 4);
            else {
                zp[0] = znew & 0xff;
                zp[1] = (znew >> 8) & 0xff;
            }
        }
next:
        z += s->dz;
        for (int i = 0; i < 8; i++)
            c[i] = (int32_t) ((uint32_t) c[i] + (uint32_t) s->dc[i]);
        st0 += s->dx[0];
        st1 += s->dx[1];
        st2 += s->dx[2];
    }

    if (drawn) {
        const uint32_t first = ((s->lin + x0) * g->bpp) & g->vram_mask;
        const uint32_t last  = ((s->lin + x1) * g->bpp - 1) & g->vram_mask;

        for (uint32_t pg = first >> 12; pg <= (last >> 12); pg++)
            g->changed[pg] = g->changed_val;
        if (last < first)
            g->changed[first >> 12] = g->changed[last >> 12] = g->changed_val;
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

int
g200_3d_triangle(g200_3d_t *g, const g200_3d_vertex_t vertex[3])
{
    enum { Z = 0, COL = 1, ST = 9, COUNT = 12 };
    g200_3d_vertex_t        in[3] = { vertex[0], vertex[1], vertex[2] };
    const g200_3d_vertex_t *v[3] = { &in[0], &in[1], &in[2] };
    double         a[3][COUNT];
    double         dx[COUNT];
    double         dy[COUNT];
    double         area;
    double         k_long, k_top = 0.0, k_bot = 0.0;
    int            y0, y1, rows = 0;
    int            long_left;
    int            clockwise;
    g200_3d_span_t s;

    if (!g->ready)
        return 0;
    for (int i = 0; i < 3; i++) {
        in[i].x -= g->sample;
        in[i].y -= g->sample;
        if (!(fabsf(in[i].x) < 32768.0f) || !(fabsf(in[i].y) < 32768.0f))
            return 0;
    }

    area = ((double) in[1].x - in[0].x) * ((double) in[2].y - in[0].y)
        - ((double) in[2].x - in[0].x) * ((double) in[1].y - in[0].y);
    if (area == 0.0)
        return 0;
    clockwise = (area > 0.0) ? 1 : -1; /* y goes down */
    if (g->cull == clockwise)
        return 0;

    /* By y, then x: two triangles with a common edge walk it from the same end. */
#define BEFORE(p, q) (((p)->y < (q)->y) || (((p)->y == (q)->y) && ((p)->x < (q)->x)))
#define SWAP(i, j)                          \
    if (BEFORE(v[j], v[i])) {               \
        const g200_3d_vertex_t *t = v[i];   \
                                            \
        v[i]      = v[j];                   \
        v[j]      = t;                      \
    }
    SWAP(0, 1)
    SWAP(1, 2)
    SWAP(0, 1)
#undef SWAP
#undef BEFORE
    area = ((double) v[1]->x - v[0]->x) * ((double) v[2]->y - v[0]->y)
        - ((double) v[2]->x - v[0]->x) * ((double) v[1]->y - v[0]->y);

    y0 = (int) ceil((double) v[0]->y);
    y1 = (int) ceil((double) v[2]->y);
    if (y0 < 0)
        y0 = 0;
    if (y0 >= y1)
        return 0;

    for (int i = 0; i < 3; i++) {
        const double w = !g->tex ? 0.0 : ((g->texctl & TC_NPCEN) ? 1.0 : v[i]->rhw);

        a[i][Z] = v[i]->z * g->zscale * 16777216.0;
        for (int b = 0; b < 4; b++) {
            static const uint8_t shift[4] = { 16, 8, 0, 24 };

            a[i][COL + b] = (double) ((v[i]->color >> shift[b]) & 0xff) * 32768.0;
        }
        a[i][COL + 4] = (double) (v[i]->specular >> 24) * 32768.0;
        for (int b = 0; b < 3; b++)
            a[i][COL + 5 + b] = (double) ((v[i]->specular >> (16 - 8 * b)) & 0xff) * 32768.0;
        a[i][ST]     = g->tex ? (v[i]->u * w * (double) (1 << g->log2_w)) : 0.0;
        a[i][ST + 1] = g->tex ? (v[i]->v * w * (double) (1 << g->log2_h)) : 0.0;
        a[i][ST + 2] = w;
    }
    {
        const double inv = 1.0 / area;
        const double x10 = ((double) v[1]->x - v[0]->x) * inv;
        const double x20 = ((double) v[2]->x - v[0]->x) * inv;
        const double y10 = ((double) v[1]->y - v[0]->y) * inv;
        const double y20 = ((double) v[2]->y - v[0]->y) * inv;

        for (int i = 0; i < COUNT; i++) {
            const double d1 = a[1][i] - a[0][i];
            const double d2 = a[2][i] - a[0][i];

            dx[i] = d1 * y20 - d2 * y10;
            dy[i] = d2 * x10 - d1 * x20;
        }
    }

    /* the edge from the first to the last vertex, and the two on the other side */
    k_long = ((double) v[2]->x - v[0]->x) / ((double) v[2]->y - v[0]->y);
    if (v[1]->y > v[0]->y)
        k_top = ((double) v[1]->x - v[0]->x) / ((double) v[1]->y - v[0]->y);
    if (v[2]->y > v[1]->y)
        k_bot = ((double) v[2]->x - v[1]->x) / ((double) v[2]->y - v[1]->y);
    long_left = (area > 0.0);

    s.dz = to_fixed(dx[Z], 4e18);
    for (int i = 0; i < 8; i++)
        s.dc[i] = (int32_t) to_fixed(dx[COL + i], 1e9);
    for (int i = 0; i < 3; i++) {
        s.dx[i] = dx[ST + i];
        s.dy[i] = dy[ST + i];
    }

    for (int y = y0; y < y1; y++) {
        const double yc = (double) y;
        const double xa = v[0]->x + (yc - v[0]->y) * k_long;
        const double xb = (yc < v[1]->y) ? (v[0]->x + (yc - v[0]->y) * k_top) : (v[1]->x + (yc - v[1]->y) * k_bot);
        const double xl = long_left ? xa : xb;
        const double xr = long_left ? xb : xa;
        double       ox, oy;

        s.lin = g->org + (uint32_t) y * g->pitch;
        if ((s.lin < g->ytop) || (s.lin > g->ybot))
            continue;
        s.x0 = (int) ceil(xl);
        s.x1 = (int) ceil(xr);
        if (s.x0 < g->cxleft) /* here, not in the span: far outside, its sums would overflow */
            s.x0 = g->cxleft;
        if (s.x0 >= s.x1)
            continue;
        s.y = y;
        ox  = (double) s.x0 - v[0]->x;
        oy  = yc - v[0]->y;
        s.z = to_fixed(a[0][Z] + ox * dx[Z] + oy * dy[Z], 4e18);
        for (int i = 0; i < 8; i++)
            s.c[i] = (int32_t) to_fixed(a[0][COL + i] + ox * dx[COL + i] + oy * dy[COL + i], 1e9);
        for (int i = 0; i < 3; i++)
            s.st[i] = a[0][ST + i] + ox * dx[ST + i] + oy * dy[ST + i];
        g200_3d_span(g, &s);
        rows++;
    }
    return rows;
}
