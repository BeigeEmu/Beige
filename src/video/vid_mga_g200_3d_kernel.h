/*
 * Beige    The Matrox G200's 3D pixels and triangle setup: the loops of vid_mga_g200_3d.c,
 *          which includes this once for any processor and once more for AVX2.
 *          KERNEL(name) is a function's name, KERNEL_TARGET its attributes.
 *
 *          Pixels are drawn in batches. frag_row() tests the depth of a row's pixels and
 *          keeps those that pass; frag_shade() takes them through the texture, the colours,
 *          the tests, blending and dithering, one short loop for each step, so that a
 *          register is looked at once a batch and the compiler can use vectors. The loops run to a
 *          multiple of 8 (<m>): the arrays have room (ROOM), and nothing past <n> is stored.
 */

/* A comparison as ZMODE and ALPHACTRL's atmode number them; DO(cond) has the loop. */
#define COMPARE_LOOP(mode, a, b, DO) \
    switch (mode) {                  \
        case 2:                      \
            DO((a) == (b));          \
            break;                   \
        case 3:                      \
            DO((a) != (b));          \
            break;                   \
        case 4:                      \
            DO((a) < (b));           \
            break;                   \
        case 5:                      \
            DO((a) <= (b));          \
            break;                   \
        case 6:                      \
            DO((a) > (b));           \
            break;                   \
        case 7:                      \
            DO((a) >= (b));          \
            break;                   \
        default:                     \
            DO(1);                   \
            break;                   \
    }

/* The texels (s, t) of each pixel's map, as stored. They are in the map. */
KERNEL_TARGET static void
KERNEL(tex_fetch)(g200_3d_t *restrict g, const texmap_t *restrict tm, const int32_t *restrict s, const int32_t *restrict t, int n, uint32_t *restrict raw)
{
    const int m   = (n + 7) & ~7;
    const int fmt = g->fmt;
    uint32_t  addr[ROOM];

    switch (fmt) {
        case TW4:
            for (int i = 0; i < m; i++)
                addr[i] = tm->org[i] + ((uint32_t) (t[i] * tm->pitch[i] + s[i]) >> 1);
            break;
        case TW8:
            for (int i = 0; i < m; i++)
                addr[i] = tm->org[i] + (uint32_t) (t[i] * tm->pitch[i] + s[i]);
            break;
        case TW32:
            for (int i = 0; i < m; i++)
                addr[i] = tm->org[i] + (uint32_t) (t[i] * tm->pitch[i] + s[i]) * 4;
            break;
        case TW422:
            for (int i = 0; i < m; i++)
                addr[i] = tm->org[i] + ((uint32_t) (t[i] * tm->pitch[i] + s[i]) & ~1u) * 2;
            break;
        default:
            for (int i = 0; i < m; i++)
                addr[i] = tm->org[i] + (uint32_t) (t[i] * tm->pitch[i] + s[i]) * 2;
            break;
    }

    if ((fmt != TW4) && (fmt != TW8) && (fmt != TW32) && (fmt != TW422) && !tm->sys) {
        const uint8_t *vram = g->vram;
        const uint32_t mask = g->vram_mask;

        for (int i = 0; i < n; i++) {
            const uint8_t *p = &vram[addr[i] & mask];

            raw[i] = p[0] | (p[1] << 8);
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        const uint8_t *p   = tex_ptr(g, tm->sysmem[i], addr[i]);
        const int      odd = (t[i] * tm->pitch[i] + s[i]) & 1;

        switch (fmt) {
            case TW4:
                raw[i] = odd ? (*p >> 4) : (*p & 0xf);
                break;
            case TW8:
                raw[i] = *p;
                break;
            case TW32:
                raw[i] = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
                break;
            case TW422: /* Y0 Cb Y1 Cr: this texel's Y, Cb, Cr */
                raw[i] = p[odd << 1] | (p[1] << 8) | (p[3] << 16);
                break;
            default:
                raw[i] = p[0] | (p[1] << 8);
                break;
        }
    }
}

/* The same for the texels (s0, t) and (s1, t), mostly neighbours, of maps of 16 or 32 bits. */
KERNEL_TARGET static void
KERNEL(tex_fetch_pair)(g200_3d_t *restrict g, const texmap_t *restrict tm, const int32_t *restrict s0, const int32_t *restrict s1,
                       const int32_t *restrict t, int n, uint32_t *restrict raw0, uint32_t *restrict raw1)
{
    const int            m     = (n + 7) & ~7;
    const int            shift = (g->fmt == TW32) ? 2 : 1;
    const uint32_t       size  = 1u << shift;
    const uint8_t *const vram  = g->vram;
    const uint32_t       mask  = g->vram_mask;
    uint32_t             a0[ROOM], a1[ROOM];

    for (int i = 0; i < m; i++) {
        const int row = t[i] * tm->pitch[i];

        a0[i] = tm->org[i] + ((uint32_t) (row + s0[i]) << shift);
        a1[i] = tm->org[i] + ((uint32_t) (row + s1[i]) << shift);
    }

#define PAIRS(near, at)                                     \
    if (shift == 1) {                                       \
        for (int i = 0; i < n; i++) {                       \
            uint32_t both;                                  \
                                                            \
            if ((a1[i] == a0[i] + 2) && (near))             \
                memcpy(&both, at(a0[i]), 4);                \
            else {                                          \
                uint16_t k0, k1;                            \
                                                            \
                memcpy(&k0, at(a0[i]), 2);                  \
                memcpy(&k1, at(a1[i]), 2);                  \
                both = k0 | ((uint32_t) k1 << 16);          \
            }                                               \
            raw0[i] = both;                                 \
        }                                                   \
        for (int i = 0; i < m; i++) {                       \
            raw1[i] = raw0[i] >> 16;                        \
            raw0[i] &= 0xffff;                              \
        }                                                   \
    } else {                                                \
        for (int i = 0; i < n; i++) {                       \
            memcpy(&raw0[i], at(a0[i]), 4);                 \
            memcpy(&raw1[i], at(a1[i]), 4);                 \
        }                                                   \
    }
#define AT_VRAM(a) (&vram[(a) & mask])
#define AT_ANY(a)  tex_ptr(g, tm->sysmem[i], a)
    if (!tm->sys)
        PAIRS((a0[i] & mask) + size < mask, AT_VRAM)
    else
        PAIRS((a0[i] & (G200_3D_LINE - 1)) <= (G200_3D_LINE - 4), AT_ANY)
#undef AT_VRAM
#undef AT_ANY
#undef PAIRS
}

/* Texels as red, green, blue and alpha. */
KERNEL_TARGET static void
KERNEL(tex_decode)(const g200_3d_t *restrict g, const uint32_t *restrict raw, int n, col_t *restrict c)
{
    const int m = (n + 7) & ~7;

    switch (g->fmt) {
        case TW4:
        case TW8:
            for (int i = 0; i < n; i++) {
                const uint8_t *l = &g->lut[((g->fmt == TW4) ? (raw[i] | (g->texctl & 0xf0)) : raw[i]) * 3];

                c->r[i] = l[0];
                c->g[i] = l[1];
                c->b[i] = l[2];
                c->a[i] = 255;
            }
            break;
        case TW15:
            for (int i = 0; i < m; i++) {
                const int v = (int) raw[i];

                c->r[i] = ((v >> 7) & 0xf8) | ((v >> 12) & 7);
                c->g[i] = ((v >> 2) & 0xf8) | ((v >> 7) & 7);
                c->b[i] = ((v << 3) & 0xf8) | ((v >> 2) & 7);
                c->a[i] = ((v >> 15) & 1) * 255;
            }
            break;
        case TW16:
            for (int i = 0; i < m; i++) {
                const int v = (int) raw[i];

                c->r[i] = ((v >> 8) & 0xf8) | ((v >> 13) & 7);
                c->g[i] = ((v >> 3) & 0xfc) | ((v >> 9) & 3);
                c->b[i] = ((v << 3) & 0xf8) | ((v >> 2) & 7);
                c->a[i] = 255;
            }
            break;
        case TW12:
            for (int i = 0; i < m; i++) {
                const int v = (int) raw[i];

                c->r[i] = ((v >> 8) & 0xf) * 17;
                c->g[i] = ((v >> 4) & 0xf) * 17;
                c->b[i] = (v & 0xf) * 17;
                c->a[i] = ((v >> 12) & 0xf) * 17;
            }
            break;
        case TW32:
            for (int i = 0; i < m; i++) {
                const uint32_t v = raw[i];

                c->r[i] = (int32_t) ((v >> 16) & 0xff);
                c->g[i] = (int32_t) ((v >> 8) & 0xff);
                c->b[i] = (int32_t) (v & 0xff);
                c->a[i] = (int32_t) (v >> 24);
            }
            break;
        default: /* TW422: video, 16-235 */
            for (int i = 0; i < m; i++) {
                const int v  = (int) (raw[i] & 0xffffff);
                const int y  = 298 * ((v & 0xff) - 16);
                const int cb = ((v >> 8) & 0xff) - 128;
                const int cr = ((v >> 16) & 0xff) - 128;

                c->r[i] = clamp255((y + 409 * cr + 128) >> 8);
                c->g[i] = clamp255((y - 100 * cb - 208 * cr + 128) >> 8);
                c->b[i] = clamp255((y + 516 * cb + 128) >> 8);
                c->a[i] = 255;
            }
            break;
    }
}

/* Repeats or clamps coordinates; <out> gets those outside the texture, where the border
   colour goes. */
KERNEL_TARGET static void
KERNEL(tex_wrap)(const int32_t *restrict in, const int32_t *restrict mask, int clamp, int m, int32_t *restrict to, int32_t *restrict out)
{
    if (!clamp) {
        for (int i = 0; i < m; i++)
            to[i] = in[i] & mask[i];
        return;
    }
    for (int i = 0; i < m; i++) {
        const int v = in[i];
        const int l = (v < 0) ? 0 : v;

        to[i] = (l > mask[i]) ? mask[i] : l;
        out[i] |= (v < 0) | (v > mask[i]);
    }
}

/* The registers of each pixel's map. */
KERNEL_TARGET static void
KERNEL(tex_maps)(const g200_3d_t *restrict g, const int32_t *restrict map, int n, texmap_t *restrict tm)
{
    const int m    = (n + 7) & ~7;
    int       same = 1;

    if (map) {
        for (int i = 1; i < n; i++)
            same &= (map[i] == map[0]);
    }
    tm->sys = 0;
    if (same) {
        const int      k     = map ? map[0] : 0;
        const float    scale = 1.0f / (float) (1 << k);
        const uint32_t org   = g->texorg[k];
        const int      pitch = MAX(g->tex_pitch >> k, 1);
        const int      mw    = g->mask_w >> k;
        const int      mh    = g->mask_h >> k;

        for (int i = 0; i < m; i++) {
            tm->scale[i]  = scale;
            tm->org[i]    = org & ~0x1fu;
            tm->sysmem[i] = org & 1;
            tm->pitch[i]  = pitch;
            tm->mask_w[i] = mw;
            tm->mask_h[i] = mh;
        }
        tm->sys = org & 1;
        return;
    }
    for (int i = 0; i < m; i++) {
        const int k = (i < n) ? map[i] : 0;

        tm->scale[i]  = 1.0f / (float) (1 << k);
        tm->org[i]    = g->texorg[k] & ~0x1fu;
        tm->sysmem[i] = g->texorg[k] & 1;
        tm->pitch[i]  = MAX(g->tex_pitch >> k, 1);
        tm->mask_w[i] = g->mask_w >> k;
        tm->mask_h[i] = g->mask_h >> k;
        tm->sys |= tm->sysmem[i];
    }
}

KERNEL_TARGET static void
KERNEL(tex_border)(const g200_3d_t *restrict g, const int32_t *restrict out, int m, col_t *restrict c)
{
    for (int i = 0; i < m; i++) {
        c->r[i] = out[i] ? (int) ((g->texbordercol >> 16) & 0xff) : c->r[i];
        c->g[i] = out[i] ? (int) ((g->texbordercol >> 8) & 0xff) : c->g[i];
        c->b[i] = out[i] ? (int) (g->texbordercol & 0xff) : c->b[i];
        c->a[i] = out[i] ? (int) (g->texbordercol >> 24) : c->a[i];
    }
}

/* The nearest texels in each pixel's map (NULL: map 0). */
KERNEL_TARGET static void
KERNEL(tex_nearest)(g200_3d_t *restrict g, const int32_t *restrict map, const float *restrict u, const float *restrict v, int n, col_t *restrict c)
{
    const int m = (n + 7) & ~7;
    texmap_t  tm;
    int32_t   s[ROOM], t[ROOM], ws[ROOM], wt[ROOM];
    int32_t   out[ROOM] = { 0 };
    uint32_t  raw[ROOM];

    KERNEL(tex_maps)(g, map, n, &tm);
    for (int i = 0; i < m; i++) {
        s[i] = ifloor(u[i] * tm.scale[i]);
        t[i] = ifloor(v[i] * tm.scale[i]);
    }
    KERNEL(tex_wrap)(s, tm.mask_w, !!(g->texctl & TC_CLAMPU), m, ws, out);
    KERNEL(tex_wrap)(t, tm.mask_h, !!(g->texctl & TC_CLAMPV), m, wt, out);
    KERNEL(tex_fetch)(g, &tm, ws, wt, n, raw);
    KERNEL(tex_decode)(g, raw, n, c);
    if (g->texctl2 & TC2_BORDEREN)
        KERNEL(tex_border)(g, out, m, c);
}

KERNEL_TARGET static void
KERNEL(lerp4)(const int32_t *restrict a, const int32_t *restrict b, const int32_t *restrict c, const int32_t *restrict d,
              const int32_t *restrict ws, const int32_t *restrict wt, int m, int32_t *restrict to)
{
    for (int i = 0; i < m; i++) {
        const int top = a[i] * 256 + (b[i] - a[i]) * ws[i];
        const int bot = c[i] * 256 + (d[i] - c[i]) * ws[i];

        to[i] = (top * 256 + (bot - top) * wt[i] + 32768) >> 16;
    }
}

/* Four texels weighted by where the pixel is between them, or as a constant (cnst). */
KERNEL_TARGET static void
KERNEL(tex_bilinear)(g200_3d_t *restrict g, const int32_t *restrict map, const float *restrict u, const float *restrict v, int cnst, int n, col_t *restrict c)
{
    const int m = (n + 7) & ~7;
    texmap_t  tm;
    int32_t   s[2][ROOM], t[2][ROOM], x[2][ROOM], y[2][ROOM], ws[ROOM], wt[ROOM];
    int32_t   ox[2][ROOM] = { 0 }, oy[2][ROOM] = { 0 };
    uint32_t  raw[4][ROOM];
    const int pairs = (g->fmt != TW4) && (g->fmt != TW8) && (g->fmt != TW422);
    col_t     q[4];

    KERNEL(tex_maps)(g, map, n, &tm);
    for (int i = 0; i < m; i++) {
        const float fu = u[i] * tm.scale[i] - 0.5f;
        const float fv = v[i] * tm.scale[i] - 0.5f;
        const int   si = ifloor(fu);
        const int   ti = ifloor(fv);

        s[0][i] = si;
        s[1][i] = si + 1;
        t[0][i] = ti;
        t[1][i] = ti + 1;
        ws[i]   = (int) ((fu - (float) si) * 256.0f);
        wt[i]   = (int) ((fv - (float) ti) * 256.0f);
    }
    if (cnst) {
        for (int i = 0; i < m; i++)
            ws[i] = wt[i] = 64;
    }
    for (int k = 0; k < 2; k++) {
        KERNEL(tex_wrap)(s[k], tm.mask_w, !!(g->texctl & TC_CLAMPU), m, x[k], ox[k]);
        KERNEL(tex_wrap)(t[k], tm.mask_h, !!(g->texctl & TC_CLAMPV), m, y[k], oy[k]);
    }
    for (int k = 0; k < 4; k++) {
        if (!pairs)
            KERNEL(tex_fetch)(g, &tm, x[k & 1], y[k >> 1], n, raw[k]);
        else if (!(k & 1))
            KERNEL(tex_fetch_pair)(g, &tm, x[0], x[1], y[k >> 1], n, raw[k], raw[k + 1]);
        KERNEL(tex_decode)(g, raw[k], n, &q[k]);
        if (g->texctl2 & TC2_BORDEREN) {
            int32_t out[ROOM];

            for (int i = 0; i < m; i++)
                out[i] = ox[k & 1][i] | oy[k >> 1][i];
            KERNEL(tex_border)(g, out, m, &q[k]);
        }
    }
    KERNEL(lerp4)(q[0].r, q[1].r, q[2].r, q[3].r, ws, wt, m, c->r);
    KERNEL(lerp4)(q[0].g, q[1].g, q[2].g, q[3].g, ws, wt, m, c->g);
    KERNEL(lerp4)(q[0].b, q[1].b, q[2].b, q[3].b, ws, wt, m, c->b);
    if (g->texfilter & TF_FILTERALPHA)
        KERNEL(lerp4)(q[0].a, q[1].a, q[2].a, q[3].a, ws, wt, m, c->a);
    else { /* the alpha of the texel the point is in */
        for (int i = 0; i < m; i++) {
            const int top = (ws[i] >= 128) ? q[1].a[i] : q[0].a[i];
            const int bot = (ws[i] >= 128) ? q[3].a[i] : q[2].a[i];

            c->a[i] = (wt[i] >= 128) ? bot : top;
        }
    }
}

/* Texels filtered by <mode>, with <lod> in 1/1024 maps for the modes that have maps. */
KERNEL_TARGET static void
KERNEL(tex_filter)(g200_3d_t *restrict g, int mode, const float *restrict u, const float *restrict v, const int32_t *restrict lod, int n, col_t *restrict c)
{
    const int      linear = (mode == TF_BILIN) || (mode == TF_CNST) || (mode == TF_MM4S) || (mode == TF_MM8S);
    const int      two    = (mode == TF_MM2S) || (mode >= TF_MM8S);
    int32_t        map[ROOM], map2[ROOM], frac[ROOM];
    const int32_t *use = NULL;
    int            any = 0;

    if (n < 1)
        return;
    if (mode >= TF_MM1S) {
        for (int i = 0; i < n; i++) {
            const int l = MIN(lod[i], g->maps << 10);

            map[i]  = two ? (l >> 10) : ((l + 512) >> 10);
            frac[i] = two ? ((l & 1023) >> 2) : 0;
            map2[i] = MIN(map[i] + 1, g->maps);
            any |= frac[i];
        }
        use = map;
    }
    if (linear)
        KERNEL(tex_bilinear)(g, use, u, v, mode == TF_CNST, n, c);
    else
        KERNEL(tex_nearest)(g, use, u, v, n, c);
    if (any) {
        col_t c2;

        if (linear)
            KERNEL(tex_bilinear)(g, map2, u, v, 0, n, &c2);
        else
            KERNEL(tex_nearest)(g, map2, u, v, n, &c2);
        for (int i = 0; i < n; i++) {
            c->r[i] = (c->r[i] * (256 - frac[i]) + c2.r[i] * frac[i] + 128) >> 8;
            c->g[i] = (c->g[i] * (256 - frac[i]) + c2.g[i] * frac[i] + 128) >> 8;
            c->b[i] = (c->b[i] * (256 - frac[i]) + c2.b[i] * frac[i] + 128) >> 8;
            c->a[i] = (c->a[i] * (256 - frac[i]) + c2.a[i] * frac[i] + 128) >> 8;
        }
    }
}

/* The filtered texels at (u, v), in texels of map 0, where a pixel covers <step> (squared). */
KERNEL_TARGET static void
KERNEL(tex_sample)(g200_3d_t *restrict g, const float *restrict u, const float *restrict v, const float *restrict step, int n, col_t *restrict c)
{
    const int mag = g->bilinear_mag;
    const int min = g->texfilter & 0xf;
    int32_t   lod[ROOM];
    int       small = 0; /* pixels with texels smaller than they are */

    if (!g->need_lod) {
        memset(lod, 0, sizeof(lod));
        KERNEL(tex_filter)(g, mag, u, v, lod, n, c);
        return;
    }
    for (int i = 0; i < n; i++)
        small += (step[i] > g->fthres);
    if (((small > 0) && (min >= TF_MM1S)) || (mag >= TF_MM1S)) {
        for (int i = 0; i < n; i++)
            lod[i] = lod_of(step[i]);
    }
    if (small < n)
        KERNEL(tex_filter)(g, mag, u, v, lod, n, c);
    if (small == n)
        KERNEL(tex_filter)(g, min, u, v, lod, n, c);
    else if (small) {
        col_t c2;

        KERNEL(tex_filter)(g, min, u, v, lod, n, &c2);
        for (int i = 0; i < n; i++) {
            const int f = (step[i] > g->fthres);

            c->r[i] = f ? c2.r[i] : c->r[i];
            c->g[i] = f ? c2.g[i] : c->g[i];
            c->b[i] = f ? c2.b[i] : c->b[i];
            c->a[i] = f ? c2.a[i] : c->a[i];
        }
    }
}

/* One side's blending factor: <other> is the other side's colour. */
KERNEL_TARGET static void
KERNEL(blend_factor)(int f, int src, const int32_t *restrict other, const int32_t *restrict sa, const int32_t *restrict da, int m, int32_t *restrict to)
{
#define LOOP(v)                     \
    for (int i = 0; i < m; i++)     \
        to[i] = (v);                \
    break
    switch (f) {
        case 0:
            LOOP(0);
        case 1:
            LOOP(255);
        case 2:
            LOOP(other[i]);
        case 3:
            LOOP(255 - other[i]);
        case 4:
            LOOP(sa[i]);
        case 5:
            LOOP(255 - sa[i]);
        case 6:
            LOOP(da[i]);
        case 7:
            LOOP(255 - da[i]);
        case 8:
            LOOP(src ? MIN(sa[i], 255 - da[i]) : 0);
        default:
            LOOP(src ? 255 : 0);
    }
#undef LOOP
}

KERNEL_TARGET static void
KERNEL(modulate)(int32_t *restrict p, const int32_t *restrict t, int m)
{
    for (int i = 0; i < m; i++)
        p[i] = div255(p[i] * t[i]);
}

KERNEL_TARGET static void
KERNEL(mix)(int32_t *restrict p, const int32_t *restrict q, const int32_t *restrict k, int m)
{
    for (int i = 0; i < m; i++)
        p[i] = div255(q[i] * k[i] + p[i] * (255 - k[i]));
}

/* Draws the pixels that are waiting. */
KERNEL_TARGET static void
KERNEL(frag_shade)(g200_3d_t *restrict g)
{
    g200_3d_frag_t *restrict f   = &g->frag;
    const int                n   = f->n;
    const int                m   = (n + 7) & ~7;
    const uint32_t           ac  = g->alphactrl;
    const int                atref  = (ac >> 16) & 0xff;
    const int                atmode = (ac >> 13) & 7;
    const int                dit555 = g->dither & 2;
    const int                bop    = (g->dwgctl >> 16) & 0xf; /* the raster operation, on shaded pixels, too */
    int32_t *restrict        a      = f->c[3];
    int32_t                  live[ROOM], da[ROOM];
    uint32_t                 old[ROOM], pix[ROOM];

    f->n = 0;
    if (!n)
        return;
    for (int i = 0; i < m; i++)
        live[i] = 1;

    if (g->tex) {
        float   u[ROOM], v[ROOM], step[ROOM];
        int32_t tr[ROOM], ct[ROOM], at[ROOM];
        col_t   t;

        for (int i = 0; i < m; i++) {
            const double w  = (f->st[2][i] > 0.0) ? (1.0 / f->st[2][i]) : 0.0;
            const float  ui = (float) (f->st[0][i] * w);
            const float  vi = (float) (f->st[1][i] * w);

            u[i]    = ((ui > -1e8f) && (ui < 1e8f)) ? ui : 0.0f;
            v[i]    = ((vi > -1e8f) && (vi < 1e8f)) ? vi : 0.0f;
            step[i] = (float) w;
        }
        if (g->need_lod) {
            const float d0 = (float) f->dx[0], d1 = (float) f->dx[1], d2 = (float) f->dx[2];
            const float e0 = (float) f->dy[0], e1 = (float) f->dy[1], e2 = (float) f->dy[2];
            const int   avg = !!(g->texfilter & TF_AVGSTRIDE);

            for (int i = 0; i < m; i++) {
                const float fw = step[i];
                const float ux = (d0 - u[i] * d2) * fw;
                const float vx = (d1 - v[i] * d2) * fw;
                const float uy = (e0 - u[i] * e2) * fw;
                const float vy = (e1 - v[i] * e2) * fw;
                const float sx = ux * ux + vx * vx;
                const float sy = uy * uy + vy * vy;

                step[i] = avg ? ((sx + sy) * 0.5f) : ((sx > sy) ? sx : sy);
            }
        }
        KERNEL(tex_sample)(g, u, v, step, n, &t);

        if (g->key_color || g->key_alpha) {
            for (int i = 0; i < n; i++)
                tex_keys(g, u[i], v[i], &ct[i], &at[i]);
        } else {
            memset(ct, 0, sizeof(ct));
            memset(at, 0, sizeof(at));
        }
        memcpy(tr, (g->texctl & TC_DECALCKEY) ? ct : at, sizeof(tr));
        if (g->key_color && !(g->texctl & TC_DECALCKEY) && !(g->texctl2 & TC2_CKSTRANSDIS)) {
            for (int i = 0; i < n; i++)
                live[i] &= !ct[i];
        }
        if (g->texctl & TC_STRANS) {
            for (int i = 0; i < n; i++)
                live[i] &= (tr[i] == !!(g->texctl & TC_ITRANS));
        }
        if (g->texctl & TC_OWALPHA) {
            for (int i = 0; i < n; i++)
                t.a[i] = ct[i] ? 0 : t.a[i];
        }
        if (ac & AC_ATEN) {
#define DO(cond) for (int i = 0; i < m; i++) live[i] &= (cond)
            COMPARE_LOOP(atmode, t.a[i], atref, DO)
        }

        if (g->texctl & TC_TMODULATE) {
            KERNEL(modulate)(f->c[0], t.r, m);
            KERNEL(modulate)(f->c[1], t.g, m);
            KERNEL(modulate)(f->c[2], t.b, m);
        } else if (g->texctl2 & TC2_DECALBLEND) { /* before DECALDIS: Matrox's OpenGL sets both for GL_DECAL */
            int32_t k[ROOM];

            for (int i = 0; i < m; i++)
                k[i] = (g->texctl2 & TC2_IDECAL) ? (255 - t.a[i]) : t.a[i];
            KERNEL(mix)(f->c[0], t.r, k, m);
            KERNEL(mix)(f->c[1], t.g, k, m);
            KERNEL(mix)(f->c[2], t.b, k, m);
        } else {
            const int all = !!(g->texctl2 & TC2_DECALDIS);
            const int inv = !!(g->texctl2 & TC2_IDECAL);

            for (int i = 0; i < m; i++) {
                const int k = all | !(tr[i] ^ inv);

                f->c[0][i] = k ? t.r[i] : f->c[0][i];
                f->c[1][i] = k ? t.g[i] : f->c[1][i];
                f->c[2][i] = k ? t.b[i] : f->c[2][i];
            }
        }

        switch ((ac >> 24) & 3) {
            case 0:
                memcpy(a, t.a, m * sizeof(a[0]));
                break;
            case 2:
                KERNEL(modulate)(a, t.a, m);
                break;
            case 3:
                for (int i = 0; i < m; i++)
                    a[i] = tr[i] ? 0 : a[i];
                break;
            default:
                break;
        }
    }

    if (g->color_ops & CO_SPECULAR) {
        for (int k = 0; k < 3; k++) {
            for (int i = 0; i < m; i++)
                f->c[k][i] = MIN(f->c[k][i] + f->c[5 + k][i], 255);
        }
    }
    if (g->color_ops & CO_FOG) {
        for (int k = 0; k < 3; k++) {
            const int fc = (g->fogcol >> (16 - 8 * k)) & 0xff;

            for (int i = 0; i < m; i++)
                f->c[k][i] = div255(f->c[k][i] * f->c[4][i] + fc * (255 - f->c[4][i]));
        }
    }
    if (g->color_ops & CO_TEST)
        COMPARE_LOOP(atmode, a[i], atref, DO)
#undef DO
    if (g->color_ops & CO_STIPPLE) {
        for (int i = 0; i < n; i++)
            live[i] &= stipple(ac, a[i], f->pos[i] & 3, f->pos[i] >> 2);
    }

    if (g->bpp == 4) {
        for (int i = 0; i < n; i++)
            memcpy(&old[i], &g->vram[f->da[i]], 4);
        for (int i = 0; i < m; i++)
            da[i] = (int32_t) (old[i] >> 24);
    } else {
        for (int i = 0; i < n; i++) {
            const uint8_t *dp = &g->vram[f->da[i]];

            old[i] = dp[0] | (dp[1] << 8);
        }
        for (int i = 0; i < m; i++)
            da[i] = dit555 ? (int32_t) (((old[i] >> 15) & 1) * 255) : 255;
    }

    if (g->color_ops & CO_BLEND) {
        int32_t d[3][ROOM];

        if (g->bpp == 4) {
            for (int i = 0; i < m; i++) {
                d[0][i] = (int32_t) ((old[i] >> 16) & 0xff);
                d[1][i] = (int32_t) ((old[i] >> 8) & 0xff);
                d[2][i] = (int32_t) (old[i] & 0xff);
            }
        } else if (dit555) {
            for (int i = 0; i < m; i++) {
                d[0][i] = (int32_t) (((old[i] >> 7) & 0xf8) | ((old[i] >> 12) & 7));
                d[1][i] = (int32_t) (((old[i] >> 2) & 0xf8) | ((old[i] >> 7) & 7));
                d[2][i] = (int32_t) (((old[i] << 3) & 0xf8) | ((old[i] >> 2) & 7));
            }
        } else {
            for (int i = 0; i < m; i++) {
                d[0][i] = (int32_t) (((old[i] >> 8) & 0xf8) | ((old[i] >> 13) & 7));
                d[1][i] = (int32_t) (((old[i] >> 3) & 0xfc) | ((old[i] >> 9) & 3));
                d[2][i] = (int32_t) (((old[i] << 3) & 0xf8) | ((old[i] >> 2) & 7));
            }
        }
        for (int k = 0; k < 3; k++) {
            int32_t           fs[ROOM], fd[ROOM];
            int32_t *restrict p = f->c[k];

            KERNEL(blend_factor)(ac & 0xf, 1, d[k], a, da, m, fs);
            KERNEL(blend_factor)((ac >> 4) & 0xf, 0, p, a, da, m, fd);
            for (int i = 0; i < m; i++)
                p[i] = MIN(div255(p[i] * fs[i] + d[k][i] * fd[i]), 255);
        }
    }

    switch ((ac >> 8) & 3) { /* the alpha that goes in the frame buffer */
        case 1:
            break;
        case 2:
            for (int i = 0; i < m; i++)
                a[i] = 255 - div255((255 - a[i]) * (255 - da[i]));
            break;
        default:
            for (int i = 0; i < m; i++)
                a[i] = (int32_t) (g->fcol >> 24);
            break;
    }

    if (g->bpp == 4) {
        for (int i = 0; i < m; i++)
            pix[i] = ((uint32_t) a[i] << 24) | (uint32_t) (f->c[0][i] << 16) | (uint32_t) (f->c[1][i] << 8) | (uint32_t) f->c[2][i];
    } else if (g->dither == 1) { /* 5:6:5 */
        for (int i = 0; i < m; i++)
            pix[i] = (uint32_t) ((f->c[2][i] >> 3) | ((f->c[1][i] >> 2) << 5) | ((f->c[0][i] >> 3) << 11));
    } else if (g->dither == 3) { /* 5:5:5 */
        for (int i = 0; i < m; i++)
            pix[i] = (uint32_t) ((f->c[2][i] >> 3) | ((f->c[1][i] >> 3) << 5) | ((f->c[0][i] >> 3) << 10) | ((a[i] & 0x80) << 8));
    } else { /* dithered: a quarter to three quarters of a step is added first */
        const int g6 = (g->dither == 0);

        for (int i = 0; i < m; i++) {
            const int k  = f->pos[i];
            const int d  = ((k & 1) * 6) ^ ((k & 4) ? 4 : 0); /* 0 6 / 4 2 */
            const int rr = MIN((f->c[0][i] + d) >> 3, 31);
            const int gg = g6 ? MIN((f->c[1][i] + (d >> 1)) >> 2, 63) : MIN((f->c[1][i] + d) >> 3, 31);
            const int bb = MIN((f->c[2][i] + d) >> 3, 31);

            pix[i] = (uint32_t) (g6 ? (bb | (gg << 5) | (rr << 11)) : (bb | (gg << 5) | (rr << 10) | ((a[i] & 0x80) << 8)));
        }
    }

    if (bop != 0xc) {
        for (int i = 0; i < n; i++)
            pix[i] = ((bop & 8) ? (pix[i] & old[i]) : 0) | ((bop & 4) ? (pix[i] & ~old[i]) : 0) | ((bop & 2) ? (~pix[i] & old[i]) : 0) | ((bop & 1) ? (~pix[i] & ~old[i]) : 0);
    }
    for (int i = 0; i < m; i++)
        pix[i] = (pix[i] & g->plnwt) | (old[i] & ~g->plnwt);

    {
        uint8_t *const vram   = g->vram;
        const int      zbytes = (ATYPE(g->dwgctl) == ATYPE_ZI) ? g->zbytes : 0;

#define STORE(bytes, zstore)                             \
    for (int i = 0; i < n; i++) {                        \
        if (live[i]) {                                   \
            memcpy(&vram[f->da[i]], &pix[i], bytes);     \
            zstore;                                      \
        }                                                \
    }
        if ((g->bpp == 2) && !zbytes)
            STORE(2, (void) 0)
        else if ((g->bpp == 2) && (zbytes == 2))
            STORE(2, memcpy(&vram[f->za[i]], &f->z[i], 2))
        else if (g->bpp == 2)
            STORE(2, memcpy(&vram[f->za[i]], &f->z[i], 4))
        else if (!zbytes)
            STORE(4, (void) 0)
        else if (zbytes == 2)
            STORE(4, memcpy(&vram[f->za[i]], &f->z[i], 2))
        else
            STORE(4, memcpy(&vram[f->za[i]], &f->z[i], 4))
#undef STORE
    }
}

/* Puts a row's pixels that pass the depth test in the batch, and draws it when it is full. */
KERNEL_TARGET static void
KERNEL(frag_row)(g200_3d_t *restrict g, const g200_3d_span_t *restrict s)
{
    g200_3d_frag_t *restrict f      = &g->frag;
    const int                zmode  = ZMODE(g->dwgctl);
    const int                zshift = (g->zbytes == 4) ? 2 : 1;
    const uint32_t           zmask  = g->vram_mask & ~(uint32_t) (g->zbytes - 1);
    const uint32_t           zrow   = (s->lin << zshift) + g->zorg;
    const uint64_t           zmax   = (g->zbytes == 4) ? 0xffffffffull : 0xffffull;
    const int                ncol   = (g->color_ops & (CO_SPECULAR | CO_FOG)) ? 8 : 4;
    const uint8_t *const     vram   = g->vram;
    int                      x      = MAX(s->x0, g->cxleft);
    const int                x1     = MIN(s->x1, g->cxright + 1);
    int64_t                  z;

    if ((x >= x1) || (s->lin < g->ytop) || (s->lin > g->ybot))
        return;
    g->pixels += x1 - x;
    z = s->z + s->dz * (x - s->x0);
    memcpy(f->dx, s->dx, sizeof(f->dx));
    memcpy(f->dy, s->dy, sizeof(f->dy));

    while (x < x1) {
        const int first = f->n;
        const int n0    = MIN(x1 - x, BATCH - first);
        const int m0    = (n0 + 7) & ~7;
        const int xoff  = x - s->x0;
        const int door  = (g->dwgctl >> 20) & 0xf; /* the screen door: 0 lets every pixel through */
        int       k     = first + n0;
        int       all   = 1;
        int32_t   off[ROOM], pass[ROOM];
        uint32_t  zold[ROOM], za[ROOM];
        uint32_t *restrict znew = &f->z[first];

        for (int i = 0; i < m0; i++) {
            const int64_t  zi = z + s->dz * i;
            const uint64_t zp = (uint64_t) ((zi < 0) ? 0 : zi) >> 24;

            znew[i] = (uint32_t) ((zp > zmax) ? zmax : zp);
        }
        for (int i = 0; i < m0; i++) {
            off[i] = xoff + i;
            za[i]  = (zrow + ((uint32_t) (x + i) << zshift)) & zmask;
        }
        if (zmode > 1) {
            const uint32_t za0 = (zrow + ((uint32_t) x << zshift)) & zmask;

            if ((za0 + ((uint32_t) (n0 - 1) << zshift)) > zmask) { /* round the end of the memory */
                for (int i = 0; i < n0; i++) {
                    zold[i] = 0;
                    memcpy(&zold[i], &vram[za[i]], (size_t) 1 << zshift);
                }
            } else if (zshift == 2)
                memcpy(zold, &vram[za0], (size_t) n0 * 4);
            else {
                uint16_t z16[ROOM];

                memcpy(z16, &vram[za0], (size_t) n0 * 2);
                for (int i = 0; i < m0; i++)
                    zold[i] = z16[i];
            }
#define DO(cond)                 \
    for (int i = 0; i < m0; i++) \
        pass[i] = (cond)
            COMPARE_LOOP(zmode, znew[i], zold[i], DO)
#undef DO
            for (int i = 0; i < n0; i++)
                all &= pass[i];
        }
        if (door) {
            for (int i = 0; i < n0; i++)
                pass[i] = (all || pass[i]) && g->trans[(s->y & 3) * 4 + ((x + i) & 3)];
            all = 0;
        }
        if (all)
            memcpy(&f->za[first], za, (size_t) m0 * 4);
        else {
            int to = 0;

            for (int i = 0; i < n0; i++) {
                const uint32_t zi = znew[i];

                off[to]           = xoff + i;
                f->za[first + to] = za[i];
                znew[to]          = zi;
                to += pass[i];
            }
            k = first + to;
        }
        x += n0;
        z += s->dz * n0;
        if (k == first)
            continue;

        {
            const int      n    = k - first;
            const int      m    = (n + 7) & ~7;
            const uint32_t base = s->lin + (uint32_t) s->x0;
            const uint32_t bpp  = (uint32_t) g->bpp;
            const int      row  = (s->y & 3) << 2;

            for (int i = 0; i < m; i++) {
                f->da[first + i]  = ((base + (uint32_t) off[i]) * bpp) & g->vram_mask;
                f->pos[first + i] = row | ((s->x0 + off[i]) & 3);
            }
            for (uint32_t pg = f->da[first] >> 12; pg != (f->da[k - 1] >> 12); pg = (pg + 1) & (g->vram_mask >> 12))
                g->changed[pg] = g->changed_val;
            g->changed[f->da[k - 1] >> 12] = g->changed_val;
            for (int j = 0; j < ncol; j++) {
                const uint32_t c0 = (uint32_t) s->c[j];
                const uint32_t dc = (uint32_t) s->dc[j];
                int32_t *restrict to = &f->c[j][first];

                for (int i = 0; i < m; i++)
                    to[i] = ival((int32_t) (c0 + (uint32_t) off[i] * dc));
            }
            if (g->tex) {
                for (int j = 0; j < 3; j++) {
                    const double st0 = s->st[j];
                    const double dst = s->dx[j];
                    double *restrict to = &f->st[j][first];

                    for (int i = 0; i < m; i++)
                        to[i] = st0 + dst * (double) off[i];
                }
            }
        }
        f->n = k;
        if (k == BATCH)
            KERNEL(frag_shade)(g);
    }
}

KERNEL_TARGET static void
KERNEL(span)(g200_3d_t *g, const g200_3d_span_t *s)
{
    if (!g->ready)
        return;
    KERNEL(frag_row)(g, s);
    KERNEL(frag_shade)(g);
}

KERNEL_TARGET static int
KERNEL(triangle)(g200_3d_t *g, const g200_3d_vertex_t vertex[3])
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

    y0 = iceil((double) v[0]->y);
    y1 = iceil((double) v[2]->y);
    y0 = MAX(y0, g->row0);
    y1 = MIN(y1, g->row1);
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
        s.dc[i] = to_fixed32(dx[COL + i]);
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
        s.x0 = iceil(xl);
        s.x1 = iceil(xr);
        if (s.x0 < g->cxleft) /* here, not in the span: far outside, its sums would overflow */
            s.x0 = g->cxleft;
        if (s.x0 >= s.x1)
            continue;
        s.y = y;
        ox  = (double) s.x0 - v[0]->x;
        oy  = yc - v[0]->y;
        s.z = to_fixed(a[0][Z] + ox * dx[Z] + oy * dy[Z], 4e18);
        for (int i = 0; i < 8; i++)
            s.c[i] = to_fixed32(a[0][COL + i] + ox * dx[COL + i] + oy * dy[COL + i]);
        for (int i = 0; i < 3; i++)
            s.st[i] = a[0][ST + i] + ox * dx[ST + i] + oy * dy[ST + i];
        KERNEL(frag_row)(g, &s);
        rows++;
    }
    KERNEL(frag_shade)(g);
    return rows;
}

#undef COMPARE_LOOP
