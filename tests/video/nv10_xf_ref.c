/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          FROZEN REFERENCE for tests/video/nv10_xf_test.c: nv10_xf.c as it
 *          was before the speed work (master 7e1d7ca4e), symbols renamed.
 *          Never change it: it is what the fast engine must equal bit for
 *          bit. Original header follows.
 *
 *          NVIDIA GeForce 256 (NV10) -- the Celsius transform and lighting
 *          engine, bit for bit as the chip computes it.
 *
 *          A port of envytools' hardware-tested model (nvhw/xf.c,
 *          nvhw/pgraph_celsius_xfrm.c, include/nvhw/fp.h; the method to
 *          pipe-slot mapping from hwtest/pgraph_class_celsius.cc): the
 *          transform unit's float multiply and multi-input adds (truncating,
 *          flush to zero), its table-driven reciprocal and reciprocal square
 *          root, and the lighting unit's 22-bit "lighting floats" (fp32
 *          rounded to 13 fraction bits). The pipe state (the xfrm vec4
 *          file, the light_v vec3 file, the single-word lighting constants
 *          and the two mode words) is rebuilt from the class's methods when
 *          one of them changes.
 *
 *          Where the model has no answer -- the chip's results are
 *          non-deterministic, or envytools never worked it out -- this
 *          code picks something sensible instead of aborting: texture
 *          coordinates with neither matrix nor divide pass through, and
 *          the spotlight factor (an "XXX" in envytools) is computed from
 *          the driver's constants as the rational function its other terms
 *          use (inferred, see nv10_spot()).
 *
 *          envytools is Copyright (C) 2016-2018 Marcelina Kościelnicka
 *          <mwk@0x04.net>, under the MIT licence:
 *
 *          Permission is hereby granted, free of charge, to any person
 *          obtaining a copy of this software and associated documentation
 *          files (the "Software"), to deal in the Software without
 *          restriction, including without limitation the rights to use,
 *          copy, modify, merge, publish, distribute, sublicense, and/or
 *          sell copies of the Software, and to permit persons to whom the
 *          Software is furnished to do so, subject to the following
 *          conditions: The above copyright notice and this permission
 *          notice shall be included in all copies or substantial portions
 *          of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT
 *          WARRANTY OF ANY KIND, EXPRESS OR IMPLIED.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#define nv10_xf_build  nv10_xf_ref_build
#define nv10_xf_vertex nv10_xf_ref_vertex
#include <math.h>
#include <stdbool.h>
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

/* ------------------------------------------------------------------ */
/* envytools' fp helpers (include/nvhw/fp.h, include/util.h).          */
/* ------------------------------------------------------------------ */
#define FP_RN  0
#define FP_RZ  3
#define FP_RZO 5
#define FP_FTZ 0x08

#define FP32_SIGN(x)  ((x) >> 31 & 1)
#define FP32_EXP(x)   ((x) >> 23 & 0xff)
#define FP32_FRACT(x) ((x) & 0x7fffff)
#define FP32_IONE     0x800000
#define FP32_ONE      0x3f800000
#define FP32_MAXE     0xff
#define FP32_CNAN     0x7fffffff
#define FP32_ISNAN(x) (FP32_EXP(x) == FP32_MAXE && FP32_FRACT(x) != 0)
#define FP32_ISINF(x) (FP32_EXP(x) == FP32_MAXE && FP32_FRACT(x) == 0)
#define FP32_INF(s)   ((uint32_t) (s) << 31 | 0x7f800000u)

static inline uint32_t
extr(uint32_t a, int b, int c)
{
    return (a >> b) & ((c >= 32) ? 0xffffffffu : ((1u << c) - 1));
}

static inline uint32_t
insrt(uint32_t a, int b, int c, uint32_t d)
{
    uint32_t m = ((c >= 32) ? 0xffffffffu : ((1u << c) - 1)) << b;

    return (a & ~m) | ((d << b) & m);
}

static inline uint32_t
shr32(uint32_t x, int shift, int rm)
{
    if (shift == 0)
        return x;
    if (shift > 0) {
        uint32_t rest;
        int      rncase;

        if (shift >= 32) {
            rest   = x;
            x      = 0;
            rncase = (shift > 32) ? 0 : ((rest < 0x80000000u) ? 0 : ((rest == 0x80000000u) ? 1 : 2));
        } else {
            rest = x & ((1u << shift) - 1);
            x >>= shift;
            rncase = (rest < (1u << (shift - 1))) ? 0 : ((rest == (1u << (shift - 1))) ? 1 : 2);
        }
        if ((rm == FP_RN) && ((rncase == 2) || ((rncase == 1) && (x & 1))))
            x++;
        return x;
    }
    if (shift <= -32)
        return 0;
    return x << -shift;
}

static inline uint32_t
norm32(uint32_t x, int *e, int bit)
{
    if (!x)
        return 0;
    while (!(x & (1u << bit))) {
        x <<= 1;
        (*e)--;
    }
    return x;
}

static inline uint32_t
fp32_mkfin(bool s, int e, uint32_t f, int flags)
{
    bool ftz = !!(flags & FP_FTZ);
    int  rm  = flags & 7;

    if (!f)
        e = 1;
    if (f == 2 * FP32_IONE) {
        f >>= 1;
        e++;
    }
    if ((e <= 0) || (f < FP32_IONE)) {
        if (ftz)
            f = 0;
        e = 0;
    } else if (e >= FP32_MAXE) {
        if (rm == FP_RZ) {
            e = FP32_MAXE - 1;
            f = FP32_IONE - 1;
        } else {
            e = FP32_MAXE;
            f = 0;
        }
    } else
        f -= FP32_IONE;
    return (uint32_t) s << 31 | (uint32_t) e << 23 | f;
}

/* ------------------------------------------------------------------ */
/* The transform unit's arithmetic (nvhw/xf.c).                        */
/* ------------------------------------------------------------------ */
static uint32_t
xf_s2lt(uint32_t x)
{
    if (extr(x, 10, 8) != 0xff)
        x += 0x200;
    return x >> 10;
}

static uint32_t
xf_sum(const uint32_t *v, int n, int version)
{
    bool     infn = false, infp = false, sv[4], sr;
    int      ev[4], er = 0;
    uint32_t fv[4];
    int32_t  res = 0;

    for (int i = 0; i < n; i++)
        if (FP32_ISNAN(v[i]))
            return FP32_CNAN;
    for (int i = 0; i < n; i++) {
        if (FP32_ISINF(v[i])) {
            if (FP32_SIGN(v[i]))
                infn = true;
            else
                infp = true;
        }
    }
    if (infn && infp)
        return FP32_CNAN;
    if (infn || infp)
        return FP32_INF(infn);
    for (int i = 0; i < n; i++) {
        sv[i] = FP32_SIGN(v[i]);
        ev[i] = FP32_EXP(v[i]);
        fv[i] = FP32_FRACT(v[i]);
        if (ev[i])
            fv[i] |= FP32_IONE;
        if (ev[i] + 2 > er)
            er = ev[i] + 2;
    }
    for (int i = 0; i < n; i++) {
        if ((version >= 3) && !ev[i])
            continue;
        fv[i] = shr32(fv[i], er - ev[i] - 7, FP_RZ);
        res += sv[i] ? -(int32_t) fv[i] : (int32_t) fv[i];
    }
    if (res == 0) {
        er = 0;
        sr = 0;
    } else {
        sr = res < 0;
        if (sr)
            res = -res;
        res = (int32_t) norm32((uint32_t) res, &er, 30);
        res = (int32_t) shr32((uint32_t) res, 7, FP_RZ);
    }
    return fp32_mkfin(sr, er, (uint32_t) res, FP_FTZ | ((version < 3) ? FP_RZ : FP_RZO));
}

static uint32_t
xf_add(uint32_t a, uint32_t b)
{
    uint32_t v[2] = { a, b };

    return xf_sum(v, 2, 1);
}

static const uint8_t xf_rcp_lut_v1[0x40] = {
    0x7f, 0x7d, 0x7b, 0x79, 0x77, 0x75, 0x74, 0x72, 0x70, 0x6f, 0x6d, 0x6c, 0x6b, 0x69, 0x68, 0x67,
    0x65, 0x64, 0x63, 0x62, 0x60, 0x5f, 0x5e, 0x5d, 0x5c, 0x5b, 0x5a, 0x59, 0x58, 0x57, 0x56, 0x55,
    0x54, 0x54, 0x53, 0x52, 0x51, 0x50, 0x4f, 0x4f, 0x4e, 0x4d, 0x4c, 0x4c, 0x4b, 0x4a, 0x4a, 0x49,
    0x48, 0x48, 0x47, 0x46, 0x46, 0x45, 0x45, 0x44, 0x43, 0x43, 0x42, 0x42, 0x41, 0x41, 0x40, 0x40,
};

static const uint8_t xf_rsq_lut_v1[0x80] = {
    0x7f, 0x7e, 0x7d, 0x7c, 0x7b, 0x7a, 0x79, 0x79, 0x78, 0x77, 0x76, 0x75, 0x75, 0x74, 0x73, 0x72,
    0x72, 0x71, 0x70, 0x70, 0x6f, 0x6e, 0x6e, 0x6d, 0x6c, 0x6c, 0x6b, 0x6b, 0x6a, 0x69, 0x69, 0x68,
    0x68, 0x67, 0x67, 0x66, 0x66, 0x65, 0x65, 0x64, 0x64, 0x63, 0x63, 0x62, 0x62, 0x61, 0x61, 0x60,
    0x60, 0x60, 0x5f, 0x5f, 0x5e, 0x5e, 0x5e, 0x5d, 0x5d, 0x5c, 0x5c, 0x5c, 0x5b, 0x5b, 0x5b, 0x5a,
    0x5a, 0x59, 0x58, 0x58, 0x57, 0x56, 0x56, 0x55, 0x55, 0x54, 0x53, 0x53, 0x52, 0x52, 0x51, 0x51,
    0x50, 0x50, 0x4f, 0x4f, 0x4e, 0x4e, 0x4d, 0x4d, 0x4c, 0x4c, 0x4c, 0x4b, 0x4b, 0x4a, 0x4a, 0x4a,
    0x49, 0x49, 0x48, 0x48, 0x48, 0x47, 0x47, 0x47, 0x46, 0x46, 0x46, 0x45, 0x45, 0x45, 0x44, 0x44,
    0x44, 0x43, 0x43, 0x43, 0x43, 0x42, 0x42, 0x42, 0x41, 0x41, 0x41, 0x41, 0x40, 0x40, 0x40, 0x40
};

static uint32_t
xf_rcp(uint32_t x, bool rcc)
{
    bool     sx = FP32_SIGN(x);
    int      ex = FP32_EXP(x);
    uint32_t fx = FP32_FRACT(x);
    int      er;
    uint32_t fr = 0;

    if (FP32_ISNAN(x))
        return FP32_CNAN;
    if (!ex && !rcc)
        return FP32_INF(sx);
    er = 0xfe - ex;
    if (fx) {
        uint64_t s0, s1, s2;

        fx += 0x800000;
        s0 = xf_rcp_lut_v1[fx >> 17 & 0x3f];
        s1 = ((1u << 31) - s0 * fx) * s0 >> 24;
        s2 = ((1ull << 37) - s1 * fx) * s1 >> 25;
        fr = (uint32_t) (s2 - 0x800000) & 0x7fffff;
        er--;
    }
    if (rcc) {
        if (er < 0x3f)
            er = 0x3f;
        if (er >= 0xbf)
            er = 0xbf;
    } else if (er <= 0) {
        er = 0;
        fr = 0;
    }
    return (uint32_t) sx << 31 | (uint32_t) er << 23 | fr;
}

static uint32_t
xf_rsq(uint32_t x)
{
    int      ex = FP32_EXP(x);
    uint32_t fx = FP32_FRACT(x);
    int      er;
    uint64_t s0, s1, s2;

    if (FP32_ISNAN(x))
        return FP32_CNAN;
    if (!ex)
        return FP32_INF(0);
    if (FP32_ISINF(x))
        return 0;
    if (ex & 1)
        er = 0x7f - (ex - 0x7f) / 2 - 1;
    else {
        er = 0x7f - (ex - 0x80) / 2 - 1;
        fx |= 0x800000;
    }
    s0 = xf_rsq_lut_v1[fx >> 17 & 0x7f];
    if (fx >= 0x800000)
        fx *= 2;
    else
        fx += 0x800000;
    s1 = ((3ull << 37) - s0 * s0 * fx) * s0 >> 32;
    s2 = ((3ull << 49) - s1 * s1 * fx) * s1 >> 39;
    return (uint32_t) er << 23 | ((uint32_t) (s2 - 0x800000) & 0x7fffff);
}

/* ------------------------------------------------------------------ */
/* Transform (pgraph_celsius_xfrm.c: xfrm_*).                          */
/* ------------------------------------------------------------------ */
static uint32_t
x_mul(uint32_t a, uint32_t b)
{
    bool     sign = extr(a, 31, 1) ^ extr(b, 31, 1);
    int      expa = extr(a, 23, 8), expb = extr(b, 23, 8);
    uint32_t fra  = extr(a, 0, 23) | 1u << 23;
    uint32_t frb  = extr(b, 0, 23) | 1u << 23;
    uint64_t frx;
    uint32_t fr;
    int      exp;

    if (((expa == 0xff) && (fra > 0x800000)) || ((expb == 0xff) && (frb > 0x800000)))
        return 0x7fffffff;
    if (!expa || !expb)
        return 0;
    if ((expa == 0xff) || (expb == 0xff))
        return 0x7f800000;
    exp = expa + expb - 0x7f;
    frx = ((uint64_t) fra * frb) >> 23;
    if (frx > 0xffffff) {
        frx >>= 1;
        exp++;
    }
    fr = (uint32_t) frx;
    if (exp <= 0) {
        exp = 0;
        fr  = 0;
    } else if (exp >= 0xff) {
        exp = 0xfe;
        fr  = 0x7fffff;
    }
    return (uint32_t) sign << 31 | (uint32_t) exp << 23 | (fr & 0x7fffff);
}

static void
x_vmul(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
    for (int i = 0; i < 4; i++)
        d[i] = x_mul(a[i], b[i]);
}

static void
x_vmula(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
    uint32_t w = a[3];

    for (int i = 0; i < 3; i++)
        d[i] = x_mul(a[i], b[i]);
    d[3] = w;
}

static void
x_vadda(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
    uint32_t w = a[3];

    for (int i = 0; i < 3; i++)
        d[i] = xf_add(a[i], b[i]);
    d[3] = w;
}

static void
x_vsuba(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
    uint32_t w = a[3];

    for (int i = 0; i < 3; i++)
        d[i] = xf_add(a[i], b[i] ^ 0x80000000u);
    d[3] = w;
}

static void
x_vsmr(uint32_t d[4], uint32_t a)
{
    for (int i = 0; i < 4; i++)
        d[i] = a;
}

static uint32_t
x_dp4(const uint32_t a[4], const uint32_t b[4])
{
    uint32_t t[4];

    x_vmul(t, a, b);
    return xf_sum(t, 4, 1);
}

static uint32_t
x_dp3(const uint32_t a[4], const uint32_t b[4])
{
    uint32_t t[4];

    x_vmul(t, a, b);
    return xf_sum(t, 3, 1);
}

static void
x_mmul(uint32_t d[4], const uint32_t a[4], const uint32_t (*b)[4])
{
    uint32_t r[4];

    for (int i = 0; i < 4; i++)
        r[i] = x_dp4(a, b[i]);
    memcpy(d, r, sizeof(r));
}

static void
x_mmul3(uint32_t d[4], const uint32_t a[4], const uint32_t (*b)[4])
{
    uint32_t r[4];

    for (int i = 0; i < 4; i++)
        r[i] = x_dp3(a, b[i]);
    memcpy(d, r, sizeof(r));
}

static void
x_vnormf(uint32_t d[4], const uint32_t a[4])
{
    x_vsmr(d, xf_rsq(x_dp3(a, a) & 0x7fffffffu));
}

static void
x_vnorm(uint32_t d[4], const uint32_t a[4])
{
    uint32_t r[4];

    x_vnormf(r, a);
    x_vmul(d, a, r);
}

/* ------------------------------------------------------------------ */
/* Lighting (pgraph_celsius_xfrm.c: lt_*).                              */
/* ------------------------------------------------------------------ */
static uint32_t
lt_v(uint32_t v)
{
    return xf_s2lt(v) << 10;
}

static uint32_t
lt_sx(uint32_t v)
{
    if (!extr(v, 23, 8))
        return 0;
    if (extr(v, 23, 8) == 0xff)
        return extr(v, 9, 14) ? 0x7ffffc00 : 0x7f800000;
    return xf_s2lt(v) << 10;
}

static uint32_t
lt_mul_x(uint32_t a, uint32_t b, int sat)
{
    bool     sign = extr(a, 31, 1) ^ extr(b, 31, 1);
    int      expa = extr(a, 23, 8), expb = extr(b, 23, 8);
    uint32_t fra  = extr(a, 10, 13) | 1u << 13;
    uint32_t frb  = extr(b, 10, 13) | 1u << 13;
    uint32_t fr;
    int      exp;

    if (((expa == 0xff) && (fra > 0x2000)) || ((expb == 0xff) && (frb > 0x2000)))
        return 0x7ffffc00;
    if (!expa || !expb)
        return 0;
    if ((expa == 0xff) || (expb == 0xff))
        return sat ? FP32_INF(sign) : 0x7f800000;
    exp = expa + expb - 0x7f;
    if (sat && (exp >= 0xff))
        return FP32_INF(sign);
    fr = (fra * frb) >> 13;
    if (fr > 0x3fff) {
        fr >>= 1;
        exp++;
    }
    if (exp <= 0) {
        exp = 0;
        fr  = 0;
    } else if (exp >= 0xff) {
        exp = 0xfe;
        fr  = 0x1fff;
    }
    return (uint32_t) sign << 31 | (uint32_t) exp << 23 | (fr & 0x1fff) << 10;
}

#define lt_mul(a, b)  lt_mul_x((a), (b), 0)
#define lts_mul(a, b) lt_mul_x((a), (b), 1)

static uint32_t
lt_add3(const uint32_t *v)
{
    bool     pinf = false, ninf = false, sv[3], sr;
    int      ev[3], er = 0;
    uint32_t fv[3];
    int32_t  res = 0;

    for (int i = 0; i < 3; i++)
        if (FP32_ISNAN(v[i]))
            return FP32_CNAN & ~0x3ffu;
    for (int i = 0; i < 3; i++) {
        if (FP32_ISINF(v[i])) {
            if (FP32_SIGN(v[i]))
                ninf = true;
            else
                pinf = true;
        }
    }
    if (pinf && ninf)
        return FP32_CNAN & ~0x3ffu;
    if (pinf || ninf)
        return FP32_INF(0);
    for (int i = 0; i < 3; i++) {
        sv[i] = FP32_SIGN(v[i]);
        ev[i] = FP32_EXP(v[i]);
        fv[i] = FP32_FRACT(v[i]);
        if (ev[i])
            fv[i] |= FP32_IONE;
        fv[i] >>= 10;
        if (ev[i] + 2 > er)
            er = ev[i] + 2;
    }
    for (int i = 0; i < 3; i++) {
        fv[i] = shr32(fv[i], er - ev[i] - 7, FP_RZ);
        res += sv[i] ? -(int32_t) fv[i] : (int32_t) fv[i];
    }
    if (res == 0) {
        er = 0;
        sr = 0;
    } else {
        sr = res < 0;
        if (sr)
            res = -res;
        res = (int32_t) norm32((uint32_t) res, &er, 20);
        res = (int32_t) shr32((uint32_t) res, 7, FP_RZ);
    }
    if (er >= 0xff) {
        er  = 0xfe;
        res = 0x3fff;
    }
    return fp32_mkfin(sr, er, (uint32_t) res << 10, FP_RZ | FP_FTZ);
}

static uint32_t
lt_add(uint32_t a, uint32_t b)
{
    uint32_t v[3] = { a, b, 0 };

    return lt_add3(v);
}

static uint32_t
lts_add(uint32_t a, uint32_t b)
{
    bool     sa, sb, sr;
    int      ea, eb, er;
    uint32_t fa, fb;
    int32_t  res = 0;

    if (FP32_ISNAN(a) || FP32_ISNAN(b))
        return FP32_CNAN & ~0x3ffu;
    sa = FP32_SIGN(a);
    ea = FP32_EXP(a);
    fa = FP32_FRACT(a) >> 10;
    sb = FP32_SIGN(b);
    eb = FP32_EXP(b);
    fb = FP32_FRACT(b) >> 10;
    if (FP32_ISINF(a) || FP32_ISINF(b))
        return (FP32_ISINF(a) && FP32_ISINF(b) && (sa != sb)) ? (FP32_CNAN & ~0x3ffu) : FP32_INF(0);
    fa = ea ? (fa | (FP32_IONE >> 10)) : 0;
    fb = eb ? (fb | (FP32_IONE >> 10)) : 0;
    er = ((ea > eb) ? ea : eb) + 1;
    fa = shr32(fa, er - ea - 1, FP_RZ);
    fb = shr32(fb, er - eb - 1, FP_RZ);
    res += sa ? -(int32_t) fa : (int32_t) fa;
    res += sb ? -(int32_t) fb : (int32_t) fb;
    if (res == 0) {
        er = 0;
        sr = 0;
    } else {
        sr = res < 0;
        if (sr)
            res = -res;
        res = (int32_t) norm32((uint32_t) res, &er, 14);
        res = (int32_t) shr32((uint32_t) res, 1, FP_RZ);
    }
    return fp32_mkfin(sr, er, (uint32_t) res << 10, FP_RZ | FP_FTZ);
}

static uint32_t
lt_rcp(uint32_t x)
{
    bool     sx = FP32_SIGN(x);
    int      ex = FP32_EXP(x);
    uint32_t fx = FP32_FRACT(x);
    int      er;
    uint64_t s0, s1;
    uint32_t fr;

    if (FP32_ISNAN(x))
        return FP32_CNAN & ~0x3ffu;
    if (!ex)
        return FP32_INF(0);
    if (FP32_ISINF(x))
        return 0;
    er = 0xfd - ex;
    fx += 0x800000;
    fx >>= 10;
    s0 = xf_rcp_lut_v1[fx >> 7 & 0x3f];
    s1 = ((1u << 21) - s0 * fx) * s0 >> 14;
    s1 <<= 11;
    s1 -= 0x800000;
    fr = (uint32_t) s1 & 0x7fffff;
    if (er <= 0) {
        er = 0;
        fr = 0;
    }
    return (uint32_t) sx << 31 | (uint32_t) er << 23 | fr;
}

static uint32_t
lt_dp(const uint32_t a[3], const uint32_t b[3])
{
    uint32_t t[3];

    for (int i = 0; i < 3; i++)
        t[i] = lt_mul(a[i], b[i]);
    return lt_add3(t);
}

static void
lt_vmul(uint32_t d[3], const uint32_t a[3], const uint32_t b[3])
{
    for (int i = 0; i < 3; i++)
        d[i] = lt_mul(a[i], b[i]);
}

static void
lt_vadd(uint32_t d[3], const uint32_t a[3], const uint32_t b[3])
{
    for (int i = 0; i < 3; i++)
        d[i] = lt_add(a[i], b[i]);
}

/* f2b: a lighting float to an 8-bit colour */
static uint8_t
x_f2b(uint32_t val)
{
    int      exp;
    uint32_t fr;

    if (extr(val, 31, 1))
        return 0;
    exp = extr(val, 23, 8);
    if (exp >= 0x7f)
        return 0xff;
    if (exp < 0x76)
        return 0;
    fr = extr(val, 10, 13) | 1u << 13;
    fr <<= exp - 0x74;
    fr *= 0xff;
    fr >>= 23;
    fr++;
    fr >>= 1;
    return (fr > 0xff) ? 0xff : (uint8_t) fr;
}

/* ------------------------------------------------------------------ */
/* The pipe state, from the class's methods.                           */
/* ------------------------------------------------------------------ */
#define R(m) (c->r[(m) >> 2])

static void
xv(uint32_t d[4], const nv10_cel_t *c, uint32_t m, int n, uint32_t w)
{
    for (int i = 0; i < 4; i++)
        d[i] = (i < n) ? R(m + i * 4) : w;
}

static void
lv3(uint32_t d[3], const nv10_cel_t *c, uint32_t m)
{
    for (int i = 0; i < 3; i++)
        d[i] = lt_v(R(m + i * 4));
}

static int
texgen_mode(uint32_t v)
{
    switch (v) {
        case 0x2400: return 1; /* EYE_LINEAR */
        case 0x2401: return 2; /* OBJECT_LINEAR */
        case 0x2402: return 3; /* SPHERE_MAP */
        case 0x8511: return 4; /* NORMAL_MAP */
        case 0x8512: return 5; /* REFLECTION_MAP */
        case 0x855f: return 6; /* EMBOSS */
        default:     return 0;
    }
}

void
nv10_xf_build(nv10_cel_t *c)
{
    nv10_xf_t *x = &c->xf;
    uint32_t   lights = R(0x3bc);

    memset(x, 0, sizeof(*x));
    /* the vec4 file: matrices row by row as the methods give them */
    for (int r = 0; r < 4; r++) {
        xv(x->xfrm[0x00 + r], c, 0x400 + r * 16, 4, 0);
        xv(x->xfrm[0x08 + r], c, 0x500 + r * 16, 4, 0);
        xv(x->xfrm[0x0c + r], c, 0x440 + r * 16, 4, 0);
        xv(x->xfrm[0x14 + r], c, 0x600 + r * 16, 4, 0);
        xv(x->xfrm[0x18 + r], c, 0x540 + r * 16, 4, 0);
        xv(x->xfrm[0x1c + r], c, 0x640 + r * 16, 4, 0);
        xv(x->xfrm[0x20 + r], c, 0x580 + r * 16, 4, 0);
    }
    for (int r = 0; r < 3; r++) {
        xv(x->xfrm[0x04 + r], c, 0x480 + r * 16, 4, 0);
        xv(x->xfrm[0x10 + r], c, 0x4c0 + r * 16, 4, 0);
    }
    for (int i = 0; i < 8; i++) {
        uint32_t L = 0x800 + i * 0x80;

        xv(x->xfrm[0x24 + i], c, L + 0x5c, 3, FP32_ONE);
        xv(x->xfrm[0x2c + i], c, L + 0x4c, 4, 0);
    }
    xv(x->xfrm[0x34], c, 0x718, 4, 0);
    x_vsmr(x->xfrm[0x35], 0x40000000); /* 2.0: reflection scale */
    x->xfrm[0x36][2] = FP32_ONE;       /* reflection offset, fog z coefficient */
    x->xfrm[0x37][0] = 0x3f000000;     /* sphere map 0.5, 0.5 */
    x->xfrm[0x37][1] = 0x3f000000;
    xv(x->xfrm[0x38], c, 0x68c, 4, 0);
    xv(x->xfrm[0x39], c, 0x6e8, 4, 0);
    x_vsmr(x->xfrm[0x3a], FP32_ONE);

    /* the vec3 file in lighting floats */
    for (int i = 0; i < 8; i++) {
        uint32_t L = 0x800 + i * 0x80;
        int      mode = (lights >> (i * 2)) & 3;

        lv3(x->lv[i * 5 + 0], c, L + 0x00);
        lv3(x->lv[i * 5 + 1], c, L + 0x0c);
        lv3(x->lv[i * 5 + 2], c, L + 0x18);
        /* one slot for the half vector (infinite) or the attenuation */
        lv3(x->lv[i * 5 + 3], c, (mode == 1) ? (L + 0x28) : (L + 0x68));
        lv3(x->lv[i * 5 + 4], c, L + 0x34);
        x->sb[3 + i]  = lt_sx(R(L + 0x24));
        x->sb[11 + i] = lt_sx(R(L + 0x40));
        x->sc[4 + i]  = lt_sx(R(L + 0x44));
        x->sd[3 + i]  = lt_sx(R(L + 0x48));
    }
    x->lv[0x28][2] = FP32_ONE; /* the infinite viewer's eye vector */
    lv3(x->lv[0x29], c, 0x6c4);
    lv3(x->lv[0x2a], c, 0x3a8);
    lv3(x->lv[0x2b], c, 0x680);
    lv3(x->lv[0x2d], c, 0x6f8);
    lv3(x->lv[0x2e], c, 0x704);
    x->sb[1]  = lt_sx(R(0x6a0));
    x->sc[1]  = lt_sx(R(0x6a4));
    x->sd[2]  = lt_sx(R(0x6a8));
    x->sa[2]  = lt_sx(R(0x6ac));
    x->sc[2]  = lt_sx(R(0x6b0));
    x->sc[3]  = lt_sx(R(0x6b4));
    x->sd[11] = lt_sx(R(0x3b4));
    x->sb[2]  = lt_sx(R(0x710));
    x->sd[1]  = lt_sx(R(0x714));
    /* the range test's distance scale: dr = d * sa[1] + range < 0 drops
       the light (sa[1] is not set by any method; -1 makes range a
       distance -- inferred) */
    x->sa[1] = 0xbf800000;

    /* mode words (NVIDIA's XFMODE1 / XFMODE0 layouts) */
    x->misc_a = (lights & 0xffff) | ((R(0x2a0) & 3) << 16) | (((R(0x294) >> 2) & 1) << 18) | ((R(0x294) & 1) << 19)
        | (((R(0x294) >> 1) & 1) << 20) | ((R(0x298) & 0xf) << 21) | ((R(0x318) & 1) << 25) | ((R(0x328) & 1) << 27)
        | ((R(0x3e8) & 1) << 28);
    for (int u = 0; u < 2; u++) {
        uint32_t t = 1 | ((R(0x3e0 + u * 4) & 1) << 1) | (((R(0x3e8) >> (1 + u)) & 1) << 2);

        for (int k = 0; k < 4; k++)
            t |= (uint32_t) texgen_mode(R(0x3c0 + u * 0x10 + k * 4)) << (3 + k * 3);
        x->misc_b |= t << (14 * u);
    }
    x->misc_b |= ((R(0x294) >> 16) & 1) << 28 | (R(0x314) & 1) << 29 | (R(0x3a4) & 1) << 30 | (R(0x2a4) & 1) << 31;
    x->built = 1;
}

/* ------------------------------------------------------------------ */
/* One vertex.                                                         */
/* ------------------------------------------------------------------ */
static uint32_t
fb(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

static float
bf(uint32_t u)
{
    float f;

    memcpy(&f, &u, 4);
    return f;
}

/* The spotlight factor (envytools: "XXX spotlight"). The driver loads
   three scalars k0..k2 (spot cutoff words 0..2) and a vector k3..k6
   (spot direction): Mesa's NV10 driver gives k3..k5 = -c * spot
   direction and k6 = 1 - c, c = 1 / (1 - cos cutoff), so s = k3..5 . lv
   + k6 = 1 - c (1 - cos) runs from 0 at the cone's edge to 1 on its
   axis; and k0..k2 from the same kind of curve fits as the specular
   power. Taken here as the same rational function, (s + k0) / (s k1 +
   k2), 0 outside the cone -- inferred, not from hardware tests. */
static uint32_t
nv10_spot(const nv10_xf_t *x, int i, const uint32_t lv[3])
{
    uint32_t k[3] = { lt_v(x->xfrm[0x2c + i][0]), lt_v(x->xfrm[0x2c + i][1]), lt_v(x->xfrm[0x2c + i][2]) };
    uint32_t s    = lt_add(lt_dp(k, lv), lt_v(x->xfrm[0x2c + i][3]));
    uint32_t t, b;

    if (s & 0x80000000)
        return 0;
    t = lts_add(s, x->sb[11 + i]);
    b = lts_add(lts_mul(s, x->sc[4 + i]), x->sd[3 + i]);
    if ((t & 0x80000000) || !FP32_EXP(b) || (b & 0x80000000))
        return (t & 0x80000000) ? 0 : FP32_ONE;
    t = lts_mul(t, lt_rcp(b));
    return (bf(t) > 1.0f) ? FP32_ONE : t;
}

void
nv10_xf_vertex(const nv10_xf_t *x, const nv10_attr_t *a, nv10_xf_out_t *o)
{
    uint32_t vab[7][4];
    uint32_t mode_a = x->misc_a, mode_b = x->misc_b;
    bool     light = extr(mode_b, 29, 1);
    bool     weight = extr(mode_a, 27, 1);
    uint32_t vwei[4], viwei[4], rw[4], epos[4], cpos[4], nrm[4], ev[4], ed, epos3[4];
    uint32_t lvv[8][4], ld[8], rp[4] = { 0 }, rm[4], sm[4];
    uint32_t txc[2][4], fogv[3];
    int      lm[8];

    for (int i = 0; i < 4; i++) {
        vab[0][i] = fb(a->pos[i]);
        vab[1][i] = fb(a->col0[i]);
        vab[2][i] = fb(a->col1[i]);
        vab[3][i] = fb(a->tex[0][i]);
        vab[4][i] = fb(a->tex[1][i]);
    }
    vab[2][3] = fb(a->fog);
    vab[5][0] = fb(a->nrm[0]);
    vab[5][1] = fb(a->nrm[1]);
    vab[5][2] = fb(a->nrm[2]);
    vab[5][3] = 0;
    x_vsmr(vab[6], fb(a->wgt));

    for (int i = 0; i < 8; i++)
        lm[i] = light ? extr(mode_a, 2 * i, 2) : 0;

    /* weights */
    if (weight) {
        x_vsmr(vwei, vab[6][0]);
        x_vsuba(viwei, x->xfrm[0x3a], vwei);
    }

    /* position: eye and clip, then 1/w and the viewport translate */
    {
        uint32_t mepos[2][4];

        x_mmul(mepos[0], vab[0], &x->xfrm[0]);
        x_mmul(mepos[1], vab[0], &x->xfrm[0xc]);
        if (weight) {
            uint32_t t0[4], t1[4];

            x_vmula(t0, mepos[0], vwei);
            x_vmula(t1, mepos[1], viwei);
            x_vadda(epos, t0, t1);
            x_mmul(cpos, epos, &x->xfrm[8]);
        } else {
            memcpy(epos, mepos[0], sizeof(epos));
            x_mmul(cpos, vab[0], &x->xfrm[8]);
        }
        x_vsmr(rw, xf_rcp(cpos[3], true));
        x_vmula(o->pos, rw, cpos);
        x_vadda(o->pos, o->pos, x->xfrm[0x39]);
        for (int i = 0; i < 4; i++)
            o->clip[i] = bf(cpos[i]);
    }

    /* normal */
    {
        uint32_t enrm[4];

        if (weight) {
            uint32_t m0[4], m1[4], t0[4], t1[4];

            x_mmul3(m0, vab[5], &x->xfrm[4]);
            x_mmul3(m1, vab[5], &x->xfrm[0x10]);
            x_vmula(t0, m0, vwei);
            x_vmula(t1, m1, viwei);
            x_vadda(enrm, t0, t1);
        } else
            x_mmul3(enrm, vab[5], &x->xfrm[4]);
        if (extr(mode_b, 30, 1))
            x_vnorm(nrm, enrm);
        else
            memcpy(nrm, enrm, sizeof(nrm));
    }

    /* eye vector */
    {
        uint32_t rwe[4], uev[4];

        x_vsmr(rwe, xf_rcp(epos[3], false));
        x_vmul(epos3, epos, rwe);
        x_vsuba(uev, x->xfrm[0x34], epos3);
        ed = uev[3] = x_dp3(uev, uev);
        x_vnorm(ev, uev);
    }

    /* reflection and sphere map */
    {
        uint32_t t[4], dp[4], rs[4];

        x_vmul(t, x->xfrm[0x35], nrm);
        x_vsmr(dp, x_dp3(ev, t));
        x_vmul(t, nrm, dp);
        x_vadda(rp, t, x->xfrm[0x36]);
        x_vsuba(rp, rp, ev);
        x_vsuba(rm, rp, x->xfrm[0x36]);
        x_vnormf(rs, rp);
        x_vmul(t, rp, x->xfrm[0x37]);
        x_vmul(t, t, rs);
        x_vadda(sm, t, x->xfrm[0x37]);
    }

    /* light vectors */
    for (int i = 0; i < 8; i++) {
        if ((lm[i] == 0) || (lm[i] == 1)) {
            memcpy(lvv[i], x->xfrm[0x24 + i], sizeof(lvv[i]));
            ld[i] = 0;
        } else {
            uint32_t ulv[4];

            x_vsuba(ulv, x->xfrm[0x24 + i], epos3);
            ld[i] = ulv[3] = x_dp3(ulv, ulv);
            x_vnorm(lvv[i], ulv);
        }
    }

    /* texture coordinates: texgen, matrix, divide */
    for (int u = 0; u < 2; u++) {
        uint32_t tconf  = extr(mode_b, u * 14, 14);
        bool     div_en = extr(tconf, 2, 1);
        bool     mat_en = extr(tconf, 1, 1);
        uint32_t ptxc[4], mtxc[4];

        memcpy(ptxc, vab[3 + u], sizeof(ptxc));
        for (int j = 0; j < 4; j++) {
            switch (extr(tconf, j * 3 + 3, 3)) {
                case 1:
                    ptxc[j] = x_dp4(epos, x->xfrm[0x14 + u * 8 + j]);
                    break;
                case 2:
                    ptxc[j] = x_dp4(vab[0], x->xfrm[0x14 + u * 8 + j]);
                    break;
                case 3:
                    if (j < 2)
                        ptxc[j] = sm[j];
                    break;
                case 4:
                    ptxc[j] = nrm[j];
                    break;
                case 5:
                    ptxc[j] = rm[j];
                    break;
                default:
                    break;
            }
        }
        if (mat_en) {
            uint32_t ftxc[4];

            x_mmul(mtxc, ptxc, &x->xfrm[0x18 + u * 8]);
            /* the NV10's q: the matrix's last row against s already
               transformed (envytools: "chipset == 0x10") */
            memcpy(ftxc, ptxc, sizeof(ftxc));
            ftxc[0] = mtxc[0];
            mtxc[3] = x_dp4(ftxc, x->xfrm[0x1b + u * 8]);
        } else
            memcpy(mtxc, ptxc, sizeof(mtxc));
        if (div_en)
            x_vmul(txc[u], mtxc, rw);
        else
            memcpy(txc[u], mtxc, sizeof(txc[u]));
        /* as s/q, t/q for the TNT's rasterizer, which is perspective
           correct by 1/w itself */
        {
            float q = bf(txc[u][3]);

            for (int j = 0; j < 4; j++)
                o->texraw[u][j] = bf(mtxc[j]);
            o->tex[u][0] = bf(txc[u][0]);
            o->tex[u][1] = bf(txc[u][1]);
            o->tex[u][2] = bf(txc[u][2]);
            if (div_en && (q != 0.0f)) {
                o->tex[u][0] /= q;
                o->tex[u][1] /= q;
                o->tex[u][2] /= q;
            }
        }
    }

    /* fog inputs: (constant, distance, distance squared) */
    switch (extr(mode_a, 16, 2)) {
        case 0:
            fogv[0] = x->xfrm[0x36][2];
            fogv[1] = vab[2][3];
            fogv[2] = x_mul(fogv[1], fogv[1]);
            break;
        case 1:
            fogv[0] = FP32_ONE;
            fogv[1] = ev[3];
            fogv[2] = ed;
            break;
        default:
            fogv[0] = x->xfrm[0x36][2];
            fogv[1] = x_dp4(epos3, x->xfrm[0x38]);
            fogv[2] = x_mul(fogv[1], fogv[1]);
            if (extr(mode_a, 16, 2) == 3) {
                fogv[0] &= 0x7fffffff;
                fogv[1] &= 0x7fffffff;
                fogv[2] &= 0x7fffffff;
            }
            break;
    }

    /* lighting */
    {
        bool     att_mode = extr(mode_a, 18, 1), spec_in = extr(mode_a, 19, 1), spec_out = extr(mode_a, 20, 1);
        bool     lm_e = extr(mode_a, 21, 1), lm_a = extr(mode_a, 22, 1), lm_d = extr(mode_a, 23, 1);
        bool     lm_s = extr(mode_a, 24, 1), eye_local = extr(mode_b, 28, 1);
        uint32_t in_col0[3], in_col1[3], in_nrm[3], in_ev[3], in_fog[3], col0[3], col1[3], alpha;

        for (int i = 0; i < 3; i++) {
            in_col0[i] = lt_v(vab[1][i]);
            in_col1[i] = lt_v(vab[2][i]);
            in_nrm[i]  = lt_v(nrm[i]);
            in_ev[i]   = lt_v(ev[i]);
            in_fog[i]  = lt_v(fogv[i]);
        }
        o->fog  = bf(lt_dp(x->lv[0x2b], in_fog));
        o->fogd = bf(fogv[1]);

        if (!light) {
            memcpy(col0, in_col0, sizeof(col0));
            if (spec_out && spec_in)
                memcpy(col1, in_col1, sizeof(col1));
            else
                memcpy(col1, x->lv[0x2c], sizeof(col1));
            alpha = vab[1][3];
        } else {
            uint32_t evv[3];
            bool     was_off = false;

            if (lm_a) {
                lt_vmul(col0, in_col0, x->lv[0x29]);
                lt_vadd(col0, col0, x->lv[0x2a]);
            } else {
                memcpy(col0, x->lv[0x29], sizeof(col0));
                if (lm_e)
                    lt_vadd(col0, col0, in_col0);
            }
            memcpy(col1, x->lv[0x2c], sizeof(col1));
            if (eye_local)
                memcpy(evv, in_ev, sizeof(evv));
            else
                memcpy(evv, x->lv[0x28], sizeof(evv));

            for (int i = 0; i < 8; i++) {
                int      mode = extr(mode_a, i * 2, 2);
                uint32_t lvl[3], ca, cd, cs, tmp[3], sca[3], scd[3], scs[3];
                bool     zero = false;

                if (!mode) {
                    was_off = true;
                    continue;
                }
                if (was_off)
                    break; /* lights after a disabled one: the chip's result is undefined */
                if (mode == 1) {
                    memcpy(lvl, x->lv[i * 5 + 4], sizeof(lvl));
                    ca = FP32_ONE;
                } else {
                    uint32_t ldv[3] = { FP32_ONE, lt_v(lvv[i][3]), lt_v(ld[i]) };
                    uint32_t att, dr;

                    for (int k = 0; k < 3; k++)
                        lvl[k] = lt_v(lvv[i][k]);
                    att = lt_dp(ldv, x->lv[i * 5 + 3]);
                    ca  = att_mode ? att : lt_rcp(att);
                    dr  = lts_add(lts_mul(ldv[1], x->sa[1]), x->sb[3 + i]);
                    if (dr & 0x80000000)
                        zero = true;
                    if (mode == 3)
                        ca = lt_mul(ca, nv10_spot(x, i, lvl));
                    if (zero)
                        ca = 0;
                }

                cd = lt_dp(in_nrm, lvl);
                if (extr(cd, 31, 1))
                    zero = true;
                if (zero)
                    cd = 0;
                cd = lt_mul(ca, cd);

                if (!eye_local && (mode == 1)) {
                    uint32_t s  = lt_dp(in_nrm, x->lv[i * 5 + 3]);
                    uint32_t t  = lts_add(s, x->sb[1]);
                    uint32_t b  = lts_add(lts_mul(s, x->sc[1]), x->sd[2]);

                    if (extr(t, 31, 1))
                        zero = true;
                    cs = lts_mul(t, lt_rcp(b));
                } else {
                    uint32_t hi[3], hd, s, ss, t, bl, br, b;

                    lt_vadd(hi, evv, lvl);
                    hd = lt_dp(hi, hi);
                    s  = lt_dp(in_nrm, hi);
                    if (extr(s, 31, 1))
                        zero = true;
                    ss = lts_mul(s, s);
                    t  = lts_add(ss, lts_mul(hd, x->sa[2]));
                    if (extr(t, 31, 1))
                        zero = true;
                    bl = lts_add(lts_mul(ss, x->sc[2]), 0);
                    br = lts_mul(hd, x->sc[3]);
                    b  = lts_add(bl, br);
                    cs = lts_mul(t, lt_rcp(b));
                }
                if (zero)
                    cs = 0;
                cs = lt_mul(ca, cs);

                for (int k = 0; k < 3; k++) {
                    sca[k] = ca;
                    scd[k] = cd;
                    scs[k] = cs;
                }
                lt_vmul(tmp, sca, x->lv[i * 5 + 0]);
                if (lm_a)
                    lt_vmul(tmp, tmp, in_col0);
                lt_vadd(col0, col0, tmp);
                lt_vmul(tmp, scd, x->lv[i * 5 + 1]);
                if (lm_d)
                    lt_vmul(tmp, tmp, in_col0);
                lt_vadd(col0, col0, tmp);
                lt_vmul(tmp, scs, x->lv[i * 5 + 2]);
                if (lm_s)
                    lt_vmul(tmp, tmp, (spec_in && spec_out) ? in_col1 : in_col0);
                if (spec_out)
                    lt_vadd(col1, col1, tmp);
                else
                    lt_vadd(col0, col0, tmp);
            }
            alpha = lm_d ? vab[1][3] : x->sd[11];
        }
        for (int i = 0; i < 3; i++) {
            o->col0[i] = x_f2b(col0[i]);
            o->col1[i] = x_f2b(col1[i]);
        }
        o->col0[3] = x_f2b(alpha);
    }
}
