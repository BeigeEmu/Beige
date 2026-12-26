/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA GeForce 256 (NV10) -- the Celsius 3D class (56h): its
 *          methods, vertex input and the transform and lighting engine.
 *
 *          The methods are kept as written (envytools' rnndb,
 *          graph/nv10_3d.xml, names them). A primitive's vertices come
 *          from inline arrays (begin 17FCh, data from 1800h), vertex
 *          buffers (begin 13FCh: BATCH 1400h; element indices E00h /
 *          1100h, begins DFCh / 10FCh) or immediate-mode attributes (the
 *          VERTEX_* methods from C00h: writing the position sends the
 *          vertex). Each vertex has eight attributes -- 0 position, 1
 *          colour, 2 secondary colour, 3/4 texture coordinates, 5 normal,
 *          6 weight, 7 fog -- laid out by VTXBUF_FMT (D04h + 8 * attribute:
 *          type 3:0, fields 7:4, stride 15:8, homogeneous 24) at
 *          VTXBUF_OFFSET (D00h + 8 * attribute); inline arrays a dword
 *          each from the highest attribute down, the position last. An
 *          attribute with no fields takes its current (immediate) value.
 *
 *          TL_MODE (3E8h) bit 0 passes vertices through: the position is
 *          window x, y, z and 1/w (what NVIDIA's Win9x driver sends for
 *          Direct3D's TL vertices). Otherwise the transform engine runs,
 *          as envytools models it and Mesa's NV10 driver programs it
 *          (Reports\NV10 Celsius reference 2026-11-21.md in the
 *          workspace): the "projection" matrix (500h) is the whole
 *          model-view-projection-viewport product, the window position is
 *          P.v / w plus VIEWPORT_TRANSLATE (6E8h), in a space where the
 *          render target starts at 2048; model view (400h) and its
 *          inverse (480h, rows of the inverse transpose) give eye-space
 *          position and normal for lighting (8 lights from 800h, light x
 *          material colours premultiplied by the driver, the
 *          rational-function specular of MATERIAL_SHININESS), texgen and
 *          fog. Arithmetic is plain float, not the chip's reduced-precision
 *          lighting floats. Primitives are clipped against w, the near
 *          plane and a guard band. Polygons are filled, or drawn as lines
 *          or points (POLYGON_MODE), with the polygon offset. Smoothed
 *          points and lines and stipples are not done.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/nv/vid_nv4.h>

#define CR(m) (c->r[(m) >> 2])
#define CF(m) f32(c->r[(m) >> 2])

enum {
    PRIM_NONE,
    PRIM_POINTS,
    PRIM_LINES,
    PRIM_LINE_LOOP,
    PRIM_LINE_STRIP,
    PRIM_TRIANGLES,
    PRIM_TRIANGLE_STRIP,
    PRIM_TRIANGLE_FAN,
    PRIM_QUADS,
    PRIM_QUAD_STRIP,
    PRIM_POLYGON
};

static float
f32(uint32_t v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

static int
clampb(float f)
{
    int i = (int) lrintf(f * 255.0f);

    return (i < 0) ? 0 : ((i > 255) ? 255 : i);
}

static float
clamp01(float f)
{
    return (f < 0.0f) ? 0.0f : ((f > 1.0f) ? 1.0f : f);
}

/* ------------------------------------------------------------------ */
/* Vertex attributes.                                                  */
/* ------------------------------------------------------------------ */
/* Dwords an attribute takes, 0 when it is off */
static int
attr_words(uint32_t fmt)
{
    int type   = fmt & 0xf;
    int fields = (fmt >> 4) & 0xf;

    if (!fields)
        return 0;
    switch (type) {
        case 0: /* B8G8R8A8_UNORM */
            return 1;
        case 2: /* V32_FLOAT */
            return fields;
        case 1: /* V16_SNORM */
        case 3: /* V16_FLOAT */
        case 5: /* V16_SSCALED */
            return (fields + 1) / 2;
        default: /* U8 */
            return (fields + 3) / 4;
    }
}

static float
half(uint16_t h)
{
    int   e = (h >> 10) & 0x1f;
    int   m = h & 0x3ff;
    float v;

    if (!e)
        v = ldexpf((float) m, -24);
    else if (e == 31)
        v = 65504.0f;
    else
        v = ldexpf((float) (m | 0x400), e - 25);
    return (h & 0x8000) ? -v : v;
}

/* An attribute's components into out[] (the fields it has; the rest are
   left as they were). A packed colour (type 0, B8G8R8A8 in memory) comes
   out as r, g, b, a in 0-1. */
static void
attr_decode(uint32_t fmt, const uint32_t *w, float *out, int maxf)
{
    int type   = fmt & 0xf;
    int fields = (fmt >> 4) & 0xf;

    if (fields > maxf)
        fields = maxf;
    switch (type) {
        case 0:
            out[0] = ((w[0] >> 16) & 0xff) / 255.0f;
            if (maxf > 1)
                out[1] = ((w[0] >> 8) & 0xff) / 255.0f;
            if (maxf > 2)
                out[2] = (w[0] & 0xff) / 255.0f;
            if (maxf > 3)
                out[3] = (w[0] >> 24) / 255.0f;
            break;
        case 2:
            for (int i = 0; i < fields; i++)
                out[i] = f32(w[i]);
            break;
        case 1:
        case 5:
            for (int i = 0; i < fields; i++) {
                int16_t v = (int16_t) (w[i >> 1] >> ((i & 1) * 16));

                out[i] = (type == 1) ? v / 32767.0f : (float) v;
            }
            break;
        case 3:
            for (int i = 0; i < fields; i++)
                out[i] = half((uint16_t) (w[i >> 1] >> ((i & 1) * 16)));
            break;
        default:
            for (int i = 0; i < fields; i++) {
                uint8_t v = (uint8_t) (w[i >> 2] >> ((i & 3) * 8));

                out[i] = (type == 4) ? v / 255.0f : (float) v;
            }
            break;
    }
}

/* The attributes of a vertex: the current values, overridden by the
   arrays that have fields (words[a] for attribute a) */
static void
gather(const nv10_cel_t *c, const uint32_t *const words[8], nv10_attr_t *a)
{
    *a = c->cur;
    if (words[0]) {
        a->pos[2] = 0.0f;
        a->pos[3] = 1.0f;
        attr_decode(CR(0xd04), words[0], a->pos, 4);
    }
    if (words[1])
        attr_decode(CR(0xd0c), words[1], a->col0, 4);
    if (words[2])
        attr_decode(CR(0xd14), words[2], a->col1, 4);
    for (int t = 0; t < 2; t++) {
        if (words[3 + t]) {
            a->tex[t][2] = 0.0f;
            a->tex[t][3] = 1.0f;
            attr_decode(CR(0xd1c + t * 8), words[3 + t], a->tex[t], 4);
        }
    }
    if (words[5])
        attr_decode(CR(0xd2c), words[5], a->nrm, 3);
    if (words[6])
        attr_decode(CR(0xd34), words[6], &a->wgt, 1);
    if (words[7])
        attr_decode(CR(0xd3c), words[7], &a->fog, 1);
}

/* ------------------------------------------------------------------ */
/* Transform and lighting.                                             */
/* ------------------------------------------------------------------ */
/* the 4x4 matrix at <m> times v: row r is words 4r..4r+3 */
static void
mat4(const nv10_cel_t *c, uint32_t m, const float v[4], float out[4])
{
    for (int r = 0; r < 4; r++)
        out[r] = CF(m + r * 16) * v[0] + CF(m + r * 16 + 4) * v[1] + CF(m + r * 16 + 8) * v[2] + CF(m + r * 16 + 12) * v[3];
}

static float
dot3(const float *a, const float *b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void
norm3(float *v)
{
    float l = sqrtf(dot3(v, v));

    if (l > 0.0f) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}

/* the rational approximation of s^shininess the driver fits: (s + A) /
   (s B + C) for infinite lights and an infinite viewer (words 0..2 of
   MATERIAL_SHININESS), (s^2 + h A') / (s^2 B' + h C') otherwise (3..5) */
static float
spec_power(const nv10_cel_t *c, float s, float hd, int local)
{
    float t, b;

    if (s <= 0.0f)
        return 0.0f;
    if (!local) {
        t = s + CF(0x6a0);
        b = s * CF(0x6a4) + CF(0x6a8);
    } else {
        float ss = s * s;

        t = ss + hd * CF(0x6ac);
        b = ss * CF(0x6b0) + hd * CF(0x6b4);
    }
    if ((t <= 0.0f) || (b == 0.0f))
        return 0.0f;
    t /= b;
    return (t < 0.0f) ? 0.0f : t;
}

/* LIGHTING_ENABLE: the colours from eye position <ep>, eye normal <n>
   and the vertex colours */
static void
light(const nv10_cel_t *c, const float ep[4], const float n[3], const nv10_attr_t *a, float col0[4], float col1[4])
{
    uint32_t cm      = CR(0x298); /* colour material: 1 emission, 2 ambient, 4 diffuse, 8 specular */
    uint32_t lm      = CR(0x294); /* bit 1 separate specular, 16 local viewer */
    uint32_t enabled = CR(0x3bc);
    float    e[3]    = { ep[0], ep[1], ep[2] };
    float    ev[3];
    float    spec[3] = { 0.0f, 0.0f, 0.0f };

    if ((ep[3] != 0.0f) && (ep[3] != 1.0f)) {
        e[0] /= ep[3];
        e[1] /= ep[3];
        e[2] /= ep[3];
    }
    ev[0] = -e[0];
    ev[1] = -e[1];
    ev[2] = -e[2];
    norm3(ev);

    /* scene colour: LIGHT_MODEL_AMBIENT and MATERIAL_FACTOR, as the driver
       folds the emission and ambient terms into them */
    for (int i = 0; i < 3; i++) {
        float lma = CF(0x6c4 + i * 4);
        float mf  = CF(0x3a8 + i * 4);

        if (cm & 2)
            col0[i] = a->col0[i] * lma + mf;
        else
            col0[i] = lma + mf + ((cm & 1) ? a->col0[i] : 0.0f);
    }
    col0[3] = (cm & 4) ? a->col0[3] : CF(0x3b4);

    for (int i = 0; i < 8; i++) {
        int      mode = (enabled >> (i * 2)) & 3;
        uint32_t L    = 0x800 + i * 0x80;
        float    lv[3], ca = 1.0f, cd, cs = 0.0f, nl;

        if (!mode)
            break;
        if (mode == 1) {
            /* infinite: the direction to the light */
            lv[0] = CF(L + 0x34);
            lv[1] = CF(L + 0x38);
            lv[2] = CF(L + 0x3c);
        } else {
            float d, d2, att;

            lv[0] = CF(L + 0x5c) - e[0];
            lv[1] = CF(L + 0x60) - e[1];
            lv[2] = CF(L + 0x64) - e[2];
            d2    = dot3(lv, lv);
            d     = sqrtf(d2);
            norm3(lv);
            att = CF(L + 0x68) + CF(L + 0x6c) * d + CF(L + 0x70) * d2;
            ca  = (att > 0.0f) ? 1.0f / att : 1.0f;
        }
        nl = dot3(n, lv);
        cd = (nl > 0.0f) ? nl * ca : 0.0f;
        if (nl > 0.0f) {
            if ((mode == 1) && !(lm & 0x10000)) {
                float hv[3] = { CF(L + 0x28), CF(L + 0x2c), CF(L + 0x30) };

                cs = spec_power(c, dot3(n, hv), 0.0f, 0) * ca;
            } else {
                float h[3] = { ev[0] + lv[0], ev[1] + lv[1], ev[2] + lv[2] };

                cs = spec_power(c, dot3(n, h), dot3(h, h), 1) * ca;
            }
        }
        for (int k = 0; k < 3; k++) {
            float amb  = CF(L + k * 4);
            float diff = CF(L + 0x0c + k * 4);
            float spc  = CF(L + 0x18 + k * 4);

            col0[k] += ca * amb * ((cm & 2) ? a->col0[k] : 1.0f) + cd * diff * ((cm & 4) ? a->col0[k] : 1.0f);
            spec[k] += cs * spc * ((cm & 8) ? a->col0[k] : 1.0f);
        }
    }
    for (int k = 0; k < 3; k++) {
        if (lm & 2)
            col1[k] = spec[k];
        else {
            col0[k] += spec[k];
            col1[k] = 0.0f;
        }
        col0[k] = clamp01(col0[k]);
        col1[k] = clamp01(col1[k]);
    }
    col0[3] = clamp01(col0[3]);
}

/* A texture coordinate set: texgen per component, the texture matrix,
   the divide by q */
static void
texcoord(const nv10_cel_t *c, int u, const nv10_attr_t *a, const float ep[4], const float n[3], float out[3], int divide,
         int cube)
{
    float tc[4]  = { a->tex[u][0], a->tex[u][1], a->tex[u][2], a->tex[u][3] };
    float r[3]   = { 0.0f, 0.0f, 0.0f };
    int   have_r = 0;

    for (int k = 0; k < 4; k++) {
        uint32_t mode = CR(0x3c0 + u * 0x10 + k * 4);
        uint32_t pl   = 0x600 + u * 0x40 + k * 0x10;

        switch (mode) {
            case 0x2400: /* EYE_LINEAR */
                tc[k] = CF(pl) * ep[0] + CF(pl + 4) * ep[1] + CF(pl + 8) * ep[2] + CF(pl + 12) * ep[3];
                break;
            case 0x2401: /* OBJECT_LINEAR */
                tc[k] = CF(pl) * a->pos[0] + CF(pl + 4) * a->pos[1] + CF(pl + 8) * a->pos[2] + CF(pl + 12) * a->pos[3];
                break;
            case 0x2402: /* SPHERE_MAP */
            case 0x8512: /* REFLECTION_MAP */
                if (!have_r) {
                    float uv[3] = { ep[0], ep[1], ep[2] };
                    float d;

                    norm3(uv);
                    d      = 2.0f * dot3(n, uv);
                    r[0]   = uv[0] - d * n[0];
                    r[1]   = uv[1] - d * n[1];
                    r[2]   = uv[2] - d * n[2];
                    have_r = 1;
                }
                if (mode == 0x8512)
                    tc[k] = (k < 3) ? r[k] : 1.0f;
                else {
                    float m = 2.0f * sqrtf(r[0] * r[0] + r[1] * r[1] + (r[2] + 1.0f) * (r[2] + 1.0f));

                    tc[k] = ((m > 0.0f) && (k < 2)) ? r[k] / m + 0.5f : 0.0f;
                }
                break;
            case 0x8511: /* NORMAL_MAP */
                tc[k] = (k < 3) ? n[k] : 1.0f;
                break;
            default:
                break;
        }
    }
    if (CR(0x3e0 + u * 4)) {
        float t[4];

        mat4(c, 0x540 + u * 0x40, tc, t);
        memcpy(tc, t, sizeof(tc));
    }
    if (cube) {
        /* a cube map's direction is s, t, q (see TEX_CUBE) */
        out[0] = tc[0];
        out[1] = tc[1];
        out[2] = tc[3];
        return;
    }
    if (divide && (tc[3] != 0.0f) && (tc[3] != 1.0f)) {
        tc[0] /= tc[3];
        tc[1] /= tc[3];
        tc[2] /= tc[3];
    }
    out[0] = tc[0];
    out[1] = tc[1];
    out[2] = tc[2];
}

/* fog from a distance: FOG_MODE with FOG_COEFF (Mesa's fits: linear
   k0 + k1 d - 1; exp and exp2 with density -k1 / 0.09 and -k1 / 0.21) */
static float
fog_factor(const nv10_cel_t *c, float d)
{
    float k0 = CF(0x680), k1 = CF(0x684);

    switch (CR(0x29c)) {
        case 0x2601:
            return clamp01(k0 + k1 * d - 1.0f);
        case 0x800:
        case 0x802:
            return clamp01(expf(k1 / 0.09f * fabsf(d)));
        case 0x801:
        case 0x803: {
            float x = -k1 / 0.21f * d;

            return clamp01(expf(-x * x));
        }
        default:
            return 1.0f;
    }
}

/* The chip's own arithmetic (nv10_xf.c) unless BEIGE_NV10_FLOAT_TL=1
   asks for the plain float engine below */
static int
nv10_exact_tl(void)
{
    static int exact = -1;

    if (exact < 0) {
        const char *e = getenv("BEIGE_NV10_FLOAT_TL");

        exact = !(e && atoi(e));
    }
    return exact;
}

/* A cube-map unit looks up the direction (s, t, q), undivided: r is not
   part of it. Inferred from NVIDIA's driver (21.83), which always puts the
   direction's third component in q with TL_MODE's divide on (a divide would
   turn a direction with q < 0 around):
   - pretransformed vertices: four coordinates with q = r;
   - hardware T&L with D3DTSS_TCI_CAMERASPACEPOSITION: eye-linear S, T, R
     and a texture matrix whose rows 2 and 3 are 0 and (0, 0, 1, 0), so
     r = 0 and q = eye z.
   A vertex format with fewer than four coordinates (no q sent) keeps r. */
#define TEX_CUBE(u)     ((CR(0x228 + (u) * 4) & (1u << 30)) && (CR(0x220 + (u) * 4) & 4))
#define TEX_CUBE_DIR(u) ((((CR(0xd1c + (u) * 8) >> 4) & 0xf) >= 4) ? 3 : 2)

/* The exact engine's result <xo> as the clipper's vertex */
static void
exact_out(const nv10_cel_t *c, const nv10_attr_t *a, const nv10_xf_out_t *xo, nv10_cvtx_t *o)
{
    memset(o, 0, sizeof(*o));
    memcpy(o->c, xo->clip, sizeof(o->c));
    o->has_win = 1;
    for (int i = 0; i < 4; i++) {
        memcpy(&o->win[i], &xo->pos[i], 4);
        o->col0[i] = xo->col0[i] / 255.0f;
        o->col1[i] = xo->col1[i] / 255.0f;
    }
    for (int u = 0; u < 2; u++) {
        if (TEX_CUBE(u)) {
            o->tex[u][0] = xo->texraw[u][0];
            o->tex[u][1] = xo->texraw[u][1];
            o->tex[u][2] = xo->texraw[u][3];
        } else {
            o->tex[u][0] = xo->tex[u][0];
            o->tex[u][1] = xo->tex[u][1];
            o->tex[u][2] = xo->tex[u][2];
        }
    }
    if (CR(0x2a4))
        o->col1[3] = fog_factor(c, xo->fogd);
    else
        o->col1[3] = (CR(0xd3c) & 0xf0) ? a->fog : a->col1[3];
}

/* One vertex through the engine */
static void
process(const nv10_cel_t *c, const nv10_attr_t *a, nv10_cvtx_t *o)
{
    uint32_t tl = CR(0x3e8);

    memset(o, 0, sizeof(*o));
    if (tl & 1) {
        /* passed through: window x, y, z and 1/w */
        o->pass = 1;
        o->c[0] = a->pos[0];
        o->c[1] = a->pos[1];
        o->c[2] = a->pos[2];
        o->c[3] = (((CR(0xd04) >> 4) & 0xf) >= 4) ? a->pos[3] : 1.0f;
        memcpy(o->col0, a->col0, sizeof(o->col0));
        memcpy(o->col1, a->col1, sizeof(o->col1));
        for (int u = 0; u < 2; u++) {
            o->tex[u][0] = a->tex[u][0];
            o->tex[u][1] = a->tex[u][1];
            o->tex[u][2] = a->tex[u][TEX_CUBE(u) ? TEX_CUBE_DIR(u) : 2];
            if ((tl & (2 << u)) && !TEX_CUBE(u) && (a->tex[u][3] != 0.0f) && (a->tex[u][3] != 1.0f)) {
                o->tex[u][0] /= a->tex[u][3];
                o->tex[u][1] /= a->tex[u][3];
                o->tex[u][2] /= a->tex[u][3];
            }
        }
        o->col1[3] = (CR(0xd3c) & 0xf0) ? a->fog : a->col1[3];
        return;
    }

    if (nv10_exact_tl()) {
        nv10_xf_out_t xo;

        if (!c->xf.built)
            nv10_xf_build((nv10_cel_t *) c);
        nv10_xf_vertex(&c->xf, a, &xo);
        exact_out(c, a, &xo, o);
        return;
    }

    {
        float ep[4], n[3] = { 0.0f, 0.0f, 1.0f };
        int   need_eye = CR(0x314) || CR(0x2a4);

        for (int k = 0; k < 8; k++)
            need_eye |= !!CR(0x3c0 + k * 4);
        mat4(c, 0x500, a->pos, o->c);
        if (need_eye) {
            mat4(c, 0x400, a->pos, ep);
            /* the inverse model view's rows (the inverse transpose's) */
            for (int r = 0; r < 3; r++)
                n[r] = CF(0x480 + r * 16) * a->nrm[0] + CF(0x480 + r * 16 + 4) * a->nrm[1] + CF(0x480 + r * 16 + 8) * a->nrm[2];
            if (CR(0x3a4) || CR(0x314))
                norm3(n);
        } else
            memcpy(ep, a->pos, sizeof(ep));

        if (CR(0x314))
            light(c, ep, n, a, o->col0, o->col1);
        else {
            memcpy(o->col0, a->col0, sizeof(o->col0));
            memcpy(o->col1, a->col1, sizeof(o->col1));
        }

        for (int u = 0; u < 2; u++)
            texcoord(c, u, a, ep, n, o->tex[u], (tl & (2 << u)) && !TEX_CUBE(u), TEX_CUBE(u));

        /* fog: the fog coordinate, the eye distance (radial) or eye z */
        if (CR(0x2a4)) {
            float d;

            switch (CR(0x2a0)) {
                case 1:
                    d = sqrtf(dot3(ep, ep));
                    break;
                case 2:
                    d = -ep[2];
                    break;
                case 3:
                    d = fabsf(ep[2]);
                    break;
                default:
                    d = a->fog;
                    break;
            }
            o->col1[3] = fog_factor(c, d);
        } else
            o->col1[3] = (CR(0xd3c) & 0xf0) ? a->fog : a->col1[3];
    }
}

/* ------------------------------------------------------------------ */
/* Clipping and setup.                                                 */
/* ------------------------------------------------------------------ */
#define NCLIP 7

/* distance of a clip-space vertex from plane p (inside >= 0): w, the
   near plane (window z >= 0) and a guard band around the window */
static float
plane_dist(const nv10_cel_t *c, const nv10_cvtx_t *v, int p)
{
    float tx = CF(0x6e8) + 2047.5f, ty = CF(0x6ec) + 2047.5f, tz = CF(0x6f0);

    switch (p) {
        case 0:
            return v->c[3] - 1e-6f;
        case 1:
            return v->c[2] + tz * v->c[3];
        case 2:
            return v->c[0] + (tx + 2000.0f) * v->c[3]; /* window x >= -2000 */
        case 3:
            return (4000.0f - tx) * v->c[3] - v->c[0]; /* window x <= 4000 */
        case 4:
            return v->c[1] + (ty + 2000.0f) * v->c[3];
        case 5:
            return (4000.0f - ty) * v->c[3] - v->c[1];
        default:
            return 1.0f; /* the far plane: passed-through vertices only */
    }
}

static void
lerp_v(const nv10_cvtx_t *a, const nv10_cvtx_t *b, float t, nv10_cvtx_t *o)
{
    for (int i = 0; i < 4; i++) {
        o->c[i]    = a->c[i] + (b->c[i] - a->c[i]) * t;
        o->col0[i] = a->col0[i] + (b->col0[i] - a->col0[i]) * t;
        o->col1[i] = a->col1[i] + (b->col1[i] - a->col1[i]) * t;
    }
    for (int u = 0; u < 2; u++)
        for (int i = 0; i < 3; i++)
            o->tex[u][i] = a->tex[u][i] + (b->tex[u][i] - a->tex[u][i]) * t;
    o->pass    = (a->pass == 2) ? 2 : 0;
    o->has_win = 0;
    o->edge    = 1;
}

static uint32_t
pack(const float col[4])
{
    return ((uint32_t) clampb(col[3]) << 24) | (clampb(col[0]) << 16) | (clampb(col[1]) << 8) | clampb(col[2]);
}

/* to the TNT's TL vertex: window coordinates with D3D pixel centres (the
   window space puts the render target's origin at 2048; Direct3D's
   driver offsets its vertices by -2047.5 to get its centres) */
static void
to_window(const nv10_cel_t *c, const nv10_cvtx_t *v, nv4_d3d_vtx_t *o)
{
    memset(o, 0, sizeof(*o));
    if (v->pass == 2) {
        /* a passed-through vertex made homogeneous for clipping */
        float iw = 1.0f / v->c[3];

        o->sx  = v->c[0] * iw;
        o->sy  = v->c[1] * iw;
        o->sz  = v->c[2] * iw;
        o->rhw = iw;
    } else if (v->pass) {
        o->sx  = v->c[0];
        o->sy  = v->c[1];
        o->sz  = v->c[2];
        o->rhw = v->c[3];
    } else {
        float zr = CF(0x398);

        if (v->has_win) {
            /* the engine's own result: VIEWPORT_TRANSLATE is in it */
            o->sx  = v->win[0] + 2047.5f;
            o->sy  = v->win[1] + 2047.5f;
            o->sz  = v->win[2];
            o->rhw = v->win[3];
        } else {
            float iw = 1.0f / v->c[3];

            o->sx  = v->c[0] * iw + CF(0x6e8) + 2047.5f;
            o->sy  = v->c[1] * iw + CF(0x6ec) + 2047.5f;
            o->sz  = v->c[2] * iw + CF(0x6f0);
            o->rhw = iw;
        }
        /* Mesa's depth range is in the depth buffer's units, Direct3D's
           0 to 1. The depth buffer is 16-bit under a 16-bit colour format
           (1-3) and 24-bit otherwise, as the rasterizer has it: 21.83
           leaves RT_FORMAT's depth field at 0 (Z24S8) for 3DMark 2000's
           R5G6B5 + Z16 target and sets DEPTH_RANGE_FAR to 65535, and a
           divide by 2^24 - 1 crushed every depth into 1/256 of the
           buffer (the fountain in Game 2 z-fought the floor). */
        if (zr > 1.5f)
            o->sz /= (((CR(0x208) & 0xf) >= 1) && ((CR(0x208) & 0xf) <= 3)) ? 65535.0f : 16777215.0f;
    }
    if (CR(0x290) & 0x10000) {
        /* W-buffering (290h bit 16, what 21.83 sets for D3DZB_USEW): the
           depth is w in depth-buffer units, 0 to 65535 or 2^24 - 1.
           Transformed, the driver scales the whole projection so clip w
           is that (w row 65535/far for Z16, 16777215/far for Z24).
           Passed through, the vertex's 1/w is the application's and the
           driver sets 44Ch (1.0 otherwise) to far/65535 or far/16777215:
           1/w times it is the reciprocal in buffer units. The rasterizer
           takes 1/q per pixel as the depth (zfloat 2), so 1/w is scaled
           here to make that 0-1; a uniform scale of q leaves the
           perspective-correct attributes alone. */
        float dmax = (((CR(0x208) & 0xf) >= 1) && ((CR(0x208) & 0xf) <= 3)) ? 65535.0f : 16777215.0f;

        if (v->pass)
            o->rhw *= CF(0x44c);
        o->rhw *= dmax;
    }
    o->color    = pack(v->col0);
    o->specular = pack(v->col1);
    o->tu[0]    = v->tex[0][0];
    o->tv[0]    = v->tex[0][1];
    o->tu[1]    = v->tex[1][0];
    o->tv[1]    = v->tex[1][1];
    o->tr[0]    = v->tex[0][2];
    o->tr[1]    = v->tex[1][2];
}

/* a passed-through vertex needs no clipping (1/w > 0, z in 0-1) */
static int
pass_inside(const nv10_cvtx_t *v)
{
    return (v->pass != 1) || ((v->c[3] > 0.0f) && (v->c[2] >= 0.0f) && (v->c[2] <= 1.0f));
}

/* window x, y, z and 1/w back to homogeneous: (x, y, z, 1) / (1/w) */
static void
pass_homogeneous(const nv10_cvtx_t *v, nv10_cvtx_t *o)
{
    float w = (v->c[3] != 0.0f) ? 1.0f / v->c[3] : -1e30f;

    *o      = *v;
    o->pass = 2;
    o->c[0] = v->c[0] * w;
    o->c[1] = v->c[1] * w;
    o->c[2] = v->c[2] * w;
    o->c[3] = w;
}

/* the clip planes for either kind: a passed-through vertex's are w > 0,
   0 <= z <= w and the same guard band in window pixels; the
   transformed ones' plane_dist() */
static float
vtx_dist(const nv10_cel_t *c, const nv10_cvtx_t *v, int p)
{
    if (v->pass != 2)
        return plane_dist(c, v, p);
    switch (p) {
        case 0:
            return v->c[3] - 1e-6f;
        case 1:
            return v->c[2] + 1e-7f * v->c[3];
        case 2:
            return v->c[0] + 2000.0f * v->c[3];
        case 3:
            return 4000.0f * v->c[3] - v->c[0];
        case 4:
            return v->c[1] + 2000.0f * v->c[3];
        case 5:
            return 4000.0f * v->c[3] - v->c[1];
        default:
            return (1.0f + 1e-6f) * v->c[3] - v->c[2];
    }
}

/* Flat shading takes the colours of one vertex. 290h bit 0 clear (what
   21.83's Direct3D sends) leaves that to the rasterizer, which takes the
   triangle's first; set (its OpenGL ICD, always) makes it OpenGL's
   provoking vertex <pv>: the last of each triangle, line, quad or strip
   step, a polygon's first. Seen with Test-Programs/nv10-config: the ICD
   sends GL_TRIANGLES, strips, quads and polygons in their own order with
   bit 0 set; envytools names the bit nowhere (config A bit 25). */
static int
flat_from(const nv10_cel_t *c)
{
    return (CR(0x290) & 1) && (CR(0x37c) == 0x1d00);
}

static void
flat_colours(nv10_cvtx_t *v, const nv10_cvtx_t *pv)
{
    memcpy(v->col0, pv->col0, sizeof(v->col0));
    memcpy(v->col1, pv->col1, sizeof(v->col1));
}

/* Points and lines, drawn as screen-aligned quads (POINT_SIZE 3ECh and
   LINE_WIDTH 380h in eighths of a pixel, as Mesa's driver writes them;
   smoothing and stipples are not done). Their quads are never culled:
   each triangle is turned to face the viewer. */
static void
cel_tri_nocull(nv4_t *nv4, int chid, nv10_cel_t *c, int cull, nv4_d3d_vtx_t *p, nv4_d3d_vtx_t *q, nv4_d3d_vtx_t *r)
{
    float area = (q->sx - p->sx) * (r->sy - p->sy) - (r->sx - p->sx) * (q->sy - p->sy);

    if (((cull == 2) && (area > 0.0f)) || ((cull == 3) && (area < 0.0f)))
        nv4_3d_cel_triangle(nv4, chid, c, p, r, q);
    else
        nv4_3d_cel_triangle(nv4, chid, c, p, q, r);
}

static int
cel_cull(const nv10_cel_t *c)
{
    int front_cw = CR(0x3a0) != 0x901;

    if (!CR(0x308))
        return 0;
    if (CR(0x39c) == 0x405)
        return front_cw ? 3 : 2;
    if (CR(0x39c) == 0x404)
        return front_cw ? 2 : 3;
    return 0;
}

/* a point (no <wb>) or line between window vertices */
static void
window_point_line(nv4_t *nv4, int chid, nv10_cel_t *c, const nv4_d3d_vtx_t *wa, const nv4_d3d_vtx_t *wb)
{
    nv4_d3d_vtx_t q[4];
    float         hw, ox[4], oy[4];
    int           cull = cel_cull(c);

    if (!wb) {
        hw = (CR(0x3ec) & 0x1ff) / 16.0f;
        if (hw < 0.5f)
            hw = 0.5f;
        for (int i = 0; i < 4; i++)
            q[i] = *wa;
        ox[0] = -hw;
        oy[0] = -hw;
        ox[1] = hw;
        oy[1] = -hw;
        ox[2] = hw;
        oy[2] = hw;
        ox[3] = -hw;
        oy[3] = hw;
    } else {
        float dx, dy, len, nx, ny;

        hw = (CR(0x380) & 0x1ff) / 16.0f;
        if (hw < 0.5f)
            hw = 0.5f;
        dx  = wb->sx - wa->sx;
        dy  = wb->sy - wa->sy;
        len = sqrtf(dx * dx + dy * dy);
        if (len < 1e-6f)
            return;
        nx    = -dy / len * hw;
        ny    = dx / len * hw;
        q[0]  = *wa;
        q[1]  = *wb;
        q[2]  = *wb;
        q[3]  = *wa;
        ox[0] = nx;
        oy[0] = ny;
        ox[1] = nx;
        oy[1] = ny;
        ox[2] = -nx;
        oy[2] = -ny;
        ox[3] = -nx;
        oy[3] = -ny;
    }
    for (int i = 0; i < 4; i++) {
        q[i].sx += ox[i];
        q[i].sy += oy[i];
    }
    cel_tri_nocull(nv4, chid, c, cull, &q[0], &q[1], &q[2]);
    cel_tri_nocull(nv4, chid, c, cull, &q[0], &q[2], &q[3]);
}

/* POLYGON_MODE_FRONT / BACK (38Ch, 390h): a face drawn as points (1B00h)
   or lines (1B01h) rather than filled (1B02h) */
static int
mode_outlines(uint32_t m)
{
    return (m == 0x1b00) || (m == 0x1b01);
}

static int
cel_outlines(const nv10_cel_t *c)
{
    return mode_outlines(CR(0x38c)) || mode_outlines(CR(0x390));
}

#define EDGE_LAST 8 /* triangle()'s <edges>: only the edge, never a fill */

/* A clipped polygon in window coordinates, <n> vertices: filled, or its
   boundary edges (<edge>: the edge from vertex i to the next is one) or
   the vertices they start at, as its face's mode says. The polygon offset
   (enables 330h point, 334h line, 338h fill; FACTOR 384h, UNITS 388h) is
   OpenGL's: factor * m + units * r on every depth, m the larger of the
   polygon's depth slopes in x and y, r one step of the depth buffer. */
static void
window_polygon(nv4_t *nv4, int chid, nv10_cel_t *c, nv4_d3d_vtx_t *w, const uint8_t *edge, int n, int fill)
{
    int   outlines = cel_outlines(c);
    int   offsets  = CR(0x330) || CR(0x334) || CR(0x338);
    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
    int   mode = 0x1b02;

    if (outlines || offsets) {
        /* the plane's normal, the triangles' summed; nz is twice the
           area, positive when clockwise on screen (y grows down) */
        for (int i = 1; i + 1 < n; i++) {
            float x1 = w[i].sx - w[0].sx, y1 = w[i].sy - w[0].sy, z1 = w[i].sz - w[0].sz;
            float x2 = w[i + 1].sx - w[0].sx, y2 = w[i + 1].sy - w[0].sy, z2 = w[i + 1].sz - w[0].sz;

            nx += y1 * z2 - z1 * y2;
            ny += z1 * x2 - x1 * z2;
            nz += x1 * y2 - x2 * y1;
        }
        if (outlines) {
            int front = (CR(0x3a0) != 0x901) ? (nz > 0.0f) : (nz < 0.0f);

            mode = CR(front ? 0x38c : 0x390);
        }
        if (CR((mode == 0x1b00) ? 0x330 : ((mode == 0x1b01) ? 0x334 : 0x338)) && (nz != 0.0f)) {
            int   z16 = ((CR(0x208) & 0xf) >= 1) && ((CR(0x208) & 0xf) <= 3);
            float mx = fabsf(nx / nz), my = fabsf(ny / nz);
            float off = CF(0x384) * ((mx > my) ? mx : my) + CF(0x388) / (z16 ? 65535.0f : 16777215.0f);

            for (int i = 0; i < n; i++)
                w[i].sz += off;
        }
    }
    if (mode_outlines(mode)) {
        int cull = cel_cull(c);

        if (((cull == 2) && (nz > 0.0f)) || ((cull == 3) && (nz < 0.0f)))
            return;
        /* flat: the colours the filled polygon would have */
        if (CR(0x37c) == 0x1d00)
            for (int i = 1; i < n; i++) {
                w[i].color    = w[0].color;
                w[i].specular = (w[i].specular & 0xff000000) | (w[0].specular & 0xffffff);
            }
        for (int i = 0; i < n; i++)
            if (edge[i])
                window_point_line(nv4, chid, c, &w[i], (mode == 0x1b01) ? &w[(i + 1) % n] : NULL);
        return;
    }
    for (int i = 1; fill && (i + 1 < n); i++)
        nv4_3d_cel_triangle(nv4, chid, c, &w[0], &w[i], &w[i + 1]);
}

/* A triangle of a primitive; <edges>: which of its edges a-b, b-d and
   d-a (bits 0-2) are the primitive's own, not a quad's or a polygon's
   inner ones */
static void
triangle(nv4_t *nv4, int chid, nv10_cel_t *c, const nv10_cvtx_t *a, const nv10_cvtx_t *b, const nv10_cvtx_t *d,
         const nv10_cvtx_t *pv, int edges)
{
    nv10_cvtx_t   buf[2][16];
    nv10_cvtx_t   fa, fb, fd;
    int           n = 3, cur = 0;
    nv4_d3d_vtx_t w[16];
    uint8_t       edge[16];

    if (CR(0x308) && (CR(0x39c) == 0x408)) /* FRONT_AND_BACK culled */
        return;

    if (pv && flat_from(c)) {
        fa = *a;
        fb = *b;
        fd = *d;
        flat_colours(&fa, pv);
        flat_colours(&fb, pv);
        flat_colours(&fd, pv);
        a = &fa;
        b = &fb;
        d = &fd;
    }

    if (a->pass || b->pass || d->pass) {
        if (pass_inside(a) && pass_inside(b) && pass_inside(d)) {
            to_window(c, a, &w[0]);
            to_window(c, b, &w[1]);
            to_window(c, d, &w[2]);
            for (int i = 0; i < 3; i++)
                edge[i] = (edges >> i) & 1;
            window_polygon(nv4, chid, c, w, edge, 3, !(edges & EDGE_LAST));
            return;
        }
        /* the chip clips passed-through vertices too, in the space their
           1/w gives them: behind the eye (1/w <= 0), z outside 0-1 */
        pass_homogeneous(a, &buf[0][0]);
        pass_homogeneous(b, &buf[0][1]);
        pass_homogeneous(d, &buf[0][2]);
    } else {
        buf[0][0] = *a;
        buf[0][1] = *b;
        buf[0][2] = *d;
    }
    for (int i = 0; i < 3; i++)
        buf[0][i].edge = (edges >> i) & 1;
    for (int p = 0; p < NCLIP; p++) {
        int out = 0, m = 0;

        for (int i = 0; i < n; i++)
            out |= vtx_dist(c, &buf[cur][i], p) < 0.0f;
        if (!out)
            continue;
        for (int i = 0; i < n; i++) {
            const nv10_cvtx_t *v0 = &buf[cur][i];
            const nv10_cvtx_t *v1 = &buf[cur][(i + 1) % n];
            float              d0 = vtx_dist(c, v0, p);
            float              d1 = vtx_dist(c, v1, p);

            if ((d0 >= 0.0f) && (m < 16))
                buf[cur ^ 1][m++] = *v0;
            if (((d0 >= 0.0f) != (d1 >= 0.0f)) && (m < 16)) {
                /* the edge along the clip plane is a boundary; coming
                   back in, the rest of the edge is as it was */
                lerp_v(v0, v1, d0 / (d0 - d1), &buf[cur ^ 1][m]);
                if (d0 < 0.0f)
                    buf[cur ^ 1][m].edge = v0->edge;
                m++;
            }
        }
        cur ^= 1;
        n = m;
        if (n < 3)
            return;
    }
    for (int i = 0; i < n; i++) {
        to_window(c, &buf[cur][i], &w[i]);
        edge[i] = (uint8_t) buf[cur][i].edge;
    }
    window_polygon(nv4, chid, c, w, edge, n, !(edges & EDGE_LAST));
}

/* a point or line end behind the eye is dropped (no clipping) */
static int
cel_visible(const nv10_cel_t *c, const nv10_cvtx_t *v)
{
    return v->pass || ((v->c[3] > 1e-6f) && (plane_dist(c, v, 1) >= 0.0f));
}

static void
point_line(nv4_t *nv4, int chid, nv10_cel_t *c, const nv10_cvtx_t *a, const nv10_cvtx_t *b, const nv10_cvtx_t *pv)
{
    nv4_d3d_vtx_t wa, wb;
    nv10_cvtx_t   fa, fb;

    if (pv && b && flat_from(c)) {
        fa = *a;
        fb = *b;
        flat_colours(&fa, pv);
        flat_colours(&fb, pv);
        a = &fa;
        b = &fb;
    }

    if (!cel_visible(c, a) || (b && !cel_visible(c, b)))
        return;
    to_window(c, a, &wa);
    if (b)
        to_window(c, b, &wb);
    window_point_line(nv4, chid, c, &wa, b ? &wb : NULL);
}

/* ------------------------------------------------------------------ */
/* Primitive assembly.                                                 */
/* ------------------------------------------------------------------ */
/* a triangle's edges from the edge flags (separate triangles, quads and
   polygons have them; strips and fans draw every edge) */
#define EDGES(ab, bd, da) (((ab) ? 1 : 0) | ((bd) ? 2 : 0) | ((da) ? 4 : 0))

/* Primitive assembly of one vertex out of the engine */
static void
assemble(nv4_t *nv4, int chid, nv10_cel_t *c, const nv10_cvtx_t *vin)
{
    nv10_cvtx_t v = *vin;
    int         n = c->nv;

    c->hist[n & 3] = v;
    if (!n)
        c->first = v;
    c->nv++;
    switch (c->prim) {
        case PRIM_TRIANGLES:
            if ((n % 3) == 2)
                triangle(nv4, chid, c, &c->hist[(n - 2) & 3], &c->hist[(n - 1) & 3], &v, &v,
                         EDGES(c->hist[(n - 2) & 3].edge, c->hist[(n - 1) & 3].edge, v.edge));
            break;
        case PRIM_TRIANGLE_STRIP:
            if (n >= 2) {
                if (n & 1)
                    triangle(nv4, chid, c, &c->hist[(n - 1) & 3], &c->hist[(n - 2) & 3], &v, &v, 7);
                else
                    triangle(nv4, chid, c, &c->hist[(n - 2) & 3], &c->hist[(n - 1) & 3], &v, &v, 7);
            }
            break;
        case PRIM_TRIANGLE_FAN:
            if (n >= 2)
                triangle(nv4, chid, c, &c->first, &c->hist[(n - 1) & 3], &v, &v, 7);
            break;
        case PRIM_POLYGON:
            /* (its last edge: begin_end) */
            if (n >= 2)
                triangle(nv4, chid, c, &c->first, &c->hist[(n - 1) & 3], &v, &c->first,
                         EDGES((n == 2) && c->first.edge, c->hist[(n - 1) & 3].edge, 0));
            break;
        case PRIM_QUADS:
            if ((n & 3) == 3) {
                triangle(nv4, chid, c, &c->hist[(n - 3) & 3], &c->hist[(n - 2) & 3], &c->hist[(n - 1) & 3], &v,
                         EDGES(c->hist[(n - 3) & 3].edge, c->hist[(n - 2) & 3].edge, 0));
                triangle(nv4, chid, c, &c->hist[(n - 3) & 3], &c->hist[(n - 1) & 3], &v, &v,
                         EDGES(0, c->hist[(n - 1) & 3].edge, v.edge));
            }
            break;
        case PRIM_QUAD_STRIP:
            if ((n >= 3) && (n & 1)) {
                triangle(nv4, chid, c, &c->hist[(n - 3) & 3], &c->hist[(n - 2) & 3], &v, &v, 3);
                triangle(nv4, chid, c, &c->hist[(n - 3) & 3], &v, &c->hist[(n - 1) & 3], &v, 6);
            }
            break;
        case PRIM_POINTS:
            point_line(nv4, chid, c, &v, NULL, NULL);
            break;
        case PRIM_LINES:
            if (n & 1)
                point_line(nv4, chid, c, &c->hist[(n - 1) & 3], &v, &v);
            break;
        case PRIM_LINE_STRIP:
        case PRIM_LINE_LOOP:
            if (n >= 1)
                point_line(nv4, chid, c, &c->hist[(n - 1) & 3], &v, &v);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Beige: the T&L queue.                                               */
/* ------------------------------------------------------------------ */
/* The exact engine's arithmetic (nv10_xf_compute) is a pure function of
   the channel's built engine state and a vertex's attributes, and is
   most of what a lit, transformed vertex costs. Vertex methods gather
   their attributes here, on the emulation thread (the vertex buffers are
   guest memory), and queue them; every TLQ_CHUNK queued vertices go to
   worker threads while the emulation runs on. Before anything that
   could see the result -- any other method (state, begin/end, another
   class or channel: nv4_pgraph_method asks nv10_tl_keeps) and any 3D
   flush -- nv10_tl_drain waits for the workers and runs the rest of each
   vertex (exact_out, clipping, setup) in submission order, as it ran
   before: the bytes drawn are the same. The engine's vertex cache stays
   on the emulation thread: a hit or a vertex already queued is not
   computed again. NV10_TL_THREADS sets the workers (0: none, every
   vertex at once as before); default 3. */
#define TLQ_MAX    8192
#define TLQ_CHUNK  128
#define TLQ_CHUNKS (TLQ_MAX / TLQ_CHUNK + 2)

enum { TLR_COMPUTE, TLR_CACHED, TLR_DUP, TLR_PROCESS };

typedef struct {
    nv10_attr_t   a;
    nv10_xf_out_t xo;
    int           kind; /* TLR_* */
    int           dup;  /* TLR_DUP: the earlier record with the same attributes */
    int           edge; /* its edge flag */
} nv10_tlr_t;

typedef struct nv10_tlq_s {
    nv4_t      *nv4;
    nv10_cel_t *c;
    int         chid;
    nv10_tlr_t *rec;
    int         n;      /* records queued */
    int         sent;   /* records handed to the workers in chunks */
    int         draining;
    /* chunks: [first, last) record ranges; published, claimed and done
       count up for ever, a chunk being slot (k % TLQ_CHUNKS) */
    int         cfirst[TLQ_CHUNKS], clast[TLQ_CHUNKS];
    atomic_int  published, claimed, done;
    atomic_int  stop;
    atomic_int  alive; /* workers not yet out (thread_wait cannot tell on Windows) */
    int         nworkers;
    thread_t   *workers[8];
    event_t    *wake;
    uint64_t    st_vertices, st_computed, st_drains;
} nv10_tlq_t;

static void
tlq_run_chunk(nv10_tlq_t *q, int k)
{
    const nv10_xf_t *x = &q->c->xf;

    for (int i = q->cfirst[k % TLQ_CHUNKS]; i < q->clast[k % TLQ_CHUNKS]; i++)
        if (q->rec[i].kind == TLR_COMPUTE)
            nv10_xf_compute(x, &q->rec[i].a, &q->rec[i].xo);
}

/* claim the next published chunk, or -1 */
static int
tlq_claim(nv10_tlq_t *q)
{
    int k = atomic_load(&q->claimed);

    while (k < atomic_load(&q->published)) {
        if (atomic_compare_exchange_weak(&q->claimed, &k, k + 1))
            return k;
    }
    return -1;
}

static void
tlq_worker(void *priv)
{
    nv10_tlq_t *q = (nv10_tlq_t *) priv;

    while (!atomic_load(&q->stop)) {
        int k = tlq_claim(q);

        if (k < 0) {
            thread_wait_event(q->wake, 1);
            continue;
        }
        tlq_run_chunk(q, k);
        atomic_fetch_add(&q->done, 1);
    }
    atomic_fetch_sub(&q->alive, 1);
}

static void
tlq_publish(nv10_tlq_t *q)
{
    int k = atomic_load(&q->published);

    if (q->sent >= q->n)
        return;
    q->cfirst[k % TLQ_CHUNKS] = q->sent;
    q->clast[k % TLQ_CHUNKS]  = q->n;
    q->sent                   = q->n;
    atomic_store(&q->published, k + 1);
    for (int i = 0; i < q->nworkers; i++)
        thread_set_event(q->wake);
}

static nv10_tlq_t *
tlq_get(nv4_t *nv4)
{
    nv10_tlq_t *q = nv4->tlq;
    const char *e;
    int         n = 3;

    if (q)
        return q;
    if ((e = getenv("NV10_TL_THREADS")) && *e)
        n = atoi(e);
    if (n <= 0)
        return NULL;
    if (n > 8)
        n = 8;
    q = calloc(1, sizeof(nv10_tlq_t));
    q->rec = calloc(TLQ_MAX, sizeof(nv10_tlr_t));
    if (!q->rec) {
        free(q);
        return NULL;
    }
    q->nv4      = nv4;
    q->chid     = -1;
    q->wake     = thread_create_event();
    q->nworkers = n;
    atomic_store(&q->alive, n);
    for (int i = 0; i < n; i++)
        q->workers[i] = thread_create_named(tlq_worker, q, "NV10 T&L");
    nv4->tlq = q;
    pclog("NV10: T&L on %d worker thread(s)\n", n);
    return q;
}

/* Every queued vertex through the rest of the pipeline, in order */
void
nv10_tl_drain(nv4_t *nv4)
{
    nv10_tlq_t *q = nv4->tlq;
    nv10_cel_t *c;
    int         k;

    if (!q || !q->n || q->draining)
        return;
    q->draining = 1;
    c           = q->c;
    tlq_publish(q);
    /* help the workers, then wait for the chunks they hold */
    while ((k = tlq_claim(q)) >= 0) {
        tlq_run_chunk(q, k);
        atomic_fetch_add(&q->done, 1);
    }
    while (atomic_load(&q->done) < atomic_load(&q->published))
        ;
    q->st_drains++;
    /* the cache gets each computed result (the entry still pointing at
       its record) before assembly, which may run no T&L of its own */
    for (int i = 0; i < q->n; i++) {
        nv10_tlr_t *r = &q->rec[i];

        if (r->kind == TLR_COMPUTE) {
            nv10_xf_vc_t *e = nv10_xf_vc_slot(&c->xf, &r->a);

            if (e->pend == (uint32_t) (i + 1)) {
                e->o    = r->xo;
                e->pend = 0;
            }
        }
    }
    for (int i = 0; i < q->n; i++) {
        nv10_tlr_t *r = &q->rec[i];
        nv10_cvtx_t v;

        switch (r->kind) {
            case TLR_PROCESS:
                process(c, &r->a, &v);
                break;
            case TLR_DUP:
                exact_out(c, &r->a, &q->rec[r->dup].xo, &v);
                break;
            default:
                exact_out(c, &r->a, &r->xo, &v);
                break;
        }
        v.edge = r->edge;
        assemble(nv4, q->chid, c, &v);
    }
    q->n        = 0;
    q->sent     = 0;
    q->chid     = -1;
    q->c        = NULL;
    q->draining = 0;
}

/* nv4_pgraph_method: may this method go on while vertices are queued
   (a vertex method of the channel they came from)? */
int
nv10_tl_keeps(nv4_t *nv4, int cls, int chid, uint32_t mthd)
{
    const nv10_tlq_t *q = nv4->tlq;

    if (!q || !q->n)
        return 1;
    if ((cls != 0x56) || (chid != q->chid))
        return 0;
    if ((mthd == 0xdfc) || (mthd == 0x10fc) || (mthd == 0x13fc) || (mthd == 0x17fc))
        return 0; /* begin/end */
    return ((mthd >= 0xc00) && (mthd < 0xd00)) || ((mthd >= 0xe00) && (mthd < 0x2000));
}

static void
tlq_enqueue(nv10_tlq_t *q, int chid, nv10_cel_t *c, const nv10_attr_t *a)
{
    nv10_tlr_t *r;

    if (q->n && ((q->c != c) || (q->chid != chid)))
        nv10_tl_drain(q->nv4);
    if (q->n >= TLQ_MAX)
        nv10_tl_drain(q->nv4);
    q->c    = c;
    q->chid = chid;
    r       = &q->rec[q->n];
    r->a    = *a;
    r->edge = c->edge;
    q->st_vertices++;
    if ((CR(0x3e8) & 1) || !nv10_exact_tl())
        r->kind = TLR_PROCESS;
    else {
        nv10_xf_vc_t *e;

        if (!c->xf.built)
            nv10_xf_build(c);
        e = nv10_xf_vc_slot(&c->xf, a);
        if ((e->gen == c->xf.vc_gen) && !memcmp(&e->a, a, sizeof(*a))) {
            if (e->pend) {
                r->kind = TLR_DUP;
                r->dup  = (int) e->pend - 1;
            } else {
                r->kind = TLR_CACHED;
                r->xo   = e->o;
            }
        } else {
            r->kind = TLR_COMPUTE;
            e->a    = *a;
            e->gen  = c->xf.vc_gen;
            e->pend = (uint32_t) (q->n + 1);
            q->st_computed++;
        }
    }
    q->n++;
    if (q->n - q->sent >= TLQ_CHUNK)
        tlq_publish(q);
}

static void
emit_vertex(nv4_t *nv4, int chid, nv10_cel_t *c, const nv10_attr_t *attr)
{
    nv10_tlq_t *q = tlq_get(nv4);
    nv10_cvtx_t v;

    if (q) {
        tlq_enqueue(q, chid, c, attr);
        return;
    }
    process(c, attr, &v);
    v.edge = c->edge;
    assemble(nv4, chid, c, &v);
}

/* A reset: what is queued is dropped (the channels' state goes too) once
   the workers are done with it */
static void
tlq_discard(nv4_t *nv4)
{
    nv10_tlq_t *q = nv4->tlq;

    if (!q)
        return;
    while (atomic_load(&q->done) < atomic_load(&q->published))
        ;
    q->n    = 0;
    q->sent = 0;
    q->chid = -1;
    q->c    = NULL;
}

void
nv10_tl_close(nv4_t *nv4)
{
    nv10_tlq_t *q = nv4->tlq;

    if (!q)
        return;
    nv10_tl_drain(nv4);
    atomic_store(&q->stop, 1);
    for (int i = 0; i < q->nworkers; i++)
        thread_set_event(q->wake);
    while (atomic_load(&q->alive) > 0)
        thread_set_event(q->wake);
    pclog("NV10: T&L queue: %llu vertices, %llu computed, %llu drains\n", (unsigned long long) q->st_vertices,
          (unsigned long long) q->st_computed, (unsigned long long) q->st_drains);
    thread_destroy_event(q->wake);
    free(q->rec);
    free(q);
    nv4->tlq = NULL;
}

/* Inline array words: a vertex once every enabled attribute has its */
static void
inline_word(nv4_t *nv4, int chid, nv10_cel_t *c, uint32_t data)
{
    int total = c->inline_total;

    /* Beige: summed again only after a vertex format changed */
    if (!total) {
        for (int a = 0; a < 8; a++)
            total += attr_words(CR(0xd04 + a * 8));
        c->inline_total = total;
    }
    if (!total || (total > 32))
        return;
    c->w[c->nw++] = data;
    if (c->nw < total)
        return;
    {
        const uint32_t *words[8];
        nv10_attr_t     at;
        int             o = 0;

        /* highest attribute first: the position comes last and sends
           the vertex (NVIDIA's 21.83 sends u, v, specular, diffuse, then
           x, y, z, 1/w) */
        for (int a = 7; a >= 0; a--) {
            int n = attr_words(CR(0xd04 + a * 8));

            words[a] = n ? &c->w[o] : NULL;
            o += n;
        }
        gather(c, words, &at);
        emit_vertex(nv4, chid, c, &at);
    }
    c->nw = 0;
}

/* Vertex <idx> of the vertex buffers: each attribute at its offset +
   idx * stride, through DMA_VTXBUF (18Ch; offset bit 31 picks 190h).
   The offsets count from the start of the DMA object's first page: the
   fetch does not add the object's adjust (nv4_dma_read_page). */
static void
buffer_vertex(nv4_t *nv4, int chid, nv10_cel_t *c, uint32_t idx)
{
    uint32_t        buf[8][4];
    const uint32_t *words[8];
    nv10_attr_t     at;

    for (int a = 0; a < 8; a++) {
        uint32_t fmt = CR(0xd04 + a * 8);
        uint32_t off = CR(0xd00 + a * 8);
        int      n   = attr_words(fmt);
        uint32_t dma = ((off & 0x80000000) ? CR(0x190) : CR(0x18c)) & 0xffff;

        words[a] = NULL;
        if (!n || (n > 4) || !dma)
            continue;
        memset(buf[a], 0, sizeof(buf[a]));
        if (nv4_dma_read_page(nv4, dma, (off & 0x0ffffffc) + idx * ((fmt >> 8) & 0xff), (uint8_t *) buf[a], n * 4) != NV4_DMA_OK)
            continue;
        words[a] = buf[a];
    }
    /* for "dev pick" */
    nv10_dbg_idx[0] = nv10_dbg_idx[1];
    nv10_dbg_idx[1] = nv10_dbg_idx[2];
    nv10_dbg_idx[2] = idx;
    nv10_dbg_off    = CR(0xd00);
    if (nv10_cel_dbg_tris > 0)
        pclog("nv10 cel: vtx %u pos @%08x fmt %08x dma %04x: %08x %08x %08x %08x  col @%08x %08x  tex0 @%08x %08x %08x\n", idx,
              CR(0xd00), CR(0xd04), CR(0x18c) & 0xffff, buf[0][0], buf[0][1], buf[0][2], buf[0][3], CR(0xd08), buf[1][0],
              CR(0xd18), buf[3][0], buf[3][1]);
    gather(c, words, &at);
    emit_vertex(nv4, chid, c, &at);
}

/* Two texture coordinates packed as signed 16-bit integers */
static void
tex_2i(float *t, uint32_t data)
{
    t[0] = (float) (int16_t) data;
    t[1] = (float) (int16_t) (data >> 16);
}

/* Immediate mode: the attribute methods set the current values; the
   position's last component sends the vertex */
static void
immediate(nv4_t *nv4, int chid, nv10_cel_t *c, uint32_t mthd, uint32_t data)
{
    nv10_attr_t *a = &c->cur;
    float        f = f32(data);

    switch (mthd) {
        case 0xc00:
        case 0xc18:
            a->pos[0] = f;
            break;
        case 0xc04:
        case 0xc1c:
            a->pos[1] = f;
            break;
        case 0xc08:
            a->pos[2] = f;
            a->pos[3] = 1.0f;
            emit_vertex(nv4, chid, c, a);
            break;
        case 0xc20:
            a->pos[2] = f;
            break;
        case 0xc24:
            a->pos[3] = f;
            emit_vertex(nv4, chid, c, a);
            break;
        case 0xc30:
        case 0xc34:
        case 0xc38:
            a->nrm[(mthd - 0xc30) >> 2] = f;
            break;
        case 0xc40: /* NRM_3I: 16-bit normalized x, y; z */
            a->nrm[0] = (float) (int16_t) data / 32767.0f;
            a->nrm[1] = (float) (int16_t) (data >> 16) / 32767.0f;
            break;
        case 0xc44:
            a->nrm[2] = (float) (int16_t) data / 32767.0f;
            break;
        case 0xc50:
        case 0xc54:
        case 0xc58:
        case 0xc5c:
            a->col0[(mthd - 0xc50) >> 2] = f;
            break;
        case 0xc60:
        case 0xc64:
        case 0xc68:
            a->col0[(mthd - 0xc60) >> 2] = f;
            break;
        case 0xc6c: /* COL_4I, A8B8G8R8 */
            a->col0[0] = (data & 0xff) / 255.0f;
            a->col0[1] = ((data >> 8) & 0xff) / 255.0f;
            a->col0[2] = ((data >> 16) & 0xff) / 255.0f;
            a->col0[3] = (data >> 24) / 255.0f;
            break;
        case 0xc80:
        case 0xc84:
        case 0xc88:
            a->col1[(mthd - 0xc80) >> 2] = f;
            break;
        case 0xc8c: /* COL2_3I */
            a->col1[0] = (data & 0xff) / 255.0f;
            a->col1[1] = ((data >> 8) & 0xff) / 255.0f;
            a->col1[2] = ((data >> 16) & 0xff) / 255.0f;
            break;
        case 0xc90:
        case 0xc94:
            a->tex[0][(mthd - 0xc90) >> 2] = f;
            a->tex[0][2] = 0.0f;
            a->tex[0][3] = 1.0f;
            break;
        case 0xca0:
        case 0xca4:
        case 0xca8:
        case 0xcac:
            a->tex[0][(mthd - 0xca0) >> 2] = f;
            break;
        case 0xcb8:
        case 0xcbc:
            a->tex[1][(mthd - 0xcb8) >> 2] = f;
            a->tex[1][2] = 0.0f;
            a->tex[1][3] = 1.0f;
            break;
        case 0xcc8:
        case 0xccc:
        case 0xcd0:
        case 0xcd4:
            a->tex[1][(mthd - 0xcc8) >> 2] = f;
            break;
        /* TX0/TX1_2I, 4I: 16-bit integers, not normalized (ForceWare
           53.04 to 66.94 draw a zoomed glDrawPixels with TX0_2I, in
           texels of a RECT texture) */
        case 0xc98:
        case 0xcc0:
            tex_2i(a->tex[mthd == 0xcc0], data);
            a->tex[mthd == 0xcc0][2] = 0.0f;
            a->tex[mthd == 0xcc0][3] = 1.0f;
            break;
        case 0xcb0:
        case 0xcb4:
            tex_2i(&a->tex[0][(mthd - 0xcb0) >> 1], data);
            break;
        case 0xcd8:
        case 0xcdc:
            tex_2i(&a->tex[1][(mthd - 0xcd8) >> 1], data);
            break;
        case 0xce0:
            a->fog = f;
            break;
        case 0xce4:
            a->wgt = f;
            break;
        case 0xcec: /* EDGEFLAG */
            c->edge = data & 1;
            break;
        default:
            break;
    }
}

static void
begin_end(nv4_t *nv4, int chid, nv10_cel_t *c, uint32_t data)
{
    /* the end of a line loop: its closing segment */
    if ((c->prim == PRIM_LINE_LOOP) && (c->nv >= 2))
        point_line(nv4, chid, c, &c->hist[(c->nv - 1) & 3], &c->first, &c->first);
    /* the end of a polygon drawn as lines or points: its last edge */
    if ((c->prim == PRIM_POLYGON) && (c->nv >= 3) && cel_outlines(c))
        triangle(nv4, chid, c, &c->first, &c->hist[(c->nv - 2) & 3], &c->hist[(c->nv - 1) & 3], &c->first,
                 EDGES(0, 0, c->hist[(c->nv - 1) & 3].edge) | EDGE_LAST);
    c->prim = (data <= PRIM_POLYGON) ? (int) data : PRIM_NONE;
    c->nv   = 0;
    c->nw   = 0;
}

int
nv10_celsius_method(nv4_t *nv4, int chid, uint32_t mthd, uint32_t data)
{
    nv10_cel_t *c;

    if (!nv4->cel)
        return NV4_GR_OK;
    c = &nv4->cel[chid];
    if (mthd < 0x2000)
        c->r[mthd >> 2] = data;
    /* a clip window's write reaches the windows after it as well
       (envytools' hardware tests) */
    if ((mthd >= 0x2c0) && (mthd < 0x300))
        for (uint32_t m = mthd + 4; m & 0x1c; m += 4)
            c->r[m >> 2] = data;

    /* the state a draw state is made from: methods from 180h up to the
       vertex methods, and the vertex formats */
    if (((mthd >= 0x180) && (mthd < 0xc00)) || ((mthd >= 0xd00) && (mthd < 0xd40))) {
        c->state    = -1;
        c->xf.built = 0;
        if (mthd >= 0xd00)
            c->inline_total = 0;
    }

    /* the four begin/end words in front of the data windows */
    if ((mthd == 0xdfc) || (mthd == 0x10fc) || (mthd == 0x13fc) || (mthd == 0x17fc)) {
        begin_end(nv4, chid, c, data);
        return NV4_GR_OK;
    }
    if ((mthd >= 0x1800) && (mthd < 0x2000)) {
        inline_word(nv4, chid, c, data);
        return NV4_GR_OK;
    }
    if ((mthd >= 0x1400) && (mthd < 0x17fc)) {
        /* VTXBUF_BATCH: first vertex 23:0, count - 1 in 31:24 */
        uint32_t first = data & 0xffffff;
        uint32_t n     = (data >> 24) + 1;

        for (uint32_t i = 0; i < n; i++)
            buffer_vertex(nv4, chid, c, first + i);
        return NV4_GR_OK;
    }
    if ((mthd >= 0xe00) && (mthd < 0x10fc)) {
        buffer_vertex(nv4, chid, c, data & 0xffff);
        buffer_vertex(nv4, chid, c, data >> 16);
        return NV4_GR_OK;
    }
    if ((mthd >= 0x1100) && (mthd < 0x13fc)) {
        buffer_vertex(nv4, chid, c, data);
        return NV4_GR_OK;
    }
    if ((mthd >= 0xc00) && (mthd < 0xd00))
        immediate(nv4, chid, c, mthd, data);
    return NV4_GR_OK;
}

void
nv10_celsius_reset(nv4_t *nv4)
{
    if (!nv4->cel)
        return;
    tlq_discard(nv4);
    for (int i = 0; i < NV4_CHANNELS; i++) {
        nv10_cel_t *c = &nv4->cel[i];

        memset(c, 0, sizeof(*c));
        c->state = -1;
        /* the current attributes at power-on: colour white (nouveau's
           context init loads 1,0,0,1; Direct3D's default is white), normal
           0,0,1, texture coordinates 0,0,0,1 */
        for (int k = 0; k < 4; k++)
            c->cur.col0[k] = 1.0f;
        c->cur.pos[3]    = 1.0f;
        c->edge          = 1;
        c->cur.nrm[2]    = 1.0f;
        c->cur.tex[0][3] = 1.0f;
        c->cur.tex[1][3] = 1.0f;
        /* one combiner stage, every colour channel written, pass-through */
        c->r[0x284 >> 2] = 0x10000000;
        c->r[0x358 >> 2] = 0x01010101;
        c->r[0x3e8 >> 2] = 1;
        /* the engine's power-on constants nouveau's context init loads:
           eye position w 1.0, fog plane (0, 0, 1, 0), every light's
           local range 1e30 */
        c->r[0x724 >> 2] = 0x3f800000;
        c->r[0x694 >> 2] = 0x3f800000;
        for (int l = 0; l < 8; l++)
            c->r[(0x824 + l * 0x80) >> 2] = 0x7149f2ca;
    }
}
