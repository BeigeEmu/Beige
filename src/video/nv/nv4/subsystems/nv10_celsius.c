/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA GeForce 256 (NV10) -- the Celsius 3D class (56h).
 *
 *          The methods are kept as written (envytools' rnndb,
 *          graph/nv10_3d.xml, names them); a primitive's vertices come
 *          from inline arrays (BEGIN_END 17FCh, data from 1800h), vertex
 *          buffers (VTXBUF_BEGIN_END 13FCh: BATCH 1400h, element indices
 *          E00h/1100h) or immediate-mode attributes (BEGIN_END DFCh, the
 *          VERTEX_* methods from C00h). Each vertex has eight attributes
 *          -- 0 position, 1 colour, 2 secondary colour, 3/4 texture
 *          coordinates, 5 normal, 6 weight, 7 fog -- laid out by
 *          VTXBUF_FMT (D04h + 8 * attribute: type 3:0, fields 7:4,
 *          stride 15:8, homogeneous 24) at VTXBUF_OFFSET (D00h + 8 *
 *          attribute), inline arrays a dword each from the highest
 *          attribute down, the position last.
 *
 *          So far the vertices are taken as transformed: a position of
 *          four fields is window x, y, z and 1/w (Direct3D's TL vertex,
 *          what NVIDIA's Win9x driver sends for pre-transformed
 *          vertices). Triangles go to the TNT's batch with a draw state
 *          made from these methods (nv4_pgraph_3d.c, nv10_cel_make_state)
 *          and are shaded through the register combiners. The transform
 *          and lighting engine, lines, points and the RECT/DXT texture
 *          formats are not done yet.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <math.h>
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
    int      e = (h >> 10) & 0x1f;
    int      m = h & 0x3ff;
    float    v;

    if (!e)
        v = ldexpf((float) m, -24);
    else if (e == 31)
        v = 65504.0f;
    else
        v = ldexpf((float) (m | 0x400), e - 25);
    return (h & 0x8000) ? -v : v;
}

/* An attribute's components as floats (colours 0-1); a packed colour
   (type 0) also comes back as its A8R8G8B8 word in *packed */
static int
attr_decode(uint32_t fmt, const uint32_t *w, float out[4], uint32_t *packed)
{
    int type   = fmt & 0xf;
    int fields = (fmt >> 4) & 0xf;

    out[0] = out[1] = out[2] = 0.0f;
    out[3] = 1.0f;
    if (fields > 4)
        fields = 4;
    switch (type) {
        case 0:
            *packed = w[0];
            out[0]  = ((w[0] >> 16) & 0xff) / 255.0f;
            out[1]  = ((w[0] >> 8) & 0xff) / 255.0f;
            out[2]  = (w[0] & 0xff) / 255.0f;
            out[3]  = (w[0] >> 24) / 255.0f;
            return 1;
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
    return 0;
}

static uint32_t
pack_color(const float c[4])
{
    return ((uint32_t) clampb(c[3]) << 24) | (clampb(c[0]) << 16) | (clampb(c[1]) << 8) | clampb(c[2]);
}

/* One vertex from its attributes' dwords (words[a] for attribute a) */
static void
make_vertex(nv4_t *nv4, nv10_cel_t *c, const uint32_t *const words[8], nv4_d3d_vtx_t *v)
{
    float    f[4];
    uint32_t packed = 0;
    uint32_t pfmt   = CR(0xd04);

    memset(v, 0, sizeof(*v));
    v->color = 0xffffffff;
    if (words[0]) {
        attr_decode(pfmt, words[0], f, &packed);
        v->sx  = f[0];
        v->sy  = f[1];
        v->sz  = f[2];
        v->rhw = (((pfmt >> 4) & 0xf) >= 4) ? f[3] : 1.0f;
        if (!(pfmt & (1u << 24)) || (((pfmt >> 4) & 0xf) < 4))
            nv4_gap(nv4, 0x56, 0xd04, "vertices that need the transform engine");
    }
    if (words[1]) {
        if (attr_decode(CR(0xd0c), words[1], f, &packed))
            v->color = packed;
        else
            v->color = pack_color(f);
    }
    if (words[2]) {
        if (attr_decode(CR(0xd14), words[2], f, &packed))
            v->specular = packed;
        else
            v->specular = pack_color(f) | 0xff000000;
    } else
        v->specular = 0xff000000;
    for (int t = 0; t < 2; t++) {
        if (words[3 + t]) {
            attr_decode(CR(0xd1c + t * 8), words[3 + t], f, &packed);
            v->tu[t] = f[0];
            v->tv[t] = f[1];
            if ((((CR(0xd1c + t * 8) >> 4) & 0xf) >= 4) && (f[3] != 0.0f) && (f[3] != 1.0f)) {
                v->tu[t] /= f[3];
                v->tv[t] /= f[3];
            }
        }
    }
    if (words[7]) {
        /* the fog coordinate as the factor the combiners' fog alpha holds */
        attr_decode(CR(0xd3c), words[7], f, &packed);
        v->specular = (v->specular & 0x00ffffff) | ((uint32_t) clampb(f[0]) << 24);
    }
}

/* A vertex joins the primitive being assembled */
static void
emit_vertex(nv4_t *nv4, int chid, nv10_cel_t *c, const nv4_d3d_vtx_t *v)
{
    int n = c->nv;

    c->hist[n & 3] = *v;
    if (!n)
        c->first = *v;
    c->nv++;
    switch (c->prim) {
        case PRIM_TRIANGLES:
            if ((n % 3) == 2)
                nv4_3d_cel_triangle(nv4, chid, c, &c->hist[(n - 2) & 3], &c->hist[(n - 1) & 3], v);
            break;
        case PRIM_TRIANGLE_STRIP:
            if (n >= 2) {
                if (n & 1)
                    nv4_3d_cel_triangle(nv4, chid, c, &c->hist[(n - 1) & 3], &c->hist[(n - 2) & 3], v);
                else
                    nv4_3d_cel_triangle(nv4, chid, c, &c->hist[(n - 2) & 3], &c->hist[(n - 1) & 3], v);
            }
            break;
        case PRIM_TRIANGLE_FAN:
        case PRIM_POLYGON:
            if (n >= 2)
                nv4_3d_cel_triangle(nv4, chid, c, &c->first, &c->hist[(n - 1) & 3], v);
            break;
        case PRIM_QUADS:
            if ((n & 3) == 3) {
                nv4_3d_cel_triangle(nv4, chid, c, &c->hist[(n - 3) & 3], &c->hist[(n - 2) & 3], &c->hist[(n - 1) & 3]);
                nv4_3d_cel_triangle(nv4, chid, c, &c->hist[(n - 3) & 3], &c->hist[(n - 1) & 3], v);
            }
            break;
        case PRIM_QUAD_STRIP:
            if ((n >= 3) && (n & 1)) {
                nv4_3d_cel_triangle(nv4, chid, c, &c->hist[(n - 3) & 3], &c->hist[(n - 2) & 3], v);
                nv4_3d_cel_triangle(nv4, chid, c, &c->hist[(n - 3) & 3], v, &c->hist[(n - 1) & 3]);
            }
            break;
        case PRIM_NONE:
            break;
        default:
            nv4_gap(nv4, 0x56, 0x17fc, "points and lines");
            break;
    }
}

/* Inline array words: a vertex once every enabled attribute has its */
static void
inline_word(nv4_t *nv4, int chid, nv10_cel_t *c, uint32_t data)
{
    int total = 0;

    for (int a = 0; a < 8; a++)
        total += attr_words(CR(0xd04 + a * 8));
    if (!total || (total > 32))
        return;
    c->w[c->nw++] = data;
    if (c->nw < total)
        return;
    {
        const uint32_t *words[8];
        nv4_d3d_vtx_t   v;
        int             o = 0;

        /* highest attribute first: the position comes last and sends
           the vertex (NVIDIA's 21.83 sends u, v, specular, diffuse, then
           x, y, z, 1/w) */
        for (int a = 7; a >= 0; a--) {
            int n = attr_words(CR(0xd04 + a * 8));

            words[a] = n ? &c->w[o] : NULL;
            o += n;
        }
        make_vertex(nv4, c, words, &v);
        emit_vertex(nv4, chid, c, &v);
    }
    c->nw = 0;
}

/* Vertex <idx> of the vertex buffers: each attribute at its offset +
   idx * stride, through DMA_VTXBUF (18Ch; offset bit 31 picks 190h) */
static void
buffer_vertex(nv4_t *nv4, int chid, nv10_cel_t *c, uint32_t idx)
{
    uint32_t        buf[8][4];
    const uint32_t *words[8];
    nv4_d3d_vtx_t   v;

    for (int a = 0; a < 8; a++) {
        uint32_t fmt = CR(0xd04 + a * 8);
        uint32_t off = CR(0xd00 + a * 8);
        int      n   = attr_words(fmt);
        uint32_t dma = ((off & 0x80000000) ? CR(0x190) : CR(0x18c)) & 0xffff;

        words[a] = NULL;
        if (!n || (n > 4) || !dma)
            continue;
        memset(buf[a], 0, sizeof(buf[a]));
        if (nv4_dma_read(nv4, dma, (off & 0x7fffffff) + idx * ((fmt >> 8) & 0xff), (uint8_t *) buf[a], n * 4) != NV4_DMA_OK)
            continue;
        words[a] = buf[a];
    }
    make_vertex(nv4, c, words, &v);
    emit_vertex(nv4, chid, c, &v);
}

/* Immediate mode: the attribute methods fill the current vertex; the
   position's last component sends it */
static int
immediate(nv4_t *nv4, int chid, nv10_cel_t *c, uint32_t mthd, uint32_t data)
{
    nv4_d3d_vtx_t *v = &c->cur;

    switch (mthd) {
        case 0xc00:
        case 0xc18:
            v->sx = f32(data);
            return 1;
        case 0xc04:
        case 0xc1c:
            v->sy = f32(data);
            return 1;
        case 0xc08:
            v->sz  = f32(data);
            v->rhw = 1.0f;
            emit_vertex(nv4, chid, c, v);
            return 1;
        case 0xc20:
            v->sz = f32(data);
            return 1;
        case 0xc24:
            v->rhw = f32(data);
            emit_vertex(nv4, chid, c, v);
            return 1;
        case 0xc6c: /* COL_4I, A8B8G8R8 */
            v->color = (data & 0xff00ff00) | ((data >> 16) & 0xff) | ((data & 0xff) << 16);
            return 1;
        case 0xc8c: /* COL2_3I */
            v->specular = (v->specular & 0xff000000) | ((data >> 16) & 0xff) | (data & 0xff00) | ((data & 0xff) << 16);
            return 1;
        case 0xc90:
        case 0xca0:
            v->tu[0] = f32(data);
            return 1;
        case 0xc94:
        case 0xca4:
            v->tv[0] = f32(data);
            return 1;
        case 0xcb8:
        case 0xcc8:
            v->tu[1] = f32(data);
            return 1;
        case 0xcbc:
        case 0xccc:
            v->tv[1] = f32(data);
            return 1;
        case 0xce0:
            v->specular = (v->specular & 0x00ffffff) | ((uint32_t) clampb(f32(data)) << 24);
            return 1;
        default:
            return (mthd >= 0xc00) && (mthd < 0xd00);
    }
}

static void
begin_end(nv10_cel_t *c, uint32_t data)
{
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

    /* the state a draw state is made from: methods from 180h up to the
       vertex methods, and the vertex formats */
    if (((mthd >= 0x180) && (mthd < 0xc00)) || ((mthd >= 0xd00) && (mthd < 0xd40)))
        c->state = -1;

    if ((mthd == 0x17fc) || (mthd == 0xdfc) || (mthd == 0x13fc)) {
        begin_end(c, data);
        return NV4_GR_OK;
    }
    if ((mthd >= 0x1800) && (mthd < 0x2000)) {
        inline_word(nv4, chid, c, data);
        return NV4_GR_OK;
    }
    if ((mthd >= 0x1400) && (mthd < 0x17fc)) {
        /* VTXBUF_BATCH: first index 23:0, count - 1 in 31:24 */
        uint32_t first = data & 0xffffff;
        uint32_t n     = (data >> 24) + 1;

        for (uint32_t i = 0; i < n; i++)
            buffer_vertex(nv4, chid, c, first + i);
        return NV4_GR_OK;
    }
    if ((mthd >= 0xe00) && (mthd < 0x1100)) {
        buffer_vertex(nv4, chid, c, data & 0xffff);
        buffer_vertex(nv4, chid, c, data >> 16);
        return NV4_GR_OK;
    }
    if ((mthd >= 0x1100) && (mthd < 0x13fc)) {
        buffer_vertex(nv4, chid, c, data);
        return NV4_GR_OK;
    }
    if (immediate(nv4, chid, c, mthd, data))
        return NV4_GR_OK;
    return NV4_GR_OK;
}

void
nv10_celsius_reset(nv4_t *nv4)
{
    if (!nv4->cel)
        return;
    for (int i = 0; i < NV4_CHANNELS; i++) {
        memset(&nv4->cel[i], 0, sizeof(nv4->cel[i]));
        nv4->cel[i].state         = -1;
        nv4->cel[i].cur.color     = 0xffffffff;
        nv4->cel[i].cur.specular  = 0xff000000;
        nv4->cel[i].cur.rhw       = 1.0f;
        /* every combiner stage, every colour channel written */
        nv4->cel[i].r[0x284 >> 2] = 0x10000000;
        nv4->cel[i].r[0x358 >> 2] = 0x01010101;
    }
}
