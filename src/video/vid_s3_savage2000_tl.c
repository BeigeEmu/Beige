/*
 * Beige    The S3 Savage2000's transform and lighting. Included by vid_s3_savage2000_3d.c.
 *
 *          4164h bits 4:0 say what the chip does to a vertex before it is drawn:
 *            bit 0       model-view matrix, on the position and the normal (off: they are in eye space)
 *            bits 1, 2   clipping at the near and the far plane
 *            bit 3       projection matrix
 *            bit 4       the divide by W, and the viewport
 *          None of them: the vertices are in screen space, and 40FCh does not matter.
 *
 *            4000h-40F3h  eight lights, 20 values each, 20h apart
 *              0-2   position in eye space, or the opposite of a directional light's direction
 *              3-5   the direction, the opposite of it for a spot
 *              6-8   attenuation: constant, linear, quadratic
 *              9-14  light times material, ambient, diffuse, specular: red, then green 28:16 and blue
 *                    12:0; signed, 1024 is 1.0
 *              15    1:0 0 point, 1 spot, 2 directional; 27:16 the spot's falloff x 16
 *              16-17 cosines of half its inner and outer angle
 *              19    range
 *            40F8h, 40F9h  ambient and emissive, as 9-10; 40F8h 23:16 the lit colour's alpha
 *            40FCh        23:12 the material's power x 16, 26:24 lights less one, 27 lighting on, 29 the
 *                         viewer is at the origin (else infinitely far)
 *            4100h-410Fh  model-view matrix, four values for each of X, Y, Z, W
 *            4110h-4118h  the normals' matrix, three for each of X, Y, Z
 *            411Ch-412Bh  projection matrix, as 4100h
 *            412Ch-4130h  viewport: X scale and offset, Y scale and offset, Z scale (2^31: depth 1.0)
 *            416Eh, 416Fh the near and the far plane, as Z in eye space: 1 and 20 from Direct3D, -1 and -20
 *                         from OpenGL. What lies between them is kept whatever its depth comes to, and the
 *                         depth stops at 0 and 1.0: S3's OpenGL drivers send a sky (a depth range of 1 to
 *                         1) with a depth of 1.0 at the far plane and more in front of it
 *            4181h bit 7  the specular colour is added at the end, so it is worked out
 *
 *          The formulas are those of S3's own drivers, which light on the processor what the chip cannot.
 */

/* A signed 13-bit colour, 1024 = 1.0. */
static float
savage2000_tl_colour(uint32_t v)
{
    return (float) ((int32_t) (v << 19) >> 19) / 1024.0f;
}

static void
savage2000_tl_rgb(float *c, uint32_t r, uint32_t gb)
{
    c[0] = savage2000_tl_colour(r);
    c[1] = savage2000_tl_colour(gb >> 16);
    c[2] = savage2000_tl_colour(gb);
}

static void
savage2000_tl_state(savage_t *dev, savage2000_tl_t *t)
{
    uint32_t ctrl = S2K3D(0x40fc);

    t->stages = S2K3D(0x4164) & 0x1f;
    for (int i = 0; i < 4; i++) {
        for (int k = 0; k < 4; k++) {
            t->mv[i][k]   = savage_float(S2K3D(0x4100 + i * 4 + k));
            t->proj[i][k] = savage_float(S2K3D(0x411c + i * 4 + k));
        }
    }
    for (int i = 0; i < 9; i++)
        t->nm[i / 3][i % 3] = savage_float(S2K3D(0x4110 + i));
    for (int i = 0; i < 5; i++)
        t->vp[i] = savage_float(S2K3D(0x412c + i));

    t->lit      = !!(ctrl & 0x08000000);
    t->local    = !!(ctrl & 0x20000000);
    t->nlights  = t->lit ? (int) (((ctrl >> 24) & 7) + 1) : 0;
    t->specular = !!(S2K3D(0x4181) & 0x80);
    t->power    = floorf((float) ((int32_t) (ctrl << 8) >> 20) / 16.0f + 0.5f);
    t->alpha    = (S2K3D(0x40f8) & 0x00ff0000) << 8;
    /* A viewer infinitely far off looks along +Z in Direct3D's eye space and along -Z in OpenGL's. No
       register says which: the projection's W does. */
    t->view = (t->proj[3][2] < 0.0f) ? 1.0f : -1.0f;
    /* The least W that is in front of the eye goes by the matrix: S3's OpenGL driver for Windows 98 scales
       all of it by 2^-30 or so. */
    t->zclip[0] = savage_float(S2K3D(0x416e));
    t->zclip[1] = savage_float(S2K3D(0x416f));
    t->wmin     = 0.0f;
    for (int i = 0; i < 4; i++)
        t->wmin = MAX(t->wmin, fabsf(t->proj[3][i]));
    t->wmin = ((t->stages & 8) && (t->wmin > 0.0f)) ? (t->wmin * 1e-6f) : 1e-6f;
    savage2000_tl_rgb(t->base, S2K3D(0x40f8), S2K3D(0x40f9));
    for (int n = 0; n < t->nlights; n++) {
        const uint32_t     *r = &S2K3D(0x4000 + n * 0x20);
        savage2000_light_t *l = &t->light[n];

        for (int i = 0; i < 3; i++) {
            l->pos[i] = savage_float(r[i]);
            l->dir[i] = savage_float(r[3 + i]);
            l->att[i] = savage_float(r[6 + i]);
        }
        savage2000_tl_rgb(l->amb, r[9], r[10]);
        savage2000_tl_rgb(l->diff, r[11], r[12]);
        savage2000_tl_rgb(l->spec, r[13], r[14]);
        l->type    = r[15] & 3;
        l->falloff = floorf((float) ((int32_t) (r[15] << 4) >> 20) / 16.0f + 0.5f);
        l->theta   = savage_float(r[16]);
        l->phi     = savage_float(r[17]);
        l->range2  = savage_float(r[19]);
        l->range2 *= l->range2; /* a range of FLT_MAX becomes infinite */
    }
}

static inline float
savage2000_dot3(const float *a, const float *b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static uint32_t
savage2000_tl_pack(const float *c)
{
    uint32_t v = 0;

    for (int i = 0; i < 3; i++)
        v = (v << 8) | (uint32_t) ((c[i] > 0.0f) ? ((c[i] < 1.0f) ? (c[i] * 255.0f + 0.5f) : 255.0f) : 0.0f);
    return v;
}

/* The colours of a vertex at p with normal n, in eye space. */
static void
savage2000_tl_light(const savage2000_tl_t *t, const float *p, const float *n, savage2000_vtx_t *v)
{
    float diff[3] = { t->base[0], t->base[1], t->base[2] };
    float spec[3] = { 0.0f, 0.0f, 0.0f };
    float eye[3]  = { 0.0f, 0.0f, t->view };

    if (t->local) {
        float d = sqrtf(savage2000_dot3(p, p));

        for (int i = 0; (d > 0.0f) && (i < 3); i++)
            eye[i] = -p[i] / d;
    }

    for (int k = 0; k < t->nlights; k++) {
        const savage2000_light_t *l = &t->light[k];
        float                     d[3], att = 1.0f, nl;

        for (int i = 0; i < 3; i++)
            diff[i] += l->amb[i];
        if (l->type >= 2) {
            memcpy(d, l->pos, sizeof(d));
            nl = savage2000_dot3(n, d);
            if (!(nl > 0.0f))
                continue;
        } else {
            float d2, len;

            for (int i = 0; i < 3; i++)
                d[i] = l->pos[i] - p[i];
            d2 = savage2000_dot3(d, d);
            nl = savage2000_dot3(n, d);
            if (!(d2 > 0.0f) || (d2 >= l->range2) || !(nl > 0.0f))
                continue;
            len = sqrtf(d2);
            for (int i = 0; i < 3; i++)
                d[i] /= len;
            nl /= len;
            att = l->att[0] + l->att[1] * len + l->att[2] * d2;
            att = (att != 0.0f) ? (1.0f / att) : 1.0f;
            if (l->type == 1) {
                float c = savage2000_dot3(d, l->dir);

                if (!(c > l->phi))
                    continue;
                if (c < l->theta)
                    att *= powf((c - l->phi) / (l->theta - l->phi), l->falloff);
            }
        }
        for (int i = 0; i < 3; i++)
            diff[i] += l->diff[i] * att * nl;
        if (t->specular) {
            float h[3], len, nh;

            for (int i = 0; i < 3; i++)
                h[i] = eye[i] + d[i];
            len = sqrtf(savage2000_dot3(h, h));
            nh  = (len > 0.0f) ? (savage2000_dot3(n, h) / len) : 0.0f;
            if (nh > 0.0f) {
                nh = powf(nh, t->power) * att;
                for (int i = 0; i < 3; i++)
                    spec[i] += l->spec[i] * nh;
            }
        }
    }
    v->diff = t->alpha | savage2000_tl_pack(diff);
    v->spec = (v->spec & 0xff000000) | savage2000_tl_pack(spec);
}

static void
savage2000_tl_mul(const float m[4][4], const float *p, float *out)
{
    for (int i = 0; i < 4; i++)
        out[i] = p[0] * m[i][0] + p[1] * m[i][1] + p[2] * m[i][2] + p[3] * m[i][3];
}

/* A vertex as it was sent, its normal in n, up to clip space. */
static void
savage2000_tl_vertex(const savage2000_tl_t *t, savage2000_vtx_t *v, const float *n)
{
    float p[4] = { v->x, v->y, v->z, v->w };
    float q[4];

    if (t->stages & 1) {
        float m[3];

        savage2000_tl_mul(t->mv, p, q);
        memcpy(p, q, sizeof(p));
        for (int i = 0; i < 3; i++)
            m[i] = savage2000_dot3(n, t->nm[i]);
        if (t->lit)
            savage2000_tl_light(t, p, m, v);
    } else if (t->lit)
        savage2000_tl_light(t, p, n, v);
    v->ez = p[2];
    if (t->stages & 8) {
        savage2000_tl_mul(t->proj, p, q);
        memcpy(p, q, sizeof(p));
    }
    v->x = p[0];
    v->y = p[1];
    v->z = p[2];
    v->w = p[3];
}

/* The divide and the viewport: W becomes 1/W, as the drivers send it with vertices of their own. */
static void
savage2000_tl_project(const savage2000_tl_t *t, savage2000_vtx_t *v, float half)
{
    if (t->stages & 0x10) {
        double w = 1.0 / v->w;

        v->x = (float) (v->x * w * t->vp[0] + t->vp[1]);
        v->y = (float) (v->y * w * t->vp[2] + t->vp[3]);
        v->z = (float) (v->z * w * t->vp[4] * 0x1p-31);
        v->w = (float) w;
    }
    v->x -= half;
    v->y -= half;
}

/* How far inside a plane a vertex in clip space is. 0 is in front of the eye, whatever the clipping
   says: nothing else can be divided. 3 to 6 are the sides of a square so large that only triangles
   the coordinates could not hold are cut by it. */
#define S2K_TL_GUARD 32768.0f

static float
savage2000_tl_dist(const savage2000_tl_t *t, const savage2000_vtx_t *v, int plane)
{
    float g;

    switch (plane) {
        case 0:
            return v->w - t->wmin;
        case 1:
        case 2:
            /* Vertices sent in clip space have no Z in eye space. No driver sends them so: a guess. */
            if (!(t->stages & 8))
                return (plane == 1) ? v->z : (v->w - v->z * t->vp[4] * 0x1p-31f);
            g = (plane == 1) ? (v->ez - t->zclip[0]) : (t->zclip[1] - v->ez);
            return (t->zclip[1] < t->zclip[0]) ? -g : g;
        case 3:
        case 4:
            g = v->x * t->vp[0] + v->w * t->vp[1];
            break;
        default:
            g = v->y * t->vp[2] + v->w * t->vp[3];
            break;
    }
    return v->w * S2K_TL_GUARD + ((plane & 1) ? g : -g);
}

static uint32_t
savage2000_tl_mix(uint32_t a, uint32_t b, float f)
{
    uint32_t v = 0;

    for (int s = 0; s < 32; s += 8) {
        float x = (float) ((a >> s) & 0xff), y = (float) ((b >> s) & 0xff);

        v |= (uint32_t) (x + (y - x) * f + 0.5f) << s;
    }
    return v;
}

/* Triangle v0 v1 v2 in clip space: clip it and draw what is left. */
static void
savage2000_tl_triangle(savage_t *dev, const savage2000_tl_t *t, const savage2000_vtx_t *v0, const savage2000_vtx_t *v1,
                       const savage2000_vtx_t *v2, const savage2000_vtx_t *flat)
{
    savage2000_vtx_t buf[2][10] = { { *v0, *v1, *v2 } };
    int              n    = 3, cur = 0;
    float            half = (S2K3D(0x4164) & 0x4000) ? 0.0f : 0.5f;

    if (t->stages & 0x10) {
        for (int plane = 0; (plane < 7) && (n >= 3); plane++) {
            const savage2000_vtx_t *in  = buf[cur];
            savage2000_vtx_t       *out = buf[cur ^ 1];
            float                   d[10];
            int                     cut = 0, m = 0;

            if (((plane == 1) || (plane == 2)) && !(t->stages & (1 << plane)))
                continue;
            for (int i = 0; i < n; i++) {
                d[i] = savage2000_tl_dist(t, &in[i], plane);
                cut |= !(d[i] >= 0.0f);
            }
            if (!cut)
                continue;
            for (int i = 0; i < n; i++) {
                int k = (i + 1) % n;

                if (d[i] >= 0.0f)
                    out[m++] = in[i];
                if ((d[i] >= 0.0f) != (d[k] >= 0.0f)) {
                    /* From the inner end to the outer, so that two triangles cut their edge alike. */
                    const savage2000_vtx_t *a = (d[i] >= 0.0f) ? &in[i] : &in[k];
                    const savage2000_vtx_t *b = (d[i] >= 0.0f) ? &in[k] : &in[i];
                    float                   da = (d[i] >= 0.0f) ? d[i] : d[k];
                    float                   db = (d[i] >= 0.0f) ? d[k] : d[i];
                    float                   f  = da / (da - db);
                    savage2000_vtx_t       *o  = &out[m++];

                    if (!(f >= 0.0f)) /* an endless or missing number */
                        return;
                    o->x    = a->x + (b->x - a->x) * f;
                    o->y    = a->y + (b->y - a->y) * f;
                    o->z    = a->z + (b->z - a->z) * f;
                    o->w    = a->w + (b->w - a->w) * f;
                    o->ez   = a->ez + (b->ez - a->ez) * f;
                    o->diff = savage2000_tl_mix(a->diff, b->diff, f);
                    o->spec = savage2000_tl_mix(a->spec, b->spec, f);
                    for (int s = 0; s < 4; s++) {
                        o->tc[s][0] = a->tc[s][0] + (b->tc[s][0] - a->tc[s][0]) * f;
                        o->tc[s][1] = a->tc[s][1] + (b->tc[s][1] - a->tc[s][1]) * f;
                    }
                }
            }
            n = m;
            cur ^= 1;
        }
    }
    if (n < 3)
        return;
    for (int i = 0; i < n; i++)
        savage2000_tl_project(t, &buf[cur][i], half);
    for (int i = 2; i < n; i++)
        savage2000_triangle(dev, &buf[cur][0], &buf[cur][i - 1], &buf[cur][i], flat);
}
