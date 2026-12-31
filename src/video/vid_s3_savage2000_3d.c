/*
 * Beige    The S3 Savage2000's 3D engine, drawn on the CPU. Included by vid_s3_savage.c.
 *
 *          Its registers are the BCI's set-register numbers 4000h-41FFh, kept in s2k_regs[]:
 *            4140h-414Fh  fog table                4164h  shading, depth mode, coordinate sets
 *            4166h        target                   416Ah, 416Bh  clip, dither, culling, write mask
 *            416Ch-416Dh  depth buffer and test    4172h  fog
 *            4174h        stencil                  417Ah, 417Bh  texture factor, depth bias
 *            4180h        blending, alpha test     4181h  the last step after the combiners
 *            4182h        palette                  4183h-41B2h  four texture units, 12 each
 *            41B3h-41B6h  two combiners, a colour and an alpha word each
 *
 *          What the registers do was worked out from what S3's drivers write for each Direct3D and
 *          OpenGL state. The transform and lighting (4000h-4130h) is in vid_s3_savage2000_tl.c.
 */

#define S2K3D(r) (dev->s2k_regs[r])

static const savage2000_tile_t savage2000_tiles[5] = {
    { 7, 6, 4, 4, 3, 2, 2, 2, 2 }, /* DXT1 */
    { 6, 6, 4, 3, 0, 0, 4, 0, 3 }, /* 8 bpp */
    { 6, 6, 4, 3, 4, 2, 2, 2, 1 }, /* DXT2-5 */
    { 6, 5, 3, 3, 1, 0, 3, 0, 3 }, /* 16 bpp */
    { 5, 5, 3, 3, 2, 0, 3, 0, 3 }, /* 32 bpp */
};

static const uint8_t savage2000_fmt_tile[16] = { 0, 1, 1, 4, 3, 3, 3, 1, 2, 2, 0, 1, 1, 1, 1, 1 };

/* Offset of texel (u, v), or of its S3TC block, in a level of 2^wlog x 2^hlog. The levels below 4x4
   are to the right of the 4x4 one, in its block: 2x2 from texel 4, 1x1 from texel 6. */
static uint32_t
savage2000_texel_off(const savage2000_tile_t *t, int wlog, int hlog, uint32_t u, uint32_t v)
{
    int      wl    = MAX(MIN(wlog, t->wl), t->wmin);
    int      hl    = MAX(MIN(hlog, t->hl), t->hmin);
    uint32_t tiles = (wlog > wl) ? (1 << (wlog - wl)) : 1;
    int      pos   = t->low;
    int      xs    = t->xs + t->xn;
    int      ys    = t->ys + t->yn;
    uint32_t off;

    if ((wlog <= 1) && (hlog <= 1)) {
        u += (wlog || hlog) ? 4 : 6;
    }

    off = ((u >> t->xs) & ((1 << t->xn) - 1)) << pos;
    pos += t->xn;
    off |= ((v >> t->ys) & ((1 << t->yn) - 1)) << pos;
    pos += t->yn;
    off |= ((u & ((1 << wl) - 1)) >> xs) << pos;
    pos += wl - xs;
    off |= ((v & ((1 << hl) - 1)) >> ys) << pos;
    pos += hl - ys;
    off += ((v >> hl) * tiles + (u >> wl)) << pos;

    /* Neighbouring rows of tiles start in different memory banks. */
    if ((wlog > t->wl) && (hlog > t->hl))
        off ^= ((v >> hl) & 1) << 12;
    return off;
}

/* The same looked up: u and v each have their own bits of the offset, so it is a value for u with one
   for v. A table for each kind of tile and size, made when a texture of that size is first used. */
#define S2K_TAB_LOG 11

static uint32_t *savage2000_tabs[5][S2K_TAB_LOG + 1][S2K_TAB_LOG + 1];

static void
savage2000_tab_make(int kind, int wlog, int hlog)
{
    const savage2000_tile_t *t = &savage2000_tiles[kind];
    uint32_t                *p;

    if ((wlog > S2K_TAB_LOG) || (hlog > S2K_TAB_LOG) || savage2000_tabs[kind][wlog][hlog])
        return;
    p = (uint32_t *) malloc(((1 << wlog) + (1 << hlog)) * sizeof(uint32_t));
    for (int u = 0; u < (1 << wlog); u++)
        p[u] = savage2000_texel_off(t, wlog, hlog, u, 0);
    for (int v = 0; v < (1 << hlog); v++)
        p[(1 << wlog) + v] = savage2000_texel_off(t, wlog, hlog, 0, v) ^ p[0];
    savage2000_tabs[kind][wlog][hlog] = p;
}

/* Texture unit n's registers. */
static void
savage2000_tex_setup(savage_t *dev, int n, savage2000_tex_t *t)
{
    const uint32_t *r = &S2K3D(0x4183 + n * 12);

    t->on     = !!(r[0] & 0x00800000);
    t->minl   = r[0] & 3; /* 0 point, 1 linear, 2 trilinear with the unit beside it */
    t->magl   = !!(r[0] & 4);
    t->mip    = !!(r[0] & 8);
    t->lod    = (float) (int8_t) ((r[0] >> 4) & 0xff) / 4.0f; /* log2 of the larger side, and the bias */
    t->key    = !!(r[0] & 0x4000);
    t->levels = MIN((int) ((r[0] >> 15) & 0xf) + 1, 10);
    t->umode  = (r[0] >> 19) & 3;
    t->vmode  = (r[0] >> 21) & 3;
    t->set    = (S2K3D(0x4164) >> (24 + ((r[0] >> 23) & 6))) & 3;
    t->wlog   = r[1] & 0xf;
    t->hlog   = (r[1] >> 4) & 0xf;
    t->fmt    = (r[1] >> 8) & 0xf;
    t->keyval = r[1] >> 16;
    t->tile   = &savage2000_tiles[savage2000_fmt_tile[t->fmt]];
    for (int i = 0; i < 10; i++)
        t->addr[i] = r[2 + i] & ~0xe; /* bit 0: system memory; with bit 1 (Beige's), its copy */
    t->pal = S2K3D(0x4182);
    if (t->on) {
        for (int i = 0; i < (t->mip ? t->levels : 1); i++)
            savage2000_tab_make(savage2000_fmt_tile[t->fmt], MAX(t->wlog - i, 0), MAX(t->hlog - i, 0));
    }
}

/* A texel of a level as ARGB8888; *raw gets what the colour key looks at. */
static uint32_t
savage2000_texel(savage_t *dev, const savage2000_tex_t *t, int level, int u, int v, uint32_t *raw)
{
    /* The levels below 4x4 are in the 4x4 one's block: their own registers are not looked at (S3's
       Direct3D drivers leave them 0, its OpenGL driver points them at the next texture). */
    int      lv   = MIN(level, MAX(MAX(t->wlog, t->hlog) - 2, 0));
    int      sys  = t->addr[lv] & 3;
    int      wlog = MAX(t->wlog - level, 0);
    int      hlog = MAX(t->hlog - level, 0);
    uint32_t addr = t->addr[lv] & ~0xf;
    uint32_t c;

    if ((wlog <= S2K_TAB_LOG) && (hlog <= S2K_TAB_LOG)) {
        const uint32_t *tab = savage2000_tabs[t->tile - savage2000_tiles][wlog][hlog];

        addr += tab[u] ^ tab[(1 << wlog) + v];
    } else
        addr += savage2000_texel_off(t->tile, wlog, hlog, u, v);

    switch (t->fmt) {
        case 1: /* palette, 565 entries */
        case 2: /* palette, 1555 entries */
        case 7: /* palette, 4444 entries (as the other Savages') */
            c    = savage_3d_read(dev, sys, addr, 1);
            c    = savage_3d_read(dev, 0, (t->pal & ~0xf) + (c << 1), 2);
            *raw = c;
            return (t->fmt == 1) ? savage_565_to_argb(c) : ((t->fmt == 2) ? savage_1555_to_argb(c) : savage_4444_to_argb(c));

        case 4:
        case 5:
        case 6:
            c    = savage_3d_read(dev, sys, addr, 2);
            *raw = c;
            return (t->fmt == 4) ? savage_1555_to_argb(c) : ((t->fmt == 5) ? savage_4444_to_argb(c) : savage_565_to_argb(c));

        case 3:
            c = savage_3d_read(dev, sys, addr, 4);
            break;

        case 8: /* DXT2, DXT3 */
        case 9: /* DXT4, DXT5 */
            c = savage_dxt1_texel(savage_3d_read(dev, sys, addr + 8, 4), savage_3d_read(dev, sys, addr + 12, 4), u, v, 1);
            c = (c & 0xffffff) | (savage_s3tc_alpha(dev, sys, addr, t->fmt, u, v) << 24);
            break;

        case 0:
        case 10:
            c = savage_dxt1_texel(savage_3d_read(dev, sys, addr, 4), savage_3d_read(dev, sys, addr + 4, 4), u, v, 0);
            break;

        case 12: /* L8 */
            c = 0xff000000 | (savage_3d_read(dev, sys, addr, 1) * 0x010101);
            break;

        case 14: /* the other Savages' I8 and A8: no driver sends them */
            c = savage_3d_read(dev, sys, addr, 1) * 0x01010101;
            break;
        case 15:
            c = (savage_3d_read(dev, sys, addr, 1) << 24) | 0xffffff;
            break;

        default: /* 13 (and 11): A4L4 */
            c = savage_3d_read(dev, sys, addr, 1);
            c = (((c >> 4) * 0x11) << 24) | (((c & 0x0f) * 0x11) * 0x010101);
            break;
    }
    *raw = ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
    return c;
}

/* An S3TC block's four colours, kept while a triangle is drawn. */
typedef struct {
    uint32_t addr, idx;
    uint32_t c[4];
} savage2000_block_t;

#define S2K_BLOCKS 4 /* a texture unit, a power of two */

/* The four texels at (u[0] or u[1], v[0] or v[1]), for smoothing. */
static inline void
savage2000_texels(savage_t *dev, const savage2000_tex_t *t, int level, const int *u, const int *v, uint32_t *c, savage2000_block_t *blk)
{
    int             lv   = MIN(level, MAX(MAX(t->wlog, t->hlog) - 2, 0));
    int             wlog = MAX(t->wlog - level, 0);
    int             hlog = MAX(t->hlog - level, 0);
    uint32_t        base = t->addr[lv] & ~0xf;
    uint32_t        mask = dev->svga.vram_mask;
    const uint8_t  *vram = dev->svga.vram;
    const uint32_t *tab;
    uint32_t        raw, a[4];

    if ((t->addr[lv] & 3) == 3) {
        vram = dev->s2k_pool;
        mask = 0xffffffff;
    }
    if (((t->addr[lv] & 3) == 1) || (wlog > S2K_TAB_LOG) || (hlog > S2K_TAB_LOG) || !((1 << t->fmt) & 0x0779)) {
        for (int i = 0; i < 4; i++)
            c[i] = savage2000_texel(dev, t, level, u[i & 1], v[i >> 1], &raw);
        return;
    }

    tab = savage2000_tabs[t->tile - savage2000_tiles][wlog][hlog];
    for (int i = 0; i < 4; i++)
        a[i] = (base + (tab[u[i & 1]] ^ tab[(1 << wlog) + v[i >> 1]])) & mask;

    switch (t->fmt) {
        case 3:
            for (int i = 0; i < 4; i++)
                c[i] = *(const uint32_t *) &vram[a[i] & ~3];
            break;
        case 4:
            for (int i = 0; i < 4; i++)
                c[i] = savage_1555_to_argb(*(const uint16_t *) &vram[a[i] & ~1]);
            break;
        case 5:
            for (int i = 0; i < 4; i++)
                c[i] = savage_4444_to_argb(*(const uint16_t *) &vram[a[i] & ~1]);
            break;
        case 6:
            for (int i = 0; i < 4; i++)
                c[i] = savage_565_to_argb(*(const uint16_t *) &vram[a[i] & ~1]);
            break;
        default: { /* 0 and 10 DXT1; 8 and 9 with alpha in the block's first half */
            int alpha = (t->fmt == 8) || (t->fmt == 9);

            for (int i = 0; i < 4; i++) {
                savage2000_block_t *b = &blk[(a[i] >> (alpha ? 4 : 3)) & (S2K_BLOCKS - 1)];

                if (b->addr != a[i]) {
                    uint32_t col = savage_3d_read(dev, 0, a[i] + (alpha ? 8 : 0), 4);

                    b->addr = a[i];
                    b->idx  = savage_3d_read(dev, 0, a[i] + (alpha ? 12 : 4), 4);
                    for (int k = 0; k < 4; k++)
                        b->c[k] = savage_dxt1_texel(col, 0xe4, k, 0, alpha);
                }
                c[i] = b->c[(b->idx >> ((((v[i >> 1] & 3) << 2) + (u[i & 1] & 3)) << 1)) & 3];
                if (alpha)
                    c[i] = (c[i] & 0xffffff) | (savage_s3tc_alpha(dev, 0, a[i], t->fmt, u[i & 1], v[i >> 1]) << 24);
            }
            break;
        }
    }
}

/* Two of a colour's channels in the halves of 64 bits: blue and red, or green and alpha. */
static inline uint64_t
savage2000_two(uint32_t c)
{
    return (c & 0xff) | ((uint64_t) (c & 0xff0000) << 16);
}

static uint32_t
savage2000_sample(savage_t *dev, const savage2000_tex_t *t, int level, float u, float v, int linear, savage2000_block_t *blk)
{
    int      wlog = MAX(t->wlog - level, 0);
    int      hlog = MAX(t->hlog - level, 0);
    int      tw   = 1 << wlog;
    int      th   = 1 << hlog;
    float    fu   = u * (float) tw;
    float    fv   = v * (float) th;
    uint32_t c[4], raw, a, b, out = 0;
    int      u0, v0, ui[2], vi[2];
    int      keyed = 0;

    if (!(fabsf(fu) < 1.0e8f) || !(fabsf(fv) < 1.0e8f)) /* also not a number */
        fu = fv = 0.0f;

    if (t->key || !linear) {
        out = savage2000_texel(dev, t, level, savage_3d_wrap((int) floorf(fu), tw, t->umode),
                               savage_3d_wrap((int) floorf(fv), th, t->vmode), &raw);
        keyed = t->key && ((raw & 0xffff) == t->keyval);
        if (!linear)
            return keyed ? (out & 0xffffff) : out;
        out = 0;
    }

    fu -= 0.5f;
    fv -= 0.5f;
    u0 = (int) floorf(fu);
    v0 = (int) floorf(fv);
    a  = (uint32_t) ((fu - (float) u0) * 256.0f);
    b  = (uint32_t) ((fv - (float) v0) * 256.0f);
    ui[0] = savage_3d_wrap(u0, tw, t->umode);
    ui[1] = savage_3d_wrap(u0 + 1, tw, t->umode);
    vi[0] = savage_3d_wrap(v0, th, t->vmode);
    vi[1] = savage_3d_wrap(v0 + 1, th, t->vmode);

    savage2000_texels(dev, t, level, ui, vi, c, blk);
    for (int sh = 0; sh < 16; sh += 8) {
        uint64_t top = savage2000_two(c[0] >> sh) * (256 - a) + savage2000_two(c[1] >> sh) * a;
        uint64_t bot = savage2000_two(c[2] >> sh) * (256 - a) + savage2000_two(c[3] >> sh) * a;

        top = top * (256 - b) + bot * b + 0x0000800000008000ull;
        out |= (uint32_t) (((top >> 16) & 0xff) | ((top >> 32) & 0xff0000)) << sh;
    }
    return keyed ? (out & 0xffffff) : out;
}

/* Colours in four 16-bit lanes: blue, green, red, alpha. */
static inline simde__m128i
savage2000_lanes(uint32_t c)
{
    return simde_mm_unpacklo_epi8(simde_mm_cvtsi32_si128((int) c), simde_mm_setzero_si128());
}

static inline simde__m128i
savage2000_l64(const uint64_t *v)
{
    return simde_mm_loadl_epi64((const simde__m128i *) v);
}

static inline uint32_t
savage2000_pack(simde__m128i v)
{
    return (uint32_t) simde_mm_cvtsi128_si32(simde_mm_packus_epi16(v, v));
}

/* (t + 127) / 255, for t up to 255 x 255 */
static inline simde__m128i
savage2000_div255(simde__m128i t)
{
    t = simde_mm_add_epi16(t, simde_mm_set1_epi16(127));
    return simde_mm_srli_epi16(simde_mm_add_epi16(simde_mm_add_epi16(t, simde_mm_set1_epi16(1)), simde_mm_srli_epi16(t, 8)), 8);
}

static inline simde__m128i
savage2000_mul(simde__m128i a, simde__m128i b)
{
    return savage2000_div255(simde_mm_mullo_epi16(a, b));
}

static inline simde__m128i
savage2000_alpha(simde__m128i v)
{
    return simde_mm_shufflelo_epi16(v, 0xff);
}

/* One combiner: colour = X x Y + C x D and the same for alpha, every input 0-255.
   Sources: 0 and 1 the two textures, 2 diffuse, 3 the texture factor, 4 specular, 5 the combiner
   before, 6 how far the level of detail is between two mipmaps. */
static inline simde__m128i
savage2000_arg(const savage2000_arg_t *a, const simde__m128i *src)
{
    simde__m128i c = src[a->csrc];

    if (a->crep)
        c = savage2000_alpha(c);
    return simde_mm_xor_si128(simde_mm_or_si128(simde_mm_and_si128(c, savage2000_l64(&a->con)),
                                                simde_mm_and_si128(src[a->asrc], savage2000_l64(&a->aon))), savage2000_l64(&a->inv));
}

static void
savage2000_arg_set(savage2000_arg_t *a, int csrc, int crep, int con, int cinv, int asrc, int aon, int ainv)
{
    a->csrc = csrc & 7;
    a->crep = !!crep;
    a->asrc = asrc & 7;
    a->con  = con ? 0x000000ff00ff00ffull : 0;
    a->aon  = aon ? 0x00ff000000000000ull : 0;
    a->inv  = (cinv ? 0x000000ff00ff00ffull : 0) | (ainv ? 0x00ff000000000000ull : 0);
}

/* A combiner's colour and alpha words. */
static void
savage2000_combine_setup(savage2000_tri_t *t, int c)
{
    uint32_t          cw = t->comb[c * 2], aw = t->comb[c * 2 + 1];
    savage2000_arg_t *a  = t->arg[c];
    int               cd = !!((cw >> 28) & 3);
    int               ad = !!(aw & 0x100000); /* D is used; bit 21 is only always set, as bit 30 of the colour word */
    uint64_t          cl = 0, al = 0;

    for (int i = 0; i < 3; i++)
        savage2000_arg_set(&a[i], cw >> (i * 4), cw & (0x10000 << i), cw & (0x200000 << (i * 2)), cw & (0x100000 << (i * 2)),
                           aw >> (i * 3), aw & (0x2000 << (i * 2)), aw & (0x1000 << (i * 2)));
    savage2000_arg_set(&a[3], cw >> 12, cw & 0x80000, cd && (cw & 0x8000000), !cd || (cw & 0x4000000), aw >> 9, ad && (aw & 0x80000),
                       !ad || (aw & 0x40000));

    if ((cw & 0x03f00000) == 0x02d00000) /* 1 x (1 - B) + C: taken to be C - B, a subtraction (the drivers
                                            write the same for adding a complemented B) */
        cl = 255;
    else if (!cd && ((cw & 0x0c000000) == 0x0c000000))
        cl = 128; /* add signed */
    if ((aw & 0x3f000) == 0x2d000)
        al = 255;
    else if (!ad && ((aw & 0xc0000) == 0xc0000))
        al = 128;
    t->less[c] = cl * 0x0000000100010001ull | (al << 48);
}

static inline simde__m128i
savage2000_combine(const savage2000_tri_t *t, int c, const simde__m128i *src, int dot)
{
    const savage2000_arg_t *a = t->arg[c];
    simde__m128i            v;

    if (dot) {
        /* The dot product of C and B, each -1 to 1. */
        uint32_t sb = savage2000_pack(src[a[1].csrc]);
        uint32_t sc = savage2000_pack(src[a[2].csrc]);
        int      n  = 0;

        for (int sh = 0; sh < 24; sh += 8)
            n += ((int) ((sc >> sh) & 0xff) * 2 - 255) * ((int) ((sb >> sh) & 0xff) * 2 - 255);
        return simde_mm_set1_epi16((int16_t) savage_clamp255(n / 255));
    }

    v = simde_mm_add_epi16(savage2000_mul(savage2000_arg(&a[0], src), savage2000_arg(&a[1], src)),
                           savage2000_mul(savage2000_arg(&a[2], src), savage2000_arg(&a[3], src)));
    v = simde_mm_sub_epi16(v, savage2000_l64(&t->less[c]));
    return simde_mm_min_epi16(simde_mm_max_epi16(v, simde_mm_setzero_si128()), simde_mm_set1_epi16(255));
}

/* Blend factors: D3DBLEND less one. */
static inline simde__m128i
savage2000_blend_factor(int mode, simde__m128i s, simde__m128i d)
{
    const simde__m128i one = simde_mm_set1_epi16(255);

    switch (mode) {
        case 0:
            return simde_mm_setzero_si128();
        case 1:
            return one;
        case 2:
            return s;
        case 3:
            return simde_mm_xor_si128(s, one);
        case 4:
            return savage2000_alpha(s);
        case 5:
            return simde_mm_xor_si128(savage2000_alpha(s), one);
        case 6:
            return savage2000_alpha(d);
        case 7:
            return simde_mm_xor_si128(savage2000_alpha(d), one);
        case 8:
            return d;
        case 9:
            return simde_mm_xor_si128(d, one);
        default: /* 10: source alpha saturated, 1 for the alpha */
            return simde_mm_or_si128(simde_mm_min_epi16(savage2000_alpha(s), simde_mm_xor_si128(savage2000_alpha(d), one)),
                                     simde_mm_set_epi16(0, 0, 0, 0, 255, 0, 0, 0));
    }
}

/* The interpolated colours, alpha first, rounded and held to 0-255. */
static inline simde__m128i
savage2000_colour(const double c[3][4], const double *ew, double q)
{
    simde__m128  f[2];
    simde__m128i i;

    for (int k = 0; k < 2; k++) {
        simde__m128d v = simde_mm_add_pd(simde_mm_mul_pd(simde_mm_set1_pd(ew[0]), simde_mm_loadu_pd(&c[0][k * 2])),
                                         simde_mm_mul_pd(simde_mm_set1_pd(ew[1]), simde_mm_loadu_pd(&c[1][k * 2])));

        v    = simde_mm_add_pd(v, simde_mm_mul_pd(simde_mm_set1_pd(ew[2]), simde_mm_loadu_pd(&c[2][k * 2])));
        f[k] = simde_mm_cvtpd_ps(simde_mm_div_pd(v, simde_mm_set1_pd(q)));
    }
    i = simde_mm_cvttps_epi32(simde_mm_add_ps(simde_mm_movelh_ps(f[0], f[1]), simde_mm_set1_ps(0.5f)));
    i = simde_mm_shufflelo_epi16(simde_mm_packs_epi32(i, i), 0x1b);
    return simde_mm_min_epi16(simde_mm_max_epi16(i, simde_mm_setzero_si128()), simde_mm_set1_epi16(255));
}

/* The depth of a pixel as the buffer has it, 0 to 1. 4164h 6:5: 2 takes Z; 0 takes W, scaled so that
   the nearest power of two above the farthest W is 1 (416Dh 14:7 has the exponent; Direct3D's W
   buffering); 1 is what the OpenGL driver uses with a perspective projection, Z then being the same
   depth. */
static inline float
savage2000_depth(const savage2000_tri_t *t, float z, float rhw)
{
    if (!t->wbuf)
        return z;
    return (rhw > 0.0f) ? (t->wscale / rhw) : 1.0f;
}

/* 8 bits to 5 or 6 with the ordered dither the drivers load at 413Ch-413Fh: 3-bit steps for red and
   blue, 2-bit ones for green, 4 x 4. */
static inline uint32_t
savage2000_dither(const savage2000_tri_t *t, uint32_t r, uint32_t g, uint32_t b, int x, int y)
{
    int      i   = ((y & 3) << 2) | (x & 3);
    int      bit = i * 3;
    uint64_t w   = (uint64_t) t->dith[0] | ((uint64_t) t->dith[1] << 32);
    uint32_t d3  = (w >> bit) & 7;
    uint32_t d2  = (t->dith[3] >> (i * 2)) & 3;

    r = (r - (r >> 5) + d3) >> 3;
    g = (g - (g >> 6) + d2) >> 2;
    b = (b - (b >> 5) + d3) >> 3;
    return (r << 11) | (g << 5) | b;
}

/* A pixel's depth against the buffer's: *zval its own, *zaddr and *zcur (with the stencil in 31:24) what
   is there. Without stencil a pixel that fails changes nothing, so it need not be coloured. */
static inline int
savage2000_ztest(savage_t *dev, const savage2000_tri_t *t, int x, int y, float depth, uint32_t *zaddr, uint32_t *zval, uint32_t *zcur)
{
    float   dmax = t->z32 ? 16777215.0f : 65535.0f;
    double  d    = (depth > 0.0f) ? ((depth < 1.0f) ? depth : 1.0f) : 0.0f;
    int64_t zi   = (int64_t) (d * dmax) - t->zbias;

    *zval  = (uint32_t) ((zi < 0) ? 0 : ((zi > (int64_t) dmax) ? (int64_t) dmax : zi));
    *zaddr = savage2000_tiled_addr(t->zbase, t->ztiles, x << (t->z32 ? 2 : 1), y, t->z32 ? 4 : 2) & dev->svga.vram_mask;
    *zcur  = t->z32 ? *(uint32_t *) &dev->svga.vram[*zaddr] : *(uint16_t *) &dev->svga.vram[*zaddr];
    return savage_3d_compare(t->dtest & 7, *zval, *zcur & 0xffffff);
}

static inline void
savage2000_pixel(savage_t *dev, const savage2000_tri_t *t, int x, int y, float depth, int zpass, uint32_t zaddr, uint32_t zval,
                 uint32_t zcur, const float *uv, const float *lod, simde__m128i diff, simde__m128i spec,
                 savage2000_block_t (*blk)[S2K_BLOCKS])
{
    const simde__m128i rgb   = simde_mm_set_epi16(0, 0, 0, 0, 0, 255, 255, 255);
    const simde__m128i one   = simde_mm_set1_epi16(255);
    uint32_t           dtest = t->dtest;
    uint32_t           sten  = t->stencil;
    uint32_t           blend = t->blend;
    uint32_t           last  = t->last;
    simde__m128i       src[8];
    simde__m128i       cur;
    uint32_t           scur = zcur >> 24;

    zcur &= 0xffffff;

    /* The combiners. Units 0 and 1 go to the first, 2 and 3 to the second. */
    src[0] = src[1] = src[7] = one;
    src[2] = cur = diff;
    src[3] = savage2000_lanes(t->factor);
    src[4] = spec;
    src[5] = simde_mm_setzero_si128();
    for (int c = 0; c < (t->second ? 2 : 1); c++) {
        float frac = 0.0f;

        for (int n = 0; n < 2; n++) {
            const savage2000_tex_t *tx = &t->tex[c * 2 + n];
            const float            *tc = &uv[tx->set * 2];
            float                   l  = lod[c * 2 + n];
            int                     level = 0;
            int                     linear = tx->minl;

            src[n] = one;
            if (!tx->on)
                continue;
            if (l <= 0.0f)
                linear = tx->magl;
            else if (tx->mip) {
                if (t->pair[c]) { /* trilinear: the two units have the two levels */
                    float top = (float) (tx->levels - 1);

                    level = (l >= top) ? (tx->levels - 1) : (int) l;
                    frac  = (l >= top) ? 0.0f : (l - (float) level);
                    level = MIN(level + n, tx->levels - 1);
                } else
                    level = (l >= (float) (tx->levels - 1)) ? (tx->levels - 1) : MIN((int) (l + 0.5f), tx->levels - 1);
            }
            if (n && t->twin[c] && ((l <= 0.0f) || !tx->mip || !t->pair[c])) {
                src[1] = src[0]; /* the same again */
                continue;
            }
            src[n] = savage2000_lanes(savage2000_sample(dev, tx, level, tc[0], tc[1], linear, blk[c * 2 + n]));
        }
        src[6] = simde_mm_set1_epi16((int16_t) (uint8_t) (uint32_t) (frac * 255.0f + 0.5f));
        if (c)
            src[5] = cur;
        cur = savage2000_combine(t, c, src, !(c && t->second) && t->dot);
        if (!t->second)
            src[5] = cur;
    }

    /* The last step: times one more source, scaled, and specular added. */
    cur = savage2000_mul(cur, savage2000_arg(&t->scale, src));
    cur = simde_mm_min_epi16(simde_mm_mullo_epi16(cur, savage2000_l64(&t->shift)), one);
    if (last & 0x80)
        cur = simde_mm_min_epi16(simde_mm_add_epi16(cur, simde_mm_and_si128(src[4], rgb)), one);

    /* Alpha test. */
    if ((blend & 0x400000) && !savage_3d_compare((blend >> 23) & 7, simde_mm_extract_epi16(cur, 3), (blend >> 8) & 0xff))
        return;

    /* Fog: 255 is none. The factor is the specular alpha, or the 64-entry table over the depths
       from 1 - 2^-shift to 1. */
    if (t->fog & 0x08000000) {
        uint32_t     fog = t->fog;
        uint32_t     f;
        simde__m128i v;

        if (((fog >> 28) & 3) == 2)
            f = simde_mm_extract_epi16(src[4], 3);
        else {
            float range = 1.0f / (float) (1 << ((fog >> 24) & 7));
            float pos   = (depth - (1.0f - range)) / range * 64.0f;
            int   idx   = (pos > 0.0f) ? ((pos < 63.0f) ? (int) pos : 63) : 0;

            f = (t->fogtab[idx >> 2] >> ((idx & 3) << 3)) & 0xff;
        }
        v   = savage2000_div255(simde_mm_add_epi16(simde_mm_mullo_epi16(cur, simde_mm_set1_epi16((int16_t) f)),
                                                   simde_mm_mullo_epi16(savage2000_lanes(fog), simde_mm_set1_epi16((int16_t) (255 - f)))));
        cur = simde_mm_or_si128(simde_mm_and_si128(v, rgb), simde_mm_andnot_si128(rgb, cur));
    }

    /* Depth and stencil. */
    if (t->zuse) {
        if (t->sten) {
            uint32_t ref  = (dtest >> 16) & 0xff;
            uint32_t rmsk = (sten >> 4) & 0xff;
            uint32_t wmsk = (sten >> 12) & 0xff;
            int      ok   = savage_3d_compare(sten & 7, ref & rmsk, scur & rmsk);
            int      op   = (sten >> (!ok ? 20 : (zpass ? 26 : 23))) & 7;
            uint32_t news = (scur & ~wmsk) | (savage4_stencil_op(op, scur, ref) & wmsk);

            zpass = zpass && ok;
            if (news != scur) {
                *(uint32_t *) &dev->svga.vram[zaddr] = (news << 24) | zcur;
                savage_3d_mark(dev, zaddr >> 12);
                scur                                 = news;
            }
        }
        if (!zpass)
            return;
        if (t->zwrite) {
            if (t->z32)
                *(uint32_t *) &dev->svga.vram[zaddr] = (scur << 24) | zval;
            else
                *(uint16_t *) &dev->svga.vram[zaddr] = zval;
            savage_3d_mark(dev, zaddr >> 12);
        }
    }

    if (t->nocolour)
        return;

    {
        uint32_t daddr = savage2000_tiled_addr(t->dbase, t->dtiles, x << (t->d32 ? 2 : 1), y, t->d32 ? 4 : 2) & dev->svga.vram_mask;
        int      dm    = blend & 0xf;
        int      sm    = (blend >> 4) & 0xf;

        uint32_t out;

        if (dm || (sm != 1)) {
            simde__m128i d = savage2000_lanes(t->d32 ? *(uint32_t *) &dev->svga.vram[daddr]
                                                     : savage_565_to_argb(*(uint16_t *) &dev->svga.vram[daddr]));

            cur = simde_mm_add_epi16(savage2000_mul(cur, savage2000_blend_factor(sm, cur, d)),
                                     savage2000_mul(d, savage2000_blend_factor(dm, cur, d))); /* held to 255 below */
        }
        out = savage2000_pack(cur);

        if (t->d32)
            *(uint32_t *) &dev->svga.vram[daddr] = out;
        else if (t->dither)
            *(uint16_t *) &dev->svga.vram[daddr] = savage2000_dither(t, (out >> 16) & 0xff, (out >> 8) & 0xff, out & 0xff, x, y);
        else
            *(uint16_t *) &dev->svga.vram[daddr] = ((out >> 8) & 0xf800) | ((out >> 5) & 0x07e0) | ((out >> 3) & 0x001f);
        savage_3d_mark(dev, daddr >> 12);
    }
}

/* What the registers say, once for all the triangles until one is written again. */
static void
savage2000_state(savage_t *dev, savage2000_tri_t *t)
{
    uint32_t ctrl  = S2K3D(0x4164);
    uint32_t dst   = S2K3D(0x4166);
    uint32_t depth = S2K3D(0x416c);
    uint32_t dtest = S2K3D(0x416d);
    int      shift = (int8_t) ((dtest >> 7) & 0xff);
    int32_t  bias  = (int32_t) S2K3D(0x417b);

    for (int n = 0; n < 4; n++)
        savage2000_tex_setup(dev, n, &t->tex[n]);
    /* With a texture on both units of a pair, for trilinear filtering, the drivers leave the second
       one pointing at a coordinate set the vertices do not have: it takes the first one's. If they
       have it, the two are meant to differ (an embossed texture less itself, moved a little). */
    for (int n = 1; n < 4; n += 2) {
        if (t->tex[n].on && t->tex[n - 1].on && (t->tex[n].addr[0] == t->tex[n - 1].addr[0]) && !(dev->s2k_sets & (1 << t->tex[n].set)))
            t->tex[n].set = t->tex[n - 1].set;
    }

    t->second = !!(S2K3D(0x4181) & 0x400000);
    t->dot    = ((S2K3D(0x4181) >> 10) & 3) == 3;
    for (int c = 0; c < 2; c++) {
        const savage2000_tex_t *a = &t->tex[c * 2];
        const savage2000_tex_t *b = a + 1;

        t->pair[c] = a->on && b->on && (a->minl == 2) && (b->minl == 2) && (a->addr[0] == b->addr[0]) && (a->set == b->set);
    }

    t->d32    = !!(dst & 0x80000000);
    t->dtiles = (dst & 0x3f) ? (dst & 0x3f) : 64;
    t->dbase  = ((dst & 0x7fffffff) >> 6) << 10;
    t->dither = !!(S2K3D(0x416a) & 0x01000000);

    t->z32    = !!(depth & 0x80000000);
    t->ztiles = ((depth >> 23) & 0x3f) ? ((depth >> 23) & 0x3f) : 64;
    t->zbase  = (depth & 0xffff) << 12;
    t->zwrite = !!(depth & 0x00020000);
    t->sten   = t->z32 && (S2K3D(0x4174) & 8);
    t->zuse   = ((dtest & 7) != 7) || t->zwrite || t->sten;
    t->zbias  = ((bias > -0x10000) && (bias < 0x10000)) ? bias : 0; /* OpenGL's has another scale */
    t->wbuf   = !((ctrl >> 5) & 3);
    t->wscale = ldexpf(1.0f, -(shift + (t->z32 ? 31 : 29)));

    t->flat     = !!(ctrl & 0x2000);
    t->cull     = (S2K3D(0x416a) >> 26) & 3;
    t->nocolour = (S2K3D(0x416b) >> 28) == 0xf;
    t->cl       = S2K3D(0x416a) & 0x7ff;
    t->ct       = (S2K3D(0x416a) >> 11) & 0x1fff;
    t->cr       = S2K3D(0x416b) & 0x7ff;
    t->cb       = (S2K3D(0x416b) >> 11) & 0x1fff;
    /* Both of S3's Direct3D drivers give the row after the last one here (and the last column), its
       OpenGL and MeTaL the last row. Taken as it stands, the depth buffer's row too many shows on top
       of the picture that follows it. 4167h, which only the Direct3D drivers set, tells them apart:
       a guess, no real card has been looked at. */
    if (S2K3D(0x4167) && t->cb)
        t->cb--;

    /* What the pixels need, so that they never look at the registers. */
    t->dtest   = dtest;
    t->stencil = S2K3D(0x4174);
    t->blend   = S2K3D(0x4180);
    t->last    = S2K3D(0x4181);
    t->factor  = S2K3D(0x417a);
    t->fog     = S2K3D(0x4172);
    for (int i = 0; i < 4; i++) {
        t->comb[i] = S2K3D(0x41b3 + i);
        t->dith[i] = S2K3D(0x413c + i);
    }
    for (int i = 0; i < 16; i++)
        t->fogtab[i] = S2K3D(0x4140 + i);
    for (int c = 0; c < 2; c++) {
        const savage2000_tex_t *a = &t->tex[c * 2];
        const savage2000_tex_t *b = a + 1;

        savage2000_combine_setup(t, c);
        t->twin[c] = a->on && b->on && (a->set == b->set) && !((S2K3D(0x4183 + c * 24) ^ S2K3D(0x418f + c * 24)) & ~0x01800000);
        for (int i = 1; i < 12; i++)
            t->twin[c] &= S2K3D(0x4183 + c * 24 + i) == S2K3D(0x418f + c * 24 + i);
    }
    savage2000_arg_set(&t->scale, t->last >> 2, t->last & 0x20, !(t->last & 1), (t->last & 1) || (t->last & 0x40), t->last >> 14,
                       !(t->last & 0x1000), (t->last & 0x1000) || (t->last & 0x20000));
    t->shift = (t->dot ? 1ull : (1ull << ((t->last >> 10) & 3))) * 0x0000000100010001ull | (1ull << (48 + ((t->last >> 20) & 3)));

    memset(t->need, 0, sizeof(t->need));
    memset(t->lod_set, 0, sizeof(t->lod_set));
    for (int n = 0; n < 4; n++) {
        savage2000_tex_t *tx  = &t->tex[n];
        int               big = MAX(tx->wlog, tx->hlog);

        tx->lod_used = 0;

        /* The size against the larger side's, and the coordinates in use. */
        t->su[n] = ldexpf(1.0f, tx->wlog - big);
        t->sv[n] = ldexpf(1.0f, tx->hlog - big);
        if (!tx->on || ((n >= 2) && !t->second))
            continue;
        t->need[tx->set & 3] = 1;
        tx->lod_used         = tx->mip || (!!tx->minl != tx->magl);
        t->lod_set[tx->set & 3] |= tx->lod_used;
    }

    /* Whether anything takes the specular colour or its alpha, which may be the fog. */
    t->spec_used = (t->last & 0x80) || (((t->last >> 2) & 7) == 4) || (((t->last >> 14) & 7) == 4)
        || ((t->fog & 0x08000000) && (((t->fog >> 28) & 3) == 2));
    for (int c = 0; c < (t->second ? 2 : 1); c++) {
        for (int i = 0; i < 4; i++)
            t->spec_used |= (((t->comb[c * 2] >> (i * 4)) & 7) == 4) || (((t->comb[c * 2 + 1] >> (i * 3)) & 7) == 4);
    }
}

/* A coordinate pair at the weights ew, whose sum is q. */
static inline void
savage2000_coords(const double tc[3][2], const double *ew, double q, float *out)
{
    simde__m128d v = simde_mm_add_pd(simde_mm_mul_pd(simde_mm_set1_pd(ew[0]), simde_mm_loadu_pd(tc[0])),
                                     simde_mm_mul_pd(simde_mm_set1_pd(ew[1]), simde_mm_loadu_pd(tc[1])));

    v = simde_mm_add_pd(v, simde_mm_mul_pd(simde_mm_set1_pd(ew[2]), simde_mm_loadu_pd(tc[2])));
    simde_mm_storel_pi((simde__m64 *) out, simde_mm_cvtpd_ps(simde_mm_div_pd(v, simde_mm_set1_pd(q))));
}

/* Draw a triangle. Of nthreads render threads, tid draws its own bands of rows only, as on the
   Savage4 (savage4_raster()). */
static void
savage2000_raster(savage_t *dev, const savage2000_tri_t *t, const savage2000_prim_t *p, int tid, int nthreads)
{
    const savage2000_vtx_t *v     = p->v;
    const float            *w     = p->w;
    int                     minx  = p->minx;
    int                     maxx  = p->maxx;
    int                     alone = t->nocolour && !(t->blend & 0x400000); /* depth and stencil only, whatever the colour */
    savage2000_block_t      blk[4][S2K_BLOCKS];

    if (nthreads > 1) { /* the first of this thread's bands at or after the triangle's first */
        int first = p->miny >> savage4_rt_band;

        first += (tid + nthreads - (first % nthreads)) % nthreads;
        if (first > (p->maxy >> savage4_rt_band))
            return;
    }

    for (int n = 0; n < 4; n++) {
        for (int i = 0; i < S2K_BLOCKS; i++)
            blk[n][i].addr = 0xffffffff;
    }

    for (int y = p->miny; y <= p->maxy; y++) {
        int    x0 = minx, x1 = maxx;
        double er[3];

        if ((nthreads > 1) && (((y >> savage4_rt_band) % nthreads) != tid)) {
            y |= (1 << savage4_rt_band) - 1; /* the rest of this band is another thread's */
            continue;
        }

        /* Where the edges leave this line, a pixel wider than it can be. */
        for (int i = 0; i < 3; i++) {
            const savage2000_vtx_t *a = &v[(i + 1) % 3], *b = &v[(i + 2) % 3];

            er[i] = savage_edge(a->x, a->y, b->x, b->y, minx, y);
            if (p->ex[i] > 0.0) {
                double n = -er[i] / p->ex[i] - 1.0;

                if (n > (double) (x0 - minx))
                    x0 = (n > (double) (maxx - minx)) ? (maxx + 1) : (minx + (int) n);
            } else if (p->ex[i] < 0.0) {
                double n = er[i] / -p->ex[i] + 1.0;

                if (n < (double) (x1 - minx))
                    x1 = (n < 0.0) ? (minx - 1) : (minx + (int) n);
            } else if (er[i] < 0.0)
                x1 = minx - 1;
        }

        for (int x = x0; x <= x1; x++) {
            double   e[3], ew[3];
            float    uv[8] = { 0.0f }, lod[4] = { 0.0f };
            double   q;
            float    depth;
            uint32_t zaddr = 0, zval = 0, zcur = 0;
            int      zpass = 1;
            int      out   = 0;
            simde__m128i diff = simde_mm_setzero_si128(), spec = diff;

            for (int i = 0; i < 3; i++) {
                e[i] = er[i] + p->ex[i] * (x - minx);
                if ((e[i] < 0.0) || ((e[i] == 0.0) && !p->tl[i]))
                    out = 1;
            }
            if (out)
                continue;
            for (int i = 0; i < 3; i++) {
                e[i] /= p->area;
                ew[i] = e[i] * w[i];
            }

            q     = ew[0] + ew[1] + ew[2];
            depth = savage2000_depth(t, (float) (e[0] * v[0].z + e[1] * v[1].z + e[2] * v[2].z), (float) q);
            if (t->zuse) {
                zpass = savage2000_ztest(dev, t, x, y, depth, &zaddr, &zval, &zcur);
                if (!zpass && !t->sten)
                    continue;
            }

            if (!alone) {
                diff = savage2000_colour(p->cd, ew, q);
                if (t->spec_used)
                    spec = savage2000_colour(p->spc, ew, q);
            }

            for (int k = 0; !alone && (k < 4); k++) {
                float du[2][2];

                if (!t->need[k])
                    continue;
                savage2000_coords(p->tc[k], ew, q, &uv[k * 2]);
                if (!t->lod_set[k])
                    continue;
                /* How far the coordinates move to the next pixel right and down. */
                for (int m = 0; m < 2; m++) {
                    double b[3];

                    for (int i = 0; i < 3; i++)
                        b[i] = (e[i] + p->step[m][i]) * w[i];
                    savage2000_coords(p->tc[k], b, b[0] + b[1] + b[2], du[m]);
                    du[m][0] -= uv[k * 2];
                    du[m][1] -= uv[k * 2 + 1];
                }
                for (int n = 0; n < 4; n++) {
                    const savage2000_tex_t *tx = &t->tex[n];
                    float                   su = t->su[n], sv = t->sv[n], rho;

                    if (!tx->on || (tx->set != k) || !tx->lod_used)
                        continue;
                    /* In parts of the larger side; the control register's field makes texels of it. */
                    rho = MAX(du[0][0] * du[0][0] * su * su + du[0][1] * du[0][1] * sv * sv,
                              du[1][0] * du[1][0] * su * su + du[1][1] * du[1][1] * sv * sv);
                    lod[n] = (rho > 0.0f) ? (0.5f * log2f(rho) + (tx->mip ? tx->lod : (float) MAX(tx->wlog, tx->hlog))) : -32.0f;
                }
            }

            savage2000_pixel(dev, t, x, y, depth, zpass, zaddr, zval, zcur, uv, lod, diff, spec, blk);
        }
    }
}

/* A rectangle, or a render thread's bands of it. */
static void
savage2000_rect(savage_t *dev, const savage2000_rect_t *r, int tid, int nthreads)
{
    const savage_bd_t d     = { r->d[0], r->d[1] };
    const savage_bd_t s     = { r->s[0], r->s[1] };
    uint8_t          *vram  = dev->svga.vram;
    int               shift = r->bpp >> 1;

    for (int y = r->y0; y <= r->y1; y++) {
        if ((nthreads > 1) && (((y >> savage4_rt_band) % nthreads) != tid)) {
            y |= (1 << savage4_rt_band) - 1;
            continue;
        }
        /* Eight pixels are together in a tile. */
        for (int x = r->x0, n; x <= r->x1; x += n) {
            uint32_t a = savage_bd_addr(dev, &d, x, y, r->bpp);

            n = MIN(8 - (x & 7), r->x1 - x + 1);
            if (r->copy) {
                n = MIN(n, 8 - ((x + r->sx) & 7));
                memcpy(&vram[a], &vram[savage_bd_addr(dev, &s, x + r->sx, y + r->sy, r->bpp)], (size_t) n << shift);
            } else if (r->bpp == 4) {
                for (int i = 0; i < n; i++)
                    *(uint32_t *) &vram[a + (i << 2)] = r->color;
            } else if (r->bpp == 2) {
                for (int i = 0; i < n; i++)
                    *(uint16_t *) &vram[a + (i << 1)] = r->color;
            } else
                memset(&vram[a], r->color, n);
            savage_3d_mark(dev, a >> 12);
            savage_3d_mark(dev, (a + (n << shift) - 1) >> 12);
        }
    }
}

static void
savage2000_job(savage_t *dev, const savage2000_job_t *job, const savage2000_tri_t *t, int tid, int nthreads)
{
    if (t)
        savage2000_raster(dev, t, &job->p, tid, nthreads);
    else
        savage2000_rect(dev, &job->r, tid, nthreads);
}

/* The bytes that rows y0 to y1 of a surface take; 0 if x1 is past its right edge, where rows of tiles run
   into each other, or it goes past the end of the memory. */
static int
savage2000_rt_surface(savage_t *dev, savage2000_surf_t *s, int x1, int y0, int y1)
{
    uint32_t row = (s->tiles < 0) ? (uint32_t) -s->tiles : ((uint32_t) s->tiles << 12);
    int      sh  = (s->tiles < 0) ? 0 : 5;

    if (((x1 + 1) * s->bpp) > ((s->tiles < 0) ? -s->tiles : (s->tiles << 7)))
        return 0;
    s->base &= dev->svga.vram_mask;
    s->lo    = s->base + (uint32_t) (y0 >> sh) * row;
    s->hi    = s->base + (uint32_t) ((y1 >> sh) + 1) * row;
    return s->hi <= dev->svga.vram_max;
}

static inline int
savage2000_rt_same(const savage2000_surf_t *a, const savage2000_surf_t *b)
{
    return (a->base == b->base) && (a->tiles == b->tiles) && (a->bpp == b->bpp);
}

/* Whether a surface is one of the queue's already, rows and all. */
static int
savage2000_rt_known(const savage4_rt_t *rt, const savage2000_surf_t *s)
{
    for (int i = 0; i < rt->nsurf; i++) {
        if (savage2000_rt_same(&rt->surf[i], s))
            return (rt->surf[i].lo <= s->lo) && (rt->surf[i].hi >= s->hi);
    }
    return 0;
}

/* Whether what is queued has to be drawn before a surface is used: it takes the same memory as another
   one, whose rows are in other threads' bands, or reads textures there. */
static int
savage2000_rt_conflict(const savage4_rt_t *rt, const savage2000_surf_t *s, int written)
{
    for (int i = 0; i < rt->nsurf; i++) {
        if ((rt->surf[i].lo < s->hi) && (rt->surf[i].hi > s->lo) && !savage2000_rt_same(&rt->surf[i], s))
            return 1;
    }
    return written && savage4_rt_is_read(rt, s->lo, s->hi);
}

/* The surfaces of the job that comes next; the first nw are written. */
static void
savage2000_rt_use(savage_t *dev, const savage2000_surf_t *s, int n, int nw)
{
    savage4_rt_t *rt   = dev->rt;
    uint32_t      next = atomic_load(&rt->tail) + 1;

    for (int k = 0; k < n; k++) {
        int i = 0;

        if (k < nw)
            savage4_rt_wrote(rt, s[k].lo, s[k].hi);
        while ((i < rt->nsurf) && !savage2000_rt_same(&rt->surf[i], &s[k]))
            i++;
        if (i == rt->nsurf) {
            rt->surf[i] = s[k];
            rt->nsurf++;
        } else {
            rt->surf[i].lo = MIN(rt->surf[i].lo, s[k].lo);
            rt->surf[i].hi = MAX(rt->surf[i].hi, s[k].hi);
        }
        rt->surf[i].last = next;
    }
}

/* A job that is filled in, to the workers. */
static void
savage2000_rt_push(savage_t *dev, const savage2000_job_t *job, const savage2000_tri_t *t)
{
    savage4_rt_t *rt = dev->rt;

    rt->tris++;
    if (rt->verify) {
        if (!rt->nvjobs)
            memcpy(rt->vsnap, dev->svga.vram, dev->svga.vram_max);
        if (rt->nvjobs == rt->vjobs_cap) {
            rt->vjobs_cap = rt->vjobs_cap ? (rt->vjobs_cap * 2) : 256;
            rt->vjobs2k   = (savage2000_job_t *) realloc(rt->vjobs2k, rt->vjobs_cap * sizeof(savage2000_job_t));
            rt->vstates   = (savage2000_tri_t *) realloc(rt->vstates, rt->vjobs_cap * sizeof(savage2000_tri_t));
        }
        if (t)
            rt->vstates[rt->nvjobs] = *t;
        rt->vjobs2k[rt->nvjobs++] = *job;
    }
    savage4_rt_push(rt);
}

/* The surfaces a triangle writes, or reads there: the target and the depth buffer. */
static int
savage2000_written(const savage2000_tri_t *t, savage2000_surf_t *wr)
{
    int nw = 0;

    if (!t->nocolour) {
        wr[nw].base  = t->dbase;
        wr[nw].tiles = t->dtiles;
        wr[nw++].bpp = t->d32 ? 4 : 2;
    }
    if (t->zuse) {
        wr[nw].base  = t->zbase;
        wr[nw].tiles = t->ztiles;
        wr[nw++].bpp = t->z32 ? 4 : 2;
    }
    return nw;
}

/* Textures in system memory are copied for the render threads and the GPU: only the emulation thread
   may read the bus, and the guest may use the memory for something else once a draw command is done.
   A copy lasts until the pool is full, and is used again while the memory is still the same: looked
   at for every new state and every draw command. */
#define S2K_POOL_SIZE (40u << 20)

/* Copy <size> bytes at <addr> to <out>, or (out NULL) compare them with <was>: 1 if they are the same. */
static int
savage2000_pool_bus(uint32_t addr, uint32_t size, uint8_t *out, const uint8_t *was)
{
    for (uint32_t at = 0; at < size;) {
        uint32_t       n = MIN(size - at, 0x1000 - ((addr + at) & 0xfff));
        const uint8_t *p = agpgart_bus_ptr(addr + at, n);
        uint32_t       v[1024];

        if (!p) {
            for (uint32_t i = 0; i < n; i += 4)
                v[i >> 2] = mem_readl_phys(addr + at + i);
            p = (const uint8_t *) v;
        }
        if (out)
            memcpy(out + at, p, n);
        else if (memcmp(was + at, p, n))
            return 0;
        at += n;
    }
    return 1;
}

static void
savage2000_pool_reset(savage_t *dev)
{
    dev->s2k_npool = dev->s2k_pool_used = 0;
    for (int i = 0; i < 256; i++)
        dev->s2k_pool_hash[i] = -1;
    if (dev->gpu)
        savage_gpu_pool_reset(dev->gpu);
}

/* Where in the pool the copy of a level is; -1: the pool is full. */
static int64_t
savage2000_pool_get(savage_t *dev, uint32_t addr, uint32_t size)
{
    uint32_t off;
    int     *hash = &dev->s2k_pool_hash[((addr >> 4) ^ (addr >> 12) ^ (addr >> 20)) & 0xff];
    int      i;

    for (i = *hash; i >= 0; i = dev->s2k_pools[i].next) { /* the newest of it */
        if ((dev->s2k_pools[i].addr == addr) && (dev->s2k_pools[i].size == size))
            break;
    }
    if ((i >= 0) && savage2000_pool_bus(addr, size, NULL, &dev->s2k_pool[dev->s2k_pools[i].off]))
        return dev->s2k_pools[i].off;
    if ((dev->s2k_npool == S2K_POOLS) || (size > (dev->s2k_pool_size - dev->s2k_pool_used)))
        return -1;
    off = dev->s2k_pool_used;
    savage2000_pool_bus(addr, size, &dev->s2k_pool[off], NULL);
    dev->s2k_pools[dev->s2k_npool].addr = addr;
    dev->s2k_pools[dev->s2k_npool].size = size;
    dev->s2k_pools[dev->s2k_npool].off  = off;
    dev->s2k_pools[dev->s2k_npool].next = *hash;
    *hash                               = dev->s2k_npool++;
    dev->s2k_pool_used += (size + 15) & ~15;
    return off;
}

/* The levels a texture's triangles read, and the bytes of level l. */
static inline int
savage2000_tex_levels(const savage2000_tex_t *tx)
{
    return tx->mip ? MIN(tx->levels, MAX(MAX(tx->wlog, tx->hlog) - 2, 0) + 1) : 1;
}

static inline int
savage2000_tex_bits(const savage2000_tex_t *tx, int l)
{
    int wl = MAX(MAX(tx->wlog - l, 0), tx->tile->wmin);
    int hl = MAX(MAX(tx->hlog - l, 0), tx->tile->hmin);

    return tx->tile->low + (wl - tx->tile->xs) + (hl - tx->tile->ys);
}

/* A new state's textures in system memory become copies. 0: they are too big. */
static int
savage2000_pool_state(savage_t *dev, savage2000_tri_t *t)
{
    dev->s2k_sys = 0;
    for (int again = 0; again < 2; again++) {
        int full = 0;

        for (int n = 0; !full && (n < (t->second ? 4 : 2)); n++) {
            savage2000_tex_t *tx = &t->tex[n];

            for (int l = 0; tx->on && !full && (l < savage2000_tex_levels(tx)); l++) {
                uint32_t addr = S2K3D(0x4185 + n * 12 + l) & ~0xe;
                int64_t  off;

                if (!(addr & 1))
                    continue;
                dev->s2k_sys = 1;
                if (!dev->s2k_pool) {
                    dev->s2k_pool = dev->gpu ? savage_gpu_pool(dev->gpu, &dev->s2k_pool_size) : NULL;
                    if (!dev->s2k_pool) {
                        dev->s2k_pool_size = S2K_POOL_SIZE;
                        dev->s2k_pool      = (uint8_t *) malloc(S2K_POOL_SIZE);
                        dev->s2k_pool_own  = 1;
                    }
                    savage2000_pool_reset(dev);
                }
                off = (savage2000_tex_bits(tx, l) > 25) ? -1
                                                         : savage2000_pool_get(dev, addr & ~1, 1u << savage2000_tex_bits(tx, l));
                if (off < 0)
                    full = 1;
                else
                    tx->addr[l] = (uint32_t) off | 3;
            }
        }
        if (!full)
            return 1;
        /* Nothing may use the copies any more; then once more from the start. */
        savage_gpu_sync(dev);
        savage2000_pool_reset(dev);
        for (int n = 0; n < 4; n++) {
            for (int l = 0; l < 10; l++)
                t->tex[n].addr[l] = S2K3D(0x4185 + n * 12 + l) & ~0xe;
        }
    }
    return 0;
}

/* Whether a state's copies are still what the memory holds. */
static int
savage2000_pool_same(savage_t *dev, const savage2000_tri_t *t)
{
    for (int n = 0; n < (t->second ? 4 : 2); n++) {
        const savage2000_tex_t *tx = &t->tex[n];

        for (int l = 0; tx->on && (l < savage2000_tex_levels(tx)); l++) {
            if ((tx->addr[l] & 3) != 3)
                continue;
            if (!savage2000_pool_bus(S2K3D(0x4185 + n * 12 + l) & ~0xf, 1u << savage2000_tex_bits(tx, l), NULL, &dev->s2k_pool[tx->addr[l] & ~0xf]))
                return 0;
        }
    }
    return 1;
}

/* What a state's triangles read: textures and palettes, in video memory. -1: some in system memory
   that could not be copied. */
static int
savage2000_reads(savage_t *dev, const savage2000_tri_t *t, uint32_t *rlo, uint32_t *rhi)
{
    int nr = 0;

    for (int n = 0; n < (t->second ? 4 : 2); n++) {
        const savage2000_tex_t *tx  = &t->tex[n];
        int                     pal = (tx->fmt == 1) || (tx->fmt == 2) || (tx->fmt == 7);

        if (!tx->on)
            continue;
        for (int l = pal ? -1 : 0; l < savage2000_tex_levels(tx); l++) {
            uint32_t lo, hi;

            if (l < 0) {
                lo = tx->pal & ~0xf & dev->svga.vram_mask;
                hi = lo + 512;
            } else {
                if ((tx->addr[l] & 3) == 3)
                    continue;
                if (tx->addr[l] & 1)
                    return -1;
                lo = tx->addr[l] & ~0xf & dev->svga.vram_mask;
                hi = lo + (1u << savage2000_tex_bits(tx, l));
            }
            if (hi > dev->svga.vram_max) { /* it goes on at the start of the memory */
                lo = 0;
                hi = dev->svga.vram_max;
            }
            rlo[nr]   = lo;
            rhi[nr++] = hi;
        }
    }
    return nr;
}

/* ---- The GPU lane ("gpu_raster" 1): the same jobs as records for vid_s3_savage2000_gpu.comp ---- */

/* A combiner's input in a word: the colour's source 2:0, the alpha's 6:4, 8 the colour is its source's
   alpha, 9 and 10 the colour and the alpha are kept, 11 and 12 turned round. */
static uint32_t
savage2000_gpu_arg(const savage2000_arg_t *a)
{
    return a->csrc | (a->asrc << 4) | (a->crep ? 0x100 : 0) | ((a->con & 0xff) ? 0x200 : 0) | ((a->aon >> 48) ? 0x400 : 0)
        | ((a->inv & 0xff) ? 0x800 : 0) | ((a->inv >> 48) ? 0x1000 : 0);
}

static void
savage2000_gpu_state(savage_t *dev, const savage2000_tri_t *t, savage2000_gpu_state_t *o)
{
    memset(o, 0, sizeof(*o));
    o->vram_mask = dev->svga.vram_mask;
    o->second    = t->second;
    o->dot       = t->dot;
    o->nocolour  = t->nocolour;
    o->need_spec = !!t->spec_used;
    o->d32       = t->d32;
    o->dtiles    = t->dtiles;
    o->dither    = t->dither;
    o->dbase     = t->dbase;
    o->z32       = t->z32;
    o->ztiles    = t->ztiles;
    o->zuse      = t->zuse;
    o->zwrite    = t->zwrite;
    o->sten      = !!t->sten;
    o->wbuf      = t->wbuf;
    o->zbias     = t->zbias;
    o->zbase     = t->zbase;
    o->wscale    = t->wscale;
    o->dtest     = t->dtest;
    o->stencil   = t->stencil;
    o->blend     = t->blend;
    o->last      = t->last;
    o->factor    = t->factor;
    o->fog       = t->fog;
    memcpy(o->dith, t->dith, sizeof(o->dith));
    memcpy(o->fogtab, t->fogtab, sizeof(o->fogtab));
    memcpy(o->need, t->need, sizeof(o->need));
    memcpy(o->lod_set, t->lod_set, sizeof(o->lod_set));
    o->scale = savage2000_gpu_arg(&t->scale);
    o->mul_c = t->shift & 0xff;
    o->mul_a = (t->shift >> 48) & 0xff;
    for (int c = 0; c < 2; c++) {
        o->pair[c]   = t->pair[c];
        o->twin[c]   = t->twin[c];
        o->less_c[c] = t->less[c] & 0xffff;
        o->less_a[c] = t->less[c] >> 48;
        for (int i = 0; i < 4; i++)
            o->arg[c * 4 + i] = savage2000_gpu_arg(&t->arg[c][i]);
    }
    for (int n = 0; n < (t->second ? 4 : 2); n++) {
        const savage2000_tex_t *tx = &t->tex[n];
        savage2000_gpu_unit_t  *u  = &o->tex[n];

        if (!tx->on)
            continue;
        u->on       = 1;
        u->minl     = tx->minl;
        u->magl     = tx->magl;
        u->mip      = tx->mip;
        u->key      = tx->key;
        u->levels   = tx->levels;
        u->umode    = tx->umode;
        u->vmode    = tx->vmode;
        u->set      = tx->set;
        u->wlog     = tx->wlog;
        u->hlog     = tx->hlog;
        u->fmt      = tx->fmt;
        u->kind     = (int) (tx->tile - savage2000_tiles);
        u->lod_used = tx->lod_used;
        u->keyval   = tx->keyval;
        u->pal      = tx->pal;
        u->lod      = tx->mip ? tx->lod : (float) MAX(tx->wlog, tx->hlog);
        u->su       = t->su[n];
        u->sv       = t->sv[n];
        for (int l = 0; l < 10; l++) /* bit 31: in the arena, where the pool is */
            u->addr[l] = ((tx->addr[l] & 3) == 3) ? (0x80000000 | (savage_gpu_pool_at(dev->gpu) + (tx->addr[l] & ~0xf)))
                                                  : (tx->addr[l] & 0x7ffffff0);
    }
}

/* What the lane tells surfaces apart by: base, tiles a row (or bytes, negative), bytes a pixel. */
static inline uint64_t
savage2000_gpu_key(const savage2000_surf_t *s)
{
    return ((uint64_t) s->base << 32) | (((uint32_t) s->tiles & 0xffffff) << 8) | (uint32_t) s->bpp;
}

/* A job the lane has: remembered for the CPU, which draws it again to compare (SAVAGE_3D_VERIFY) or if
   the GPU fails. */
static savage2000_job_t *
savage2000_gpu_keep(savage_t *dev, const savage2000_tri_t *t)
{
    savage2000_replay_t *r;

    if (t && (!dev->gpu_nregs || !dev->s2k_use.same)) {
        if (dev->gpu_nregs == dev->gpu_regs_cap) {
            dev->gpu_regs_cap = dev->gpu_regs_cap ? (dev->gpu_regs_cap * 2) : 64;
            dev->s2k_rstates  = (savage2000_tri_t *) realloc(dev->s2k_rstates, dev->gpu_regs_cap * sizeof(savage2000_tri_t));
        }
        dev->s2k_rstates[dev->gpu_nregs++] = *t;
    }
    if (dev->gpu_nrtris == dev->gpu_rtris_cap) {
        dev->gpu_rtris_cap = dev->gpu_rtris_cap ? (dev->gpu_rtris_cap * 2) : 1024;
        dev->gpu_rtris     = realloc(dev->gpu_rtris, dev->gpu_rtris_cap * sizeof(savage2000_replay_t));
    }
    r        = (savage2000_replay_t *) dev->gpu_rtris + dev->gpu_nrtris++;
    r->state = t ? (dev->gpu_nregs - 1) : -1;
    return &r->job;
}

static void
savage2000_gpu_replay(savage_t *dev)
{
    for (int i = 0; i < dev->gpu_nrtris; i++) {
        const savage2000_replay_t *r = (const savage2000_replay_t *) dev->gpu_rtris + i;

        savage2000_job(dev, &r->job, (r->state < 0) ? NULL : &dev->s2k_rstates[r->state], 0, 1);
    }
}

/* Hand the lane a triangle, or draw it here after what it has. */
static void
savage2000_gpu_queue(savage_t *dev, const savage2000_tri_t *t, const savage2000_prim_t *p)
{
    savage_gpu_use_t      *u = &dev->s2k_use;
    savage2000_surf_t      wr[2];
    savage2000_gpu_tri_t   o;
    int                    nw, why = -1, r;

    if ((p->minx > p->maxx) || (p->miny > p->maxy))
        return;
    nw = savage2000_written(t, wr);
    if (!nw)
        return;

    if (dev->s2k_state_new) {
        savage2000_gpu_state(dev, t, &dev->s2k_gstate);
        u->nrd  = savage2000_reads(dev, t, u->rd_lo, u->rd_hi);
        u->pool = dev->s2k_pool_used;
        u->lod  = t->lod_set[0] || t->lod_set[1] || t->lod_set[2] || t->lod_set[3];
        u->nsys = 0;
        u->same = 0;
        dev->s2k_state_new = 0;
    }
    if (u->nrd < 0)
        why = SAVAGE_GPU_FB_ARENA;
    else if (p->maxy > 4095)
        why = SAVAGE_GPU_FB_ROWS;
    for (int k = 0; (why < 0) && (k < nw); k++) {
        if (!savage2000_rt_surface(dev, &wr[k], p->maxx, p->miny, p->maxy))
            why = SAVAGE_GPU_FB_ALIAS;
        u->wr_lo[k]  = wr[k].lo;
        u->wr_hi[k]  = wr[k].hi;
        u->wr_key[k] = savage2000_gpu_key(&wr[k]);
    }
    if (why >= 0) {
        savage_gpu_fallback(dev->gpu, why);
        goto cpu;
    }
    u->nwr = nw;

    o.state = 0;
    o.minx  = p->minx;
    o.maxx  = p->maxx;
    o.miny  = p->miny;
    o.maxy  = p->maxy;
    o.flags = (p->tl[0] ? 1 : 0) | (p->tl[1] ? 2 : 0) | (p->tl[2] ? 4 : 0);
    memcpy(o.area, &p->area, sizeof(o.area));
    memcpy(o.ex, p->ex, sizeof(o.ex));
    memcpy(o.ey, p->ey, sizeof(o.ey));
    memcpy(o.step, p->step, sizeof(o.step));
    for (int i = 0; i < 3; i++) {
        const savage2000_vtx_t *a = &p->v[(i + 1) % 3]; /* where edge i starts */

        o.ax[i]   = a->x;
        o.ay[i]   = a->y;
        o.z[i]    = p->v[i].z;
        o.w[i]    = p->w[i];
        o.diff[i] = o.spec[i] = 0;
        for (int k = 0; k < 4; k++) {
            o.diff[i] |= (uint32_t) p->cd[i][k] << (24 - k * 8);
            o.spec[i] |= (uint32_t) p->spc[i][k] << (24 - k * 8);
            memcpy(&o.tc[k * 6 + i * 2], p->v[i].tc[k], 8);
        }
    }

    while ((r = savage_gpu_add(dev->gpu, &dev->s2k_gstate, &o, u)) == SAVAGE_GPU_FLUSH)
        savage_gpu_sync(dev);
    if (r == SAVAGE_GPU_QUEUED) {
        savage2000_gpu_keep(dev, t)->p = *p;
        u->same = 1;
        return;
    }
cpu:
    savage_gpu_sync(dev);
    savage2000_raster(dev, t, p, 0, 1);
}

/* ... or a rectangle: 0 if it is to be drawn on the CPU. */
static int
savage2000_gpu_rect(savage_t *dev, const savage2000_rect_t *r, const savage2000_surf_t *s)
{
    savage_gpu_use_t     u;
    savage2000_gpu_tri_t o;

    if ((r->copy && r->sx) || (r->y1 > 4095) || (r->x1 > 4095))
        return 0;
    memset(&o, 0, sizeof(o));
    o.minx  = r->x0;
    o.maxx  = r->x1;
    o.miny  = r->y0;
    o.maxy  = r->y1;
    o.flags = r->copy ? SAVAGE2000_GPU_COPY : SAVAGE2000_GPU_FILL;
    o.tc[0] = r->color;
    o.tc[1] = r->bpp;
    o.tc[2] = dev->svga.vram_mask;
    u.nrd = u.nsys = u.lod = u.same = u.pool = 0;
    u.nwr = 1 + r->copy; /* the source is one of the batch's surfaces: each pixel is copied after it is drawn */
    for (int k = 0; k < u.nwr; k++) {
        o.tc[3 + k * 3] = s[k].base;
        o.tc[4 + k * 3] = (s[k].tiles > 0) ? s[k].tiles : 0;
        o.tc[5 + k * 3] = (s[k].tiles < 0) ? -s[k].tiles : 0;
        u.wr_lo[k]      = s[k].lo;
        u.wr_hi[k]      = s[k].hi;
        u.wr_key[k]     = savage2000_gpu_key(&s[k]);
    }
    if (savage_gpu_add(dev->gpu, NULL, &o, &u) != SAVAGE_GPU_QUEUED)
        return 0;
    savage2000_gpu_keep(dev, NULL)->r = *r;
    return 1;
}

/* Queue a triangle for the render threads, or draw it here after what is queued if they cannot. */
static void
savage2000_rt_queue(savage_t *dev, const savage2000_tri_t *t, const savage2000_prim_t *p)
{
    savage4_rt_t     *rt = dev->rt;
    savage2000_surf_t wr[2];
    int               nw, why = -1, sync = 0, known;
    savage2000_job_t *job;

    if ((p->minx > p->maxx) || (p->miny > p->maxy))
        return;

    nw = savage2000_written(t, wr);
    if (!nw)
        return;
    for (int k = 0; k < nw; k++) {
        if (!savage2000_rt_surface(dev, &wr[k], p->maxx, p->miny, p->maxy))
            why = 1;
    }
    if ((why < 0) && (nw == 2) && (wr[0].lo < wr[1].hi) && (wr[0].hi > wr[1].lo))
        why = 3;

    /* Mostly nothing is new since the last triangle. */
    known = (why < 0) && rt->checked && !dev->s2k_state_new;
    for (int k = 0; known && (k < nw); k++)
        known = savage2000_rt_known(rt, &wr[k]);

    if (!known) {
        uint32_t rlo[SAVAGE_GPU_READS], rhi[SAVAGE_GPU_READS];
        int      nr = 0;

        if (!savage4_rt_pending(dev))
            savage4_rt_sync(dev); /* all drawn: nothing to look out for any more */
        for (int k = 0; (why < 0) && (k < nw); k++)
            sync |= savage2000_rt_conflict(rt, &wr[k], 1);
        if (why < 0) {
            nr = savage2000_reads(dev, t, rlo, rhi);
            if (nr < 0)
                why = 0;
        }
        for (int i = 0; i < nr; i++) {
            for (int k = 0; k < nw; k++) {
                if ((rlo[i] < wr[k].hi) && (rhi[i] > wr[k].lo))
                    why = 2;
            }
            for (int k = 0; k < rt->nsurf; k++) {
                if ((rlo[i] < rt->surf[k].hi) && (rhi[i] > rt->surf[k].lo))
                    sync = 1; /* it reads what they draw */
            }
        }

        if (why >= 0) {
            savage4_rt_sync(dev);
            rt->inline_tris++;
            rt->why[why]++;
            rt->checked = 0;
            savage2000_raster(dev, t, p, 0, 1);
            return;
        }
        if (sync || ((rt->nsurf + nw) > S2KRT_SURF))
            savage4_rt_sync(dev);
        for (int i = 0; i < nr; i++)
            savage4_rt_reads(rt, rlo[i], rhi[i]);
        rt->checked = 1;
    }

    if (dev->s2k_state_new) {
        rt->state = (rt->state + 1) & (S2KRT_STATES - 1);
        if ((int32_t) (savage4_rt_head(rt) - rt->state_last[rt->state]) < 0)
            savage4_rt_wait(rt, rt->state_last[rt->state]);
        rt->states[rt->state] = *t;
        dev->s2k_state_new    = 0;
    }
    job    = &rt->jobs2k[savage4_rt_slot(rt)];
    job->t = &rt->states[rt->state];
    job->p = *p;
    rt->state_last[rt->state] = atomic_load(&rt->tail) + 1;
    savage2000_rt_use(dev, wr, nw, nw);
    savage2000_rt_push(dev, job, t);
}

static void
savage2000_rt_bitmap(savage2000_surf_t *s, const savage_bd_t *bd, int bpp)
{
    int stride = bd->hi & 0xffff;

    s->base  = bd->offset;
    s->bpp   = bpp;
    s->tiles = ((bd->hi >> 24) & 3) ? ((stride * bpp + 127) >> 7) : -(stride * bpp);
}

/* A 2D rectangle with triangles queued, for the threads or the GPU: a depth buffer's clear, or the finished picture's copy to the
   screen, goes through the queue too. 0: it is to be drawn here, and what was queued is drawn. */
static int
savage2000_rt_rect(savage_t *dev)
{
    uint32_t          cmd  = dev->bci.cmd;
    int               src  = savage_src_type(cmd);
    int               w    = dev->bci.p[P_WH] & 0xfff;
    int               h    = (dev->bci.p[P_WH] >> 16) & 0xfff;
    int               dy   = (int16_t) (dev->bci.p[P_DST_XY] >> 16);
    int               dx   = (int16_t) (dev->bci.p[P_DST_XY] & 0xffff);
    int               clip = (cmd >> 13) & 3;
    savage4_rt_t     *rt   = dev->rt;
    savage2000_surf_t s[2];
    savage2000_job_t *job;
    savage2000_rect_t r = { 0 };
    const savage_bd_t *d, *sb = NULL;
    uint32_t          mask;
    int               ready = 0; /* r is good for savage2000_rect() */

    if (dev->chip != SAVAGE_2000)
        goto here;

    d     = savage_bd(dev, savage_dst_bd(cmd));
    r.bpp = savage_bd_bytespp(d);
    mask  = savage_color_mask(r.bpp);
    if (savage_pat_type(cmd) || (((cmd >> 16) & 0xff) != 0xcc) || ((dev->write_mask & mask) != mask) || (cmd & BCI_SRC_TRANSP)
        || savage_src_is_mono(src) || !w || !h)
        goto here;
    if (!(cmd & BCI_X_POSITIVE))
        dx -= w - 1;
    if (!(cmd & BCI_Y_POSITIVE))
        dy -= h - 1;
    r.x0 = MAX(dx, 0);
    r.y0 = MAX(dy, 0);
    r.x1 = dx + w - 1;
    r.y1 = dy + h - 1;
    if (clip) {
        r.x0 = MAX(r.x0, dev->bci.clip_l);
        r.x1 = MIN(r.x1, dev->bci.clip_r);
        if (clip != 2) {
            r.y0 = MAX(r.y0, dev->bci.clip_t);
            r.y1 = MIN(r.y1, dev->bci.clip_b);
        }
    }
    if ((r.x0 > r.x1) || (r.y0 > r.y1))
        return 1; /* nothing of it */

    savage2000_rt_bitmap(&s[0], d, r.bpp);
    if ((s[0].base & 15) || !s[0].tiles || !savage2000_rt_surface(dev, &s[0], r.x1, r.y0, r.y1))
        goto here;
    r.d[0]  = d->offset;
    r.d[1]  = d->hi;
    r.color = dev->bci.p[P_COLOR0] & mask;
    if (savage_src_bd(src) != BD_NONE) {
        int sx = (int16_t) (dev->bci.p[P_SRC_XY] & 0xffff);
        int sy = (int16_t) (dev->bci.p[P_SRC_XY] >> 16);

        sb = savage_bd(dev, savage_src_bd(src));
        if (!(cmd & BCI_X_POSITIVE))
            sx -= w - 1;
        if (!(cmd & BCI_Y_POSITIVE))
            sy -= h - 1;
        r.copy = 1;
        r.sx   = sx - dx;
        r.sy   = sy - dy;
        r.s[0] = sb->offset;
        r.s[1] = sb->hi;
        savage2000_rt_bitmap(&s[1], sb, r.bpp);
        if ((savage_bd_bytespp(sb) != r.bpp) || (s[1].base & 15) || !s[1].tiles || ((r.x0 + r.sx) < 0) || ((r.y0 + r.sy) < 0)
            || !savage2000_rt_surface(dev, &s[1], r.x1 + r.sx, r.y0 + r.sy, r.y1 + r.sy) || ((s[0].lo < s[1].hi) && (s[0].hi > s[1].lo)))
            goto here;
    }
    ready = 1;
    /* The queue takes copies of the same rows only, so that each thread copies what it drew. With
       nothing in it, a big one (a clear) starts it while a program draws in 3D: triangles follow. */
    if (r.sy || !(dev->rt || dev->gpu)
        || (!savage4_rt_pending(dev) && !savage_gpu_pending(dev->gpu)
            && (((uint8_t) (dev->vretrace_count - dev->s2k_3d_frame) > 4) || (((r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1)) < 16384))))
        goto here;

    if (dev->gpu) {
        if (savage2000_gpu_rect(dev, &r, s))
            return 1;
        goto here;
    }
    if (savage2000_rt_conflict(rt, &s[0], 1) || (r.copy && savage2000_rt_conflict(rt, &s[1], 0))
        || ((rt->nsurf + 1 + r.copy) > S2KRT_SURF))
        goto here;
    job    = &rt->jobs2k[savage4_rt_slot(rt)];
    job->t = NULL;
    job->r = r;
    savage2000_rt_use(dev, s, 1 + r.copy, 1);
    savage2000_rt_push(dev, job, NULL);
    return 1;

here:
    savage_gpu_sync(dev);
    if (ready) /* eight pixels at a time, not one */
        savage2000_rect(dev, &r, 0, 1);
    return ready;
}

/* A picture is about to be shown: what is queued for it is drawn first. The rest may go on. */
static void
savage2000_rt_show(savage_t *dev)
{
    savage4_rt_t *rt = dev->rt;
    uint32_t      lo, hi, stride, last = 0;
    int           lines, found = 0;

    if ((dev->chip != SAVAGE_2000) || !(savage4_rt_pending(dev) || savage_gpu_pending(dev->gpu)))
        return;
    if (!savage_primary_mmio(dev) || (dev->svga.crtc[0x67] & 0x04) || (rt && rt->verify)) { /* also the overlay's picture */
        savage_gpu_sync(dev);
        return;
    }
    stride = savage_primary_stride(dev);
    lines  = dev->core ? ((const vgacore_t *) dev->svga.vgacore)->vdispend : dev->svga.dispend;
    lo     = savage_primary_start(dev) & dev->svga.vram_mask;
    hi     = lo + (uint32_t) ((lines + 31) & ~31) * (stride & savage_stride_mask(dev));
    if (!rt) {
        if (savage_gpu_writes(dev->gpu, lo, hi))
            savage_gpu_sync(dev);
        return;
    }
    for (int i = 0; i < rt->nsurf; i++) {
        if ((rt->surf[i].lo < hi) && (rt->surf[i].hi > lo) && (!found || ((int32_t) (rt->surf[i].last - last) > 0))) {
            last  = rt->surf[i].last;
            found = 1;
        }
    }
    if (found)
        savage4_rt_wait(rt, last);
}

/* Triangle v0 v1 v2; flat shading takes the colours of vertex 'flat'. */
static void
savage2000_triangle(savage_t *dev, const savage2000_vtx_t *v0, const savage2000_vtx_t *v1, const savage2000_vtx_t *v2,
                    const savage2000_vtx_t *flat)
{
    savage2000_tri_t       *t    = &dev->s2k_tri;
    double                  area = savage_edge(v0->x, v0->y, v1->x, v1->y, v2->x, v2->y);
    const savage2000_vtx_t *v[3] = { v0, v1, v2 };
    savage2000_prim_t       p;
    double                  lo, hi;

    if (dev->s2k_look && !dev->s2k_3d_dirty)
        dev->s2k_3d_dirty = !savage2000_pool_same(dev, t);
    dev->s2k_look = 0;
    if (dev->s2k_3d_dirty) {
        savage2000_state(dev, t);
        if (dev->rt || dev->gpu)
            savage2000_pool_state(dev, t);
        dev->s2k_3d_dirty  = 0;
        dev->s2k_state_new = 1;
    }

    /* 416Ah 27:26: 2 drops the triangles that go clockwise on the screen, 3 the others. */
    if ((area == 0.0) || !isfinite(area))
        return;
    if (((t->cull == 2) && (area > 0.0)) || ((t->cull == 3) && (area < 0.0)))
        return;
    if (area < 0.0) {
        v[1] = v2;
        v[2] = v1;
        area = -area;
    }
    p.area = area;

    for (int i = 0; i < 3; i++) {
        const savage2000_vtx_t *a = v[(i + 1) % 3], *b = v[(i + 2) % 3];

        p.v[i] = *v[i];
        for (int k = 0; k < 4; k++) {
            p.cd[i][k]  = ((t->flat ? flat->diff : v[i]->diff) >> (24 - k * 8)) & 0xff;
            p.spc[i][k] = ((t->flat ? flat->spec : v[i]->spec) >> (24 - k * 8)) & 0xff;
            p.tc[k][i][0] = v[i]->tc[k][0];
            p.tc[k][i][1] = v[i]->tc[k][1];
        }
        p.spc[i][0] = v[i]->spec >> 24; /* the fog is never flat */
        p.w[i]      = (v[i]->w > 0.0f) ? v[i]->w : 1.0f;
        /* The edge function's steps, and whether pixels on the edge are in. */
        p.ex[i] = -((double) b->y - a->y);
        p.ey[i] = (double) b->x - a->x;
        p.tl[i] = savage_edge_top_left(a->x, a->y, b->x, b->y);
        p.step[0][i] = p.ex[i] / area;
        p.step[1][i] = p.ey[i] / area;
    }

    lo     = MIN(v[0]->x, MIN(v[1]->x, v[2]->x));
    hi     = MAX(v[0]->x, MAX(v[1]->x, v[2]->x));
    p.minx = (lo > t->cl) ? (int) ceil(MIN(lo, 8192.0)) : t->cl;
    p.maxx = (hi < t->cr) ? (int) floor(MAX(hi, -1.0)) : t->cr;
    lo     = MIN(v[0]->y, MIN(v[1]->y, v[2]->y));
    hi     = MAX(v[0]->y, MAX(v[1]->y, v[2]->y));
    p.miny = (lo > t->ct) ? (int) ceil(MIN(lo, 16384.0)) : t->ct;
    p.maxy = (hi < t->cb) ? (int) floor(MAX(hi, -1.0)) : t->cb;

    dev->s2k_3d_frame = dev->vretrace_count;
    if (dev->rt)
        savage2000_rt_queue(dev, t, &p);
    else if (dev->gpu)
        savage2000_gpu_queue(dev, t, &p);
    else
        savage2000_raster(dev, t, &p, 0, 1);
}

#include "vid_s3_savage2000_tl.c"

/* A complete vertex: X, Y, then what the command does not leave out. */
static void
savage2000_vertex(savage_t *dev, const uint32_t *p, uint32_t cmd)
{
    int               type = (cmd >> 25) & 3; /* 0 list, 1 strip, 2 fan */
    savage2000_vtx_t *vt   = dev->s2k_vtx;
    savage2000_vtx_t  v    = { 0 };
    savage2000_tl_t  *tl   = &dev->s2k_tl;
    int               n    = 2;
    float             normal[3] = { 0.0f, 0.0f, 0.0f };

    if (dev->s2k_tl_dirty) {
        savage2000_tl_state(dev, tl);
        dev->s2k_tl_dirty = 0;
    }

    v.x = savage_float(p[0]);
    v.y = savage_float(p[1]);
    /* 4164h bit 14: pixels have their centres at whole coordinates, as Direct3D has them; OpenGL's
       driver leaves it clear and sends OpenGL's own coordinates, with the centres at the halves. */
    if (!tl->stages && !(S2K3D(0x4164) & 0x4000)) {
        v.x -= 0.5f;
        v.y -= 0.5f;
    }
    v.z = (cmd & 0x001) ? 0.0f : savage_float(p[n++]);
    v.w = (cmd & 0x002) ? 1.0f : savage_float(p[n++]);
    for (int i = 0; !(cmd & 0x004) && (i < 3); i++)
        normal[i] = savage_float(p[n++]); /* for lighting */
    v.diff = (cmd & 0x008) ? 0xffffffff : p[n++];
    v.spec = (cmd & 0x010) ? 0x00000000 : p[n++];
    n += !(cmd & 0x020) + !(cmd & 0x040);
    for (int k = 0; k < 4; k++) {
        if (cmd & (0x080 << k))
            continue;
        v.tc[k][0] = savage_float(p[n++]);
        v.tc[k][1] = savage_float(p[n++]);
    }
    if (tl->stages)
        savage2000_tl_vertex(tl, &v, normal);

    if (dev->nvtx < 3)
        vt[dev->nvtx++] = v;
    else {
        if (type != 2)
            vt[0] = vt[1];
        vt[1] = vt[2];
        vt[2] = v;
    }
    if (dev->nvtx < 3) {
        dev->strip_odd = 0;
        return;
    }

    /* Flat shading takes the last vertex's colours, as OpenGL does; S3's Windows 2000 Direct3D driver
       turns each triangle round to match. (The Windows 9x one does not, so its flat triangles have
       the wrong corner's colour.) */
    {
        /* A strip's odd triangles go round the other way. */
        int odd = (type == 1) && dev->strip_odd;

        if (tl->stages)
            savage2000_tl_triangle(dev, tl, &vt[odd], &vt[!odd], &vt[2], &vt[2]);
        else
            savage2000_triangle(dev, &vt[odd], &vt[!odd], &vt[2], &vt[2]);
        dev->prim_count++;
    }
    dev->strip_odd ^= 1;
    if (type == 0)
        dev->nvtx = 0;
}

static void
savage2000_vertex_dword(savage_t *dev, uint32_t val)
{
    dev->s2k_vbuf[dev->bci.prim_dword++] = val;
    if (dev->bci.prim_dword < dev->bci.prim_vert_dwords)
        return;
    dev->bci.prim_dword = 0;
    savage2000_vertex(dev, dev->s2k_vbuf, dev->bci.prim_cmd);
    if (--dev->bci.skip_count <= 0)
        dev->bci.state = BCI_IDLE;
}

/* Draw commands: 80h with the vertices behind it, 88h with indices. */
static void
savage2000_draw(savage_t *dev, uint32_t cmd)
{
    static int told_index;
    int        count = (cmd >> 16) & 0xff;

    if ((cmd >> 27) == 0x11) {
        /* No driver has been seen to send it, so where its vertices are is not known. */
        if (!told_index++)
            pclog("Savage2000: indexed draws are not emulated (%08x)\n", cmd);
        dev->bci.skip_count = savage2000_draw_dwords(cmd);
        dev->bci.state      = dev->bci.skip_count ? BCI_SKIPN : BCI_IDLE;
        return;
    }

    dev->bci.prim_cmd         = cmd;
    dev->bci.prim_vert_dwords = savage2000_draw_dwords((cmd & ~0x00ff0000) | 0x00010000);
    dev->bci.prim_dword       = 0;
    dev->bci.skip_count       = count;
    /* Bit 24: more of the primitive follows in the next command (the drivers cut a long strip or fan
       into pieces of 60 or 96 vertices, and set it on all but the last). */
    if (!dev->s2k_more)
        dev->nvtx = 0;
    dev->s2k_more = !!(cmd & 0x01000000);
    if (dev->s2k_sets != ((~cmd >> 7) & 0xf)) {
        dev->s2k_sets     = (~cmd >> 7) & 0xf;
        dev->s2k_3d_dirty = 1;
    }
    if (dev->s2k_sys)
        dev->s2k_look = 1; /* the guest may have changed its textures' memory */
    if (count)
        dev->bci.state = BCI_3DVERTS;
}

static inline uint32_t savage2000_mc_addr(uint32_t base, uint32_t row, uint32_t x, uint32_t y);

/* The scaled copy (C8000000h), which S3's Windows 9x driver uses to shrink a video picture before
   the streams processor shows it.
     1280h        source: 20:4 bytes a line; 28 tiled: 20:4 bytes a row of tiles, 4 KB each, or 256
                  bytes (16x16 pixels) in the planes that motion compensation makes
     1281h-1283h  its address, and the U and V planes' of a planar one; 128Ah their bytes a line, or
                  a row of tiles
     62CAh, 62CBh steps across and down: 15:0 source pixels in 4.12, or 0.16 when enlarging; 24:16
                  target over source size x 256 when shrinking
     62CCh        size less one: height 31:16, width 15:0
     62CFh        26:25 source, 24:23 target format: 0 planar 4:2:0, 1 YUY2, 2 565, 3 8888;
                  20 and 19: enlarging across and down
     305Ch, 305Dh the target bitmap's address, and stride and depth; 3040h where in it: x 31:16, y 15:0
   What it does with the pixels it leaves out is not known: here each target pixel is the mean of
   the source pixels it covers, as the driver's size ratio suggests. */
static inline uint32_t
savage2000_scale_addr(savage_t *dev, uint32_t base, uint32_t xb, uint32_t y, int bytespp)
{
    uint32_t src = S2K3D(0x1280);

    if (src & 0x10000000)
        return savage2000_tiled_addr(base, (src >> 12) & 0x3f, xb, y, bytespp) & dev->svga.vram_mask;
    return (base + y * (src & 0x1ffff0) + xb) & dev->svga.vram_mask;
}

/*
 * A sub-picture (a DVD's subtitles, a menu's highlight) over a decoded picture, 1280h bit 2: a byte a pixel at 1284h
 * (bit 0: in system memory), 128Bh bytes a line, from the corner 1286h to 1287h (x in the low half); bits 7:4 are the
 * opacity, 0 none and n (n + 1) / 16 as a DVD has it (inferred), and bits 3:0 the colour, one of the sixteen at 62E0h-62EFh (Y, Cr, Cb from bit 23 down).
 */
typedef struct savage2000_subpic_t {
    int      on, x0, y0, x1, y1;
    int      line[4]; /* which lines are in b */
    uint8_t  b[4][2048];
} savage2000_subpic_t;

static void
savage2000_subpic_start(savage_t *dev, savage2000_subpic_t *s)
{
    s->on = !!(S2K3D(0x1280) & 4);
    s->x0 = S2K3D(0x1286) & 0x7ff;
    s->y0 = (S2K3D(0x1286) >> 16) & 0x7ff;
    s->x1 = S2K3D(0x1287) & 0x7ff;
    s->y1 = (S2K3D(0x1287) >> 16) & 0x7ff;
    for (int i = 0; i < 4; i++)
        s->line[i] = -1;
}

static inline int
savage2000_subpic_has(const savage2000_subpic_t *s, int y)
{
    return s->on && (y >= s->y0) && (y <= s->y1);
}

/* Its pixel over one of the picture's (Y, Cb, Cr). */
static void
savage2000_subpic(savage_t *dev, savage2000_subpic_t *s, int x, int y, uint32_t *c)
{
    uint32_t p, a;

    if (!savage2000_subpic_has(s, y) || (x < s->x0) || (x > s->x1))
        return;
    if (s->line[y & 3] != y) {
        uint32_t at = (S2K3D(0x1284) & ~3) + (uint32_t) (y - s->y0) * (S2K3D(0x128b) & 0xffff);
        int      n  = s->x1 - s->x0 + 1;

        if (S2K3D(0x1284) & 1)
            savage2000_pool_bus(at, n, s->b[y & 3], NULL);
        else {
            for (int i = 0; i < n; i++)
                s->b[y & 3][i] = dev->svga.vram[(at + i) & dev->svga.vram_mask];
        }
        s->line[y & 3] = y;
    }
    p = s->b[y & 3][x - s->x0];
    a = p >> 4;
    if (!a)
        return;
    a++;
    p = S2K3D(0x62e0 + (p & 15));
    p = ((p >> 16) & 0xff) | ((p & 0xff) << 8) | ((p & 0xff00) << 8); /* as c is: Y, Cb, Cr from bit 0 up */
    for (int k = 0; k < 3; k++)
        c[k] = (c[k] * (16 - a) + ((p >> (k * 8)) & 0xff) * a + 8) >> 4;
}

/* The three samples of a planar source's pixel. */
static inline void
savage2000_scale_planar(savage_t *dev, uint32_t base, uint32_t x, uint32_t y, uint32_t *c)
{
    const uint8_t *vram = dev->svga.vram;
    uint32_t       mask = dev->svga.vram_mask;
    uint32_t       u    = S2K3D(0x1282) & ~1;
    uint32_t       v    = S2K3D(0x1283) & ~1;

    if (S2K3D(0x1280) & 0x10000000) {
        uint32_t a = savage2000_mc_addr(0, S2K3D(0x128a) & 0xfff0, x >> 1, y >> 1);

        c[0] = vram[savage2000_mc_addr(base, S2K3D(0x1280) & 0x1ffff0, x, y) & mask];
        c[1] = vram[(u + a) & mask];
        c[2] = vram[(v + a) & mask];
    } else {
        uint32_t a = (S2K3D(0x128a) & 0x1fff) * (y >> 1) + (x >> 1);

        c[0] = vram[(base + y * (S2K3D(0x1280) & 0x1ffff0) + x) & mask];
        c[1] = vram[(u + a) & mask];
        c[2] = vram[(v + a) & mask];
    }
}

/* A decoded picture to YUY2, as large as it is: every field of a film. 0: not such a copy. */
static int
savage2000_scale_film(savage_t *dev, const savage_bd_t *bd, uint32_t base, int w, int h, savage2000_subpic_t *sub)
{
    const uint8_t *vram = dev->svga.vram;
    uint32_t       mask = dev->svga.vram_mask & ~15;
    uint32_t       row  = S2K3D(0x1280) & 0x1ffff0;
    uint32_t       crow = S2K3D(0x128a) & 0xfff0;
    uint32_t       u    = S2K3D(0x1282) & ~1;
    uint32_t       v    = S2K3D(0x1283) & ~1;

    if (!(S2K3D(0x1280) & 0x10000000) || ((base | u | v) & 0xff) || (row & 0xff) || (crow & 0xff) || (w & 15) || S2K3D(0x3040)
        || ((S2K3D(0x62ca) & 0xffff) != 0x1000) || ((S2K3D(0x62cb) & 0xffff) != 0x1000) || (S2K3D(0x62cf) & 0x180000)
        || ((bd->hi >> 24) & 3))
        return 0;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x += 16) {
            const uint8_t *l = &vram[savage2000_mc_addr(base, row, x, y) & mask];
            uint32_t       c = savage2000_mc_addr(0, crow, x >> 1, y >> 1);
            const uint8_t *q = &vram[((u + c) & mask) | (c & 8)];
            const uint8_t *r = &vram[((v + c) & mask) | (c & 8)];
            uint8_t        o[32];
            uint32_t       a = savage_bd_addr(dev, bd, x, y, 2) & dev->svga.vram_mask;

            for (int i = 0; i < 8; i++) {
                o[i * 4]     = l[i * 2];
                o[i * 4 + 1] = q[i];
                o[i * 4 + 2] = l[i * 2 + 1];
                o[i * 4 + 3] = r[i];
            }
            for (int i = 0; savage2000_subpic_has(sub, y) && (i < 16); i++) {
                uint32_t e[3] = { l[i], q[i >> 1], r[i >> 1] };

                savage2000_subpic(dev, sub, x + i, y, e);
                o[i * 2]     = e[0];
                o[i * 2 + 1] = e[1 + (i & 1)];
            }
            if ((a + 32) > (dev->svga.vram_mask + 1))
                continue;
            memcpy(&dev->svga.vram[a], o, 32);
            dev->svga.changedvram[a >> 12]        = dev->svga.monitor->mon_changeframecount;
            dev->svga.changedvram[(a + 31) >> 12] = dev->svga.monitor->mon_changeframecount;
        }
    }
    return 1;
}

static void
savage2000_scale(savage_t *dev)
{
    const uint8_t *vram = dev->svga.vram;
    uint32_t       ctrl = S2K3D(0x62cf);
    uint32_t       size = S2K3D(0x62cc);
    uint32_t       base = S2K3D(0x1281) & ~1;
    int            sf   = (ctrl >> 25) & 3;
    int            df   = (ctrl >> 23) & 3;
    int            w    = (size & 0x7ff) + 1;
    int            h    = ((size >> 16) & 0x7ff) + 1;
    uint32_t       hs   = (S2K3D(0x62ca) & 0xffff) << ((ctrl & 0x100000) ? 0 : 4); /* 16.16 */
    uint32_t       vs   = (S2K3D(0x62cb) & 0xffff) << ((ctrl & 0x080000) ? 0 : 4);
    int            dx   = (S2K3D(0x3040) >> 16) & 0x7ff;
    int            dy   = S2K3D(0x3040) & 0x7ff;
    int            bpp  = (df == 3) ? 4 : 2;
    savage_bd_t    bd   = { S2K3D(0x305c), S2K3D(0x305d) };
    savage2000_subpic_t sub;

    if (!df || ((df == 1) && (sf >= 2))) {
        s3_savage_log("Savage2000: scaled copy %08x not known\n", ctrl);
        return;
    }
    savage2000_subpic_start(dev, &sub);
    if (!sf && (df == 1) && savage2000_scale_film(dev, &bd, base, w, h, &sub))
        return;

    for (int y = 0; y < h; y++) {
        uint32_t y0 = (uint32_t) (((uint64_t) y * vs) >> 16);
        uint32_t y1 = MAX((uint32_t) (((uint64_t) (y + 1) * vs) >> 16), y0 + 1);

        for (int x = 0; x < w; x++) {
            uint32_t x0 = (uint32_t) (((uint64_t) x * hs) >> 16);
            uint32_t x1 = MAX((uint32_t) (((uint64_t) (x + 1) * hs) >> 16), x0 + 1);
            uint32_t sum[4] = { 0 };
            uint32_t n = (y1 - y0) * (x1 - x0);
            uint32_t a;
            int      c[4];

            for (uint32_t sy = y0; sy < y1; sy++) {
                for (uint32_t sx = x0; sx < x1; sx++) {
                    uint32_t v = 0;
                    uint32_t p[3];

                    switch (sf) {
                        case 0:
                            savage2000_scale_planar(dev, base, sx, sy, p);
                            savage2000_subpic(dev, &sub, (int) sx, (int) sy, p);
                            for (int k = 0; k < 3; k++)
                                sum[k] += p[k];
                            continue;
                        case 1:
                            v = *(const uint32_t *) &vram[savage2000_scale_addr(dev, base, (sx & ~1) << 1, sy, 2) & ~3];
                            sum[0] += (sx & 1) ? ((v >> 16) & 0xff) : (v & 0xff);
                            sum[1] += (v >> 8) & 0xff;
                            sum[2] += v >> 24;
                            continue;
                        case 2:
                            v = savage_565_to_argb(*(const uint16_t *) &vram[savage2000_scale_addr(dev, base, sx << 1, sy, 2) & ~1]);
                            break;
                        default:
                            v = *(const uint32_t *) &vram[savage2000_scale_addr(dev, base, sx << 2, sy, 4) & ~3];
                            break;
                    }
                    for (int k = 0; k < 4; k++)
                        sum[k] += (v >> (k << 3)) & 0xff;
                }
            }
            for (int k = 0; k < 4; k++)
                c[k] = (int) ((sum[k] + (n >> 1)) / n);

            a = savage_bd_addr(dev, &bd, dx + x, dy + y, bpp) & ~(uint32_t) (bpp - 1);
            if (df == 1) {
                dev->svga.vram[a]     = c[0];
                dev->svga.vram[a + 1] = ((dx + x) & 1) ? c[2] : c[1];
            } else {
                if (sf < 2) { /* YCbCr to RGB, BT.601 */
                    int l = 298 * (c[0] - 16) + 128, u = c[1] - 128, v = c[2] - 128;

                    c[0] = savage_clamp255((l + 516 * u) >> 8);
                    c[1] = savage_clamp255((l - 100 * u - 208 * v) >> 8);
                    c[2] = savage_clamp255((l + 409 * v) >> 8);
                    c[3] = 255;
                }
                if (df == 3)
                    *(uint32_t *) &dev->svga.vram[a] = ((uint32_t) c[3] << 24) | (c[2] << 16) | (c[1] << 8) | c[0];
                else
                    *(uint16_t *) &dev->svga.vram[a] = ((c[2] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[0] >> 3);
            }
            dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount;
        }
    }
}
