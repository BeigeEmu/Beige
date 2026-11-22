/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the GeForce 256's (NV10 Celsius) exact transform and
 *          lighting engine (nv10_xf.c) against a frozen copy of it as it was
 *          before its speed work (nv10_xf_ref.c, symbols renamed): random
 *          method states -- random fp32 bit patterns with denormals,
 *          infinities, NaNs, zeros, huge and tiny values, every texgen,
 *          light and fog mode on both texture units -- and realistic ones
 *          (identity and perspective matrices, 1-8 lights of each kind),
 *          many vertices each; every output byte must be the same
 *          (memcmp of nv10_xf_out_t). Then a timing loop, old against new.
 *
 *          The arithmetic helpers are compared alone too, on operands
 *          made to reach their edges.
 *
 *          nv10_xf_test [states] [vertices per state] [bench vertices]
 *                       [helper operand sets]
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

extern void nv10_xf_ref_build(nv10_cel_t *c);
extern void nv10_xf_ref_vertex(const nv10_xf_t *x, const nv10_attr_t *a, nv10_xf_out_t *o);

/* the arithmetic helpers of both (nv10_xf_test_ref.c, nv10_xf_test_new.c) */
#define HELPERS(p)                                                     \
    extern uint32_t p##x_mul(uint32_t a, uint32_t b);                  \
    extern uint32_t p##xf_sum(const uint32_t *v, int n);               \
    extern uint32_t p##x_dp4(const uint32_t *a, const uint32_t *b);    \
    extern uint32_t p##x_dp3(const uint32_t *a, const uint32_t *b);    \
    extern uint32_t p##lt_mul(uint32_t a, uint32_t b, int sat);        \
    extern uint32_t p##lt_add3(const uint32_t *v);                     \
    extern uint32_t p##lts_add(uint32_t a, uint32_t b);                \
    extern uint32_t p##lt_dp(const uint32_t *a, const uint32_t *b);    \
    extern void     p##x_vnorm(uint32_t *d, const uint32_t *a);
HELPERS(ref_)
HELPERS(new_)

/* ------------------------------------------------------------------ */
/* Random numbers and fp32 patterns.                                   */
/* ------------------------------------------------------------------ */
static uint64_t rng_s = 0x9e3779b97f4a7c15ull;

static uint32_t
rnd(void)
{
    rng_s ^= rng_s << 13;
    rng_s ^= rng_s >> 7;
    rng_s ^= rng_s << 17;
    return (uint32_t) (rng_s >> 32);
}

static float
fbits(uint32_t u)
{
    float f;

    memcpy(&f, &u, 4);
    return f;
}

static float
frange(float lo, float hi)
{
    return lo + (hi - lo) * (float) (rnd() & 0xffffff) / 16777216.0f;
}

static const uint32_t specials[] = {
    0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x7f800000, 0xff800000, 0x7fc00000, 0xffc00000,
    0x7f800001, 0xff800001, 0x7fffffff, 0xffffffff, 0x00000001, 0x80000001, 0x007fffff, 0x807fffff,
    0x00800000, 0x80800000, 0x7f7fffff, 0xff7fffff, 0x3f000000, 0x40000000, 0x3f7fffff, 0x3f800001,
    0x0003fc00, 0x3f83fc00, 0x3ffffc00, 0x7f7ffc00, 0x7f83fc00, 0x00fffc00, 0x40400000, 0x3eaaaaab,
};

static uint32_t
rnd_bits(void)
{
    uint32_t s = rnd() & 0x80000000u;

    switch (rnd() % 20) {
        case 0:
        case 1:
            return specials[rnd() % (sizeof(specials) / sizeof(specials[0]))];
        case 2:
            return s | (rnd() & 0x7fffff); /* zero exponent */
        case 3:
            return s | 0x7f800000 | ((rnd() & 3) ? 0 : (rnd() & 0x7fffff)); /* inf, NaN */
        case 4:
            return s | ((0xf0 + rnd() % 15) << 23) | (rnd() & 0x7fffff); /* huge */
        case 5:
            return s | ((1 + rnd() % 16) << 23) | (rnd() & 0x7fffff); /* tiny */
        case 6:
            return s | ((0x7c + rnd() % 8) << 23) | (rnd() & 0x7fffff) | 0x3fc00; /* s2lt carry pattern */
        case 7:
        case 8:
        case 9:
            return rnd(); /* anything */
        case 10:
            return s | ((0x40 + rnd() % 0x80) << 23) | (rnd() & 0x7fffff); /* wide range */
        default:
            return s | ((0x78 + rnd() % 12) << 23) | (rnd() & 0x7fffff); /* ordinary */
    }
}

static float
rnd_f(void)
{
    return fbits(rnd_bits());
}

/* ------------------------------------------------------------------ */
/* The arithmetic helpers alone, on operands made to reach their edges: */
/* exponents near 0 and FFh, sums that cancel, results that under- or */
/* overflow.                                                           */
/* ------------------------------------------------------------------ */
static long helper_cases, helper_failures;

static uint32_t
edge_exp(void)
{
    switch (rnd() % 8) {
        case 0:
            return rnd() % 12; /* zero, denormal, tiny */
        case 1:
            return 0xf4 + rnd() % 12; /* huge, infinite, NaN */
        case 2:
            return 0x3c + rnd() % 8; /* products near the bottom */
        case 3:
            return 0xbc + rnd() % 8; /* products near the top */
        case 4:
            return rnd() & 0xff;
        default:
            return 0x70 + rnd() % 32;
    }
}

static uint32_t
edge_bits(void)
{
    uint32_t f;

    switch (rnd() % 6) {
        case 0:
            f = 0;
            break;
        case 1:
            f = 0x7fffff;
            break;
        case 2:
            f = (rnd() & 0x7fffff) | 0x3fc00; /* s2lt carry */
            break;
        case 3:
            f = rnd() & 0x7fe000; /* exact in lighting floats */
            break;
        default:
            f = rnd() & 0x7fffff;
            break;
    }
    return (rnd() & 0x80000000u) | edge_exp() << 23 | f;
}

/* n operands, often with sums that (nearly) cancel or exponents close together */
static void
edge_vec(uint32_t *v, int n)
{
    for (int i = 0; i < n; i++)
        v[i] = (rnd() % 4) ? edge_bits() : rnd_bits();
    switch (rnd() % 4) {
        case 0: /* v1 = -v0 (+ a few ulps) */
            v[1] = (v[0] ^ 0x80000000u) + (rnd() % 5) - 2;
            break;
        case 1: /* all within a few exponents of v0 */
            for (int i = 1; i < n; i++)
                v[i] = (v[0] & 0xff800000u) + ((rnd() % 7 - 3) << 23) + (rnd() & 0x7fffff) + (rnd() & 0x80000000u);
            break;
        default:
            break;
    }
}

#define HCHECK(name, r, n)                                                                    \
    do {                                                                                      \
        uint32_t r_ = (r), n_ = (n);                                                          \
        helper_cases++;                                                                       \
        if (r_ != n_) {                                                                       \
            if (helper_failures < 10)                                                         \
                fprintf(stderr, "%s(%08x %08x %08x %08x): ref %08x, new %08x\n", name, v[0], \
                        v[1], v[2], v[3], r_, n_);                                            \
            helper_failures++;                                                                \
        }                                                                                     \
    } while (0)

static void
helpers(long n)
{
    uint32_t v[4], w[4], d0[4], d1[4];

    for (long k = 0; k < n; k++) {
        edge_vec(v, 4);
        edge_vec(w, 4);
        HCHECK("x_mul", ref_x_mul(v[0], v[1]), new_x_mul(v[0], v[1]));
        HCHECK("lt_mul", ref_lt_mul(v[0], v[1], 0), new_lt_mul(v[0], v[1], 0));
        HCHECK("lts_mul", ref_lt_mul(v[2], v[3], 1), new_lt_mul(v[2], v[3], 1));
        HCHECK("xf_sum2", ref_xf_sum(v, 2), new_xf_sum(v, 2));
        HCHECK("xf_sum3", ref_xf_sum(v, 3), new_xf_sum(v, 3));
        HCHECK("xf_sum4", ref_xf_sum(v, 4), new_xf_sum(v, 4));
        HCHECK("lt_add3", ref_lt_add3(v), new_lt_add3(v));
        HCHECK("lts_add", ref_lts_add(v[0], v[1]), new_lts_add(v[0], v[1]));
        HCHECK("x_dp4", ref_x_dp4(v, w), new_x_dp4(v, w));
        HCHECK("x_dp3", ref_x_dp3(v, w), new_x_dp3(v, w));
        HCHECK("lt_dp", ref_lt_dp(v, w), new_lt_dp(v, w));
        ref_x_vnorm(d0, v);
        new_x_vnorm(d1, v);
        HCHECK("x_vnorm", memcmp(d0, d1, 16), 0);
    }
    printf("NV10 T&L helpers: %ld results compared, %ld differ\n", helper_cases, helper_failures);
}

/* ------------------------------------------------------------------ */
/* Method states.                                                      */
/* ------------------------------------------------------------------ */
#define R(c, m) ((c)->r[(m) >> 2])

static void
setf(nv10_cel_t *c, uint32_t m, float f)
{
    memcpy(&R(c, m), &f, 4);
}

static const uint32_t texgen_vals[] = { 0, 0x2400, 0x2401, 0x2402, 0x8511, 0x8512, 0x855f };

static uint32_t
rnd_texgen(void)
{
    if (!(rnd() % 16))
        return rnd(); /* not a mode */
    return texgen_vals[rnd() % 7];
}

/* the mode methods, random */
static void
rnd_modes(nv10_cel_t *c)
{
    uint32_t lights = rnd() & 0xffff;

    switch (rnd() % 4) {
        case 0: /* a run of enabled lights, then off */
        {
            int n = rnd() % 9;

            lights = 0;
            for (int i = 0; i < n; i++)
                lights |= (1 + rnd() % 3) << (i * 2);
            break;
        }
        case 1: /* one light */
            lights = (1 + rnd() % 3) << ((rnd() % 8) * 2);
            break;
        default:
            break;
    }
    R(c, 0x3bc) = lights;
    R(c, 0x2a0) = (rnd() % 8) ? (rnd() & 3) : rnd();
    R(c, 0x294) = (rnd() % 8) ? (rnd() & 0x10007) : rnd();
    R(c, 0x298) = (rnd() % 8) ? (rnd() & 0xf) : rnd();
    R(c, 0x318) = rnd() & 1;
    R(c, 0x328) = (rnd() % 3) ? 0 : 1; /* vertex blending */
    R(c, 0x3e8) = (rnd() % 8) ? (rnd() & 7) : rnd();
    R(c, 0x3e0) = rnd() & 1;
    R(c, 0x3e4) = rnd() & 1;
    for (int u = 0; u < 2; u++)
        for (int k = 0; k < 4; k++)
            R(c, 0x3c0 + u * 0x10 + k * 4) = (rnd() % 3) ? 0 : rnd_texgen();
    R(c, 0x314) = (rnd() % 4) ? 1 : 0; /* lighting */
    R(c, 0x3a4) = rnd() & 1;          /* normalize */
    R(c, 0x2a4) = rnd() & 1;          /* fog */
    if (!(rnd() % 8)) {               /* garbage in the mode methods */
        R(c, 0x294) = rnd();
        R(c, 0x298) = rnd();
        R(c, 0x318) = rnd();
        R(c, 0x328) = rnd();
        R(c, 0x3e0) = rnd();
        R(c, 0x3e4) = rnd();
        R(c, 0x314) = rnd();
        R(c, 0x3a4) = rnd();
        R(c, 0x2a4) = rnd();
    }
}

/* every value method random bits */
static void
rnd_state(nv10_cel_t *c)
{
    memset(c, 0, sizeof(*c));
    for (uint32_t m = 0x400; m < 0xc00; m += 4)
        R(c, m) = rnd_bits();
    for (uint32_t m = 0x3a8; m < 0x3b8; m += 4)
        R(c, m) = rnd_bits();
    rnd_modes(c);
}

static void
mat_ident(nv10_cel_t *c, uint32_t m)
{
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++)
            setf(c, m + r * 16 + k * 4, (r == k) ? 1.0f : 0.0f);
}

/* a rotation-ish, scaled and translated matrix */
static void
mat_model(nv10_cel_t *c, uint32_t m, int rows)
{
    for (int r = 0; r < rows; r++)
        for (int k = 0; k < 4; k++) {
            float v = (r == k) ? frange(0.5f, 2.0f) : frange(-0.7f, 0.7f);

            if (k == 3)
                v = (r == 3) ? 1.0f : frange(-200.0f, 200.0f);
            if ((r == 3) && (k < 3))
                v = 0.0f;
            setf(c, m + r * 16 + k * 4, v);
        }
}

/* a perspective (MVP and viewport) projection */
static void
mat_proj(nv10_cel_t *c, uint32_t m)
{
    float sx = frange(300.0f, 800.0f), sy = frange(-600.0f, -200.0f), zn = frange(0.1f, 5.0f), zf = frange(100.0f, 5000.0f);
    float a = zf / (zf - zn), b = -zn * zf / (zf - zn);

    mat_ident(c, m);
    setf(c, m + 0x00, sx);
    setf(c, m + 0x04, frange(-50.0f, 50.0f));
    setf(c, m + 0x08, frange(-400.0f, 400.0f));
    setf(c, m + 0x0c, frange(-1000.0f, 1000.0f));
    setf(c, m + 0x14, sy);
    setf(c, m + 0x18, frange(-300.0f, 300.0f));
    setf(c, m + 0x1c, frange(-1000.0f, 1000.0f));
    setf(c, m + 0x28, a * 16777215.0f);
    setf(c, m + 0x2c, b * 16777215.0f);
    setf(c, m + 0x30, frange(-0.1f, 0.1f));
    setf(c, m + 0x34, frange(-0.1f, 0.1f));
    setf(c, m + 0x38, 1.0f);
    setf(c, m + 0x3c, 0.0f);
}

static void
vec_unit(float *v, int n)
{
    float l = 0.0f;

    for (int i = 0; i < n; i++) {
        v[i] = frange(-1.0f, 1.0f);
        l += v[i] * v[i];
    }
    if (l < 1e-6f) {
        v[0] = 1.0f;
        l    = 1.0f;
    }
    l = 1.0f / sqrtf(l);
    for (int i = 0; i < n; i++)
        v[i] *= l;
}

/* a state like a Direct3D or OpenGL program's */
static void
real_state(nv10_cel_t *c)
{
    int   nl   = 1 + rnd() % 8;
    int   kind = rnd() % 4; /* 0-2 all lights of that kind, 3 mixed */
    float v[3];

    memset(c, 0, sizeof(*c));
    if (rnd() & 1)
        mat_ident(c, 0x400);
    else
        mat_model(c, 0x400, 4);
    mat_model(c, 0x440, 4);
    mat_model(c, 0x480, 3);
    mat_model(c, 0x4c0, 3);
    mat_proj(c, 0x500);
    if (rnd() & 1)
        mat_ident(c, 0x540);
    else
        mat_model(c, 0x540, 4);
    mat_ident(c, 0x580);
    for (uint32_t m = 0x600; m < 0x680; m += 4)
        setf(c, m, frange(-2.0f, 2.0f));
    setf(c, 0x680, frange(0.0f, 2.0f));
    setf(c, 0x684, frange(-0.1f, 0.0f));
    setf(c, 0x688, frange(-0.001f, 0.0f));
    for (uint32_t m = 0x68c; m < 0x69c; m += 4)
        setf(c, m, frange(-1.0f, 1.0f));
    /* shininess fit */
    setf(c, 0x6a0, frange(-1.0f, 0.0f));
    setf(c, 0x6a4, frange(0.0f, 4.0f));
    setf(c, 0x6a8, frange(0.0f, 2.0f));
    setf(c, 0x6ac, frange(-1.0f, 0.0f));
    setf(c, 0x6b0, frange(0.0f, 4.0f));
    setf(c, 0x6b4, frange(0.0f, 2.0f));
    for (uint32_t m = 0x6c4; m < 0x6d0; m += 4)
        setf(c, m, frange(0.0f, 0.3f));
    setf(c, 0x6e8, -2047.5f);
    setf(c, 0x6ec, -2047.5f);
    setf(c, 0x6f0, 0.0f);
    setf(c, 0x6f4, 0.0f);
    for (uint32_t m = 0x6f8; m < 0x718; m += 4)
        setf(c, m, frange(0.0f, 1.0f));
    for (uint32_t m = 0x718; m < 0x728; m += 4)
        setf(c, m, (m == 0x724) ? 1.0f : frange(-10.0f, 10.0f));
    for (uint32_t m = 0x3a8; m < 0x3b8; m += 4)
        setf(c, m, frange(0.0f, 1.0f));

    R(c, 0x3bc) = 0;
    for (int i = 0; i < nl; i++) {
        uint32_t L = 0x800 + i * 0x80;
        int      k = (kind == 3) ? (int) (rnd() % 3) : kind;

        R(c, 0x3bc) |= (uint32_t) (k + 1) << (i * 2);
        for (uint32_t m = 0; m < 0x24; m += 4)
            setf(c, L + m, frange(0.0f, 1.0f));
        setf(c, L + 0x24, frange(-500.0f, 2000.0f)); /* range */
        vec_unit(v, 3);
        for (int j = 0; j < 3; j++) {
            setf(c, L + 0x28 + j * 4, v[j]); /* half vector */
            setf(c, L + 0x34 + j * 4, -v[j]); /* direction */
        }
        setf(c, L + 0x40, frange(-1.0f, 0.0f));
        setf(c, L + 0x44, frange(0.0f, 4.0f));
        setf(c, L + 0x48, frange(0.0f, 2.0f));
        vec_unit(v, 3);
        for (int j = 0; j < 3; j++)
            setf(c, L + 0x4c + j * 4, -3.0f * v[j]);
        setf(c, L + 0x58, -2.0f);
        for (int j = 0; j < 3; j++)
            setf(c, L + 0x5c + j * 4, frange(-300.0f, 300.0f)); /* position */
        setf(c, L + 0x68, 1.0f);
        setf(c, L + 0x6c, frange(0.0f, 0.01f));
        setf(c, L + 0x70, frange(0.0f, 0.0001f));
    }
    R(c, 0x2a0) = rnd() & 3;
    R(c, 0x294) = rnd() & 0x10007;
    R(c, 0x298) = rnd() & 0xf;
    R(c, 0x318) = rnd() & 1;
    R(c, 0x328) = !(rnd() % 4);
    R(c, 0x3e8) = rnd() & 6;
    R(c, 0x3e0) = rnd() & 1;
    R(c, 0x3e4) = !(rnd() % 4);
    for (int u = 0; u < 2; u++)
        for (int k = 0; k < 4; k++)
            R(c, 0x3c0 + u * 0x10 + k * 4) = (rnd() % 4) ? 0 : texgen_vals[rnd() % 7];
    R(c, 0x314) = (rnd() % 8) != 0;
    R(c, 0x3a4) = rnd() & 1;
    R(c, 0x2a4) = rnd() & 1;
}

/* ------------------------------------------------------------------ */
/* Vertices.                                                           */
/* ------------------------------------------------------------------ */
static void
rnd_vertex(nv10_attr_t *a)
{
    float *f = (float *) a;

    for (size_t i = 0; i < sizeof(*a) / sizeof(float); i++)
        f[i] = rnd_f();
}

static void
real_vertex(nv10_attr_t *a)
{
    for (int i = 0; i < 3; i++)
        a->pos[i] = frange(-100.0f, 100.0f);
    a->pos[3] = 1.0f;
    for (int i = 0; i < 4; i++) {
        a->col0[i]   = frange(0.0f, 1.0f);
        a->col1[i]   = frange(0.0f, 1.0f);
        a->tex[0][i] = frange(-2.0f, 2.0f);
        a->tex[1][i] = frange(-2.0f, 2.0f);
    }
    a->tex[0][3] = a->tex[1][3] = 1.0f;
    vec_unit(a->nrm, 3);
    a->fog = frange(0.0f, 100.0f);
    a->wgt = frange(0.0f, 1.0f);
}

/* ------------------------------------------------------------------ */
/* Comparison.                                                         */
/* ------------------------------------------------------------------ */
static nv10_cel_t c_ref, c_new;
static long       cases, failures;

static void
dump_out(const char *name, const nv10_xf_out_t *o)
{
    const uint32_t *w = (const uint32_t *) o;

    fprintf(stderr, "  %s:", name);
    for (size_t i = 0; i < sizeof(*o) / 4; i++)
        fprintf(stderr, " %08x", w[i]);
    fprintf(stderr, "\n");
}

static void
compare(const nv10_attr_t *a, const char *what)
{
    nv10_xf_out_t o_ref, o_new;

    memset(&o_ref, 0x5a, sizeof(o_ref));
    memset(&o_new, 0x5a, sizeof(o_new));
    nv10_xf_ref_vertex(&c_ref.xf, a, &o_ref);
    nv10_xf_vertex(&c_new.xf, a, &o_new);
    cases++;
    if (memcmp(&o_ref, &o_new, sizeof(o_ref))) {
        if (failures < 10) {
            fprintf(stderr, "%s: case %ld differs (lights %08x, misc %08x %08x)\n", what, cases, c_ref.xf.misc_a & 0xffff,
                    c_ref.xf.misc_a, c_ref.xf.misc_b);
            dump_out("ref", &o_ref);
            dump_out("new", &o_new);
        }
        failures++;
    }
}

static void
build_both(void)
{
    /* the methods only: c_new's engine state, its vertex cache with it,
       carries over from state to state as in the emulator */
    memcpy(c_new.r, c_ref.r, sizeof(c_ref.r));
    nv10_xf_ref_build(&c_ref);
    nv10_xf_build(&c_new);
}

/* ------------------------------------------------------------------ */
/* Timing.                                                             */
/* ------------------------------------------------------------------ */
static double
now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e9 + ts.tv_nsec;
}

#define BENCH_VTX 1024

static nv10_attr_t   bench_a[BENCH_VTX];
static nv10_xf_out_t bench_o[BENCH_VTX];

/* an indexed triangle list over a 32 x 32 grid of vertices, as a mesh
   drawn with DrawIndexedPrimitive sends them: each vertex about six times */
#define GRID_W 32
static uint16_t bench_idx[(GRID_W - 1) * (GRID_W - 1) * 6];

static void
bench_grid(void)
{
    int n = 0;

    for (int y = 0; y < GRID_W - 1; y++)
        for (int x = 0; x < GRID_W - 1; x++) {
            int v = y * GRID_W + x;

            bench_idx[n++] = v;
            bench_idx[n++] = v + 1;
            bench_idx[n++] = v + GRID_W;
            bench_idx[n++] = v + 1;
            bench_idx[n++] = v + GRID_W + 1;
            bench_idx[n++] = v + GRID_W;
        }
}

static double
bench_one(void (*fn)(const nv10_xf_t *, const nv10_attr_t *, nv10_xf_out_t *), const nv10_xf_t *x, long n, int indexed)
{
    double best = 1e30;
    long   ni   = sizeof(bench_idx) / sizeof(bench_idx[0]);

    for (int rep = 0; rep < 5; rep++) {
        double t0 = now_ns();

        if (indexed)
            for (long i = 0; i < n; i++)
                fn(x, &bench_a[bench_idx[i % ni]], &bench_o[i & (BENCH_VTX - 1)]);
        else
            for (long i = 0; i < n; i++)
                fn(x, &bench_a[i & (BENCH_VTX - 1)], &bench_o[i & (BENCH_VTX - 1)]);
        t0 = (now_ns() - t0) / n;
        if (t0 < best)
            best = t0;
    }
    return best;
}

/* realistic setups: lights (2 bits each), lighting, fog mode, texgen */
typedef struct {
    const char *name;
    uint32_t    lights, light, fog, fogmode, texgen0, normalize, eye_local, weight, indexed;
} bench_cfg_t;

static const bench_cfg_t bench_cfgs[] = {
    { "unlit, no fog", 0, 0, 0, 0, 0, 0, 0, 0 },
    { "1 infinite light", 0x1, 1, 0, 0, 0, 1, 0, 0 },
    { "1 infinite light, fog", 0x1, 1, 1, 2, 0, 1, 0, 0 },
    { "2 infinite + 1 local, fog", 0x25, 1, 1, 2, 0, 1, 0, 0 },
    { "8 mixed lights, local viewer", 0xe6a5, 1, 1, 1, 0, 1, 1, 0 },
    { "1 light, sphere map", 0x1, 1, 0, 0, 0x2402, 1, 0, 0 },
    { "1 light, blending", 0x1, 1, 1, 2, 0, 1, 0, 1 },
    { "1 infinite light, indexed mesh", 0x1, 1, 1, 2, 0, 1, 0, 0, 1 },
    { "2 inf. + 1 local, indexed mesh", 0x25, 1, 1, 2, 0, 1, 0, 0, 1 },
};

static void
bench(long n)
{
    double sum_ref = 0.0, sum_new = 0.0;

    printf("timing, %ld vertices each (best of 5), ns per vertex\n"
           "(indexed meshes: per vertex sent, each sent about six times):\n", n);
    bench_grid();
    for (size_t k = 0; k < sizeof(bench_cfgs) / sizeof(bench_cfgs[0]); k++) {
        const bench_cfg_t *b = &bench_cfgs[k];
        double             t_ref, t_new;

        rng_s = 0x1234567 + k;
        real_state(&c_ref);
        R(&c_ref, 0x3bc) = b->lights;
        R(&c_ref, 0x314) = b->light;
        R(&c_ref, 0x2a4) = b->fog;
        R(&c_ref, 0x2a0) = b->fogmode;
        R(&c_ref, 0x3a4) = b->normalize;
        R(&c_ref, 0x294) = b->eye_local << 16;
        R(&c_ref, 0x328) = b->weight;
        R(&c_ref, 0x3e0) = 0;
        R(&c_ref, 0x3e4) = 0;
        R(&c_ref, 0x3e8) = 0;
        for (int u = 0; u < 2; u++)
            for (int j = 0; j < 4; j++)
                R(&c_ref, 0x3c0 + u * 0x10 + j * 4) = (u == 0 && j < 2) ? b->texgen0 : 0;
        build_both();
        for (int i = 0; i < BENCH_VTX; i++)
            real_vertex(&bench_a[i]);
        t_ref = bench_one(nv10_xf_ref_vertex, &c_ref.xf, n, b->indexed);
        t_new = bench_one(nv10_xf_vertex, &c_new.xf, n, b->indexed);
        sum_ref += t_ref;
        sum_new += t_new;
        printf("  %-31s old %7.1f  new %7.1f  (%.2fx)\n", b->name, t_ref, t_new, t_ref / t_new);
    }
    printf("  %-31s old %7.1f  new %7.1f  (%.2fx)\n", "all (sum)", sum_ref, sum_new, sum_ref / sum_new);
}

int
main(int argc, char **argv)
{
    long        states = (argc > 1) ? atol(argv[1]) : 20000;
    long        verts  = (argc > 2) ? atol(argv[2]) : 40;
    long        nbench = (argc > 3) ? atol(argv[3]) : 100000;
    long        nhelp  = (argc > 4) ? atol(argv[4]) : 2000000;
    nv10_attr_t a, pool[16];

    helpers(nhelp);

    for (long s = 0; s < states; s++) {
        switch (s % 4) {
            case 0: /* everything random */
                rnd_state(&c_ref);
                break;
            case 1: /* realistic */
                real_state(&c_ref);
                break;
            case 2: /* realistic, with random bits in some values */
                real_state(&c_ref);
                for (int k = 0; k < 16; k++)
                    R(&c_ref, 0x400 + (rnd() % 0x200) * 4) = rnd_bits();
                break;
            default: /* realistic values, random modes */
                real_state(&c_ref);
                rnd_modes(&c_ref);
                break;
        }
        /* a few vertices sent again and again, kept over several states:
           the engine's vertex cache must give each state's own result */
        if (!(s % 8))
            for (int k = 0; k < 16; k++) {
                if (k & 1)
                    rnd_vertex(&pool[k]);
                else
                    real_vertex(&pool[k]);
            }
        build_both();
        if (memcmp(&c_ref.xf, &c_new.xf, offsetof(nv10_xf_t, built))) {
            if (failures < 10)
                fprintf(stderr, "state %ld: the built pipe state differs\n", s);
            failures++;
        }
        for (long v = 0; v < verts; v++) {
            if (rnd() & 1) {
                compare(&pool[rnd() % 16], "repeated vertex");
                continue;
            }
            switch (v % 3) {
                case 0:
                    rnd_vertex(&a);
                    break;
                case 1:
                    real_vertex(&a);
                    break;
                default:
                    real_vertex(&a);
                    for (int k = 0; k < 3; k++)
                        ((float *) &a)[rnd() % (sizeof(a) / sizeof(float))] = rnd_f();
                    break;
            }
            compare(&a, (s % 4) ? "realistic state" : "random state");
        }
    }
    printf("NV10 T&L: %ld states, %ld vertices compared, %ld differ\n", states, cases, failures);
    if (nbench > 0)
        bench(nbench);
    return (failures || helper_failures) ? 1 : 0;
}
