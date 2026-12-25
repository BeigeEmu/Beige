/*
 * Beige    The Intel 810/815 graphics controller's 3D rendering engine
 *          (client 3 instructions, 815 PRM chapter 13): the state
 *          instructions, GFXPRIMITIVE (triangles, strips, fans, polygons,
 *          lines and axis-aligned rectangles), the mapping engine (two
 *          texels, mip-maps, nearest/bilinear/trilinear filtering, colour
 *          and chroma keys), the three colour and alpha blend stages,
 *          specular and fog, the alpha test, the 16-bit Z buffer and the
 *          source/destination blend. Two state variable sets
 *          (GFXCMDPARSER_CONTEXT_SEL) as the PRM lists them.
 *
 *          GFXBLOCK (MPEG-2 motion compensation) writes 8-bit planes from
 *          the reference maps 0 (forward) and 1 (backward).
 *
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <beige/beige.h>
#include <beige/thread.h>
#include <beige/plat_unused.h>
#include <beige/vid_i81x.h>

#define I3D_MAX_VTX 0x4000
#define I3D_STATES  64
#define I3D_TRIS    16384
#define I3D_SPANS   262144
#define I3D_RANGES  64
#define I3D_WORKERS 8

typedef struct i3d_vtx_t {
    float    x, y, z, zbias, rhw;
    int      ef;      /* X's bits 2:0, the triangle's edge flags (V2-V0, V1-V2, V0-V1) */
    uint32_t diffuse; /* ARGB */
    uint32_t spec;    /* fog 31:24, specular RGB */
    float    tc[2][2];
} i3d_vtx_t;

/* One state variable set. */
typedef struct i3d_state_t {
    /* GFXRENDERSTATE_VERTEX_FORMAT */
    int vf_tc, vf_spec, vf_diff, vf_zoff, vf_pos;

    /* MAP_TEXELS, MAP_COORD_SETS */
    int tex_en[2], tex_cs[2], tex_map[2];
    int cs_norm[2], cs_u[2], cs_v[2];

    /* MAP_INFO, MAP_FILTER, MAP_LOD_LIMITS, MAP_LOD_CONTROL */
    uint32_t mi1[2], mi2[2], mi3[2];
    int      mip[2], mag[2], min[2];
    int      lod_max[2]; /* 4.4 */
    int      lod_min[2];
    int      lod_bias[2]; /* S2.4 */
    uint16_t pal[256];

    /* MAP_COLOR_BLEND_STAGES, MAP_ALPHA_BLEND_STAGES, COLOR_FACTOR */
    int      c_acc[3], c_a1[3], c_a1r[3], c_a1i[3], c_a2[3], c_a2r[3], c_a2i[3], c_op[3];
    int      a_a1[3], a_a1i[3], a_a2[3], a_a2i[3], a_op[3];
    uint32_t factor;

    /* COLOR_CHROMA_KEY */
    int      key_new, kill, cidx;
    uint32_t chroma_lo, chroma_hi;

    /* SRC_DST_BLEND_MONO */
    int spec_rgb, mono, src_blend, dst_blend;

    /* Z_BIAS_ALPHA_FUNC_REF */
    int zbias, afunc, aref;

    /* LINE_WIDTH_CULL_SHADE_MODE */
    int zfunc, line_w, flat_a, flat_fog, flat_spec, flat_col, cull;

    /* BOOLEAN_ENA_1, BOOLEAN_ENA_2 */
    int ckey_en, chroma_en, zbias_en, spec_en, fog_en, atest_en, blend_en, z_en;
    int fb_write, z_write, map_cache, dith, dith_a, dith_f, dith_s;

    uint32_t fog_color; /* RGB 888 */

    /* DRAWING_RECTANGLE_INFO, SCISSOR_* */
    int dr_xmin, dr_ymin, dr_xmax, dr_ymax, dr_ox, dr_oy;
    int sc_en, sc_xmin, sc_ymin, sc_xmax, sc_ymax;

    /* Stipple, PROVOKING_VTX_PIXELIZATION_RULE */
    int      stip_en;
    uint16_t stip;
    int      pv_tri, pv_fan, pv_line;

    /* DEST_BUFFER_VARIABLES */
    int hbias, vbias, dfmt, vstride, voff, ch422;

    /* ANTI_ALIASING: enable, bounding box expansion (pixels), polygon and
       line region widths (0.5 << n pixels), all edge flags on */
    int aa_en, aa_bbox, aa_pw, aa_lw, aa_ef;
} i3d_state_t;

/* What a thread shading spans needs of its own: the lookup cache and
   the counters. */
#define I3D_TLB 1024
typedef struct i3d_ctx_t {
    void    *gfx;   /* the device, for graphics address access */
    uint8_t *dirty; /* the engine's dirty pages (GPU lane), or NULL */
    uint32_t tlb_tag[I3D_TLB];
    uint8_t *tlb_ptr[I3D_TLB];
    int      st_pix, st_wr, st_zf, st_af;
} i3d_ctx_t;

struct i3d_raster_t;
struct i3d_tri_t;
struct i3d_span_t;
struct i81x_3d_t;

typedef struct i3d_worker_t {
    struct i81x_3d_t *r;
    int               id;
    thread_t         *thread;
    event_t          *wake; /* a batch to shade, or closing */
    event_t          *done; /* its rows are shaded */
    i3d_ctx_t         ctx;
} i3d_worker_t;

typedef struct i81x_3d_t {
    void *gfx; /* the device, for graphics address access */

    i3d_state_t st[2];
    int         load, use;

    uint32_t dest_buf, z_buf;

    i3d_vtx_t last;          /* the attributes a vertex leaves out */
    i3d_vtx_t vtx[I3D_MAX_VTX];

    /* The batch (see i3d_flush): draw states, triangles, spans, and the
       byte ranges its states draw into or sample. */
    struct i3d_raster_t *ds;
    struct i3d_tri_t    *tris;
    struct i3d_tedge_t  *tedge; /* deferred triangles' edges, by record */
    struct i3d_span_t   *spans;
    int                  defer;       /* triangles' spans found by the render threads */
    int                  span_charge; /* i3d_span charges the pixels' time */
    int                  nds, ntris, nspans;
    int                  cur_ds, ds_dirty;
    uint32_t             rng_lo[I3D_RANGES], rng_hi[I3D_RANGES]; /* drawn into or sampled */
    int                  nrng;
    uint32_t             wr_lo[I3D_RANGES], wr_hi[I3D_RANGES]; /* drawn into */
    int                  nwr;
    int                  serial; /* rows alias: one thread, in order */
    int                  lay_set;
    uint32_t             lay_c, lay_cp, lay_z, lay_zp; /* the batch's colour and depth layout */

    /* Render threads (the "Render threads" option): worker i shades the
       rows y mod n == i; the submitting thread takes row set 0. */
    int          nthreads;
    int          run;
    i3d_worker_t workers[I3D_WORKERS];

    /* I81X_3D_VERIFY=1: every parallel (or GPU) flush shaded again
       serially from a snapshot of its ranges, and the bytes compared. */
    int      verify;
    uint32_t v_flushes, v_bad;

    struct i3d_gpu_t *gpu; /* the GPU lane ("Draw 3D on the host GPU"), or NULL */

    /* With the GPU lane: the 4 KB pages of the graphics address space
       whose bytes in memory may differ from the GPU's mirror (written
       from outside the GPU since it last had them). */
    uint8_t *dirty;

    i3d_ctx_t ctx; /* the submitting thread's */

    int trace;   /* I81X_TRACE: log the first instructions */
    int st_prim; /* per render target, traced (pixels: the contexts) */
    int frame_no, trace_frame;
    int trace_prims_from;                     /* ... from this frame on (I81X_TRACE_PRIMS=n,frame) */
    int trace_prims;                          /* I81X_TRACE_PRIMS: trace after the first frame with this many primitives */
    double st_ns;                             /* host time in the engine, traced */
    double st_shade_ns;                       /* of which shading */                /* I81X_TRACE_FRAME: log that frame's primitives (and 2 more) */
    int trace_n;
    int trace_tri;

    /* Beige: the engine's time, in its clocks, for what was drawn since the
       parser last took it (i81x_3d_take_clocks()), and the current draw
       state's clocks a pixel. */
    double clocks;
    double cpp;
} i81x_3d_t;

/* Clocks the setup engine takes a triangle, line or rectangle: an estimate. */
#define I3D_CLK_PRIM 40.0

#ifdef ENABLE_I81X_3D_LOG
int i81x_3d_do_log = ENABLE_I81X_3D_LOG;

static void
i81x_3d_log(const char *fmt, ...)
{
    va_list ap;

    if (i81x_3d_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i81x_3d_log(fmt, ...)
#endif

/* ------------------------------------------------------------------ memory */

static void
i3d_tlb_flush(i3d_ctx_t *r)
{
    memset(r->tlb_tag, 0xff, sizeof(r->tlb_tag));
}

static inline uint8_t *
i3d_ptr(i3d_ctx_t *r, uint32_t ga)
{
    const uint32_t blk = ga >> 7;
    const int      i   = blk & (I3D_TLB - 1);

    if (r->tlb_tag[i] != blk) {
        uint32_t run;
        uint8_t *p = i81x_ga_map(r->gfx, ga & ~0x7fu, &run);

        if (!p || (run < 128)) /* unmapped, or a Y-major tile's column */
            return i81x_ga_map(r->gfx, ga, &run);
        r->tlb_tag[i] = blk;
        r->tlb_ptr[i] = p;
    }
    return r->tlb_ptr[i] + (ga & 0x7f);
}

static inline uint32_t
i3d_rd16(i3d_ctx_t *r, uint32_t ga)
{
    const uint8_t *p = i3d_ptr(r, ga & ~1u);

    return p ? (p[0] | (p[1] << 8)) : 0;
}

static inline void
i3d_wr16(i3d_ctx_t *r, uint32_t ga, uint32_t v)
{
    uint8_t *p = i3d_ptr(r, ga & ~1u);

    if (r->dirty)
        r->dirty[(ga >> 12) & 0x3fff] = 1;
    if (p) {
        p[0] = v;
        p[1] = v >> 8;
    }
}

static inline uint32_t
i3d_rd8(i3d_ctx_t *r, uint32_t ga)
{
    const uint8_t *p = i3d_ptr(r, ga);

    return p ? *p : 0;
}

static inline void
i3d_wr8(i3d_ctx_t *r, uint32_t ga, uint32_t v)
{
    uint8_t *p = i3d_ptr(r, ga);

    if (r->dirty)
        r->dirty[(ga >> 12) & 0x3fff] = 1;
    if (p)
        *p = v;
}

/* ------------------------------------------------------------------- state */

static void
i3d_defaults(i3d_state_t *s)
{
    memset(s, 0, sizeof(i3d_state_t));
    s->vf_pos    = 1;
    s->zfunc     = 8;
    s->afunc     = 8;
    s->cull      = 1;
    s->src_blend = 2; /* one */
    s->dst_blend = 1; /* zero */
    s->fb_write  = 1;
    s->key_new   = 1;
    s->dr_xmax   = 2047;
    s->dr_ymax   = 2047;
    /* Stage 0 passes the first map's texels (inferred: the manual gives no reset value; Intel's Windows driver
       sets every other state for its DirectDraw stretches but never the stages, and draws a textured rectangle
       with no vertex colour). */
    s->c_op[0] = 1;
    s->c_a1[0] = 6;
    for (int i = 0; i < 2; i++) {
        s->cs_norm[i] = 1;
        s->tex_cs[i]  = i;
        s->tex_map[i] = i;
    }
}

#define UPD(field, v, mbit, shift, mask)   \
    do {                                    \
        if (((v) >> (mbit)) & 1)            \
            (field) = ((v) >> (shift)) & (mask); \
    } while (0)

static inline float
i3d_f(uint32_t v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

/* A state instruction (not GFXPRIMITIVE) into set s. */
static void
i3d_state(i81x_3d_t *r, i3d_state_t *s, const uint32_t *c, int n)
{
    const uint32_t h  = c[0];
    const int      op = (h >> 24) & 0x1f;

    switch (op) {
        case 0x00: { /* MAP_COLOR_BLEND_STAGES */
            const int i = (h >> 20) & 3;

            if (i > 2)
                break;
            UPD(s->c_acc[i], h, 19, 18, 1);
            if (h & (1 << 17)) {
                s->c_a1[i]  = (h >> 14) & 7;
                s->c_a1r[i] = (h >> 13) & 1;
                s->c_a1i[i] = (h >> 12) & 1;
            }
            if (h & (1 << 11)) {
                s->c_a2[i]  = (h >> 8) & 7;
                s->c_a2r[i] = (h >> 7) & 1;
                s->c_a2i[i] = (h >> 6) & 1;
            }
            UPD(s->c_op[i], h, 5, 0, 0x1f);
            break;
        }
        case 0x01: { /* MAP_ALPHA_BLEND_STAGES */
            const int i = (h >> 20) & 3;

            if (i > 2)
                break;
            if (h & (1 << 18)) {
                s->a_a1[i]  = (h >> 15) & 7;
                s->a_a1i[i] = (h >> 13) & 1;
            }
            if (h & (1 << 12)) {
                s->a_a2[i]  = (h >> 8) & 7;
                s->a_a2i[i] = (h >> 6) & 1;
            }
            UPD(s->a_op[i], h, 5, 0, 0x1f);
            break;
        }
        case 0x02: /* LINE_WIDTH_CULL_SHADE_MODE */
            UPD(s->zfunc, h, 20, 16, 0xf);
            UPD(s->line_w, h, 15, 12, 7);
            UPD(s->flat_a, h, 11, 10, 1);
            UPD(s->flat_fog, h, 9, 8, 1);
            UPD(s->flat_spec, h, 7, 6, 1);
            UPD(s->flat_col, h, 5, 4, 1);
            UPD(s->cull, h, 3, 0, 7);
            break;
        case 0x03: /* BOOLEAN_ENA_1 */
            UPD(s->ckey_en, h, 15, 14, 1);
            UPD(s->chroma_en, h, 13, 12, 1);
            UPD(s->zbias_en, h, 11, 10, 1);
            UPD(s->spec_en, h, 9, 8, 1);
            UPD(s->fog_en, h, 7, 6, 1);
            UPD(s->atest_en, h, 5, 4, 1);
            UPD(s->blend_en, h, 3, 2, 1);
            UPD(s->z_en, h, 1, 0, 1);
            break;
        case 0x04: /* BOOLEAN_ENA_2 */
            UPD(s->map_cache, h, 17, 16, 1);
            UPD(s->dith_a, h, 15, 14, 1); /* Alpha Dither Enable */
            UPD(s->dith_f, h, 13, 12, 1); /* Fog Dither Enable */
            UPD(s->dith_s, h, 11, 10, 1); /* Specular Dither Enable */
            UPD(s->dith, h, 9, 8, 1);     /* Color Dither Enable */
            UPD(s->fb_write, h, 3, 2, 1);
            UPD(s->z_write, h, 1, 0, 1);
            break;
        case 0x05: /* VERTEX_FORMAT */
            s->vf_tc   = (h >> 8) & 0xf;
            s->vf_spec = (h >> 7) & 1;
            s->vf_diff = (h >> 6) & 1;
            s->vf_zoff = (h >> 5) & 1;
            s->vf_pos  = (h >> 1) & 7;
            if (s->vf_tc > 2)
                s->vf_tc = 2;
            break;
        case 0x06: /* ANTI_ALIASING (PRM 13.26) */
            UPD(s->aa_ef, h, 13, 12, 1);
            UPD(s->aa_pw, h, 11, 9, 3);
            UPD(s->aa_lw, h, 8, 6, 3);
            UPD(s->aa_bbox, h, 5, 2, 7);
            UPD(s->aa_en, h, 1, 0, 1);
            break;
        case 0x07: /* PROVOKING_VTX_PIXELIZATION_RULE */
            UPD(s->pv_line, h, 8, 6, 3);
            UPD(s->pv_fan, h, 5, 3, 3);
            UPD(s->pv_tri, h, 2, 0, 3);
            break;
        case 0x08: /* SRC_DST_BLEND_MONO */
            UPD(s->spec_rgb, h, 15, 14, 1);
            UPD(s->mono, h, 13, 12, 1);
            UPD(s->src_blend, h, 11, 6, 0x1f);
            UPD(s->dst_blend, h, 5, 0, 0x1f);
            break;
        case 0x14: /* Z_BIAS_ALPHA_FUNC_REF */
            if (h & (1 << 22))
                s->zbias = (int8_t) ((h >> 14) & 0xff);
            UPD(s->afunc, h, 13, 9, 0xf);
            UPD(s->aref, h, 8, 0, 0xf8);
            break;
        case 0x15: /* FOG_COLOR */
            s->fog_color = (((h >> 19) & 0x1f) << 19) | (((h >> 10) & 0x3f) << 10) | (((h >> 3) & 0x1f) << 3);
            s->fog_color |= ((s->fog_color >> 5) & 0x070007) | ((s->fog_color >> 6) & 0x000300);
            break;
        case 0x1c: { /* 3DState16 */
            const int sub = (h >> 19) & 0x1f;
            const int m   = (h >> 16) & 1;

            switch (sub) {
                case 0x00: /* MAP_TEXELS */
                    if (h & (1 << 15)) {
                        s->tex_en[1]  = (h >> 14) & 1;
                        s->tex_cs[1]  = (h >> 11) & 1;
                        s->tex_map[1] = (h >> 8) & 1;
                    }
                    if (h & (1 << 7)) {
                        s->tex_en[0]  = (h >> 6) & 1;
                        s->tex_cs[0]  = (h >> 3) & 1;
                        s->tex_map[0] = h & 1;
                    }
                    break;
                case 0x01: /* MAP_COORD_SETS */
                    UPD(s->cs_norm[m], h, 15, 14, 1);
                    UPD(s->cs_v[m], h, 7, 4, 3);
                    UPD(s->cs_u[m], h, 3, 0, 3);
                    break;
                case 0x02: /* MAP_FILTER */
                    UPD(s->mip[m], h, 9, 6, 3);
                    UPD(s->mag[m], h, 5, 3, 3);
                    UPD(s->min[m], h, 2, 0, 3);
                    break;
                case 0x03: /* MAP_LOD_LIMITS */
                    UPD(s->lod_max[m], h, 13, 5, 0xff);
                    UPD(s->lod_min[m], h, 4, 0, 0xf);
                    break;
                case 0x04: /* MAP_LOD_CONTROL */
                    if (h & (1 << 7))
                        s->lod_bias[m] = ((int32_t) ((h & 0x7f) << 25)) >> 25;
                    break;
                case 0x10: /* SCISSOR_ENABLE */
                    UPD(s->sc_en, h, 1, 0, 1);
                    break;
                default:
                    break;
            }
            break;
        }
        case 0x1d: { /* 3DStateMW */
            const int sub = (h >> 16) & 0xff;

            switch (sub) {
                case 0x00: /* MAP_INFO */
                    if (n >= 4) {
                        const int m = (c[1] >> 28) & 1;

                        s->mi1[m] = c[1];
                        s->mi2[m] = c[2];
                        s->mi3[m] = c[3];
                    }
                    break;
                case 0x01: /* COLOR_FACTOR */
                    if (n >= 2)
                        s->factor = c[1];
                    break;
                case 0x02: /* COLOR_CHROMA_KEY: the PRM (13.15) says 02h, */
                case 0x84: /* Intel's Windows driver sends 84h */
                    /* Bit 31 of the first DWord is the reserved one: the driver
                       sets a key with 1Fh in 31:24 (kill, index, low, high). */
                    if (n >= 3) {
                        UPD(s->key_new, c[1], 30, 29, 1);
                        UPD(s->kill, c[1], 28, 27, 1);
                        if (c[1] & (1 << 26))
                            s->cidx = c[2] >> 24;
                        if (c[1] & (1 << 25))
                            s->chroma_lo = c[1] & 0xffffff;
                        if (c[1] & (1 << 24))
                            s->chroma_hi = c[2] & 0xffffff;
                    }
                    break;
                case 0x80: /* DRAWING_RECTANGLE_INFO */
                    if (n >= 5) {
                        s->dr_ymin = (c[2] >> 16) & 0x3ff;
                        s->dr_xmin = c[2] & 0x7ff;
                        s->dr_ymax = (c[3] >> 16) & 0x3ff;
                        s->dr_xmax = c[3] & 0x7ff;
                        s->dr_oy   = ((int32_t) ((c[4] >> 16) << 21)) >> 21;
                        s->dr_ox   = ((int32_t) ((c[4] & 0xfff) << 20)) >> 20;
                    }
                    break;
                case 0x81: /* SCISSOR_RECTANGLE_INFO */
                    if (n >= 3) {
                        s->sc_ymin = (c[1] >> 16) & 0x3ff;
                        s->sc_xmin = c[1] & 0x7ff;
                        s->sc_ymax = (c[2] >> 16) & 0x3ff;
                        s->sc_xmax = c[2] & 0x7ff;
                    }
                    break;
                case 0x82: /* MAP_PALETTE_LOAD */
                    for (int i = 0; (i < 256) && ((i + 1) < n); i++)
                        s->pal[i] = c[i + 1] & 0xffff;
                    break;
                case 0x83: /* stipple */
                    if (n >= 2) {
                        s->stip_en = (c[1] >> 16) & 1;
                        s->stip    = c[1] & 0xffff;
                    }
                    break;
                case 0x85: /* DEST_BUFFER_VARIABLES */
                    if (n >= 2) {
                        s->hbias   = (c[1] >> 20) & 0xf;
                        s->vbias   = (c[1] >> 16) & 0xf;
                        s->dfmt    = (c[1] >> 8) & 7;
                        s->ch422   = (c[1] >> 12) & 3;
                        s->vstride = (c[1] >> 1) & 1;
                        s->voff    = c[1] & 1;
                    }
                    break;
                default:
                    i81x_3d_log("i81x 3D: 3DStateMW %02X ignored\n", sub);
                    break;
            }
            break;
        }
        default:
            i81x_3d_log("i81x 3D: opcode %02X ignored\n", op);
            break;
    }
    (void) r;
}

/* The variables context 1 keeps its own copy of (PRM 13.29); a state
   instruction changes the others in both sets. */
static void
i3d_state_both(i81x_3d_t *r, const uint32_t *c, int n)
{
    i3d_state_t *ld = &r->st[r->load];
    i3d_state_t *ot = &r->st[r->load ^ 1];
    i3d_state_t  keep;

    i3d_state(r, ld, c, n);

    memcpy(&keep, ot, sizeof(i3d_state_t));
    i3d_state(r, ot, c, n);
    ot->blend_en  = keep.blend_en;
    ot->src_blend = keep.src_blend;
    ot->dst_blend = keep.dst_blend;
    ot->dr_ox     = keep.dr_ox;
    ot->dr_oy     = keep.dr_oy;
    ot->hbias     = keep.hbias;
    ot->vbias     = keep.vbias;
    ot->dfmt      = keep.dfmt;
    ot->ch422     = keep.ch422;
    ot->vstride   = keep.vstride;
    ot->voff      = keep.voff;
    ot->map_cache = keep.map_cache;
    memcpy(ot->mi1, keep.mi1, sizeof(keep.mi1));
    memcpy(ot->mi2, keep.mi2, sizeof(keep.mi2));
    memcpy(ot->mi3, keep.mi3, sizeof(keep.mi3));
}

/* ----------------------------------------------------------------- texels */

typedef struct i3d_map_t {
    uint32_t base, pitch;
    int      bpt, fmt, pf, csc;
    int      tiled, ymaj; /* tiled by MAP_INFO itself, not the fences */
    int      w, h, log2;
    int      levels;
    int      row[12]; /* each level's first line */
    int      lw[12], lh[12]; /* each level's size */
    float    su[12], sv[12]; /* level texels per base texel */
} i3d_map_t;

static void
i3d_map_setup(const i3d_state_t *s, int m, i3d_map_t *mp)
{
    const uint32_t mi1 = s->mi1[m];
    const uint32_t mi2 = s->mi2[m];
    int            w, h, row;

    mp->base  = s->mi3[m] & 0x07fffff0;
    mp->pitch = 8u << (mi1 & 0xf);
    mp->fmt   = (mi1 >> 24) & 7;
    mp->pf    = (mi1 >> 21) & 3;
    mp->csc   = (mi1 >> 18) & 1;
    mp->bpt   = (mp->fmt >= 2) ? 2 : 1;
    /* Tiled Surface and Tile Walk count only without Utilize Fence Registers
       (a tiled pitch is 16 QWords or more). */
    mp->tiled = !(mi1 & 0x400) && (mi1 & 0x200) && (mp->pitch >= 128);
    mp->ymaj  = (mi1 >> 8) & 1;
    mp->log2  = !!(mi2 & 0x80000000);
    if (mp->log2) {
        mp->w = 1 << MIN((int) (mi2 & 0x3ff), 10);
        mp->h = 1 << MIN((int) ((mi2 >> 16) & 0x3ff), 10);
    } else {
        mp->w = (mi2 & 0x3ff) + 1;
        mp->h = ((mi2 >> 16) & 0x3ff) + 1;
    }

    /* Each smaller mip-map lies below the last, left-aligned, starting on
       an even line (PRM figure 34). */
    w   = mp->w;
    h   = mp->h;
    row = 0;
    mp->levels = 0;
    while (mp->levels < 12) {
        mp->lw[mp->levels]    = w;
        mp->lh[mp->levels]    = h;
        mp->su[mp->levels]    = (float) w / (float) mp->w;
        mp->sv[mp->levels]    = (float) h / (float) mp->h;
        mp->row[mp->levels++] = row;
        if ((w == 1) && (h == 1))
            break;
        row += h;
        row = (row + 1) & ~1;
        w = MAX(w >> 1, 1);
        h = MAX(h >> 1, 1);
    }
}

/* A 16-bit colour of the given texel/pixel format, as ARGB 8888. */
static inline uint32_t
i3d_conv16(int pf, uint32_t v)
{
    uint32_t r, g, b, a;

    switch (pf) {
        default:
        case 0: /* RGB 565 */
            r = (v >> 11) & 0x1f;
            g = (v >> 5) & 0x3f;
            b = v & 0x1f;
            return 0xff000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
        case 1: /* ARGB 1555 */
            r = (v >> 10) & 0x1f;
            g = (v >> 5) & 0x1f;
            b = v & 0x1f;
            a = (v & 0x8000) ? 0xff : 0;
            return (a << 24) | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
        case 2: /* ARGB 4444 */
            a = (v >> 12) & 0xf;
            r = (v >> 8) & 0xf;
            g = (v >> 4) & 0xf;
            b = v & 0xf;
            return ((a * 0x11) << 24) | ((r * 0x11) << 16) | ((g * 0x11) << 8) | (b * 0x11);
        case 3: /* AY 88 */
            a = v >> 8;
            r = v & 0xff;
            return (a << 24) | (r << 16) | (r << 8) | r;
    }
}

/* The 16-bit texel formats as ARGB 8888, by table (built once). */
static uint32_t *i3d_lut16[4];

static void
i3d_lut_init(void)
{
    if (i3d_lut16[0])
        return;
    for (int pf = 0; pf < 4; pf++) {
        i3d_lut16[pf] = (uint32_t *) malloc(65536 * sizeof(uint32_t));
        for (uint32_t v = 0; v < 65536; v++)
            i3d_lut16[pf][v] = i3d_conv16(pf, v);
    }
}

/* Float to int truncating, out of range (and NaN) giving INT_MIN as x86
   does; the GPU kernel defines it the same way. */
static inline int
i3d_f2i(float f)
{
    return ((f > -2147483648.0f) && (f < 2147483648.0f)) ? (int) f : INT32_MIN;
}

static inline int
i3d_clamp255(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

/* One texel, ARGB 8888; *key set if it matches the colour or chroma key. */
/* A map's byte (line, byte in the line): a map tiled by MAP_INFO lies in
   2 KB tiles of its own pitch, 128 bytes by 16 lines, X-major walking its
   lines, Y-major its 16-byte columns (as the fences' tiles). */
static inline uint32_t
i3d_taddr(const i3d_map_t *mp, int line, uint32_t xb)
{
    uint32_t tile, tx, ty;

    if (!mp->tiled)
        return mp->base + (uint32_t) line * mp->pitch + xb;
    tile = ((uint32_t) line >> 4) * (mp->pitch >> 7) + (xb >> 7);
    tx   = xb & 127;
    ty   = (uint32_t) line & 15;
    if (mp->ymaj)
        return mp->base + (tile << 11) + ((tx >> 4) << 8) + (ty << 4) + (tx & 15);
    return mp->base + (tile << 11) + (ty << 7) + tx;
}

static uint32_t
i3d_texel(i3d_ctx_t *r, const i3d_state_t *s, const i3d_map_t *mp, int level, int x, int y, int use_key, int *key)
{
    const int      line = mp->row[level] + y;
    uint32_t       v;
    uint32_t       argb;

    switch (mp->fmt) {
        case 0: { /* 8 bpt indexed */
            const uint32_t i = i3d_rd8(r, i3d_taddr(mp, line, x));

            argb = i3d_lut16[mp->pf][s->pal[i]];
            if (use_key && s->ckey_en && ((int) i == s->cidx))
                *key = 1;
            return argb;
        }
        case 1: /* 8 bpt: I in all four channels */
            v = i3d_rd8(r, i3d_taddr(mp, line, x));
            return v * 0x01010101;
        case 5: { /* 4:2:2 */
            const uint32_t a2 = i3d_taddr(mp, line, (x & ~1) * 2);
            const uint32_t d  = i3d_rd16(r, a2) | (i3d_rd16(r, a2 + 2) << 16);
            int            yy, cb, cr;

            switch (mp->pf) {
                case 0: /* Y swap: UYVY */
                    yy = (x & 1) ? (d >> 24) : ((d >> 8) & 0xff);
                    cb = d & 0xff;
                    cr = (d >> 16) & 0xff;
                    break;
                default:
                case 1: /* normal: YUYV */
                    yy = (x & 1) ? ((d >> 16) & 0xff) : (d & 0xff);
                    cb = (d >> 8) & 0xff;
                    cr = d >> 24;
                    break;
                case 2: /* UV swap: YVYU */
                    yy = (x & 1) ? ((d >> 16) & 0xff) : (d & 0xff);
                    cr = (d >> 8) & 0xff;
                    cb = d >> 24;
                    break;
                case 3: /* UV and Y swap: VYUY */
                    yy = (x & 1) ? (d >> 24) : ((d >> 8) & 0xff);
                    cr = d & 0xff;
                    cb = (d >> 16) & 0xff;
                    break;
            }
            if (mp->csc) {
                const int c  = yy - 16;
                const int dd = cb - 128;
                const int e  = cr - 128;

                return 0xff000000 | (i3d_clamp255((298 * c + 409 * e + 128) >> 8) << 16) |
                       (i3d_clamp255((298 * c - 100 * dd - 208 * e + 128) >> 8) << 8) |
                       i3d_clamp255((298 * c + 516 * dd + 128) >> 8);
            }
            return 0xff000000 | (cr << 16) | (yy << 8) | cb;
        }
        default: /* 16 bpt */
            v    = i3d_rd16(r, i3d_taddr(mp, line, x * 2));
            argb = i3d_lut16[mp->pf][v];
            break;
    }

    if (use_key && s->chroma_en) {
        const int rr = (argb >> 16) & 0xf8, gg = (argb >> 8) & 0xfc, bb = argb & 0xf8;

        if ((rr >= (int) ((s->chroma_lo >> 16) & 0xf8)) && (rr <= (int) ((s->chroma_hi >> 16) & 0xf8)) &&
            (gg >= (int) ((s->chroma_lo >> 8) & 0xfc)) && (gg <= (int) ((s->chroma_hi >> 8) & 0xfc)) &&
            (bb >= (int) (s->chroma_lo & 0xf8)) && (bb <= (int) (s->chroma_hi & 0xf8)))
            *key = 1;
    }
    return argb;
}

/* A coordinate in texels to an index on a map dimension of n texels. Wrap
   and mirror happen only on maps with power-of-two sizes (the others are
   always clamped). */
static inline int
i3d_addr(int t, int n, int mode)
{
    switch (mode) {
        default:
        case 0: /* wrap */
        case 3: /* wrap shortest */
            return t & (n - 1);
        case 1: { /* mirror */
            t &= (2 * n) - 1;
            return (t >= n) ? ((2 * n) - 1 - t) : t;
        }
        case 2: /* clamp */
            return (t < 0) ? 0 : ((t >= n) ? (n - 1) : t);
    }
}

static inline uint32_t
i3d_lerp4(uint32_t a, uint32_t b, int f) /* f 0..256 */
{
    const uint32_t g  = 256 - f;
    const uint32_t rb = (((a & 0x00ff00ff) * g + (b & 0x00ff00ff) * f) >> 8) & 0x00ff00ff;
    const uint32_t ag = ((((a >> 8) & 0x00ff00ff) * g + ((b >> 8) & 0x00ff00ff) * f) >> 8) & 0x00ff00ff;

    return rb | (ag << 8);
}

/* A sample of one level at (u, v) in texels. */
static uint32_t
i3d_sample_level(i3d_ctx_t *r, const i3d_state_t *s, const i3d_map_t *mp, int cs, int level, float u, float v, int linear,
                 int use_key, int *key)
{
    const int w = mp->lw[level];
    const int h = mp->lh[level];
    int       um = s->cs_u[cs];
    int       vm = s->cs_v[cs];

    if (!mp->log2) {
        um = 2;
        vm = 2;
    }
    if (level) {
        u *= mp->su[level];
        v *= mp->sv[level];
    }

    if (!linear) {
        const int x = i3d_addr(i3d_f2i(floorf(u)), w, um);
        const int y = i3d_addr(i3d_f2i(floorf(v)), h, vm);

        return i3d_texel(r, s, mp, level, x, y, use_key, key);
    } else {
        const float fu = u - 0.5f;
        const float fv = v - 0.5f;
        const int   x0 = i3d_f2i(floorf(fu));
        const int   y0 = i3d_f2i(floorf(fv));
        const int   ax = i3d_f2i((fu - (float) x0) * 256.0f);
        const int   ay = i3d_f2i((fv - (float) y0) * 256.0f);
        const int   xa = i3d_addr(x0, w, um);
        const int   xb = i3d_addr(x0 + 1, w, um);
        const int   ya = i3d_addr(y0, h, vm);
        const int   yb = i3d_addr(y0 + 1, h, vm);
        int         k[4] = { 0, 0, 0, 0 };
        uint32_t    t00 = i3d_texel(r, s, mp, level, xa, ya, use_key, &k[0]);
        uint32_t    t10 = i3d_texel(r, s, mp, level, xb, ya, use_key, &k[1]);
        uint32_t    t01 = i3d_texel(r, s, mp, level, xa, yb, use_key, &k[2]);
        uint32_t    t11 = i3d_texel(r, s, mp, level, xb, yb, use_key, &k[3]);

        if (use_key && (k[0] | k[1] | k[2] | k[3])) {
            if (s->key_new) {
                /* DX6.1/DX7: any keyed texel counts (kill), or is black with
                   no alpha (blend). */
                *key = 1;
                if (k[0])
                    t00 = 0;
                if (k[1])
                    t10 = 0;
                if (k[2])
                    t01 = 0;
                if (k[3])
                    t11 = 0;
            } else {
                /* 810: only the nearest texel decides; keyed others take its
                   value. */
                const int      ni = ((ay >= 128) << 1) | (ax >= 128);
                const uint32_t nt = (ni == 0) ? t00 : ((ni == 1) ? t10 : ((ni == 2) ? t01 : t11));

                if (k[ni])
                    *key = 1;
                if (k[0])
                    t00 = nt;
                if (k[1])
                    t10 = nt;
                if (k[2])
                    t01 = nt;
                if (k[3])
                    t11 = nt;
            }
        }
        return i3d_lerp4(i3d_lerp4(t00, t10, ax), i3d_lerp4(t01, t11, ax), ay);
    }
}

/* Texel t (0, 1) at normalized or texel coordinates, with its LOD. */
static uint32_t
i3d_sample(i3d_ctx_t *r, const i3d_state_t *s, const i3d_map_t *mp, int m, int cs, float u, float v, float lod, int *key)
{
    const int use_key = 1; /* the caller keeps texel 0's only */
    int       mip     = s->mip[m];
    int       lmax, lmin;
    float     l;

    if (s->cs_norm[cs]) {
        u *= (float) mp->w;
        v *= (float) mp->h;
    }

    l = lod + (float) s->lod_bias[m] * 0.0625f;

    if ((l <= 0.0f) || !mip || !mp->log2)
        return i3d_sample_level(r, s, mp, cs, 0, u, v, (l <= 0.0f) ? !!s->mag[m] : !!s->min[m], use_key, key);

    /* Maximum Mip Level (4.4) is the finest map allowed, 0 no limit; Minimum
       Mip Level the coarsest, 0 meaning only the base map (PRM 13.9): Final
       Reality's credits use single-level maps with it 0 and, sampled at level
       1, showed the next map in memory doubled in size. */
    lmax = s->lod_max[m] >> 4;
    lmin = (s->lod_min[m] < mp->levels) ? s->lod_min[m] : (mp->levels - 1);
    if (l < (float) lmax)
        l = (float) lmax;
    if (l > (float) lmin)
        l = (float) lmin;

    if (mip == 3) { /* linear between levels */
        const int   l0 = i3d_f2i(l);
        const int   l1 = MIN(l0 + 1, lmin);
        const int   f  = i3d_f2i((l - (float) l0) * 256.0f);
        int         k1 = 0;
        uint32_t    a  = i3d_sample_level(r, s, mp, cs, l0, u, v, !!s->min[m], use_key, key);

        if ((l1 == l0) || !f)
            return a;
        return i3d_lerp4(a, i3d_sample_level(r, s, mp, cs, l1, u, v, !!s->min[m], 0, &k1), f);
    }
    /* The level is the LOD's integer part. Intel's drivers bias every map by +0.5 (8/16 or 9/16), which makes that the
       nearest level, and the dither of 0 to 15/16 the chip can add (PRM 13.10) only fits a LOD that is cut off. */
    return i3d_sample_level(r, s, mp, cs, i3d_f2i(l), u, v, !!s->min[m], use_key, key);
}

/* -------------------------------------------------------------- the pixel */

/* Attribute planes: a(x, y) = a0 + ax * (x - x0) + ay * (y - y0). */
#define I3D_NATTR 14
enum {
    AT_Z = 0,
    AT_W,
    AT_R,
    AT_G,
    AT_B,
    AT_A,
    AT_SR,
    AT_SG,
    AT_SB,
    AT_F,
    AT_U0, /* u * w */
    AT_V0,
    AT_U1,
    AT_V1
};

typedef struct i3d_frag_t {
    int   r, g, b, a;    /* diffuse */
    int   sr, sg, sb, f; /* specular, fog */
    float z;
    float tc[2][2];
    float lod[2];
} i3d_frag_t;

static inline int
i3d_mul(int a, int b)
{
    return (a * b + 127) / 255;
}

static void
i3d_carg(const i3d_state_t *s, int st, int which, const int *col, const int *spec, const int *tex0, const int *tex1,
         const int *cur, const int *acc, int *out)
{
    const int  sel = which ? s->c_a2[st] : s->c_a1[st];
    const int  rep = which ? s->c_a2r[st] : s->c_a1r[st];
    const int  inv = which ? s->c_a2i[st] : s->c_a1i[st];
    int        v[4];
    const int *src;

    switch (sel) {
        default:
        case 0:
            v[0] = v[1] = v[2] = v[3] = 255;
            src = NULL;
            break;
        case 1:
            v[0] = (s->factor >> 16) & 0xff;
            v[1] = (s->factor >> 8) & 0xff;
            v[2] = s->factor & 0xff;
            v[3] = s->factor >> 24;
            src  = NULL;
            break;
        case 2:
            src = acc;
            break;
        case 3:
            src = col;
            break;
        case 4:
            src = spec;
            break;
        case 5:
            src = cur;
            break;
        case 6:
            src = tex0;
            break;
        case 7:
            src = tex1;
            break;
    }
    if (src)
        memcpy(v, src, sizeof(v));
    for (int i = 0; i < 3; i++) {
        int x = rep ? v[3] : v[i];

        out[i] = inv ? (255 - x) : x;
    }
}

static int
i3d_aarg(const i3d_state_t *s, int st, int which, const int *col, const int *tex0, const int *tex1, const int *cur)
{
    const int sel = which ? s->a_a2[st] : s->a_a1[st];
    const int inv = which ? s->a_a2i[st] : s->a_a1i[st];
    int       x;

    switch (sel) {
        case 1:
            x = s->factor >> 24;
            break;
        case 3:
            x = col[3];
            break;
        case 5:
            x = cur[3];
            break;
        case 6:
            x = tex0[3];
            break;
        case 7:
            x = tex1[3];
            break;
        default:
            x = 255;
            break;
    }
    return inv ? (255 - x) : x;
}

static int
i3d_blend_op(int op, int a1, int a2, int ia, int fa, int t0a, int t1a, int t0c, int t1c)
{
    switch (op) {
        case 0x01:
            return a1;
        case 0x02:
            return a2;
        case 0x03:
            return i3d_mul(a1, a2);
        case 0x04:
            return i3d_clamp255(i3d_mul(a1, a2) * 2);
        case 0x05:
            return i3d_clamp255(i3d_mul(a1, a2) * 4);
        case 0x06:
            return i3d_clamp255(a1 + a2);
        case 0x07:
            return i3d_clamp255(a1 + a2 - 128);
        case 0x08:
            return i3d_mul(ia, a1) + i3d_mul(255 - ia, a2);
        case 0x0a:
            return i3d_mul(fa, a1) + i3d_mul(255 - fa, a2);
        case 0x10:
            return i3d_mul(t0a, a1) + i3d_mul(255 - t0a, a2);
        case 0x11:
            return i3d_mul(t1a, a1) + i3d_mul(255 - t1a, a2);
        case 0x12:
            return i3d_mul(t0c, a1) + i3d_mul(255 - t0c, a2);
        case 0x13:
            return i3d_mul(t1c, a1) + i3d_mul(255 - t1c, a2);
        case 0x14:
            return i3d_clamp255(a1 - a2);
        default:
            return a1;
    }
}

static inline int
i3d_cmp(int func, int a, int b)
{
    switch (func) {
        case 1:
            return 0;
        case 2:
            return a < b;
        case 3:
            return a == b;
        case 4:
            return a <= b;
        case 5:
            return a > b;
        case 6:
            return a != b;
        case 7:
            return a >= b;
        default:
            return 1;
    }
}

static inline void
i3d_factor(int f, const int *src, const int *dst, int sa, int *out)
{
    switch (f) {
        case 1: /* zero */
            out[0] = out[1] = out[2] = out[3] = 0;
            break;
        default:
        case 2: /* one */
        case 7: /* destination alpha (the 16-bit buffers have none: 1) */
            out[0] = out[1] = out[2] = out[3] = 255;
            break;
        case 3:
            memcpy(out, src, 4 * sizeof(int));
            break;
        case 4:
            for (int i = 0; i < 4; i++)
                out[i] = 255 - src[i];
            break;
        case 5:
        case 12:
            out[0] = out[1] = out[2] = out[3] = sa;
            break;
        case 6:
        case 13:
            out[0] = out[1] = out[2] = out[3] = 255 - sa;
            break;
        case 8: /* inverse destination alpha */
            out[0] = out[1] = out[2] = out[3] = 0;
            break;
        case 9:
            memcpy(out, dst, 4 * sizeof(int));
            break;
        case 10:
            for (int i = 0; i < 4; i++)
                out[i] = 255 - dst[i];
            break;
        case 11: /* source alpha saturate */
            out[0] = out[1] = out[2] = MIN(sa, 255 - dst[3]);
            out[3]                   = 255;
            break;
    }
}

typedef struct i3d_raster_t {
    i81x_3d_t         *r;  /* setup only */
    const i3d_state_t *s;  /* sv */
    i3d_state_t        sv; /* the state it was made under */
    i3d_map_t          map[2];
    int                ntex;
    int                tex_on[2];
    uint32_t           cbase, cpitch;
    uint32_t           zbase, zpitch;
    int                cbpp;
    int                cx0, cy0, cx1, cy1; /* the clip rectangle, inclusive */
    int                need_lod[2];        /* per coordinate set: the LOD matters */
    int                need_spec, need_fog;
} i3d_raster_t;

static void i3d_frag(const i3d_raster_t *rs, int bay, const float *a0, const float *ax, const float *ay, float dx, float dy,
                     i3d_frag_t *fr);
static int  i3d_tri(i81x_3d_t *r, float x0, float y0, const float *c, const float *dx, const float *dy);
static void i3d_tri_aa(i81x_3d_t *r, int ti, int aa, float ne[3][3], float iw);
static void i3d_span(i81x_3d_t *r, int y, int x0, int x1, int ti);
static int  i3d_inside(float e[3][3], const int *tl, float fx, float fy);

/* The pixel pipeline for screen pixel (x, y). */
/* Colour dither: the PRM gives no pattern; a 4x4 ordered one (Bayer) adds up
   to 15/16 of the step the destination keeps. */
static const int i3d_bayer[4][4] = {
    { 0, 8, 2, 10 },
    { 12, 4, 14, 6 },
    { 3, 11, 1, 9 },
    { 15, 7, 13, 5 }
};

static int
i3d_dith(int v, int bits, int b)
{
    v += (b << (8 - bits)) >> 4;
    return (v > 255) ? 255 : v;
}

/* 4:2:2 destinations (formats 4-7, PRM 13.25): each pixel pair is a DWord;
   the byte of Y0 (Y1 is two on), Cb and Cr, by format - 4. */
static const int i3d_422_y[4]  = { 1, 0, 0, 1 }; /* UYVY, YUYV, YVYU, VYUY */
static const int i3d_422_cb[4] = { 0, 1, 3, 2 };
static const int i3d_422_cr[4] = { 2, 3, 1, 0 };

/* A 4:2:2 destination pixel as RGB (the maps' conversion). */
static void
i3d_rd422(i3d_ctx_t *r, int dfmt, uint32_t pair, int odd, int *rgb)
{
    const int f  = dfmt - 4;
    const int yy = i3d_rd8(r, pair + i3d_422_y[f] + (odd ? 2 : 0)) - 16;
    const int cb = i3d_rd8(r, pair + i3d_422_cb[f]) - 128;
    const int cr = i3d_rd8(r, pair + i3d_422_cr[f]) - 128;

    rgb[0] = i3d_clamp255((298 * yy + 409 * cr + 128) >> 8);
    rgb[1] = i3d_clamp255((298 * yy - 100 * cb - 208 * cr + 128) >> 8);
    rgb[2] = i3d_clamp255((298 * yy + 516 * cb + 128) >> 8);
}

/* RGB to YCrCb (ITU-R BT.601), written as the channel select says: all (the
   pixel's Y and its chroma: Cb on even pixels, Cr on odd), Y, Cr or Cb. */
static void
i3d_wr422(i3d_ctx_t *r, int dfmt, int sel, uint32_t pair, int odd, const int *rgb)
{
    const int f  = dfmt - 4;
    const int yy = ((66 * rgb[0] + 129 * rgb[1] + 25 * rgb[2] + 128) >> 8) + 16;
    const int cb = ((-38 * rgb[0] - 74 * rgb[1] + 112 * rgb[2] + 128) >> 8) + 128;
    const int cr = ((112 * rgb[0] - 94 * rgb[1] - 18 * rgb[2] + 128) >> 8) + 128;

    if (sel <= 1)
        i3d_wr8(r, pair + i3d_422_y[f] + (odd ? 2 : 0), yy);
    if (((sel == 0) && odd) || (sel == 2))
        i3d_wr8(r, pair + i3d_422_cr[f], cr);
    if (((sel == 0) && !odd) || (sel == 3))
        i3d_wr8(r, pair + i3d_422_cb[f], cb);
}

static void
i3d_pixel(i3d_ctx_t *r, const i3d_raster_t *rs, int x, int y, const float *a0, const float *ax, const float *ay, float dx,
          float dy, int cov)
{
    const i3d_state_t *s = rs->s;
    uint32_t           zaddr = 0;
    uint32_t           caddr;
    int                z16   = 0;
    int                col[4], spec[4], tex[2][4], cur[4], acc[4];
    int                key = 0;
    int                line;
    i3d_frag_t         frag;
    const i3d_frag_t  *fr = &frag;

    r->st_pix++;
    if (s->stip_en && !((s->stip >> (((y & 3) << 2) + (x & 3))) & 1))
        return;

    line = s->vstride ? ((y << 1) + s->voff) : y;

    /* Z, before the rest of the fragment is worked out. */
    if (s->z_en || s->z_write) {
        float z = a0[AT_Z] + ax[AT_Z] * dx + ay[AT_Z] * dy;

        if (z < 0.0f)
            z = 0.0f;
        if (z > 1.0f)
            z = 1.0f;
        z16 = i3d_f2i(z * 65535.0f + 0.5f);
        z16 += s->zbias;
        z16   = (z16 < 0) ? 0 : ((z16 > 65535) ? 65535 : z16);
        zaddr = rs->zbase + (uint32_t) line * rs->zpitch + (uint32_t) x * 2;
        if (s->z_en && !i3d_cmp(s->zfunc, z16, (int) i3d_rd16(r, zaddr))) {
            r->st_zf++;
            return;
        }
    }
    i3d_frag(rs, i3d_bayer[y & 3][x & 3], a0, ax, ay, dx, dy, &frag);

    col[0] = fr->r;
    col[1] = fr->g;
    col[2] = fr->b;
    col[3] = fr->a;
    if (s->mono)
        col[0] = col[1] = col[2];
    spec[0] = fr->sr;
    spec[1] = fr->sg;
    spec[2] = fr->sb;
    spec[3] = 255;
    if (!s->spec_rgb)
        spec[0] = spec[1] = spec[2];

    /* The mapping engine: texel 0 decides the colour/chroma key. */
    memset(tex, 0, sizeof(tex));
    for (int t = 0; t < 2; t++) {
        if (rs->tex_on[t]) {
            const int      m  = s->tex_map[t];
            const int      cs = s->tex_cs[t];
            int            k  = 0;
            const uint32_t v  = i3d_sample(r, s, &rs->map[m], m, cs, fr->tc[cs][0], fr->tc[cs][1], fr->lod[cs], &k);

            tex[t][0] = (v >> 16) & 0xff;
            tex[t][1] = (v >> 8) & 0xff;
            tex[t][2] = v & 0xff;
            tex[t][3] = v >> 24;
            if (!t)
                key = k;
        }
    }
    if (key) {
        if (s->kill)
            return;
        tex[0][3] = 0;
    }

    /* The blend stages. */
    memcpy(cur, col, sizeof(cur));
    memset(acc, 0, sizeof(acc));
    for (int st = 0; st < 3; st++) {
        int a1[3], a2[3], out[4];
        int aa1, aa2;
        int ao = s->a_op[st] ? s->a_op[st] : 1;

        if (!s->c_op[st])
            break;
        i3d_carg(s, st, 0, col, spec, tex[0], tex[1], cur, acc, a1);
        i3d_carg(s, st, 1, col, spec, tex[0], tex[1], cur, acc, a2);
        for (int i = 0; i < 3; i++)
            out[i] = i3d_blend_op(s->c_op[st], a1[i], a2[i], col[3], s->factor >> 24, tex[0][3], tex[1][3], tex[0][i],
                                  tex[1][i]);
        aa1 = i3d_aarg(s, st, 0, col, tex[0], tex[1], cur);
        aa2 = i3d_aarg(s, st, 1, col, tex[0], tex[1], cur);
        if (ao >= 0x12)
            ao = 1;
        out[3] = i3d_blend_op(ao, aa1, aa2, col[3], s->factor >> 24, tex[0][3], tex[1][3], 0, 0);
        memcpy(s->c_acc[st] ? acc : cur, out, sizeof(out));
    }

    /* Specular, then fog. */
    if (s->spec_en) {
        for (int i = 0; i < 3; i++)
            cur[i] = i3d_clamp255(cur[i] + spec[i]);
    }
    if (s->fog_en) {
        const int f    = fr->f;
        const int fc[3] = { (int) (s->fog_color >> 16) & 0xff, (int) (s->fog_color >> 8) & 0xff, (int) s->fog_color & 0xff };

        for (int i = 0; i < 3; i++)
            cur[i] = i3d_mul(cur[i], f) + i3d_mul(fc[i], 255 - f);
    }

    /* Anti-aliasing: the edge coverage scales the alpha (PRM 13.26). */
    if (cov < 255)
        cur[3] = i3d_mul(cur[3], cov);

    if (s->atest_en && !i3d_cmp(s->afunc, cur[3], s->aref)) {
        r->st_af++;
        return;
    }
    r->st_wr++;

    caddr = rs->cbase + (uint32_t) line * rs->cpitch + (uint32_t) x * rs->cbpp;

    if (s->fb_write) {
        uint32_t d = 0;
        int      dst[4];
        int      out[3];

        if (s->blend_en) {
            int sf[4], df[4];

            if (s->dfmt >= 4)
                i3d_rd422(r, s->dfmt, caddr - (x & 1) * 2, x & 1, dst);
            else if (rs->cbpp == 2) {
                const uint32_t pix  = i3d_rd16(r, caddr);
                const uint32_t argb = i3d_conv16((s->dfmt == 1) ? 1 : 0, pix | ((s->dfmt == 1) ? 0x8000 : 0));

                dst[0] = (argb >> 16) & 0xff;
                dst[1] = (argb >> 8) & 0xff;
                dst[2] = argb & 0xff;
            } else
                dst[0] = dst[1] = dst[2] = i3d_rd8(r, caddr);
            dst[3] = 255;
            i3d_factor(s->src_blend, cur, dst, cur[3], sf);
            if ((s->src_blend == 12) || (s->src_blend == 13))
                i3d_factor(s->src_blend == 12 ? 6 : 5, cur, dst, cur[3], df);
            else
                i3d_factor(s->dst_blend, cur, dst, cur[3], df);
            for (int i = 0; i < 3; i++)
                out[i] = i3d_clamp255(i3d_mul(cur[i], sf[i]) + i3d_mul(dst[i], df[i]));
        } else {
            for (int i = 0; i < 3; i++)
                out[i] = cur[i];
        }

        switch (s->dfmt) {
            case 0: /* 8-bit */
                i3d_wr8(r, caddr, out[2]);
                break;
            case 1: /* RGB 555 */
                if (s->dith) {
                    const int b = i3d_bayer[line & 3][x & 3];

                    for (int i = 0; i < 3; i++)
                        out[i] = i3d_dith(out[i], 5, b);
                }
                d = ((out[0] >> 3) << 10) | ((out[1] >> 3) << 5) | (out[2] >> 3);
                i3d_wr16(r, caddr, d);
                break;
            case 2: /* RGB 565 */
            case 3: /* reserved (ARGB 8888): as 565 */
                if (s->dith) {
                    const int b = i3d_bayer[line & 3][x & 3];

                    out[0] = i3d_dith(out[0], 5, b);
                    out[1] = i3d_dith(out[1], 6, b);
                    out[2] = i3d_dith(out[2], 5, b);
                }
                d = ((out[0] >> 3) << 11) | ((out[1] >> 2) << 5) | (out[2] >> 3);
                i3d_wr16(r, caddr, d);
                break;
            default: /* 4:2:2 */
                i3d_wr422(r, s->dfmt, s->ch422, caddr - (x & 1) * 2, x & 1, out);
                break;
        }
    }

    if (s->z_write)
        i3d_wr16(r, zaddr, z16);
}

/* ----------------------------------------------------------- rasterizing */


static void
i3d_attrs(const i3d_state_t *s, const i3d_vtx_t *v, const i3d_vtx_t *pv, float *a, int zb)
{
    const uint32_t dc = s->flat_col ? pv->diffuse : v->diffuse;
    const uint32_t da = s->flat_a ? pv->diffuse : v->diffuse;
    const uint32_t sc = s->flat_spec ? pv->spec : v->spec;
    const uint32_t fg = s->flat_fog ? pv->spec : v->spec;
    const float    w  = v->rhw;

    a[AT_Z]  = v->z + (zb ? pv->zbias : 0.0f);
    a[AT_W]  = w;
    a[AT_R]  = (float) ((dc >> 16) & 0xff);
    a[AT_G]  = (float) ((dc >> 8) & 0xff);
    a[AT_B]  = (float) (dc & 0xff);
    a[AT_A]  = (float) (da >> 24);
    a[AT_SR] = (float) ((sc >> 16) & 0xff);
    a[AT_SG] = (float) ((sc >> 8) & 0xff);
    a[AT_SB] = (float) (sc & 0xff);
    a[AT_F]  = (float) (fg >> 24);
    a[AT_U0] = v->tc[0][0] * w;
    a[AT_V0] = v->tc[0][1] * w;
    a[AT_U1] = v->tc[1][0] * w;
    a[AT_V1] = v->tc[1][1] * w;
}

/* log2 to about 0.005, from the float's exponent and a quadratic on its
   mantissa. */
static inline float
i3d_log2f(float x)
{
    union {
        float    f;
        uint32_t i;
    } u;
    float e, m;

    u.f = x;
    e   = (float) ((int) ((u.i >> 23) & 0xff) - 128);
    u.i = (u.i & 0x007fffff) | 0x3f800000;
    m   = u.f;
    return e + m * (-0.34484843f * m + 2.02466578f) - 0.67487759f;
}

static inline int
i3d_clampi(float f)
{
    const int i = i3d_f2i(f + 0.5f);

    return (i < 0) ? 0 : ((i > 255) ? 255 : i);
}

/* Alpha, fog and specular dither (BOOLEAN_ENA_2): the interpolated value
   rounded with the 4x4 pattern's offset (0-15/16) instead of a half, so the
   fraction the 8 bits lose is spread over the pattern. */
static inline int
i3d_clampd(float f, int bay)
{
    const int i = i3d_f2i(f + (float) bay * 0.0625f);

    return (i < 0) ? 0 : ((i > 255) ? 255 : i);
}

/* The fragment at (px, py) (vertex space) from the planes. */
static void
i3d_frag(const i3d_raster_t *rs, int bay, const float *a0, const float *ax, const float *ay, float dx, float dy, i3d_frag_t *fr)
{
    float at[I3D_NATTR];
    float w;
    const int na = rs->ntex ? I3D_NATTR : (AT_F + 1);

    for (int i = 0; i < na; i++)
        at[i] = a0[i] + ax[i] * dx + ay[i] * dy;

    fr->z  = at[AT_Z];
    fr->r  = i3d_clampi(at[AT_R]);
    fr->g  = i3d_clampi(at[AT_G]);
    fr->b  = i3d_clampi(at[AT_B]);
    fr->a  = rs->s->dith_a ? i3d_clampd(at[AT_A], bay) : i3d_clampi(at[AT_A]);
    if (rs->need_spec) {
        if (rs->s->dith_s) {
            fr->sr = i3d_clampd(at[AT_SR], bay);
            fr->sg = i3d_clampd(at[AT_SG], bay);
            fr->sb = i3d_clampd(at[AT_SB], bay);
        } else {
            fr->sr = i3d_clampi(at[AT_SR]);
            fr->sg = i3d_clampi(at[AT_SG]);
            fr->sb = i3d_clampi(at[AT_SB]);
        }
    } else
        fr->sr = fr->sg = fr->sb = 0;
    fr->f = rs->need_fog ? (rs->s->dith_f ? i3d_clampd(at[AT_F], bay) : i3d_clampi(at[AT_F])) : 255;

    if (!rs->ntex)
        return;
    w = at[AT_W];
    if (w <= 1e-20f)
        w = 1e-20f;
    w = 1.0f / w;
    for (int cs = 0; cs < 2; cs++) {
        const int   iu = AT_U0 + cs * 2;
        const int   iv = iu + 1;
        const float u  = at[iu] * w;
        const float v  = at[iv] * w;
        float       dudx, dvdx, dudy, dvdy;
        int         m  = -1;
        float       sw = 1.0f, sh = 1.0f, rho;

        fr->tc[cs][0] = u;
        fr->tc[cs][1] = v;
        fr->lod[cs]   = 0.0f;
        if (!rs->need_lod[cs])
            continue;
        for (int t = 0; t < 2; t++) {
            if (rs->tex_on[t] && (rs->s->tex_cs[t] == cs))
                m = rs->s->tex_map[t];
        }
        if (m < 0)
            continue;
        /* d(U/W)/dx = (dU/dx - u dW/dx) / W */
        dudx = (ax[iu] - u * ax[AT_W]) * w;
        dvdx = (ax[iv] - v * ax[AT_W]) * w;
        dudy = (ay[iu] - u * ay[AT_W]) * w;
        dvdy = (ay[iv] - v * ay[AT_W]) * w;
        if (rs->s->cs_norm[cs]) {
            sw = (float) rs->map[m].w;
            sh = (float) rs->map[m].h;
        }
        rho = MAX((dudx * sw) * (dudx * sw) + (dvdx * sh) * (dvdx * sh), (dudy * sw) * (dudy * sw) + (dvdy * sh) * (dvdy * sh));
        fr->lod[cs] = (rho > 0.0f) ? (0.5f * i3d_log2f(rho)) : -16.0f;
    }
}

static void
i3d_planes(float x0, float y0, float x1, float y1, float x2, float y2, const float *a0, const float *a1, const float *a2,
           float *ax, float *ay)
{
    const float dx1 = x1 - x0, dy1 = y1 - y0;
    const float dx2 = x2 - x0, dy2 = y2 - y0;
    const float det = dx1 * dy2 - dx2 * dy1;
    const float id  = (det != 0.0f) ? (1.0f / det) : 0.0f;

    for (int i = 0; i < I3D_NATTR; i++) {
        const float d1 = a1[i] - a0[i];
        const float d2 = a2[i] - a0[i];

        ax[i] = (d1 * dy2 - d2 * dy1) * id;
        ay[i] = (d2 * dx1 - d1 * dx2) * id;
    }
}

static void
i3d_setup(i81x_3d_t *r, i3d_raster_t *rs)
{
    const i3d_state_t *s;

    rs->sv     = r->st[r->use];
    rs->s      = &rs->sv;
    s          = rs->s;
    rs->r      = r;
    rs->cbase  = r->dest_buf & 0x03fff000;
    rs->cpitch = 512u << (r->dest_buf & 3);
    rs->zbase  = r->z_buf & 0x03fff000;
    rs->zpitch = 512u << (r->z_buf & 3);
    rs->cbpp   = (s->dfmt == 0) ? 1 : 2;

    rs->cx0 = s->dr_xmin;
    rs->cy0 = s->dr_ymin;
    rs->cx1 = s->dr_xmax;
    rs->cy1 = s->dr_ymax;
    /* An empty drawing rectangle, all four edges 0, does not clip (inferred: the manual only says a rectangle
       must be wider and higher than 1 pixel. Intel's Windows driver writes the packet all zeros for its
       DirectDraw stretches, which draw anywhere on the surface; clipped, they never showed). */
    if (!(s->dr_xmin | s->dr_ymin | s->dr_xmax | s->dr_ymax)) {
        rs->cx1 = 2047;
        rs->cy1 = 2047;
    }
    if (s->sc_en) {
        rs->cx0 = MAX(rs->cx0, s->dr_ox + s->sc_xmin);
        rs->cy0 = MAX(rs->cy0, s->dr_oy + s->sc_ymin);
        rs->cx1 = MIN(rs->cx1, s->dr_ox + s->sc_xmax);
        rs->cy1 = MIN(rs->cy1, s->dr_oy + s->sc_ymax);
    }

    rs->ntex        = 0;
    rs->need_lod[0] = rs->need_lod[1] = 0;
    for (int t = 0; t < 2; t++) {
        rs->tex_on[t] = s->tex_en[t] && (s->vf_tc > 0);
        if (rs->tex_on[t]) {
            const int m = s->tex_map[t];

            rs->ntex++;
            i3d_map_setup(s, m, &rs->map[m]);
            /* The LOD picks a mip-map, or between the min and mag filters. */
            if ((s->mip[m] && rs->map[m].log2) || (!!s->min[m] != !!s->mag[m]))
                rs->need_lod[s->tex_cs[t]] = 1;
        }
    }
    rs->need_fog  = s->fog_en;
    rs->need_spec = s->spec_en;
    for (int st = 0; (st < 3) && s->c_op[st]; st++) {
        if ((s->c_a1[st] == 4) || (s->c_a2[st] == 4))
            rs->need_spec = 1;
    }
}

/* Beige: the engine's clocks a pixel, an estimate (Intel published no fill
   rates): one in the pipeline, one more for a second map and for each map
   filtered between mip levels; the memory, 64 bits a clock at about half
   efficiency, for the colour write, the depth read and write and a blend's
   colour read. The longer of the two. */
static double
i3d_cpp(const i3d_raster_t *rs)
{
    const i3d_state_t *s     = rs->s;
    double             pipe  = 1.0;
    double             bytes = rs->cbpp;
    double             mem;

    if (rs->ntex > 1)
        pipe += rs->ntex - 1;
    for (int t = 0; t < 2; t++) {
        if (rs->tex_on[t] && (s->mip[s->tex_map[t]] == 3))
            pipe += 1.0;
    }
    if (s->z_en)
        bytes += 2.0;
    if (s->z_write)
        bytes += 2.0;
    if (s->blend_en)
        bytes += rs->cbpp;
    mem = bytes / 4.0;
    return (mem > pipe) ? mem : pipe;
}

/* A deferred triangle's edges (the render threads find its spans). */
typedef struct i3d_tedge_t {
    float e[3][3];
    int   tl[3];
    int   minx, maxx;
} i3d_tedge_t;

/* A span value that marks a deferred triangle: y its first row, x1 its last. */
#define I3D_DEFER (-32768)

/* Row py's covered pixels [*px0, *px1] of a triangle (edges inside positive,
   tl their top-left ownership) within [minx, maxx]; 0 if none. */
static int
i3d_row(float e[3][3], const int *tl, int minx, int maxx, int py, int *px0, int *px1)
{
    const float fy = (float) py + 0.5f;
    float       lo = (float) minx;
    float       hi = (float) maxx;
    int         x0, x1;

    /* The row's span from the three edges (a pixel of slack each way; the
       exact test below decides). */
    for (int i = 0; i < 3; i++) {
        const float c = e[i][1] * fy + e[i][2];

        if (e[i][0] > 0.0f) {
            const float t = -c / e[i][0] - 1.5f;

            if (t > lo)
                lo = t;
        } else if (e[i][0] < 0.0f) {
            const float t = -c / e[i][0] + 0.5f;

            if (t < hi)
                hi = t;
        } else if (c < 0.0f)
            lo = hi + 1.0f;
    }
    if (lo > hi)
        return 0;
    x0 = MAX(minx, (int) floorf(lo));
    x1 = MIN(maxx, (int) ceilf(hi));

    /* Covered pixels are contiguous: the first and the last. */
    while ((x0 <= x1) && !i3d_inside(e, tl, (float) x0 + 0.5f, fy))
        x0++;
    while ((x1 >= x0) && !i3d_inside(e, tl, (float) x1 + 0.5f, fy))
        x1--;
    if (x0 > x1)
        return 0;
    *px0 = x0;
    *px1 = x1;
    return 1;
}

/* A triangle; pv the vertex giving the flat-shaded values. ccw_flip: the
   strip's alternate winding. */
static void
i3d_triangle(i3d_raster_t *rs, const i3d_vtx_t *v0, const i3d_vtx_t *v1, const i3d_vtx_t *v2, const i3d_vtx_t *pv,
             int flip)
{
    const i3d_state_t *s  = rs->s;
    const float        ox = (float) s->dr_ox + (float) s->hbias / 16.0f;
    const float        oy = (float) s->dr_oy + (float) s->vbias / 16.0f;
    float              x[3] = { v0->x + ox, v1->x + ox, v2->x + ox };
    float              y[3] = { v0->y + oy, v1->y + oy, v2->y + oy };
    float              a[3][I3D_NATTR], ax[I3D_NATTR], ay[I3D_NATTR];
    float              area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    int                cw;
    int                minx, maxx, miny, maxy;
    float              e[3][3]; /* edge i: A x + B y + C */
    int                tl[3];
    int                ti = -1; /* its triangle record, made with the first span */
    int                aam = 0; /* anti-aliased edges */
    float              ne[3][3];
    float              aiw = 0.0f;

    rs->r->clocks += I3D_CLK_PRIM;
    if (rs->r->trace && (rs->r->trace_tri < 400)) {
        rs->r->trace_tri++;
        pclog("i81x 3D: tri (%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f) w %.3f %.3f %.3f uv %.3f,%.3f %.3f,%.3f %.3f,%.3f dst %08X\n",
              x[0], y[0], x[1], y[1], x[2], y[2], v0->rhw, v1->rhw, v2->rhw, v0->tc[0][0], v0->tc[0][1], v1->tc[0][0],
              v1->tc[0][1], v2->tc[0][0], v2->tc[0][1], rs->r->dest_buf);
    }

    if (area == 0.0f)
        return;

    /* Screen y grows down: a positive area is clockwise on screen. */
    cw = (area > 0.0f) ^ flip;
    switch (s->cull) {
        case 2:
            if (cw)
                return;
            break;
        case 3:
            if (!cw)
                return;
            break;
        case 4:
            return;
        default:
            break;
    }

    i3d_attrs(s, v0, pv, a[0], s->vf_zoff);
    i3d_attrs(s, v1, pv, a[1], s->vf_zoff);
    i3d_attrs(s, v2, pv, a[2], s->vf_zoff);
    i3d_planes(x[0], y[0], x[1], y[1], x[2], y[2], a[0], a[1], a[2], ax, ay);

    minx = (int) floorf(MIN(MIN(x[0], x[1]), x[2]));
    maxx = (int) ceilf(MAX(MAX(x[0], x[1]), x[2]));
    miny = (int) floorf(MIN(MIN(y[0], y[1]), y[2]));
    maxy = (int) ceilf(MAX(MAX(y[0], y[1]), y[2]));
    /* Anti-aliasing: the edges enabled by the first vertex's flags (or all,
       Edge Flag Enable) blend over the polygon region width; the bounding
       box grows by the expansion value, which bounds the blended fringe. */
    if (s->aa_en) {
        aam = s->aa_ef ? 7 : (v0->ef & 7);
        if (aam) {
            minx -= s->aa_bbox;
            maxx += s->aa_bbox;
            miny -= s->aa_bbox;
            maxy += s->aa_bbox;
        }
    }
    minx = MAX(minx, rs->cx0);
    miny = MAX(miny, rs->cy0);
    maxx = MIN(maxx, rs->cx1);
    maxy = MIN(maxy, rs->cy1);
    if ((minx > maxx) || (miny > maxy))
        return;

    /* Edges oriented so the inside is positive. */
    for (int i = 0; i < 3; i++) {
        const int j = (i + 1) % 3;
        float     A = y[i] - y[j];
        float     B = x[j] - x[i];

        if (area < 0.0f) {
            A = -A;
            B = -B;
        }
        e[i][0] = A;
        e[i][1] = B;
        e[i][2] = -(A * x[i] + B * y[i]);
        /* Top-left rule: a top edge (horizontal, inside below) or a left
           edge (inside to the right) owns its pixels. */
        tl[i] = (A > 0.0f) || ((A == 0.0f) && (B > 0.0f));
    }
    if (aam) {
        const float w = 0.5f * (float) (1 << s->aa_pw);

        aiw = 1.0f / w;
        for (int i = 0; i < 3; i++) {
            const float len = sqrtf(e[i][0] * e[i][0] + e[i][1] * e[i][1]);

            if (!((aam >> i) & 1) || (len <= 0.0f)) {
                ne[i][0] = ne[i][1] = ne[i][2] = 0.0f;
                aam &= ~(1 << i);
                continue;
            }
            ne[i][0] = e[i][0] / len;
            ne[i][1] = e[i][1] / len;
            ne[i][2] = e[i][2] / len;
            /* The fringe: pixels up to half the width outside the edge. */
            e[i][2] += 0.5f * w * len;
            tl[i] = 1;
        }
    }

    /* The time: the pixels the area covers, at most the clipped box's (the
       same for every lane; the deferred spans are not counted here). */
    {
        const double px  = 0.5 * fabs((double) area);
        const double box = (double) (maxx - minx + 1) * (double) (maxy - miny + 1);

        rs->r->clocks += ((px < box) ? px : box) * rs->r->cpp;
    }

    /* On the CPU's render threads the spans are found by each thread for its
       own rows, from the edges (the setup's main cost). */
    if (rs->r->defer && !aam) {
        i3d_tedge_t *te;

        ti = i3d_tri(rs->r, x[0], y[0], a[0], ax, ay);
        if (ti < 0)
            return;
        te = &rs->r->tedge[ti];
        memcpy(te->e, e, sizeof(te->e));
        memcpy(te->tl, tl, sizeof(te->tl));
        te->minx = minx;
        te->maxx = maxx;
        rs->r->span_charge = 0;
        i3d_span(rs->r, miny, I3D_DEFER, maxy, ti);
        rs->r->span_charge = 1;
        return;
    }

    rs->r->span_charge = 0;
    for (int py = miny; py <= maxy; py++) {
        int x0, x1;

        if (!i3d_row(e, tl, minx, maxx, py, &x0, &x1))
            continue;
        if (ti < 0) {
            ti = i3d_tri(rs->r, x[0], y[0], a[0], ax, ay);
            if (ti < 0)
                return;
            if (aam)
                i3d_tri_aa(rs->r, ti, aam, ne, aiw);
        }
        i3d_span(rs->r, py, x0, x1 + 1, ti);
    }
    rs->r->span_charge = 1;
}

/* An axis-aligned rectangle given by three corners (PRM 13.1.1). */
static void
i3d_rect(i3d_raster_t *rs, const i3d_vtx_t *v0, const i3d_vtx_t *v1, const i3d_vtx_t *v2)
{
    const i3d_state_t *s  = rs->s;
    const float        ox = (float) s->dr_ox + (float) s->hbias / 16.0f;
    const float        oy = (float) s->dr_oy + (float) s->vbias / 16.0f;
    float              x[3] = { v0->x + ox, v1->x + ox, v2->x + ox };
    float              y[3] = { v0->y + oy, v1->y + oy, v2->y + oy };
    float              a[3][I3D_NATTR], ax[I3D_NATTR], ay[I3D_NATTR];
    int                minx, maxx, miny, maxy;

    rs->r->clocks += I3D_CLK_PRIM;
    int                ti;

    i3d_attrs(s, v0, v2, a[0], s->vf_zoff);
    i3d_attrs(s, v1, v2, a[1], s->vf_zoff);
    i3d_attrs(s, v2, v2, a[2], s->vf_zoff);
    i3d_planes(x[0], y[0], x[1], y[1], x[2], y[2], a[0], a[1], a[2], ax, ay);

    /* Pixel centres in [min, max). */
    minx = (int) ceilf(MIN(MIN(x[0], x[1]), x[2]) - 0.5f);
    maxx = (int) ceilf(MAX(MAX(x[0], x[1]), x[2]) - 0.5f) - 1;
    miny = (int) ceilf(MIN(MIN(y[0], y[1]), y[2]) - 0.5f);
    maxy = (int) ceilf(MAX(MAX(y[0], y[1]), y[2]) - 0.5f) - 1;
    minx = MAX(minx, rs->cx0);
    miny = MAX(miny, rs->cy0);
    maxx = MIN(maxx, rs->cx1);
    maxy = MIN(maxy, rs->cy1);

    if ((minx > maxx) || (miny > maxy))
        return;
    ti = i3d_tri(rs->r, x[0], y[0], a[0], ax, ay);
    if (ti < 0)
        return;
    for (int py = miny; py <= maxy; py++)
        i3d_span(rs->r, py, minx, maxx + 1, ti);
}

/* A line, a pixel wide per half-unit of the line width (at least one). */
static void
i3d_line(i3d_raster_t *rs, const i3d_vtx_t *v0, const i3d_vtx_t *v1, const i3d_vtx_t *pv)
{
    const i3d_state_t *s  = rs->s;
    const float        ox = (float) s->dr_ox + (float) s->hbias / 16.0f;
    const float        oy = (float) s->dr_oy + (float) s->vbias / 16.0f;
    const float        x0 = v0->x + ox, y0 = v0->y + oy;
    const float        x1 = v1->x + ox, y1 = v1->y + oy;
    const float        dx = x1 - x0, dy = y1 - y0;
    const int          xmaj = fabsf(dx) >= fabsf(dy);
    const float        len  = xmaj ? fabsf(dx) : fabsf(dy);
    const int          wid  = MAX(1, (s->line_w + 1) >> 1);
    float              a0[I3D_NATTR], a1[I3D_NATTR];
    const int          steps = (int) (len + 0.5f);
    /* Anti-aliasing: pixels across the line out to half the line region
       width past its edges, each with its coverage in its alpha. */
    const int          aal   = s->aa_en && (s->aa_ef || (v0->ef & 1));
    const float        lw    = 0.5f * (float) (1 << s->aa_lw);
    const int          ext   = aal ? (int) ceilf(0.5f * lw) : 0;

    rs->r->clocks += I3D_CLK_PRIM;
    if (steps <= 0)
        return;
    i3d_attrs(s, v0, pv, a0, s->vf_zoff);
    i3d_attrs(s, v1, pv, a1, s->vf_zoff);

    /* The last pixel is left out, as in D3D. */
    for (int i = 0; i < steps; i++) {
        const float t  = ((float) i + 0.5f) / len;
        const float fx = x0 + dx * t;
        const float fy = y0 + dy * t;
        float       at[I3D_NATTR], zero[I3D_NATTR];
        int         ti = -1;

        for (int k = 0; k < I3D_NATTR; k++) {
            at[k]   = a0[k] + (a1[k] - a0[k]) * t;
            zero[k] = 0.0f;
        }
        for (int w = -ext; w < (wid + ext); w++) {
            const int px = (int) floorf(fx) + (xmaj ? 0 : (w - wid / 2));
            const int py = (int) floorf(fy) + (xmaj ? (w - wid / 2) : 0);

            if ((px < rs->cx0) || (px > rs->cx1) || (py < rs->cy0) || (py > rs->cy1))
                continue;
            if (aal) {
                /* Distance across from the line's centre to the pixel's. */
                const float c   = xmaj ? ((float) py + 0.5f - fy) : ((float) px + 0.5f - fx);
                const float out = fabsf(c) - 0.5f * (float) wid;
                float       k   = 0.5f - out / lw;
                float       ac[I3D_NATTR];
                int         tp;

                k = (k < 0.0f) ? 0.0f : ((k > 1.0f) ? 1.0f : k);
                if (k <= 0.0f)
                    continue;
                memcpy(ac, at, sizeof(ac));
                ac[AT_A] = at[AT_A] * k;
                tp       = i3d_tri(rs->r, 0.0f, 0.0f, ac, zero, zero);
                if (tp < 0)
                    return;
                i3d_span(rs->r, py, px, px + 1, tp);
                continue;
            }
            if (ti < 0) {
                ti = i3d_tri(rs->r, 0.0f, 0.0f, at, zero, zero);
                if (ti < 0)
                    return;
            }
            i3d_span(rs->r, py, px, px + 1, ti);
        }
    }
}

/* ------------------------------------------------------------------ batch */

static int  i3d_gpu_shade(i81x_3d_t *r);
static void i3d_gpu_wait(i81x_3d_t *r, uint32_t lo, uint32_t hi);
static int  i3d_gpu_verify(i81x_3d_t *r);

static inline double
i3d_now_ns(void)
{
    struct timespec ts;

    timespec_get(&ts, TIME_UTC);
    return (double) ts.tv_sec * 1e9 + (double) ts.tv_nsec;
}

/* The work is split as the RIVA TNT's and the Rage 128's is:

     state    The state instructions set the current state variables.
              Before a primitive the current state is frozen into a draw
              state (i3d_raster_t): its own copy of the state, the
              surfaces resolved, the clip, the maps, what the pixels
              need. A new one is made when the state, the buffers or the
              context changed since the last.
     setup    On the submitting thread: vertices to screen space, culling,
              attributes to plane equations (a triangle record), and one
              span per row of the pixels each primitive covers.
     shading  At a flush (i3d_flush): every span in submission order,
              each pixel through the pixel pipeline (i3d_pixel).

   A batch is flushed before anything that must see its pixels or change
   what they read: a 2D instruction, CPU access through the aperture to
   bytes its draw states draw into or sample (i81x_3d_touch), GTT and
   fence changes, the start of a frame on the display (i81x_3d_vblank),
   a full batch. */

static int
i3d_inside(float e[3][3], const int *tl, float fx, float fy)
{
    for (int i = 0; i < 3; i++) {
        const float d = e[i][0] * fx + e[i][1] * fy + e[i][2];

        if ((d < 0.0f) || ((d == 0.0f) && !tl[i]))
            return 0;
    }
    return 1;
}

typedef struct i3d_tri_t {
    int   ds;     /* its draw state */
    float x0, y0; /* the plane origin, screen space */
    float c[I3D_NATTR], dx[I3D_NATTR], dy[I3D_NATTR];
    int   aa;       /* anti-aliased edges (bit i: vertex i to i + 1) */
    float ne[3][3]; /* their equations, distance in pixels, inside positive */
    float iw;       /* 1 / the region width */
} i3d_tri_t;

/* The coverage of the pixel centred at (fx, fy), 0-255: per enabled edge the
   distance d gives clamp(d / width + 1/2), the product of them all. */
static int
i3d_cov(const i3d_tri_t *t, float fx, float fy)
{
    float c = 1.0f;

    for (int i = 0; i < 3; i++) {
        if ((t->aa >> i) & 1) {
            const float d = t->ne[i][0] * fx + t->ne[i][1] * fy + t->ne[i][2];
            float       k = d * t->iw + 0.5f;

            k = (k < 0.0f) ? 0.0f : ((k > 1.0f) ? 1.0f : k);
            c = c * k;
        }
    }
    return i3d_f2i(c * 255.0f + 0.5f);
}

/* Anti-aliasing data for triangle record ti. */
static void
i3d_tri_aa(i81x_3d_t *r, int ti, int aa, float ne[3][3], float iw)
{
    i3d_tri_t *t = &r->tris[ti];

    t->aa = aa;
    memcpy(t->ne, ne, sizeof(t->ne));
    t->iw = iw;
}

typedef struct i3d_span_t {
    int16_t  y, x0, x1; /* x1 exclusive */
    uint16_t tri;
} i3d_span_t;

/* A byte range [lo, hi) into a list, merged with those it meets. */
static void
i3d_range_add(uint32_t *rl, uint32_t *rh, int *n, uint32_t lo, uint32_t hi)
{
    if (hi <= lo)
        return;
    for (int i = 0; i < *n; i++) {
        if ((lo <= rh[i]) && (hi >= rl[i])) {
            rl[i] = MIN(rl[i], lo);
            rh[i] = MAX(rh[i], hi);
            return;
        }
    }
    if (*n < I3D_RANGES) {
        rl[*n] = lo;
        rh[*n] = hi;
        (*n)++;
    } else {
        /* Out of entries: the last one grows over the gap. */
        rl[I3D_RANGES - 1] = MIN(rl[I3D_RANGES - 1], lo);
        rh[I3D_RANGES - 1] = MAX(rh[I3D_RANGES - 1], hi);
    }
}

static int
i3d_range_meets(const uint32_t *rl, const uint32_t *rh, int n, uint32_t lo, uint32_t hi)
{
    for (int i = 0; i < n; i++) {
        if ((lo < rh[i]) && (hi > rl[i]))
            return 1;
    }
    return 0;
}

/* A byte range the batch draws into (wr) or only samples, kept for
   i81x_3d_touch and the render threads' rules. */
static void
i3d_range(i81x_3d_t *r, uint32_t lo, uint32_t hi, int wr)
{
    i3d_range_add(r->rng_lo, r->rng_hi, &r->nrng, lo, hi);
    if (wr)
        i3d_range_add(r->wr_lo, r->wr_hi, &r->nwr, lo, hi);
}

/* The spans of row set id of n (n 1: all), in submission order. */
static void
i3d_shade(i81x_3d_t *r, i3d_ctx_t *ctx, int id, int n)
{
    i3d_tlb_flush(ctx);
    for (int i = 0; i < r->nspans; i++) {
        const i3d_span_t   *sp = &r->spans[i];
        const i3d_tri_t    *t;
        const i3d_raster_t *rs;
        float               dy;

        t  = &r->tris[sp->tri];
        rs = &r->ds[t->ds];
        if (sp->x0 == I3D_DEFER) {
            i3d_tedge_t *te = &r->tedge[sp->tri];

            for (int py = sp->y; py <= sp->x1; py++) {
                int x0, x1;

                if ((n > 1) && (((unsigned) py % (unsigned) n) != (unsigned) id))
                    continue;
                if (!i3d_row(te->e, te->tl, te->minx, te->maxx, py, &x0, &x1))
                    continue;
                dy = (float) py + 0.5f - t->y0;
                for (int px = x0; px <= x1; px++)
                    i3d_pixel(ctx, rs, px, py, t->c, t->dx, t->dy, (float) px + 0.5f - t->x0, dy, 255);
            }
            continue;
        }
        if ((n > 1) && (((unsigned) sp->y % (unsigned) n) != (unsigned) id))
            continue;
        dy = (float) sp->y + 0.5f - t->y0;
        for (int px = sp->x0; px < sp->x1; px++)
            i3d_pixel(ctx, rs, px, sp->y, t->c, t->dx, t->dy, (float) px + 0.5f - t->x0, dy,
                      t->aa ? i3d_cov(t, (float) px + 0.5f, (float) sp->y + 0.5f) : 255);
    }
}

static void
i3d_worker(void *priv)
{
    i3d_worker_t *w = (i3d_worker_t *) priv;
    i81x_3d_t    *r = w->r;

    for (;;) {
        thread_wait_event(w->wake, -1);
        thread_reset_event(w->wake);
        if (!r->run)
            break;
        i3d_shade(r, &w->ctx, w->id, r->nthreads);
        thread_set_event(w->done);
    }
}

/* The bytes of the batch's ranges, to (out 1) or from a buffer. */
static size_t
i3d_ranges_copy(i81x_3d_t *r, uint8_t *buf, int out)
{
    size_t o = 0;

    for (int i = 0; i < r->nrng; i++) {
        uint32_t ga = r->rng_lo[i];

        while (ga < r->rng_hi[i]) {
            uint32_t run;
            uint8_t *p = i81x_ga_map(r->gfx, ga, &run);
            uint32_t n = MIN(run, r->rng_hi[i] - ga);

            if (buf && p) {
                if (out)
                    memcpy(buf + o, p, n);
                else {
                    memcpy(p, buf + o, n);
                    if (r->dirty)
                        r->dirty[(ga >> 12) & 0x3fff] = 1;
                }
            }
            o += n;
            ga += n;
        }
    }
    return o;
}

/* Shade on the render threads; with verify, again serially, compared. */
static void
i3d_shade_parallel(i81x_3d_t *r)
{
    uint8_t *snap = NULL, *par = NULL;
    size_t   len  = 0;

    if (r->verify) {
        len  = i3d_ranges_copy(r, NULL, 1);
        snap = (uint8_t *) malloc(len);
        par  = (uint8_t *) malloc(len);
        if (snap && par)
            i3d_ranges_copy(r, snap, 1);
    }
    for (int i = 1; i < r->nthreads; i++) {
        r->workers[i].ctx.st_pix = r->workers[i].ctx.st_wr = r->workers[i].ctx.st_zf = r->workers[i].ctx.st_af = 0;
        thread_set_event(r->workers[i].wake);
    }
    i3d_shade(r, &r->ctx, 0, r->nthreads);
    for (int i = 1; i < r->nthreads; i++) {
        thread_wait_event(r->workers[i].done, -1);
        thread_reset_event(r->workers[i].done);
        r->ctx.st_pix += r->workers[i].ctx.st_pix;
        r->ctx.st_wr += r->workers[i].ctx.st_wr;
        r->ctx.st_zf += r->workers[i].ctx.st_zf;
        r->ctx.st_af += r->workers[i].ctx.st_af;
    }
    if (snap && par) {
        i3d_ctx_t vc;
        size_t    bad = 0, first = 0;

        i3d_ranges_copy(r, par, 1);
        i3d_ranges_copy(r, snap, 0);
        memset(&vc, 0, sizeof(vc));
        vc.gfx = r->gfx;
        i3d_shade(r, &vc, 0, 1);
        i3d_ranges_copy(r, snap, 1); /* the serial result */
        for (size_t i = 0; i < len; i++) {
            if (snap[i] != par[i]) {
                if (!bad)
                    first = i;
                bad++;
            }
        }
        r->v_flushes++;
        if (bad) {
            r->v_bad++;
            pclog("i81x 3D verify: flush %u: %u of %u bytes differ (first at range offset %u), %d spans; serial kept\n",
                  r->v_flushes, (unsigned) bad, (unsigned) len, (unsigned) first, r->nspans);
        } else if (!(r->v_flushes % 500))
            pclog("i81x 3D verify: %u flushes compared, %u differed\n", r->v_flushes, r->v_bad);
    }
    free(snap);
    free(par);
}

/* The GPU's result compared with the serial CPU's, which is kept. */
static int
i3d_gpu_verify(i81x_3d_t *r)
{
    uint8_t  *snap, *gpu;
    size_t    len, bad = 0, first = 0;
    i3d_ctx_t vc;

    i3d_gpu_wait(r, 0, 0xffffffff);
    len  = i3d_ranges_copy(r, NULL, 1);
    snap = (uint8_t *) malloc(len);
    gpu  = (uint8_t *) malloc(len);
    if (!snap || !gpu) {
        free(snap);
        free(gpu);
        return i3d_gpu_shade(r);
    }
    i3d_ranges_copy(r, snap, 1);
    if (!i3d_gpu_shade(r)) {
        free(snap);
        free(gpu);
        return 0;
    }
    i3d_gpu_wait(r, 0, 0xffffffff);
    i3d_ranges_copy(r, gpu, 1);
    i3d_ranges_copy(r, snap, 0);
    memset(&vc, 0, sizeof(vc));
    vc.gfx   = r->gfx;
    vc.dirty = r->dirty;
    i3d_shade(r, &vc, 0, 1);
    i3d_ranges_copy(r, snap, 1);
    for (size_t i = 0; i < len; i++) {
        if (snap[i] != gpu[i]) {
            if (!bad)
                first = i;
            bad++;
        }
    }
    r->v_flushes++;
    if (bad) {
        r->v_bad++;
        pclog("i81x 3D verify (GPU): flush %u: %u of %u bytes differ (first at range offset %u: GPU %02X, CPU %02X), %d spans\n",
              r->v_flushes, (unsigned) bad, (unsigned) len, (unsigned) first, gpu[first], snap[first], r->nspans);
    } else if (!(r->v_flushes % 500))
        pclog("i81x 3D verify (GPU): %u flushes compared, %u differed\n", r->v_flushes, r->v_bad);
    free(snap);
    free(gpu);
    return 1;
}

static void
i3d_flush(i81x_3d_t *r)
{
    if (!r->nspans) {
        r->nds = r->ntris = r->nrng = r->nwr = 0;
        r->serial = r->lay_set = 0;
        r->ds_dirty = 1;
        return;
    }
    const double t0 = r->trace ? i3d_now_ns() : 0.0;

    if (r->gpu && !r->serial && (r->verify ? i3d_gpu_verify(r) : i3d_gpu_shade(r))) {
        /* in flight: its bytes come back at a sync point */
    } else {
        /* The CPU reads and writes memory: the GPU's batches first. */
        if (r->gpu)
            i3d_gpu_wait(r, 0, 0xffffffff);
        if ((r->nthreads > 1) && !r->serial)
            i3d_shade_parallel(r);
        else
            i3d_shade(r, &r->ctx, 0, 1);
    }
    r->nds = r->ntris = r->nspans = r->nrng = r->nwr = 0;
    r->serial = r->lay_set = 0;
    r->ds_dirty = 1;
    if (r->trace) {
        r->st_ns += i3d_now_ns() - t0;
        r->st_shade_ns += i3d_now_ns() - t0;
    }
}

/* The draw state for the next primitive: the current one, or a new one if
   anything changed. 0 if none can be made. */
static int
i3d_draw_state(i81x_3d_t *r)
{
    i3d_raster_t *rs;
    i3d_raster_t  tmp;
    uint32_t      c_lo = 0, c_hi = 0, z_lo = 0, z_hi = 0;
    uint32_t      t_lo[2], t_hi[2];
    int           nt = 0;
    int           zon;

    if (!r->ds_dirty && r->nds)
        return 1;
    i3d_setup(r, &tmp);
    r->cpp = i3d_cpp(&tmp);

    /* What its pixels can reach: the clip's rows of the colour and depth
       buffers, and its maps. */
    zon = tmp.s->z_en || tmp.s->z_write;
    if (tmp.cy1 >= tmp.cy0) {
        const int line0 = tmp.s->vstride ? (tmp.cy0 << 1) : tmp.cy0;
        const int line1 = tmp.s->vstride ? ((tmp.cy1 << 1) + 1) : tmp.cy1;

        c_lo = tmp.cbase + line0 * tmp.cpitch;
        c_hi = tmp.cbase + (line1 + 1) * tmp.cpitch;
        if (zon) {
            z_lo = tmp.zbase + line0 * tmp.zpitch;
            z_hi = tmp.zbase + (line1 + 1) * tmp.zpitch;
        }
    }
    for (int m = 0; m < 2; m++) {
        if ((tmp.tex_on[0] && (tmp.s->tex_map[0] == m)) || (tmp.tex_on[1] && (tmp.s->tex_map[1] == m))) {
            const i3d_map_t *mp   = &tmp.map[m];
            const int        last = mp->levels - 1;

            t_lo[nt] = mp->base;
            t_hi[nt] = mp->base + (uint32_t) (mp->row[last] + mp->lh[last]) * mp->pitch;
            nt++;
        }
    }

    /* Rows shaded apart must each stay on their own bytes: a new colour or
       depth layout, or maps on bytes the batch draws into, flush first. */
    if (r->nds && r->lay_set &&
        ((r->lay_c != tmp.cbase) || (r->lay_cp != tmp.cpitch) || (zon && ((r->lay_z != tmp.zbase) || (r->lay_zp != tmp.zpitch)))))
        i3d_flush(r);
    for (int i = 0; (i < nt) && r->nds; i++) {
        if (i3d_range_meets(r->wr_lo, r->wr_hi, r->nwr, t_lo[i], t_hi[i]))
            i3d_flush(r);
    }
    if (r->nds >= I3D_STATES)
        i3d_flush(r);

    rs  = &r->ds[r->nds];
    *rs = tmp;
    rs->s       = &rs->sv;
    r->cur_ds   = r->nds++;
    r->ds_dirty = 0;
    if (!r->lay_set || (zon && !r->lay_zp)) {
        r->lay_set = 1;
        r->lay_c   = rs->cbase;
        r->lay_cp  = rs->cpitch;
        if (zon) {
            r->lay_z  = rs->zbase;
            r->lay_zp = rs->zpitch;
        }
    }

    /* Its own colour, depth and maps meeting: in order, on one thread. */
    if (zon && (c_lo < z_hi) && (z_lo < c_hi))
        r->serial = 1;
    for (int i = 0; i < nt; i++) {
        if (((t_lo[i] < c_hi) && (c_lo < t_hi[i])) || (zon && (t_lo[i] < z_hi) && (z_lo < t_hi[i])))
            r->serial = 1;
    }

    i3d_range(r, c_lo, c_hi, 1);
    if (zon)
        i3d_range(r, z_lo, z_hi, 1);
    for (int i = 0; i < nt; i++)
        i3d_range(r, t_lo[i], t_hi[i], 0);
    return 1;
}

/* A triangle record (planes from x0, y0); its index, or -1. When the batch
   is full it is flushed and the current draw state made again. */
static int
i3d_tri(i81x_3d_t *r, float x0, float y0, const float *c, const float *dx, const float *dy)
{
    i3d_tri_t *t;

    if ((r->ntris >= I3D_TRIS) || (r->nspans >= (I3D_SPANS - 2048))) {
        i3d_flush(r);
        if (!i3d_draw_state(r))
            return -1;
    }
    t     = &r->tris[r->ntris];
    t->ds = r->cur_ds;
    t->aa = 0;
    memset(t->ne, 0, sizeof(t->ne));
    t->iw = 0.0f;
    t->x0 = x0;
    t->y0 = y0;
    memcpy(t->c, c, sizeof(t->c));
    memcpy(t->dx, dx, sizeof(t->dx));
    memcpy(t->dy, dy, sizeof(t->dy));
    return r->ntris++;
}

/* A span of triangle ti; a full span list flushes after this triangle's
   spans (a triangle spans at most 2048 rows). */
static void
i3d_span(i81x_3d_t *r, int y, int x0, int x1, int ti)
{
    i3d_span_t *sp;

    if (r->nspans >= I3D_SPANS)
        return;
    if (r->span_charge)
        r->clocks += (double) (x1 - x0) * r->cpp;
    sp      = &r->spans[r->nspans++];
    sp->y   = y;
    sp->x0  = x0;
    sp->x1  = x1;
    sp->tri = ti;
}

/* -------------------------------------------------------------- primitive */

static int
i3d_parse_vertices(i81x_3d_t *r, const uint32_t *d, int n)
{
    const i3d_state_t *s  = &r->st[r->use];
    int                nv = 0;
    int                i  = 0;
    int                need;

    need = 2 + ((s->vf_pos == 1) || (s->vf_pos == 2)) + s->vf_zoff + ((s->vf_pos == 2) || (s->vf_pos == 4)) + s->vf_diff +
           s->vf_spec + 2 * s->vf_tc;

    while (((i + need) <= n) && (nv < I3D_MAX_VTX)) {
        i3d_vtx_t *v = &r->vtx[nv++];

        *v   = r->last;
        v->ef = d[i] & 7;
        v->x  = i3d_f(d[i++] & ~0xfu);
        v->y = i3d_f(d[i++]);
        if ((s->vf_pos == 1) || (s->vf_pos == 2))
            v->z = i3d_f(d[i++]);
        if (s->vf_zoff)
            v->zbias = i3d_f(d[i++]);
        if ((s->vf_pos == 2) || (s->vf_pos == 4))
            v->rhw = i3d_f(d[i++]);
        else
            v->rhw = 1.0f;
        if (s->vf_diff)
            v->diffuse = d[i++];
        if (s->vf_spec)
            v->spec = d[i++];
        for (int t = 0; t < s->vf_tc; t++) {
            v->tc[t][0] = i3d_f(d[i++]);
            v->tc[t][1] = i3d_f(d[i++]);
        }
        r->last = *v;
    }
    return nv;
}

static void i3d_primitive_draw(i81x_3d_t *r, int type, int nv);

static void
i3d_primitive(i81x_3d_t *r, const uint32_t *c, int n)
{
    const int          type = (c[0] >> 18) & 0x1f;
    const i3d_state_t *s    = &r->st[r->use];
    const int          nv   = i3d_parse_vertices(r, c + 1, n - 1);
    const i3d_vtx_t   *v    = r->vtx;

    if (nv <= 0)
        return;
    if (!i3d_draw_state(r))
        return;
    r->st_prim++;
    if ((r->trace_frame >= 0) && (r->frame_no >= r->trace_frame) && (r->frame_no < (r->trace_frame + 3)))
        pclog("i81x 3D: f%d dst %08X prim %d nv %d v0 (%.1f,%.1f,%.4f w %.4f) col %08X tex %d/%d map %08X %08X %08X vf %d/%d/%d/%d z %08X zen %d zf %d blend %d %d/%d\n",
              r->frame_no, r->dest_buf, type, nv, v[0].x, v[0].y, v[0].z, v[0].rhw, v[0].diffuse, r->ds[r->cur_ds].tex_on[0],
              r->ds[r->cur_ds].tex_on[1], s->mi1[0], s->mi2[0], s->mi3[0], s->vf_pos, s->vf_tc, s->vf_diff, s->vf_spec, r->z_buf,
              s->z_en, s->zfunc, s->blend_en, s->src_blend, s->dst_blend);
    if ((r->trace_frame >= 0) && (r->frame_no >= r->trace_frame) && (r->frame_no < (r->trace_frame + 3))) {
        const i3d_raster_t *rs = &r->ds[r->cur_ds];

        pclog("i81x 3D:   clip %d,%d-%d,%d dr %d,%d-%d,%d o %d,%d sc %d %d,%d-%d,%d bias %d,%d atest %d %d/%02X cull %d lod %02X/%d/%d mip %d; "
              "v1 (%.1f,%.1f) v2 (%.1f,%.1f) uv0 %.3f,%.3f uv1 %.3f,%.3f uv2 %.3f,%.3f\n",
              rs->cx0, rs->cy0, rs->cx1, rs->cy1, s->dr_xmin, s->dr_ymin, s->dr_xmax, s->dr_ymax, s->dr_ox, s->dr_oy, s->sc_en,
              s->sc_xmin, s->sc_ymin, s->sc_xmax, s->sc_ymax, s->hbias, s->vbias, s->atest_en, s->afunc, s->aref, s->cull,
              s->lod_max[0], s->lod_min[0], s->lod_bias[0], s->mip[0],
              (nv > 1) ? v[1].x : 0.0f, (nv > 1) ? v[1].y : 0.0f, (nv > 2) ? v[2].x : 0.0f, (nv > 2) ? v[2].y : 0.0f, v[0].tc[0][0],
              v[0].tc[0][1], (nv > 1) ? v[1].tc[0][0] : 0.0f, (nv > 1) ? v[1].tc[0][1] : 0.0f, (nv > 2) ? v[2].tc[0][0] : 0.0f,
              (nv > 2) ? v[2].tc[0][1] : 0.0f);
        pclog("i81x 3D:   filter %d/%d/%d factor %08X spec %d (v0 %08X) fog %d %06X; ckey %d %02X chroma %d %06X-%06X new %d "
              "kill %d\n",
              s->mip[0], s->mag[0], s->min[0], s->factor, s->spec_en, v[0].spec, s->fog_en, s->fog_color, s->ckey_en, s->cidx,
              s->chroma_en, s->chroma_lo, s->chroma_hi, s->key_new, s->kill);
        for (int st = 0; (st < 3) && s->c_op[st]; st++)
            pclog("i81x 3D:   stage %d: colour op %02X (%d, %d), alpha op %02X (%d, %d)\n", st, s->c_op[st], s->c_a1[st],
                  s->c_a2[st], s->a_op[st], s->a_a1[st], s->a_a2[st]);
    }
    i3d_primitive_draw(r, type, nv);
}

static void
i3d_primitive_draw(i81x_3d_t *r, int type, int nv)
{
    const i3d_state_t *s  = &r->st[r->use];
    const i3d_vtx_t   *v  = r->vtx;
    i3d_raster_t       rs = r->ds[r->cur_ds]; /* setup reads it; the batch keeps its own */
    int                pv;

    switch (type) {
        case 0: /* triangle list */
            pv = MIN(s->pv_tri, 2);
            for (int i = 0; (i + 2) < nv; i += 3)
                i3d_triangle(&rs, &v[i], &v[i + 1], &v[i + 2], &v[i + pv], 0);
            break;
        case 1: /* strip */
        case 2: /* strip, reverse winding */
            pv = MIN(s->pv_tri, 2);
            for (int i = 0; (i + 2) < nv; i++)
                i3d_triangle(&rs, &v[i], &v[i + 1], &v[i + 2], &v[i + pv], (i & 1) ^ (type == 2));
            break;
        case 3: /* fan */
            pv = MIN(s->pv_fan, 2);
            for (int i = 1; (i + 1) < nv; i++) {
                const i3d_vtx_t *t[3] = { &v[0], &v[i], &v[i + 1] };

                i3d_triangle(&rs, t[0], t[1], t[2], t[pv], 0);
            }
            break;
        case 4: /* polygon: a fan flat-shaded from vertex 0 */
            for (int i = 1; (i + 1) < nv; i++)
                i3d_triangle(&rs, &v[0], &v[i], &v[i + 1], &v[0], 0);
            break;
        case 5: /* line list */
            pv = s->pv_line & 1;
            for (int i = 0; (i + 1) < nv; i += 2)
                i3d_line(&rs, &v[i], &v[i + 1], &v[i + pv]);
            break;
        case 6: /* line strip */
            pv = s->pv_line & 1;
            for (int i = 0; (i + 1) < nv; i++)
                i3d_line(&rs, &v[i], &v[i + 1], &v[i + pv]);
            break;
        case 7: /* rectangle list */
            for (int i = 0; (i + 2) < nv; i += 3)
                i3d_rect(&rs, &v[i], &v[i + 1], &v[i + 2]);
            break;
        default:
            i81x_3d_log("i81x 3D: primitive type %02X ignored\n", type);
            break;
    }
}

/* ------------------------------------------------------- motion compensation */

/* A predicted byte of reference map m at (x, y) plus a fraction (fx, fy) of
   one in 2^p: bilinear with rounding, which at half-pel precision is MPEG's
   (a + b + 1) / 2 and (a + b + c + d + 2) / 4. str/off: the picture
   structure's line stride and offset. */
static int
i3d_mc_ref(i81x_3d_t *r, const i3d_map_t *mp, int x, int y, int fx, int fy, int p, int str, int off)
{
    const int w  = 1 << p;
    const int xl = MAX(0, MIN(x, mp->w - 1)), xr = MAX(0, MIN(x + 1, mp->w - 1));
    const int lh = MAX(1, (mp->h - off + str - 1) / str); /* the field's (or frame's) lines */
    const int yt = MAX(0, MIN(y, lh - 1)), yb = MAX(0, MIN(y + 1, lh - 1));
    const int a  = i3d_rd8(&r->ctx, i3d_taddr(mp, yt * str + off, xl));
    int       b, c, d;

    if (!fx && !fy)
        return a;
    b = i3d_rd8(&r->ctx, i3d_taddr(mp, yt * str + off, xr));
    c = i3d_rd8(&r->ctx, i3d_taddr(mp, yb * str + off, xl));
    d = i3d_rd8(&r->ctx, i3d_taddr(mp, yb * str + off, xr));
    return (a * (w - fx) * (w - fy) + b * fx * (w - fy) + c * (w - fx) * fy + d * fx * fy + ((w * w) >> 1)) >> (p << 1);
}

/* GFXBLOCK (PRM 13.3): one Y, Cr or Cb block of an MPEG-2 picture into the
   8-bit destination buffer, intra-coded or predicted from the forward (map 0)
   and/or backward (map 1) reference with its correction data. */
static void
i3d_gfxblock(i81x_3d_t *r, const uint32_t *c, int n)
{
    const i3d_state_t *s     = &r->st[r->use];
    const uint32_t     d1    = c[1];
    const int          fmt   = (d1 >> 28) & 3;
    const int          pred  = (d1 >> 12) & 3;
    const int          hp    = (d1 >> 16) & 3;
    const int          vp    = (d1 >> 14) & 3;
    const int          dst_s = (d1 >> 6) & 3;
    const int          fwd_s = (d1 >> 3) & 3;
    const int          bwd_s = d1 & 3;
    const int          ox    = (c[2] >> 16) & 0x3ff;
    const int          oy    = c[2] & 0x3ff;
    const int          h     = (c[3] >> 16) & 0x3ff;
    const int          w     = c[3] & 0x3ff;
    const uint32_t     dbase = r->dest_buf & 0x03fff000;
    const uint32_t     dpitch = 512u << (r->dest_buf & 3);
    const int          dstr  = (dst_s & 2) ? 2 : 1;
    const int          doff  = (dst_s == 3) ? 1 : 0;
    i3d_map_t          ref[2];
    int                pat[4] = { 1, 1, 1, 1 }; /* the luminance parts with data */
    const uint32_t    *data  = c + 6;
    int                ndata = n - 6;
    int                k     = 0; /* the next correction value */
    int                parts, pw, ph;
    uint32_t           lo, hi;

    if ((n < 6) || !w || !h)
        return;
    if (fmt) {
        const int blk = (d1 >> 30) & 3;

        if ((blk == 2) || (blk == 3)) /* Cr, Cb: a single block, bit 23 or 22 */
            pat[0] = (d1 >> ((blk == 2) ? 23 : 22)) & 1;
        else
            for (int i = 0; i < 4; i++)
                pat[i] = (d1 >> (27 - i)) & 1;
        if ((blk == 2) || (blk == 3) || (fmt == 1)) {
            parts = 1;
            pw = w; ph = h;
        } else if (fmt == 2) {
            parts = 2;
            pw = w >> 1; ph = h;
        } else {
            parts = 4;
            pw = w >> 1; ph = h >> 1;
        }
    } else {
        parts = 1;
        pw = w; ph = h;
        pat[0] = 0; /* no correction data */
    }
    for (int m = 0; m < 2; m++)
        i3d_map_setup(s, m, &ref[m]);

    /* What the block writes, and what it reads, settles with 3D work first. */
    lo = dbase + (uint32_t) ((oy * dstr + doff) * dpitch) + ox;
    hi = dbase + (uint32_t) (((oy + h - 1) * dstr + doff) * dpitch) + ox + w;
    i81x_3d_touch(r, lo, hi - lo);
    for (int m = 0; m < 2; m++)
        if (((m == 0) && (pred & 1)) || ((m == 1) && (pred & 2)))
            i81x_3d_touch(r, ref[m].base, (uint32_t) ((ref[m].h * 2) + 2) * ref[m].pitch);

    for (int part = 0; part < parts; part++) {
        const int px0 = (parts == 1) ? 0 : ((part & 1) ? pw : 0);
        const int py0 = (parts == 4) ? ((part & 2) ? ph : 0) : 0;
        const int has = (parts == 1) ? pat[0] : pat[part];

        for (int y = 0; y < ph; y++) {
            for (int x = 0; x < pw; x++) {
                const int bx = ox + px0 + x;
                const int by = oy + py0 + y;
                int       v;
                int       corr = 0;

                if (has && (k < (ndata << ((pred == 0) ? 2 : 1)))) {
                    if (pred == 0)
                        corr = (data[k >> 2] >> ((k & 3) << 3)) & 0xff;
                    else
                        corr = (int16_t) ((data[k >> 1] >> ((k & 1) << 4)) & 0xffff);
                    k++;
                }
                if (pred == 0)
                    v = corr; /* intra-coded */
                else {
                    int pv[2] = { 0, 0 };

                    for (int m = 0; m < 2; m++) {
                        const uint32_t mv  = c[4 + m];
                        int            mx  = (int16_t) (mv >> 16);
                        int            my  = (int16_t) (mv & 0xffff);
                        const int      rs_ = m ? bwd_s : fwd_s;
                        const int      str = (rs_ & 2) ? 2 : 1;
                        const int      off = (rs_ == 3) ? 1 : 0;

                        if (!(pred & (1 << m)))
                            continue;
                        mx  = (int16_t) (mv >> 16) + (bx << (hp + 1));
                        my  = (int16_t) (mv & 0xffff) + (by << (vp + 1));
                        /* The vectors count in 2^-(precision + 1) pixels from the
                           block's origin; both fractions scaled to the finer one. */
                        pv[m] = i3d_mc_ref(r, &ref[m], mx >> (hp + 1), my >> (vp + 1),
                                           (mx & ((2 << hp) - 1)) << (MAX(hp, vp) - hp),
                                           (my & ((2 << vp) - 1)) << (MAX(hp, vp) - vp), MAX(hp, vp) + 1, str, off);
                    }
                    v = (pred == 3) ? ((pv[0] + pv[1] + 1) >> 1) : pv[(pred == 2) ? 1 : 0];
                    v += corr;
                }
                v = (v < 0) ? 0 : ((v > 255) ? 255 : v);
                i3d_wr8(&r->ctx, dbase + (uint32_t) ((by * dstr + doff) * dpitch) + bx, v);
            }
        }
    }
    i81x_3d_dirty(r, lo, hi);
    r->clocks += (double) (w * h) * ((pred == 3) ? 2.0 : 1.0) + I3D_CLK_PRIM;
}

/* ------------------------------------------------------------------ entry */


void
i81x_3d_cmd(void *p, const uint32_t *c, int n)
{
    i81x_3d_t *r  = (i81x_3d_t *) p;
    const int  op = (c[0] >> 24) & 0x1f;
    double     t0;

    if (!r || (n < 1))
        return;
    t0 = r->trace ? i3d_now_ns() : 0.0;
    if (r->trace && (r->trace_n < 600)) {
        r->trace_n++;
        pclog("i81x 3D: %08X n%d %08X %08X %08X %08X | dst %08X z %08X use %d\n", c[0], n, (n > 1) ? c[1] : 0,
              (n > 2) ? c[2] : 0, (n > 3) ? c[3] : 0, (n > 4) ? c[4] : 0, r->dest_buf, r->z_buf, r->use);
    }
    switch (op) {
        case 0x1f: /* GFXPRIMITIVE */
            i3d_primitive(r, c, n);
            if (r->trace)
                r->st_ns += i3d_now_ns() - t0;
            break;
        case 0x1e: /* GFXBLOCK: motion compensation */
            i3d_gfxblock(r, c, n);
            break;
        default:
            i3d_state_both(r, c, n);
            r->ds_dirty = 1;
            break;
    }
}

/* Beige: the engine clocks of what was drawn since the last call. */
double
i81x_3d_take_clocks(void *p)
{
    i81x_3d_t   *r = (i81x_3d_t *) p;
    const double c = r ? r->clocks : 0.0;

    if (r)
        r->clocks = 0.0;
    return c;
}

/* Trace: whether the I81X_TRACE_FRAME window is open. */
int
i81x_3d_trace_window(void *p)
{
    const i81x_3d_t *r = (const i81x_3d_t *) p;

    return r && (r->trace_frame >= 0) && (r->frame_no >= r->trace_frame) && (r->frame_no < (r->trace_frame + 3));
}

void
i81x_3d_trace_next(void *p)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    r->trace_frame = r->frame_no + 1;
    r->trace_tri   = 0;
}

void
i81x_3d_context(void *p, uint32_t h)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    if (h & (1 << 17))
        r->load = (h >> 8) & 1;
    if (h & (1 << 16))
        r->use = h & 1;
    r->ds_dirty = 1;
}

void
i81x_3d_buffers(void *p, uint32_t dest_buf, uint32_t z_buf)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    r->ds_dirty = 1;
    if (r->trace && (dest_buf != r->dest_buf)) {
        const i3d_state_t *s = &r->st[r->use];

        i3d_flush(r); /* its pixels counted with its frame */

        pclog("i81x 3D: frame in %08X: %.2f ms (shading %.2f), %d prims, %d px, %d written, %d Z-fail, %d alpha-fail; dr %d,%d-%d,%d o %d,%d sc %d %d,%d-%d,%d z_en %d zw %d fb %d use %d fmt %d\n",
              r->dest_buf, r->st_ns / 1e6, r->st_shade_ns / 1e6, r->st_prim, r->ctx.st_pix, r->ctx.st_wr, r->ctx.st_zf, r->ctx.st_af, s->dr_xmin, s->dr_ymin, s->dr_xmax, s->dr_ymax,
              s->dr_ox, s->dr_oy, s->sc_en, s->sc_xmin, s->sc_ymin, s->sc_xmax, s->sc_ymax, s->z_en, s->z_write, s->fb_write, r->use,
              s->dfmt);
        if (r->trace_prims && (r->trace_frame < 0) && (r->st_prim >= r->trace_prims) && (r->frame_no >= r->trace_prims_from))
            r->trace_frame = r->frame_no + 1;
        r->st_prim = r->ctx.st_pix = r->ctx.st_wr = r->ctx.st_zf = r->ctx.st_af = 0;
        r->st_ns       = 0.0;
        r->st_shade_ns = 0.0;
    }
    if (dest_buf != r->dest_buf)
        r->frame_no++;
    r->dest_buf = dest_buf;
    r->z_buf    = z_buf;
}

void
i81x_3d_reset(void *p)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    i3d_defaults(&r->st[0]);
    i3d_defaults(&r->st[1]);
    r->load = r->use = 0;
    memset(&r->last, 0, sizeof(r->last));
    r->last.rhw = 1.0f;
    r->nds = r->ntris = r->nspans = r->nrng = r->nwr = 0;
    r->serial = r->lay_set = 0;
    r->ds_dirty = 1;
    i3d_tlb_flush(&r->ctx);
}

/* Shade what is batched, and wait for it (the GPU's too). */
void
i81x_3d_sync(void *p)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    if (!r)
        return;
    if (r->nspans)
        i3d_flush(r);
    if (r->gpu)
        i3d_gpu_wait(r, 0, 0xffffffff);
}

/* Bytes [ga, ga + len) are about to be read or written from outside the
   3D engine: shade the batch first if it draws into or samples them, and
   wait for the GPU's batches on them. */
void
i81x_3d_touch(void *p, uint32_t ga, uint32_t len)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    if (!r)
        return;
    if (r->nspans) {
        for (int i = 0; i < r->nrng; i++) {
            if ((ga < r->rng_hi[i]) && ((ga + len) > r->rng_lo[i])) {
                i3d_flush(r);
                break;
            }
        }
    }
    if (r->gpu)
        i3d_gpu_wait(r, ga, ga + len);
}

/* Bytes [lo, hi) of the graphics address space were written from outside
   the 3D engine (the CPU, the blitter), or all of them changed meaning
   (GTT, fences): the GPU's mirror of them is stale. */
void
i81x_3d_dirty(void *p, uint32_t lo, uint32_t hi)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    if (!r || !r->dirty || (hi <= lo))
        return;
    for (uint32_t pg = lo >> 12; pg <= ((hi - 1) >> 12) && (pg < 0x4000); pg++)
        r->dirty[pg] = 1;
}

/* A flip was queued: the frame is complete, so its batch goes now and the
   GPU has until VSYNC to finish it. */
void
i81x_3d_flip(void *p)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    if (r && r->nspans && r->gpu)
        i3d_flush(r);
}

/* A frame starts on the display, showing [lo, hi): what is batched goes
   (to the GPU, if it is on), and the GPU's batches drawing into the
   displayed bytes are waited for. */
void
i81x_3d_vblank(void *p, uint32_t lo, uint32_t hi)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    if (!r)
        return;
    if (r->nspans)
        i3d_flush(r);
    if (r->gpu)
        i3d_gpu_wait(r, lo, hi);
}

static struct i3d_gpu_t *i3d_gpu_init(i81x_3d_t *r);
static void               i3d_gpu_close(i81x_3d_t *r);

void *
i81x_3d_init(void *gfx, int threads, int gpu)
{
    i81x_3d_t  *r = (i81x_3d_t *) calloc(1, sizeof(i81x_3d_t));
    const char *v = getenv("I81X_3D_VERIFY");

    i3d_lut_init();
    r->gfx     = gfx;
    r->ctx.gfx = gfx;
    r->ds      = (i3d_raster_t *) calloc(I3D_STATES, sizeof(i3d_raster_t));
    r->tris    = (i3d_tri_t *) malloc(I3D_TRIS * sizeof(i3d_tri_t));
    r->tedge   = (i3d_tedge_t *) malloc(I3D_TRIS * sizeof(i3d_tedge_t));
    r->span_charge = 1;
    r->spans   = (i3d_span_t *) malloc(I3D_SPANS * sizeof(i3d_span_t));
    r->trace = (getenv("I81X_TRACE") != NULL);
    r->trace_frame = getenv("I81X_TRACE_FRAME") ? atoi(getenv("I81X_TRACE_FRAME")) : -1;
    r->trace_prims = getenv("I81X_TRACE_PRIMS") ? atoi(getenv("I81X_TRACE_PRIMS")) : 0;
    if (getenv("I81X_TRACE_PRIMS") && strchr(getenv("I81X_TRACE_PRIMS"), ','))
        r->trace_prims_from = atoi(strchr(getenv("I81X_TRACE_PRIMS"), ',') + 1);
    i81x_3d_reset(r);

    r->nthreads = MAX(1, MIN(threads, I3D_WORKERS));
    r->run      = 1;
    if (gpu || (getenv("I81X_GPU") && (*getenv("I81X_GPU") == '1')))
        r->gpu = i3d_gpu_init(r);
    if (r->gpu) {
        r->dirty = (uint8_t *) malloc(0x4000);
        memset(r->dirty, 1, 0x4000);
        r->ctx.dirty = r->dirty;
    }
    r->verify = v && (*v == '1') && ((r->nthreads > 1) || r->gpu);
    /* With render threads on the CPU, each finds its own rows' spans
       (I81X_DEFER=0 keeps the setup on the submitting thread). */
    r->defer = !r->gpu && (r->nthreads > 1) && !(getenv("I81X_DEFER") && (*getenv("I81X_DEFER") == '0'));
    for (int i = 1; i < r->nthreads; i++) {
        i3d_worker_t *w = &r->workers[i];

        w->r         = r;
        w->id        = i;
        w->ctx.gfx   = gfx;
        w->ctx.dirty = r->dirty;
        w->wake    = thread_create_event();
        w->done    = thread_create_event();
        w->thread  = thread_create_named(i3d_worker, w, "i81x_3d");
    }
    pclog("i81x 3D: %d render thread%s\n", r->nthreads, (r->nthreads > 1) ? "s" : "");
    if (r->verify)
        pclog("i81x 3D: verifying every parallel flush (%d threads)\n", r->nthreads);
    return r;
}

void
i81x_3d_close(void *p)
{
    i81x_3d_t *r = (i81x_3d_t *) p;

    if (!r)
        return;
    i3d_gpu_close(r);
    free(r->dirty);
    r->dirty = NULL;
    r->run   = 0;
    for (int i = 1; i < r->nthreads; i++) {
        thread_set_event(r->workers[i].wake);
        thread_wait(r->workers[i].thread);
        thread_destroy_event(r->workers[i].wake);
        thread_destroy_event(r->workers[i].done);
    }
    free(r->ds);
    free(r->tris);
    free(r->tedge);
    free(r->spans);
    free(p);
}

/* ---------------------------------------------------------------- GPU lane */

/* The "Draw 3D on the host GPU" option (or I81X_GPU=1), as the RIVA TNT's:
   a flushed batch is shaded by a Vulkan compute kernel
   (vid_intel_i81x_3d_gpu.comp) instead of the CPU. Setup stays on the
   CPU; the kernel takes the same draw states, triangles and spans, one
   invocation per pixel walking its row's spans in submission order, and
   writes the bytes the CPU's pixel pipeline would.

   The chip has no VRAM: its surfaces are system memory behind the fences
   and the GTT. The GPU keeps a device-local mirror of the 64 MB graphics
   address space, linear; a flush copies the batch's ranges in through the
   fences and the GTT (via a staging buffer), except those a batch still in
   flight owns (the mirror's are newer), the kernel runs, and the ranges it
   draws into come back the same way when a sync point waits for the batch
   (i3d_gpu_wait: oldest first) or its slot is needed again. A flush only
   submits, so the GPU works while the guest goes on. A batch shaded
   serially (its rows alias) is left to the CPU.

   Vulkan is opened at run time (vid_intel_i81x_vk.c, the 810/815's own
   copy of the plumbing), so a host without it only logs that the lane is off.
   I81X_3D_VERIFY=1 compares every batch with the CPU's result. */

#ifndef I81X_GPU_HAVE_VULKAN

static struct i3d_gpu_t *
i3d_gpu_init(UNUSED(i81x_3d_t *r))
{
    pclog("i81x GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return NULL;
}

static void
i3d_gpu_close(UNUSED(i81x_3d_t *r))
{
}

static int
i3d_gpu_shade(UNUSED(i81x_3d_t *r))
{
    return 0;
}

static void
i3d_gpu_wait(UNUSED(i81x_3d_t *r), UNUSED(uint32_t lo), UNUSED(uint32_t hi))
{
}

#else

#    include <beige/vid_intel_i81x_vk.h>
#    include <beige/i81x_3d_gpu_spv.h>

#    define GPU_MEM   0x04000000u /* the graphics address space */
#    define GPU_ROWS  2048
#    define GPU_DOWNS I3D_RANGES
#    define GPU_UPS   (I3D_RANGES * (1 + I81X_VK_SLOTS * GPU_DOWNS))

/* Records as the kernel reads them (std430, every field 4 bytes). */
typedef struct {
    uint32_t base, pitch;
    int32_t  fmt, pf, csc, log2m, w, h, levels;
    int32_t  row[12], lw[12], lh[12];
    float    su[12], sv[12];
    int32_t  mip, mag, min, lod_max, lod_min, lod_bias, tiled, ymaj;
    uint32_t pal[256]; /* the palette in this map's texel format, ARGB */
} i3d_gpu_map_t;

typedef struct {
    uint32_t      cbase, cpitch, zbase, zpitch;
    int32_t       cbpp, dfmt, vstride, voff, stip_en, stip, dith, ch422, dith_a, dith_f, dith_s;
    int32_t       z_en, z_write, zfunc, zbias;
    int32_t       mono, spec_rgb, spec_en, fog_en;
    uint32_t      fog_color;
    int32_t       atest_en, afunc, aref, fb_write, blend_en, src_blend, dst_blend;
    int32_t       kill, key_new, ckey_en, chroma_en;
    uint32_t      chroma_lo, chroma_hi;
    int32_t       cidx;
    uint32_t      factor;
    int32_t       ntex, need_spec, need_fog;
    int32_t       c_acc[3], c_a1[3], c_a1r[3], c_a1i[3], c_a2[3], c_a2r[3], c_a2i[3], c_op[3];
    int32_t       a_a1[3], a_a1i[3], a_a2[3], a_a2i[3], a_op[3];
    int32_t       tex_on[2], tex_map[2], tex_cs[2], cs_norm[2], cs_u[2], cs_v[2], need_lod[2];
    i3d_gpu_map_t map[2];
} i3d_gpu_state_t;

typedef struct {
    int32_t y, x0, x1, tri;
} i3d_gpu_span_t;

typedef struct {
    uint32_t first, count;
} i3d_gpu_row_t;

_Static_assert(sizeof(i3d_gpu_map_t) == 333 * 4, "i3d_gpu_map_t layout");
_Static_assert(sizeof(i3d_gpu_state_t) == 761 * 4, "i3d_gpu_state_t layout");
_Static_assert(sizeof(i3d_tri_t) == (3 + 3 * I3D_NATTR + 11) * 4, "i3d_tri_t layout");
_Static_assert(I3D_NATTR == 14, "the kernel interpolates 14 attributes");

/* A batch in flight: the ranges it draws into, to copy back. */
typedef struct {
    i81x_vk_slot_t *vk;
    int               pending;
    uint64_t          seq;
    uint32_t          dlo[GPU_DOWNS], dhi[GPU_DOWNS]; /* [lo, hi) */
    int               ndown;
} i3d_gpu_slot_t;

typedef struct i3d_gpu_t {
    i81x_vk_t    vk;
    i3d_gpu_slot_t slot[I81X_VK_SLOTS];
    int            next;
    uint64_t       seq;
    uint32_t       row_count[GPU_ROWS], row_first[GPU_ROWS];
    VkBufferCopy   up[GPU_UPS];
    int            nup;
    uint64_t       batches, fallbacks, up_bytes, down_bytes, us_up, us_down, us_wait;
    uint64_t       ts_ns[3]; /* on the GPU: uploads, kernel, download */
    uint64_t       spans, rows;
    int            reupload;
} i3d_gpu_t;

static struct i3d_gpu_t *
i3d_gpu_init(i81x_3d_t *r)
{
    i3d_gpu_t             *g = (i3d_gpu_t *) calloc(1, sizeof(i3d_gpu_t));
    const i81x_vk_desc_t d = {
        .tag       = "i81x GPU",
        .app_name  = "Beige Intel 815",
        .vram_size = GPU_MEM,
        .tex_arena = 4096,
        .rec_size  = { sizeof(i3d_gpu_state_t) * I3D_STATES, sizeof(i3d_tri_t) * I3D_TRIS, sizeof(i3d_gpu_span_t) * I3D_SPANS,
                       sizeof(i3d_gpu_row_t) * GPU_ROWS },
        .spv       = (const uint32_t *) i81x_gpu_spv,
        .spv_size  = sizeof(i81x_gpu_spv),
        .queries   = 4,
        .push_size = 12,
        .vram      = NULL
    };

    (void) r;
    if (!g || !i81x_vk_open(&g->vk, &d)) {
        free(g);
        return NULL;
    }
    for (int i = 0; i < g->vk.nslots; i++)
        g->slot[i].vk = &g->vk.slot[i];
    g->reupload = getenv("I81X_GPU_REUPLOAD") && (*getenv("I81X_GPU_REUPLOAD") == '1');
    pclog("i81x GPU: 3D on the host GPU, %d batches in flight\n", g->vk.nslots);
    return g;
}

/* Bytes [lo, hi) of the graphics address space between memory and the
   staging buffer (in: to it), through the fences and the GTT. Unmapped
   pages read as zeroes and take no writes, as on the CPU. */
static void
i3d_gpu_xfer(i81x_3d_t *r, uint32_t lo, uint32_t hi, int in)
{
    uint8_t *stage = (uint8_t *) r->gpu->vk.b[I81X_VK_B_VSTAGE].map;

    while (lo < hi) {
        uint32_t run;
        uint8_t *p = i81x_ga_map(r->gfx, lo, &run);
        uint32_t n = MIN(run, hi - lo);

        if (in) {
            if (p)
                memcpy(stage + lo, p, n);
            else
                memset(stage + lo, 0, n);
        } else if (p)
            memcpy(p, stage + lo, n);
        lo += n;
    }
}

/* Wait for one batch in flight and copy its ranges back. */
static void
i3d_gpu_complete(i81x_3d_t *r, i3d_gpu_slot_t *sl)
{
    i3d_gpu_t *g  = r->gpu;
    uint64_t   t0 = i81x_vk_now_us(), t1;

    g->vk.vkWaitForFences(g->vk.dev, 1, &sl->vk->fence, VK_TRUE, UINT64_MAX);
    t1 = i81x_vk_now_us();
    g->us_wait += t1 - t0;
    if (sl->vk->qpool) {
        uint64_t ts[4];

        if (g->vk.vkGetQueryPoolResults(g->vk.dev, sl->vk->qpool, 0, 4, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT)
            == VK_SUCCESS) {
            for (int i = 0; i < 3; i++)
                g->ts_ns[i] += (uint64_t) ((double) (ts[i + 1] - ts[i]) * g->vk.ts_period);
        }
    }
    for (int i = 0; i < sl->ndown; i++) {
        i3d_gpu_xfer(r, sl->dlo[i], sl->dhi[i], 0);
        g->down_bytes += sl->dhi[i] - sl->dlo[i];
    }
    /* Pages wholly written back are as the mirror has them. */
    for (int i = 0; i < sl->ndown; i++) {
        for (uint32_t pg = (sl->dlo[i] + 0xfff) >> 12; ((pg + 1) << 12) <= sl->dhi[i]; pg++)
            r->dirty[pg] = 0;
    }
    g->us_down += i81x_vk_now_us() - t1;
    sl->pending = 0;
}

/* Complete, oldest first, the batches in flight up to one drawing into
   [lo, hi) (all of them for 0, ~0). */
static void
i3d_gpu_wait(i81x_3d_t *r, uint32_t lo, uint32_t hi)
{
    i3d_gpu_t *g = r->gpu;
    uint64_t   upto = 0;

    if (!g)
        return;
    for (int s = 0; s < g->vk.nslots; s++) {
        const i3d_gpu_slot_t *sl = &g->slot[s];

        if (!sl->pending || (sl->seq <= upto))
            continue;
        for (int i = 0; i < sl->ndown; i++) {
            if ((lo < sl->dhi[i]) && (hi > sl->dlo[i])) {
                upto = sl->seq;
                break;
            }
        }
    }
    while (upto) {
        i3d_gpu_slot_t *old = NULL;

        for (int s = 0; s < g->vk.nslots; s++) {
            if (g->slot[s].pending && (g->slot[s].seq <= upto) && (!old || (g->slot[s].seq < old->seq)))
                old = &g->slot[s];
        }
        if (!old)
            break;
        i3d_gpu_complete(r, old);
    }
}

/* Upload [lo, hi), less what a batch in flight draws into. */
static void
i3d_gpu_upload(i81x_3d_t *r, uint32_t lo, uint32_t hi)
{
    i3d_gpu_t *g = r->gpu;

    if (lo >= hi)
        return;
    for (int s = 0; s < g->vk.nslots; s++) {
        const i3d_gpu_slot_t *sl = &g->slot[s];

        for (int i = 0; sl->pending && (i < sl->ndown); i++) {
            if ((sl->dlo[i] >= hi) || (sl->dhi[i] <= lo))
                continue;
            i3d_gpu_upload(r, lo, MIN(hi, sl->dlo[i]));
            i3d_gpu_upload(r, MAX(lo, sl->dhi[i]), hi);
            return;
        }
    }
    /* The dirty pages' bytes in [lo, hi), in runs; a page wholly uploaded
       is clean (the mirror has all of it). */
    while (lo < hi) {
        uint32_t a, b;

        while ((lo < hi) && !r->dirty[lo >> 12])
            lo = (lo | 0xfff) + 1;
        if (lo >= hi)
            break;
        a = lo;
        while ((lo < hi) && r->dirty[lo >> 12]) {
            const uint32_t pe = (lo | 0xfff) + 1;

            if (((lo & 0xfff) == 0) && (pe <= hi))
                r->dirty[lo >> 12] = 0;
            lo = MIN(pe, hi);
        }
        b = lo;
        if (g->nup >= GPU_UPS) {
            /* no room: the pages stay dirty */
            for (uint32_t pg = a >> 12; pg <= ((b - 1) >> 12); pg++)
                r->dirty[pg] = 1;
            return;
        }
        i3d_gpu_xfer(r, a, b, 1);
        g->up[g->nup].srcOffset = g->up[g->nup].dstOffset = a;
        g->up[g->nup].size                                = b - a;
        g->nup++;
        g->up_bytes += b - a;
    }
}

static void
i3d_gpu_pack(i3d_gpu_state_t *o, const i3d_raster_t *rs)
{
    const i3d_state_t *s = rs->s;

    memset(o, 0, sizeof(*o));
    o->cbase     = rs->cbase;
    o->cpitch    = rs->cpitch;
    o->zbase     = rs->zbase;
    o->zpitch    = rs->zpitch;
    o->cbpp      = rs->cbpp;
    o->dfmt      = s->dfmt;
    o->dith      = s->dith;
    o->dith_a    = s->dith_a;
    o->dith_f    = s->dith_f;
    o->dith_s    = s->dith_s;
    o->ch422     = s->ch422;
    o->vstride   = s->vstride;
    o->voff      = s->voff;
    o->stip_en   = s->stip_en;
    o->stip      = s->stip;
    o->z_en      = s->z_en;
    o->z_write   = s->z_write;
    o->zfunc     = s->zfunc;
    o->zbias     = s->zbias;
    o->mono      = s->mono;
    o->spec_rgb  = s->spec_rgb;
    o->spec_en   = s->spec_en;
    o->fog_en    = s->fog_en;
    o->fog_color = s->fog_color;
    o->atest_en  = s->atest_en;
    o->afunc     = s->afunc;
    o->aref      = s->aref;
    o->fb_write  = s->fb_write;
    o->blend_en  = s->blend_en;
    o->src_blend = s->src_blend;
    o->dst_blend = s->dst_blend;
    o->kill      = s->kill;
    o->key_new   = s->key_new;
    o->ckey_en   = s->ckey_en;
    o->chroma_en = s->chroma_en;
    o->chroma_lo = s->chroma_lo;
    o->chroma_hi = s->chroma_hi;
    o->cidx      = s->cidx;
    o->factor    = s->factor;
    o->ntex      = rs->ntex;
    o->need_spec = rs->need_spec;
    o->need_fog  = rs->need_fog;
    for (int i = 0; i < 3; i++) {
        o->c_acc[i] = s->c_acc[i];
        o->c_a1[i]  = s->c_a1[i];
        o->c_a1r[i] = s->c_a1r[i];
        o->c_a1i[i] = s->c_a1i[i];
        o->c_a2[i]  = s->c_a2[i];
        o->c_a2r[i] = s->c_a2r[i];
        o->c_a2i[i] = s->c_a2i[i];
        o->c_op[i]  = s->c_op[i];
        o->a_a1[i]  = s->a_a1[i];
        o->a_a1i[i] = s->a_a1i[i];
        o->a_a2[i]  = s->a_a2[i];
        o->a_a2i[i] = s->a_a2i[i];
        o->a_op[i]  = s->a_op[i];
    }
    for (int i = 0; i < 2; i++) {
        const i3d_map_t *mp = &rs->map[i];
        i3d_gpu_map_t   *om = &o->map[i];

        o->tex_on[i]   = rs->tex_on[i];
        o->tex_map[i]  = s->tex_map[i];
        o->tex_cs[i]   = s->tex_cs[i];
        o->cs_norm[i]  = s->cs_norm[i];
        o->cs_u[i]     = s->cs_u[i];
        o->cs_v[i]     = s->cs_v[i];
        o->need_lod[i] = rs->need_lod[i];
        if (!((rs->tex_on[0] && (s->tex_map[0] == i)) || (rs->tex_on[1] && (s->tex_map[1] == i))))
            continue;
        om->base   = mp->base;
        om->pitch  = mp->pitch;
        om->fmt    = mp->fmt;
        om->pf     = mp->pf;
        om->csc    = mp->csc;
        om->log2m  = mp->log2;
        om->w      = mp->w;
        om->h      = mp->h;
        om->levels = mp->levels;
        for (int l = 0; l < 12; l++) {
            om->row[l] = mp->row[l];
            om->lw[l]  = mp->lw[l];
            om->lh[l]  = mp->lh[l];
            om->su[l]  = mp->su[l];
            om->sv[l]  = mp->sv[l];
        }
        om->mip      = s->mip[i];
        om->mag      = s->mag[i];
        om->min      = s->min[i];
        om->lod_max  = s->lod_max[i];
        om->lod_min  = s->lod_min[i];
        om->lod_bias = s->lod_bias[i];
        om->tiled    = mp->tiled;
        om->ymaj     = mp->ymaj;
        if (mp->fmt == 0) {
            for (int k = 0; k < 256; k++)
                om->pal[k] = i3d_lut16[mp->pf][s->pal[k]];
        }
    }
}

/* Submit the batch: 1, or 0 to leave it to the CPU (memory untouched). */
static int
i3d_gpu_shade(i81x_3d_t *r)
{
    i3d_gpu_t       *g  = r->gpu;
    i3d_gpu_slot_t  *sl = &g->slot[g->next];
    i3d_gpu_state_t *gs;
    i3d_gpu_span_t  *gsp;
    i3d_gpu_row_t   *gr;
    VkCommandBuffer  cb;
    VkBufferCopy     down[GPU_DOWNS];
    uint32_t         nrows = 0, at = 0;
    int              xmax  = 0, chunks;
    uint32_t         pc[3];
    uint64_t         t0;
    int              why = I81X_VK_FB_NOROWS;

    if (!r->nspans || !r->nwr)
        goto fallback;
    for (int i = 0; i < r->nrng; i++) {
        if (r->rng_hi[i] > GPU_MEM) {
            why = I81X_VK_FB_PASTVRAM;
            goto fallback;
        }
    }
    /* this slot's last batch (and any older one) first */
    if (sl->pending)
        i3d_gpu_wait(r, 0, 0xffffffff);
    gs  = (i3d_gpu_state_t *) sl->vk->rech[I81X_VK_R_STATES].map;
    gsp = (i3d_gpu_span_t *) sl->vk->rech[I81X_VK_R_SPANS].map;
    gr  = (i3d_gpu_row_t *) sl->vk->rech[I81X_VK_R_ROWS].map;
    cb  = sl->vk->cb;

    for (int i = 0; i < r->nds; i++)
        i3d_gpu_pack(&gs[i], &r->ds[i]);
    memcpy(sl->vk->rech[I81X_VK_R_TRIS].map, r->tris, sizeof(i3d_tri_t) * r->ntris);

    /* the spans grouped by row, each row in submission order */
    memset(g->row_count, 0, sizeof(g->row_count));
    for (int i = 0; i < r->nspans; i++)
        g->row_count[r->spans[i].y & (GPU_ROWS - 1)]++;
    for (int y = 0; y < GPU_ROWS; y++) {
        g->row_first[y] = at;
        if (g->row_count[y]) {
            gr[nrows].first = at;
            gr[nrows].count = g->row_count[y];
            nrows++;
        }
        at += g->row_count[y];
    }
    for (int i = 0; i < r->nspans; i++) {
        const i3d_span_t *sp = &r->spans[i];
        i3d_gpu_span_t   *o  = &gsp[g->row_first[sp->y & (GPU_ROWS - 1)]++];

        o->y   = sp->y;
        o->x0  = sp->x0;
        o->x1  = sp->x1;
        o->tri = sp->tri;
        if (sp->x1 > xmax)
            xmax = sp->x1;
    }
    chunks = (xmax + 63) / 64;
    if (!nrows || (chunks <= 0))
        goto fallback;

    /* ranges in and out (I81X_GPU_REUPLOAD=1: all of them, every batch) */
    t0     = i81x_vk_now_us();
    g->nup = 0;
    if (g->reupload)
        memset(r->dirty, 1, 0x4000);
    for (int i = 0; i < r->nrng; i++)
        i3d_gpu_upload(r, r->rng_lo[i], r->rng_hi[i]);
    for (int i = 0; i < r->nwr; i++) {
        down[i].srcOffset = down[i].dstOffset = r->wr_lo[i];
        down[i].size                          = r->wr_hi[i] - r->wr_lo[i];
    }
    g->us_up += i81x_vk_now_us() - t0;

    {
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             rc[4] = {
            { 0, 0, sizeof(i3d_gpu_state_t) * r->nds },
            { 0, 0, sizeof(i3d_tri_t) * r->ntris },
            { 0, 0, sizeof(i3d_gpu_span_t) * r->nspans },
            { 0, 0, sizeof(i3d_gpu_row_t) * nrows }
        };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (sl->vk->qpool) {
            g->vk.vkCmdResetQueryPool(cb, sl->vk->qpool, 0, 4);
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, sl->vk->qpool, 0);
        }
        if (g->nup)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[I81X_VK_B_VSTAGE].buf, g->vk.b[I81X_VK_B_VRAM].buf, g->nup, g->up);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->vk->rech[i].buf, sl->vk->rec[i].buf, 1, &rc[i]);
        i81x_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        if (sl->vk->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, sl->vk->qpool, 1);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->vk->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = nrows;
        pc[1] = 0;
        pc[2] = GPU_MEM - 1;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, nrows, chunks, 1);
        i81x_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        if (sl->vk->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, sl->vk->qpool, 2);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[I81X_VK_B_VRAM].buf, g->vk.b[I81X_VK_B_VSTAGE].buf, r->nwr, down);
        if (sl->vk->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, sl->vk->qpool, 3);
        i81x_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->vk->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->vk->fence) != VK_SUCCESS) {
            why = I81X_VK_FB_SUBMIT;
            goto fallback;
        }
    }

    sl->pending = 1;
    sl->seq     = ++g->seq;
    sl->ndown   = r->nwr;
    for (int i = 0; i < r->nwr; i++) {
        sl->dlo[i] = r->wr_lo[i];
        sl->dhi[i] = r->wr_hi[i];
    }
    g->next = (g->next + 1) % g->vk.nslots;
    g->batches++;
    g->spans += r->nspans;
    g->rows += nrows;
    return 1;

fallback:
    g->fallbacks++;
    i81x_vk_fallback(&g->vk, why);
    return 0;
}

static void
i3d_gpu_close(i81x_3d_t *r)
{
    i3d_gpu_t *g = r->gpu;

    if (!g)
        return;
    i3d_gpu_wait(r, 0, 0xffffffff);
    i81x_vk_log("i81x GPU: %llu batches on the GPU, %llu left to the CPU; %llu KB up (%llu us), %llu KB down (%llu us), waiting %llu us\n",
               (unsigned long long) g->batches, (unsigned long long) g->fallbacks, (unsigned long long) (g->up_bytes >> 10),
               (unsigned long long) g->us_up, (unsigned long long) (g->down_bytes >> 10), (unsigned long long) g->us_down,
               (unsigned long long) g->us_wait);
    i81x_vk_log("i81x GPU: on the GPU: uploads %llu us, kernel %llu us, download %llu us; %llu spans in %llu rows\n",
               (unsigned long long) (g->ts_ns[0] / 1000), (unsigned long long) (g->ts_ns[1] / 1000),
               (unsigned long long) (g->ts_ns[2] / 1000), (unsigned long long) g->spans, (unsigned long long) g->rows);
    i81x_vk_fallbacks(&g->vk, 1);
    i81x_vk_close(&g->vk);
    free(g);
    r->gpu = NULL;
}

#endif
