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
 *          OpenGL state. Vertices that the chip itself would transform and light (4164h bit 0) are
 *          not drawn yet.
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
        t->addr[i] = r[2 + i];
    t->pal = S2K3D(0x4182);
}

/* A texel of a level as ARGB8888; *raw gets what the colour key looks at. */
static uint32_t
savage2000_texel(savage_t *dev, const savage2000_tex_t *t, int level, int u, int v, uint32_t *raw)
{
    /* The levels below 4x4 are in the 4x4 one's block: their own registers are not looked at (S3's
       Direct3D drivers leave them 0, its OpenGL driver points them at the next texture). */
    int      lv   = MIN(level, MAX(MAX(t->wlog, t->hlog) - 2, 0));
    int      sys  = t->addr[lv] & 1;
    uint32_t off  = savage2000_texel_off(t->tile, MAX(t->wlog - level, 0), MAX(t->hlog - level, 0), u, v);
    uint32_t addr = (t->addr[lv] & ~0xf) + off;
    uint32_t c;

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

static uint32_t
savage2000_sample(savage_t *dev, const savage2000_tex_t *t, int level, float u, float v, int linear)
{
    int      wlog = MAX(t->wlog - level, 0);
    int      hlog = MAX(t->hlog - level, 0);
    int      tw   = 1 << wlog;
    int      th   = 1 << hlog;
    float    fu   = u * (float) tw;
    float    fv   = v * (float) th;
    uint32_t c[4], raw, a, b, out = 0;
    int      u0, u1, v0, v1;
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
    u1 = savage_3d_wrap(u0 + 1, tw, t->umode);
    v1 = savage_3d_wrap(v0 + 1, th, t->vmode);
    u0 = savage_3d_wrap(u0, tw, t->umode);
    v0 = savage_3d_wrap(v0, th, t->vmode);

    c[0] = savage2000_texel(dev, t, level, u0, v0, &raw);
    c[1] = savage2000_texel(dev, t, level, u1, v0, &raw);
    c[2] = savage2000_texel(dev, t, level, u0, v1, &raw);
    c[3] = savage2000_texel(dev, t, level, u1, v1, &raw);
    for (int sh = 0; sh < 32; sh += 8) {
        uint32_t top = ((c[0] >> sh) & 0xff) * (256 - a) + ((c[1] >> sh) & 0xff) * a;
        uint32_t bot = ((c[2] >> sh) & 0xff) * (256 - a) + ((c[3] >> sh) & 0xff) * a;

        out |= ((top * (256 - b) + bot * b + 0x8000) >> 16) << sh;
    }
    return keyed ? (out & 0xffffff) : out;
}

/* One combiner: colour = X x Y + C x D and the same for alpha, every input 0-255.
   Sources: 0 and 1 the two textures, 2 diffuse, 3 the texture factor, 4 specular, 5 the combiner
   before, 6 how far the level of detail is between two mipmaps. */
static inline int
savage2000_arg(uint32_t v, int on, int compl)
{
    if (!on)
        return compl ? 255 : 0;
    return compl ? (int) (255 - v) : (int) v;
}

static inline int
savage2000_mul(int a, int b)
{
    return (a * b + 127) / 255;
}

static uint32_t
savage2000_combine(uint32_t cw, uint32_t aw, const uint32_t *src, int dot)
{
    uint32_t sa  = src[cw & 7], sb = src[(cw >> 4) & 7], sc = src[(cw >> 8) & 7], sd = src[(cw >> 12) & 7];
    int      sub = (cw & 0x03f00000) == 0x02d00000; /* 1 x (1 - B) + C: taken to be C - B, a subtraction (the
                                                       drivers write the same for adding a complemented B) */
    uint32_t out = 0;
    int      x, y, c, d;

    if (dot) {
        /* The dot product of C and B, each -1 to 1. */
        int v = 0;

        for (int sh = 0; sh < 24; sh += 8)
            v += ((int) ((sc >> sh) & 0xff) * 2 - 255) * ((int) ((sb >> sh) & 0xff) * 2 - 255);
        v = savage_clamp255(v / 255);
        return v * 0x01010101u;
    }

    for (int sh = 0; sh < 24; sh += 8) {
        x = savage2000_arg((sa >> ((cw & 0x10000) ? 24 : sh)) & 0xff, cw & 0x200000, cw & 0x100000);
        y = savage2000_arg((sb >> ((cw & 0x20000) ? 24 : sh)) & 0xff, cw & 0x800000, cw & 0x400000);
        c = savage2000_arg((sc >> ((cw & 0x40000) ? 24 : sh)) & 0xff, cw & 0x2000000, cw & 0x1000000);
        if ((cw >> 28) & 3)
            d = savage2000_arg((sd >> ((cw & 0x80000) ? 24 : sh)) & 0xff, cw & 0x8000000, cw & 0x4000000);
        else
            d = 255;
        x = savage2000_mul(x, y) + savage2000_mul(c, d);
        if (sub)
            x -= 255;
        else if (!((cw >> 28) & 3) && ((cw & 0x0c000000) == 0x0c000000))
            x -= 128; /* add signed */
        out |= (uint32_t) savage_clamp255(x) << sh;
    }

    sa = src[aw & 7] >> 24;
    sb = src[(aw >> 3) & 7] >> 24;
    sc = src[(aw >> 6) & 7] >> 24;
    sd = src[(aw >> 9) & 7] >> 24;
    x  = savage2000_arg(sa, aw & 0x2000, aw & 0x1000);
    y  = savage2000_arg(sb, aw & 0x8000, aw & 0x4000);
    c  = savage2000_arg(sc, aw & 0x20000, aw & 0x10000);
    /* Bit 20 says D is used; 21 is only always set, as bit 30 of the colour word. */
    if (aw & 0x100000)
        d = savage2000_arg(sd, aw & 0x80000, aw & 0x40000);
    else
        d = 255;
    x = savage2000_mul(x, y) + savage2000_mul(c, d);
    if ((aw & 0x3f000) == 0x2d000)
        x -= 255;
    else if (!(aw & 0x100000) && ((aw & 0xc0000) == 0xc0000))
        x -= 128;
    return out | ((uint32_t) savage_clamp255(x) << 24);
}

/* Blend factors: D3DBLEND less one. */
static inline uint32_t
savage2000_blend_factor(int mode, uint32_t sc, uint32_t dc, uint32_t sa, uint32_t da, int alpha)
{
    switch (mode) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2:
            return sc;
        case 3:
            return 255 - sc;
        case 4:
            return sa;
        case 5:
            return 255 - sa;
        case 6:
            return da;
        case 7:
            return 255 - da;
        case 8:
            return dc;
        case 9:
            return 255 - dc;
        default: /* 10: source alpha saturated */
            return alpha ? 255 : MIN(sa, 255 - da);
    }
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
savage2000_dither(savage_t *dev, uint32_t r, uint32_t g, uint32_t b, int x, int y)
{
    int      i   = ((y & 3) << 2) | (x & 3);
    int      bit = i * 3;
    uint64_t w   = (uint64_t) S2K3D(0x413c) | ((uint64_t) S2K3D(0x413d) << 32);
    uint32_t d3  = (w >> bit) & 7;
    uint32_t d2  = (S2K3D(0x413f) >> (i * 2)) & 3;

    r = (r - (r >> 5) + d3) >> 3;
    g = (g - (g >> 6) + d2) >> 2;
    b = (b - (b >> 5) + d3) >> 3;
    return (r << 11) | (g << 5) | b;
}

static void
savage2000_pixel(savage_t *dev, const savage2000_tri_t *t, int x, int y, float z, float rhw, const float *uv, const float *lod,
                 const float *cd, const float *spc)
{
    uint32_t dtest = S2K3D(0x416d);
    uint32_t sten  = S2K3D(0x4174);
    uint32_t blend = S2K3D(0x4180);
    uint32_t last  = S2K3D(0x4181);
    uint32_t src[8] = { 0 };
    uint32_t cur, sr, sg, sb, sa;
    uint32_t zaddr = 0, zval = 0, zcur = 0, scur = 0;
    float    depth = savage2000_depth(t, z, rhw);
    int      zpass = 1;

    /* The combiners. Units 0 and 1 go to the first, 2 and 3 to the second. */
    src[2] = savage4_pack(cd);
    src[3] = S2K3D(0x417a);
    src[4] = savage4_pack(spc);
    src[7] = 0xffffffff;
    cur    = src[2];
    for (int c = 0; c < (t->second ? 2 : 1); c++) {
        float frac = 0.0f;

        for (int n = 0; n < 2; n++) {
            const savage2000_tex_t *tx = &t->tex[c * 2 + n];
            const float            *tc = &uv[tx->set * 2];
            float                   l  = lod[c * 2 + n];
            int                     level = 0;
            int                     linear = tx->minl;

            src[n] = 0xffffffff;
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
                    level = MIN((int) (l + 0.5f), tx->levels - 1);
            }
            src[n] = savage2000_sample(dev, tx, level, tc[0], tc[1], linear);
        }
        src[6] = (uint32_t) (frac * 255.0f + 0.5f) * 0x01010101u;
        if (c)
            src[5] = cur;
        cur = savage2000_combine(S2K3D(0x41b3 + c * 2), S2K3D(0x41b4 + c * 2), src, !(c && t->second) && t->dot);
        if (!t->second)
            src[5] = cur;
    }

    /* The last step: times one more source, scaled, and specular added. */
    {
        uint32_t f = src[(last >> 2) & 7];
        int      v[4];

        for (int k = 0; k < 3; k++) {
            int sh = k << 3;

            v[k] = (cur >> sh) & 0xff;
            if (!(last & 1)) {
                int m = (f >> ((last & 0x20) ? 24 : sh)) & 0xff;

                v[k] = savage2000_mul(v[k], (last & 0x40) ? (255 - m) : m);
            }
            if (!t->dot)
                v[k] <<= (last >> 10) & 3;
            if (last & 0x80)
                v[k] = MIN(v[k], 255) + (int) ((src[4] >> sh) & 0xff);
            v[k] = MIN(v[k], 255);
        }
        v[3] = cur >> 24;
        if (!(last & 0x1000)) {
            int m = src[(last >> 14) & 7] >> 24;

            v[3] = savage2000_mul(v[3], (last & 0x20000) ? (255 - m) : m);
        }
        v[3] <<= (last >> 20) & 3;
        sr = v[2];
        sg = v[1];
        sb = v[0];
        sa = MIN(v[3], 255);
    }

    /* Alpha test. */
    if ((blend & 0x400000) && !savage_3d_compare((blend >> 23) & 7, sa, (blend >> 8) & 0xff))
        return;

    /* Fog: 255 is none. The factor is the specular alpha, or the 64-entry table over the depths
       from 1 - 2^-shift to 1. */
    {
        uint32_t fog = S2K3D(0x4172);

        if (fog & 0x08000000) {
            uint32_t f;

            if (((fog >> 28) & 3) == 2)
                f = src[4] >> 24;
            else {
                float range = 1.0f / (float) (1 << ((fog >> 24) & 7));
                float pos   = (depth - (1.0f - range)) / range * 64.0f;
                int   idx   = (pos > 0.0f) ? ((pos < 63.0f) ? (int) pos : 63) : 0;

                f = (S2K3D(0x4140 + (idx >> 2)) >> ((idx & 3) << 3)) & 0xff;
            }
            sr = (sr * f + ((fog >> 16) & 0xff) * (255 - f) + 127) / 255;
            sg = (sg * f + ((fog >> 8) & 0xff) * (255 - f) + 127) / 255;
            sb = (sb * f + (fog & 0xff) * (255 - f) + 127) / 255;
        }
    }

    /* Depth and stencil. */
    if (t->zuse) {
        float  dmax = t->z32 ? 16777215.0f : 65535.0f;
        double d    = (depth > 0.0f) ? ((depth < 1.0f) ? depth : 1.0f) : 0.0f;
        int64_t zi  = (int64_t) (d * dmax) - t->zbias;

        zval  = (uint32_t) ((zi < 0) ? 0 : ((zi > (int64_t) dmax) ? (int64_t) dmax : zi));
        zaddr = savage2000_tiled_addr(t->zbase, t->ztiles, x << (t->z32 ? 2 : 1), y, t->z32 ? 4 : 2) & dev->svga.vram_mask;
        if (t->z32) {
            zcur  = *(uint32_t *) &dev->svga.vram[zaddr];
            scur  = zcur >> 24;
            zcur &= 0xffffff;
        } else
            zcur = *(uint16_t *) &dev->svga.vram[zaddr];

        zpass = savage_3d_compare(dtest & 7, zval, zcur);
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
                dev->svga.changedvram[zaddr >> 12]   = dev->svga.monitor->mon_changeframecount;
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
            dev->svga.changedvram[zaddr >> 12] = dev->svga.monitor->mon_changeframecount;
        }
    }

    if (t->nocolour)
        return;

    {
        uint32_t daddr = savage2000_tiled_addr(t->dbase, t->dtiles, x << (t->d32 ? 2 : 1), y, t->d32 ? 4 : 2) & dev->svga.vram_mask;
        int      dm    = blend & 0xf;
        int      sm    = (blend >> 4) & 0xf;

        if (dm || (sm != 1)) {
            uint32_t d  = t->d32 ? *(uint32_t *) &dev->svga.vram[daddr] : savage_565_to_argb(*(uint16_t *) &dev->svga.vram[daddr]);
            uint32_t s4[4] = { sr, sg, sb, sa };
            uint32_t d4[4] = { (d >> 16) & 0xff, (d >> 8) & 0xff, d & 0xff, d >> 24 };

            for (int k = 0; k < 4; k++) {
                uint32_t v = savage_mul8(s4[k], savage2000_blend_factor(sm, s4[k], d4[k], sa, d4[3], k == 3)) +
                             savage_mul8(d4[k], savage2000_blend_factor(dm, s4[k], d4[k], sa, d4[3], k == 3));

                v = MIN(v, 255);
                switch (k) {
                    case 0:
                        sr = v;
                        break;
                    case 1:
                        sg = v;
                        break;
                    case 2:
                        sb = v;
                        break;
                    default:
                        d = v;
                        break;
                }
            }
            sa = d;
        }

        if (t->d32)
            *(uint32_t *) &dev->svga.vram[daddr] = (sa << 24) | (sr << 16) | (sg << 8) | sb;
        else if (t->dither)
            *(uint16_t *) &dev->svga.vram[daddr] = savage2000_dither(dev, sr, sg, sb, x, y);
        else
            *(uint16_t *) &dev->svga.vram[daddr] = ((sr >> 3) << 11) | ((sg >> 2) << 5) | (sb >> 3);
        dev->svga.changedvram[daddr >> 12] = dev->svga.monitor->mon_changeframecount;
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
}

/* Triangle v0 v1 v2; flat shading takes the colours of vertex 'flat'. */
static void
savage2000_triangle(savage_t *dev, const savage2000_vtx_t *v0, const savage2000_vtx_t *v1, const savage2000_vtx_t *v2,
                    const savage2000_vtx_t *flat)
{
    savage2000_tri_t       *t    = &dev->s2k_tri;
    double                  area = savage_edge(v0->x, v0->y, v1->x, v1->y, v2->x, v2->y);
    const savage2000_vtx_t *v[3] = { v0, v1, v2 };
    float                   cd[3][4], spc[3][4], w[3];
    double                  ex[3], ey[3];
    int                     tl[3];
    int                     minx, maxx, miny, maxy;
    double                  lo, hi;
    float                   su[4], sv[4];
    int                     need[4] = { 0 };

    if (dev->s2k_3d_dirty) {
        savage2000_state(dev, t);
        dev->s2k_3d_dirty = 0;
    }
    for (int n = 0; n < 4; n++) {
        const savage2000_tex_t *tx  = &t->tex[n];
        int                     big = MAX(tx->wlog, tx->hlog);

        /* The size against the larger side's, and the coordinates in use. */
        su[n] = ldexpf(1.0f, tx->wlog - big);
        sv[n] = ldexpf(1.0f, tx->hlog - big);
        if (tx->on && ((n < 2) || t->second))
            need[tx->set & 3] = 1;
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

    for (int i = 0; i < 3; i++) {
        const savage2000_vtx_t *a = v[(i + 1) % 3], *b = v[(i + 2) % 3];

        savage_3d_unpack_color(t->flat ? flat->diff : v[i]->diff, cd[i]);
        savage_3d_unpack_color(t->flat ? flat->spec : v[i]->spec, spc[i]);
        spc[i][0] = (float) (v[i]->spec >> 24); /* the fog is never flat */
        w[i]      = (v[i]->w > 0.0f) ? v[i]->w : 1.0f;
        /* The edge function's steps, and whether pixels on the edge are in. */
        ex[i] = -((double) b->y - a->y);
        ey[i] = (double) b->x - a->x;
        tl[i] = savage_edge_top_left(a->x, a->y, b->x, b->y);
    }

    lo   = MIN(v[0]->x, MIN(v[1]->x, v[2]->x));
    hi   = MAX(v[0]->x, MAX(v[1]->x, v[2]->x));
    minx = (lo > t->cl) ? (int) ceil(MIN(lo, 8192.0)) : t->cl;
    maxx = (hi < t->cr) ? (int) floor(MAX(hi, -1.0)) : t->cr;
    lo   = MIN(v[0]->y, MIN(v[1]->y, v[2]->y));
    hi   = MAX(v[0]->y, MAX(v[1]->y, v[2]->y));
    miny = (lo > t->ct) ? (int) ceil(MIN(lo, 16384.0)) : t->ct;
    maxy = (hi < t->cb) ? (int) floor(MAX(hi, -1.0)) : t->cb;

    for (int y = miny; y <= maxy; y++) {
        int    x0 = minx, x1 = maxx;
        double er[3];

        /* Where the edges leave this line, a pixel wider than it can be. */
        for (int i = 0; i < 3; i++) {
            const savage2000_vtx_t *a = v[(i + 1) % 3], *b = v[(i + 2) % 3];

            er[i] = savage_edge(a->x, a->y, b->x, b->y, minx, y);
            if (ex[i] > 0.0) {
                double n = -er[i] / ex[i] - 1.0;

                if (n > (double) (x0 - minx))
                    x0 = (n > (double) (maxx - minx)) ? (maxx + 1) : (minx + (int) n);
            } else if (ex[i] < 0.0) {
                double n = er[i] / -ex[i] + 1.0;

                if (n < (double) (x1 - minx))
                    x1 = (n < 0.0) ? (minx - 1) : (minx + (int) n);
            } else if (er[i] < 0.0)
                x1 = minx - 1;
        }

        for (int x = x0; x <= x1; x++) {
            double e[3];
            float  uv[8] = { 0.0f }, lod[4] = { 0.0f }, c[4], s[4];
            double q, z;
            int    out = 0;

            for (int i = 0; i < 3; i++) {
                e[i] = er[i] + ex[i] * (x - minx);
                if ((e[i] < 0.0) || ((e[i] == 0.0) && !tl[i]))
                    out = 1;
                e[i] /= area;
            }
            if (out)
                continue;

            q = e[0] * w[0] + e[1] * w[1] + e[2] * w[2];
            z = e[0] * v[0]->z + e[1] * v[1]->z + e[2] * v[2]->z;
            for (int k = 0; k < 4; k++) {
                c[k] = (float) ((e[0] * w[0] * cd[0][k] + e[1] * w[1] * cd[1][k] + e[2] * w[2] * cd[2][k]) / q) + 0.5f;
                s[k] = (float) ((e[0] * w[0] * spc[0][k] + e[1] * w[1] * spc[1][k] + e[2] * w[2] * spc[2][k]) / q) + 0.5f;
            }

            for (int k = 0; k < 4; k++) {
                float du[2][2];
                float rho = 0.0f;

                if (!need[k])
                    continue;
                for (int j = 0; j < 2; j++)
                    uv[k * 2 + j] = (float) ((e[0] * w[0] * v[0]->tc[k][j] + e[1] * w[1] * v[1]->tc[k][j] + e[2] * w[2] * v[2]->tc[k][j]) / q);
                /* How far the coordinates move to the next pixel right and down. */
                for (int m = 0; m < 2; m++) {
                    double b[3], bq;

                    for (int i = 0; i < 3; i++)
                        b[i] = (e[i] + (m ? ey[i] : ex[i]) / area) * w[i];
                    bq = b[0] + b[1] + b[2];
                    for (int j = 0; j < 2; j++)
                        du[m][j] = (float) ((b[0] * v[0]->tc[k][j] + b[1] * v[1]->tc[k][j] + b[2] * v[2]->tc[k][j]) / bq) - uv[k * 2 + j];
                }
                for (int n = 0; n < 4; n++) {
                    const savage2000_tex_t *tx = &t->tex[n];

                    if (!tx->on || (tx->set != k))
                        continue;
                    /* In parts of the larger side; the control register's field makes texels of it. */
                    rho = MAX(du[0][0] * du[0][0] * su[n] * su[n] + du[0][1] * du[0][1] * sv[n] * sv[n],
                              du[1][0] * du[1][0] * su[n] * su[n] + du[1][1] * du[1][1] * sv[n] * sv[n]);
                    lod[n] = (rho > 0.0f) ? (0.5f * log2f(rho) + (tx->mip ? tx->lod : (float) MAX(tx->wlog, tx->hlog))) : -32.0f;
                }
            }

            savage2000_pixel(dev, t, x, y, (float) z, (float) q, uv, lod, c, s);
        }
    }
}

/* A complete vertex: X, Y, then what the command does not leave out. */
static void
savage2000_vertex(savage_t *dev, const uint32_t *p, uint32_t cmd)
{
    int               type = (cmd >> 25) & 3; /* 0 list, 1 strip, 2 fan */
    savage2000_vtx_t *vt   = dev->s2k_vtx;
    savage2000_vtx_t  v    = { 0 };
    int               n    = 2;

    v.x = savage_float(p[0]);
    v.y = savage_float(p[1]);
    /* 4164h bit 14: pixels have their centres at whole coordinates, as Direct3D has them; OpenGL's
       driver leaves it clear and sends OpenGL's own coordinates, with the centres at the halves. */
    if (!(S2K3D(0x4164) & 0x4000)) {
        v.x -= 0.5f;
        v.y -= 0.5f;
    }
    v.z = (cmd & 0x001) ? 0.0f : savage_float(p[n++]);
    v.w = (cmd & 0x002) ? 1.0f : savage_float(p[n++]);
    if (!(cmd & 0x004))
        n += 3; /* the normal, for lighting */
    v.diff = (cmd & 0x008) ? 0xffffffff : p[n++];
    v.spec = (cmd & 0x010) ? 0x00000000 : p[n++];
    n += !(cmd & 0x020) + !(cmd & 0x040);
    for (int k = 0; k < 4; k++) {
        if (cmd & (0x080 << k))
            continue;
        v.tc[k][0] = savage_float(p[n++]);
        v.tc[k][1] = savage_float(p[n++]);
    }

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
    if (!(S2K3D(0x4164) & 1)) { /* else the chip is to transform the vertices */
        /* A strip's odd triangles go round the other way. */
        if ((type == 1) && dev->strip_odd)
            savage2000_triangle(dev, &vt[1], &vt[0], &vt[2], &vt[2]);
        else
            savage2000_triangle(dev, &vt[0], &vt[1], &vt[2], &vt[2]);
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
    static int told_index, told_tl;
    int        count = (cmd >> 16) & 0xff;

    if ((cmd >> 27) == 0x11) {
        /* No driver has been seen to send it, so where its vertices are is not known. */
        if (!told_index++)
            pclog("Savage2000: indexed draws are not emulated (%08x)\n", cmd);
        dev->bci.skip_count = savage2000_draw_dwords(cmd);
        dev->bci.state      = dev->bci.skip_count ? BCI_SKIPN : BCI_IDLE;
        return;
    }
    if ((S2K3D(0x4164) & 1) && !told_tl++)
        pclog("Savage2000: transform and lighting is not emulated yet, its triangles are left out\n");

    dev->bci.prim_cmd         = cmd;
    dev->bci.prim_vert_dwords = savage2000_draw_dwords((cmd & ~0x00ff0000) | 0x00010000);
    dev->bci.prim_dword       = 0;
    dev->bci.skip_count       = count;
    if (!(cmd & 0x01000000))
        dev->nvtx = 0;
    if (dev->s2k_sets != ((~cmd >> 7) & 0xf)) {
        dev->s2k_sets     = (~cmd >> 7) & 0xf;
        dev->s2k_3d_dirty = 1;
    }
    if (count)
        dev->bci.state = BCI_3DVERTS;
}

/* The scaled copy (C8000000h), which S3's Windows 9x driver uses to shrink a video picture before
   the streams processor shows it.
     1280h        source: 20:4 bytes a line (28 tiled: 17:12 tiles a line)
     1281h-1283h  its address, and the U and V planes' of a planar one; 128Ah their bytes a line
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

    if (!df || ((df == 1) && (sf >= 2))) {
        s3_savage_log("Savage2000: scaled copy %08x not known\n", ctrl);
        return;
    }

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

                    switch (sf) {
                        case 0:
                            sum[0] += vram[savage2000_scale_addr(dev, base, sx, sy, 1)];
                            a = (S2K3D(0x128a) & 0x1fff) * (sy >> 1) + (sx >> 1);
                            sum[1] += vram[((S2K3D(0x1282) & ~1) + a) & dev->svga.vram_mask];
                            sum[2] += vram[((S2K3D(0x1283) & ~1) + a) & dev->svga.vram_mask];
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
