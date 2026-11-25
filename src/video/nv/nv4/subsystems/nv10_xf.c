/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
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
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#if defined(__SSE2__) && !defined(NV10_XF_SCALAR)
#    include <emmintrin.h>
#    define NV10_XF_SSE2 1
#endif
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

#define XF_ALWAYS_INLINE static inline __attribute__((always_inline))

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
xf_sum_slow(const uint32_t *v, int n, int version)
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

/* The same sum for version 1 (the NV10's), with the inputs neither NaN
   nor infinite taken without the general code: the operands' implicit
   bits, the shifts to the largest exponent + 2 (truncating), the signed
   sum normalized to bit 30 and cut to 24 bits, then fp32_mkfin()'s FTZ
   and RZ cases worked out for a 24-bit significand. */
/* xf_sum()'s end: res the signed sum of the shifted significands, emax
   the largest exponent */
XF_ALWAYS_INLINE uint32_t
xf_sum_tail(int32_t res, int emax)
{
    uint32_t u;
    int      sh, er;

    if (res == 0)
        return 0;
    u  = (res < 0) ? (uint32_t) -res : (uint32_t) res;
    sh = __builtin_clz(u) - 1;
    er = emax + 2 - sh;
    u  = (u << sh) >> 7;
    if (er <= 0)
        return (uint32_t) (res < 0) << 31;
    if (er >= FP32_MAXE)
        return (uint32_t) (res < 0) << 31 | 0x7f7fffffu;
    return (uint32_t) (res < 0) << 31 | (uint32_t) er << 23 | (u - FP32_IONE);
}

XF_ALWAYS_INLINE uint32_t
xf_sum(const uint32_t *v, int n)
{
    uint32_t amax = 0;
    int32_t  res = 0;
    int      emax, sh;

    for (int i = 0; i < n; i++) {
        uint32_t a = v[i] & 0x7fffffffu;

        if (a > amax)
            amax = a;
    }
    if (amax >= 0x7f800000u)
        return xf_sum_slow(v, n, 1);
    emax = (int) (amax >> 23);
    for (int i = 0; i < n; i++) {
        int      e = (int) FP32_EXP(v[i]);
        uint32_t f = FP32_FRACT(v[i]) | (e ? FP32_IONE : 0);
        uint32_t m = 0u - (v[i] >> 31);

        /* shr32(f, emax + 2 - e - 7, FP_RZ) -- from -5 (a left shift) up,
           truncating -- as (f << 5) >> (emax - e), exact for f < 2^24,
           and 0 once that is 31 or more; then the sign, without branches */
        sh = emax - e;
        f  = (f << 5) >> ((sh < 31) ? sh : 31);
        res += (int32_t) ((f ^ m) - m);
    }
    return xf_sum_tail(res, emax);
}

XF_ALWAYS_INLINE uint32_t
xf_add(uint32_t a, uint32_t b)
{
    uint32_t v[2] = { a, b };

    return xf_sum(v, 2);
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
x_mul_slow(uint32_t a, uint32_t b)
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

/* x_mul_slow() with both exponents 1-FEh (neither zero nor infinite
   nor NaN) worked out without the special cases */
XF_ALWAYS_INLINE uint32_t
x_mul(uint32_t a, uint32_t b)
{
    uint32_t ea = FP32_EXP(a), eb = FP32_EXP(b), sign = (a ^ b) & 0x80000000u;
    uint64_t frx;
    uint32_t hi;
    int      exp;

    if (((ea - 1) >= 0xfe) || ((eb - 1) >= 0xfe))
        return x_mul_slow(a, b);
    frx = ((uint64_t) (FP32_FRACT(a) | FP32_IONE) * (FP32_FRACT(b) | FP32_IONE)) >> 23;
    hi  = (uint32_t) (frx >> 24);
    exp = (int) (ea + eb) - 0x7f + (int) hi;
    if (exp <= 0)
        return sign;
    if (exp >= 0xff)
        return sign | 0x7f7fffffu;
    return sign | (uint32_t) exp << 23 | ((uint32_t) (frx >> hi) & 0x7fffff);
}

static void
x_vmul_s(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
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
x_vadda_s(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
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

    x_vmul_s(t, a, b);
    return xf_sum(t, 4);
}

static uint32_t
x_dp3(const uint32_t a[4], const uint32_t b[4])
{
    uint32_t t[4];

    x_vmul_s(t, a, b);
    return xf_sum(t, 3);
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

/* ------------------------------------------------------------------ */
/* The same operations four lanes at a time (SSE2), for operands with  */
/* no exponent FFh: x_mul() and xf_sum() are integer work on the bit   */
/* patterns, done here with the same steps, so the results are the    */
/* scalar functions' bit for bit. Any infinity or NaN in the operands  */
/* takes the scalar code instead.                                      */
/* ------------------------------------------------------------------ */
#ifdef NV10_XF_SSE2
/* any lane of v with exponent FFh */
XF_ALWAYS_INLINE int
xv_special(__m128i v)
{
    const __m128i e = _mm_set1_epi32(0x7f800000);

    return _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(v, e), e));
}

/* the low 32 bits of each 64-bit lane's x * y >> sh, x and y the low
   halves of the 32-bit lanes (lanes 0 and 2, then 1 and 3) */
#define XV_MULSHR(x, y, sh)                                                                                              \
    _mm_or_si128(_mm_srli_epi64(_mm_mul_epu32((x), (y)), (sh)),                                                          \
                 _mm_slli_epi64(_mm_srli_epi64(_mm_mul_epu32(_mm_srli_epi64((x), 32), _mm_srli_epi64((y), 32)), (sh)), 32))

XF_ALWAYS_INLINE __m128i
xv_blend(__m128i m, __m128i a, __m128i b)
{
    return _mm_or_si128(_mm_and_si128(m, a), _mm_andnot_si128(m, b));
}

/* x_mul() on four lanes */
XF_ALWAYS_INLINE __m128i
xv_mul(__m128i a, __m128i b)
{
    const __m128i ff = _mm_set1_epi32(0xff), fm = _mm_set1_epi32(0x7fffff), one = _mm_set1_epi32(FP32_IONE);
    const __m128i z  = _mm_setzero_si128();
    __m128i       ea = _mm_and_si128(_mm_srli_epi32(a, 23), ff), eb = _mm_and_si128(_mm_srli_epi32(b, 23), ff);
    __m128i       sign = _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi32(0x80000000));
    __m128i       fa = _mm_or_si128(_mm_and_si128(a, fm), one), fb = _mm_or_si128(_mm_and_si128(b, fm), one);
    __m128i       frx = XV_MULSHR(fa, fb, 23); /* 24 x 24 bits >> 23: below 2^25 */
    __m128i       hi  = _mm_srli_epi32(frx, 24);
    __m128i       fr  = xv_blend(_mm_sub_epi32(z, hi), _mm_srli_epi32(frx, 1), frx);
    __m128i       exp = _mm_add_epi32(_mm_sub_epi32(_mm_add_epi32(ea, eb), _mm_set1_epi32(0x7f)), hi);
    __m128i       r   = _mm_or_si128(_mm_or_si128(sign, _mm_slli_epi32(exp, 23)), _mm_and_si128(fr, fm));

    r = xv_blend(_mm_cmplt_epi32(exp, _mm_set1_epi32(1)), sign, r);
    r = xv_blend(_mm_cmpgt_epi32(exp, _mm_set1_epi32(0xfe)), _mm_or_si128(sign, _mm_set1_epi32(0x7f7fffff)), r);
    /* a zero exponent on either side: +0 */
    return _mm_andnot_si128(_mm_or_si128(_mm_cmpeq_epi32(ea, z), _mm_cmpeq_epi32(eb, z)), r);
}

/* xf_sum() of p[0..n-1], lane by lane: the signed sums of the shifted
   significands and the largest exponents; xf_sum_tail() finishes them */
XF_ALWAYS_INLINE void
xv_sum(uint32_t d[4], const __m128i *p, int n)
{
    const __m128i ff = _mm_set1_epi32(0xff), fm = _mm_set1_epi32(0x7fffff), one = _mm_set1_epi32(FP32_IONE);
    const __m128i abs = _mm_set1_epi32(0x7fffffff), z = _mm_setzero_si128(), c31 = _mm_set1_epi32(31);
    __m128i       amax = _mm_and_si128(p[0], abs), emax, res = z;
    union {
        __m128i  v;
        uint32_t u[4];
    } r, e;

    for (int k = 1; k < n; k++) {
        __m128i a = _mm_and_si128(p[k], abs);

        amax = xv_blend(_mm_cmpgt_epi32(a, amax), a, amax);
    }
    emax = _mm_srli_epi32(amax, 23);
    for (int k = 0; k < n; k++) {
        __m128i ek = _mm_and_si128(_mm_srli_epi32(p[k], 23), ff);
        __m128i f  = _mm_or_si128(_mm_and_si128(p[k], fm), _mm_andnot_si128(_mm_cmpeq_epi32(ek, z), one));
        __m128i sh = _mm_sub_epi32(emax, ek);
        __m128i m, sg;

        /* (f << 5) >> min(emax - e, 31) as xf_sum(): a multiply by
           2^(31 - shift), made as a float and converted (2^31 comes out
           as 80000000h, the unsigned 2^31), then >> 31 */
        sh = xv_blend(_mm_cmpgt_epi32(sh, c31), c31, sh);
        m  = _mm_cvttps_epi32(_mm_castsi128_ps(_mm_slli_epi32(_mm_sub_epi32(_mm_set1_epi32(127 + 31), sh), 23)));
        f  = XV_MULSHR(_mm_slli_epi32(f, 5), m, 31);
        sg = _mm_srai_epi32(p[k], 31);
        res = _mm_add_epi32(res, _mm_sub_epi32(_mm_xor_si128(f, sg), sg));
    }
    r.v = res;
    e.v = emax;
    for (int i = 0; i < 4; i++)
        d[i] = xf_sum_tail((int32_t) r.u[i], (int) e.u[i]);
}
#endif

/* x_vmul(): four products */
XF_ALWAYS_INLINE void
x_vmul(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
#ifdef NV10_XF_SSE2
    __m128i va = _mm_loadu_si128((const __m128i *) a), vb = _mm_loadu_si128((const __m128i *) b);

    if (!(xv_special(va) | xv_special(vb))) {
        _mm_storeu_si128((__m128i *) d, xv_mul(va, vb));
        return;
    }
#endif
    x_vmul_s(d, a, b);
}

/* x_vadda(): three sums, w from a */
XF_ALWAYS_INLINE void
x_vadda(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
#ifdef NV10_XF_SSE2
    __m128i p[2] = { _mm_loadu_si128((const __m128i *) a), _mm_loadu_si128((const __m128i *) b) };

    if (!(xv_special(p[0]) | xv_special(p[1]))) {
        uint32_t w = a[3];

        xv_sum(d, p, 2);
        d[3] = w;
        return;
    }
#endif
    x_vadda_s(d, a, b);
}

/* x_mmul() (n 4) and x_mmul3() (n 3) by the matrix at vec4 slot
   4 * blk, from its columns (nv10_xf_build()) */
XF_ALWAYS_INLINE void
x_mmul_x(const nv10_xf_t *x, uint32_t d[4], const uint32_t a[4], int blk, int n)
{
#ifdef NV10_XF_SSE2
    __m128i va = _mm_loadu_si128((const __m128i *) a);

    if (!x->xt_special[blk] && !xv_special(va)) {
        __m128i p[4];

        for (int k = 0; k < n; k++)
            p[k] = xv_mul(_mm_set1_epi32((int) a[k]), _mm_loadu_si128((const __m128i *) x->xt[blk][k]));
        xv_sum(d, p, n);
        return;
    }
#endif
    if (n == 4)
        x_mmul(d, a, &x->xfrm[blk * 4]);
    else
        x_mmul3(d, a, &x->xfrm[blk * 4]);
}

XF_ALWAYS_INLINE void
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
lt_mul_slow(uint32_t a, uint32_t b, int sat)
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

/* lt_mul_slow() for two finite non-zero exponents */
XF_ALWAYS_INLINE uint32_t
lt_mul_x(uint32_t a, uint32_t b, int sat)
{
    uint32_t ea = FP32_EXP(a), eb = FP32_EXP(b), sign = (a ^ b) & 0x80000000u;
    uint32_t fr, hi;
    int      exp;

    if (((ea - 1) >= 0xfe) || ((eb - 1) >= 0xfe))
        return lt_mul_slow(a, b, sat);
    exp = (int) (ea + eb) - 0x7f;
    if (sat && (exp >= 0xff))
        return sign | 0x7f800000u;
    fr = ((extr(a, 10, 13) | 1u << 13) * (extr(b, 10, 13) | 1u << 13)) >> 13;
    hi = fr >> 14;
    exp += (int) hi;
    if (exp <= 0)
        return sign;
    if (exp >= 0xff)
        return sign | 0xfeu << 23 | 0x1fffu << 10;
    return sign | (uint32_t) exp << 23 | ((fr >> hi) & 0x1fff) << 10;
}

#define lt_mul(a, b)  lt_mul_x((a), (b), 0)
#define lts_mul(a, b) lt_mul_x((a), (b), 1)

static uint32_t
lt_add3_slow(const uint32_t *v)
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

/* lt_add3_slow() with no NaN or infinity among the inputs: 14-bit
   significands shifted to the largest exponent + 2, the sum normalized
   to bit 20 and cut to 14 bits, then fp32_mkfin()'s RZ/FTZ cases */
XF_ALWAYS_INLINE uint32_t
lt_add3(const uint32_t *v)
{
    uint32_t amax = 0, u;
    int32_t  res = 0;
    int      emax, er, sh;

    for (int i = 0; i < 3; i++) {
        uint32_t a = v[i] & 0x7fffffffu;

        if (a > amax)
            amax = a;
    }
    if (amax >= 0x7f800000u)
        return lt_add3_slow(v);
    emax = (int) (amax >> 23);
    for (int i = 0; i < 3; i++) {
        int      e = (int) FP32_EXP(v[i]);
        uint32_t f = (FP32_FRACT(v[i]) | (e ? FP32_IONE : 0)) >> 10;
        uint32_t m = 0u - (v[i] >> 31);

        /* shr32(f, emax + 2 - e - 7, FP_RZ) -- from -5 (a left shift) up,
           truncating -- as (f << 5) >> (emax - e), exact for f < 2^24,
           and 0 once that is 31 or more; then the sign, without branches */
        sh = emax - e;
        f  = (f << 5) >> ((sh < 31) ? sh : 31);
        res += (int32_t) ((f ^ m) - m);
    }
    if (res == 0)
        return 0;
    u  = (res < 0) ? (uint32_t) -res : (uint32_t) res;
    sh = __builtin_clz(u) - 11; /* to bit 20 */
    er = emax + 2 - sh;
    u  = (u << sh) >> 7;
    if (er >= 0xff) {
        er = 0xfe;
        u  = 0x3fff;
    }
    if (er <= 0)
        return (uint32_t) (res < 0) << 31;
    return (uint32_t) (res < 0) << 31 | (uint32_t) er << 23 | ((u << 10) - FP32_IONE);
}

static uint32_t
lt_add(uint32_t a, uint32_t b)
{
    uint32_t v[3] = { a, b, 0 };

    return lt_add3(v);
}

static uint32_t
lts_add_slow(uint32_t a, uint32_t b)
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

/* lts_add_slow() with neither input NaN nor infinite */
XF_ALWAYS_INLINE uint32_t
lts_add(uint32_t a, uint32_t b)
{
    int      ea = (int) FP32_EXP(a), eb = (int) FP32_EXP(b), emax, er, sh;
    uint32_t fa, fb, ma, mb, u;
    int32_t  res;

    if (((a & 0x7fffffffu) >= 0x7f800000u) || ((b & 0x7fffffffu) >= 0x7f800000u))
        return lts_add_slow(a, b);
    emax = (ea > eb) ? ea : eb;
    fa   = ea ? ((FP32_FRACT(a) >> 10) | 0x2000) : 0;
    fb   = eb ? ((FP32_FRACT(b) >> 10) | 0x2000) : 0;
    sh   = emax - ea;
    fa   = fa >> ((sh < 31) ? sh : 31); /* fa < 2^14: 0 from 14 on */
    sh   = emax - eb;
    fb   = fb >> ((sh < 31) ? sh : 31);
    ma   = 0u - (a >> 31);
    mb   = 0u - (b >> 31);
    res  = (int32_t) (((fa ^ ma) - ma) + ((fb ^ mb) - mb));
    if (res == 0)
        return 0;
    u  = (res < 0) ? (uint32_t) -res : (uint32_t) res;
    sh = __builtin_clz(u) - 17; /* to bit 14 */
    er = emax + 1 - sh;
    u  = (u << sh) >> 1;
    if (er <= 0)
        return (uint32_t) (res < 0) << 31;
    if (er >= FP32_MAXE)
        return (uint32_t) (res < 0) << 31 | 0x7f7fffffu;
    return (uint32_t) (res < 0) << 31 | (uint32_t) er << 23 | ((u << 10) - FP32_IONE);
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
lt_dp_s(const uint32_t a[3], const uint32_t b[3])
{
    uint32_t t[3];

    for (int i = 0; i < 3; i++)
        t[i] = lt_mul(a[i], b[i]);
    return lt_add3(t);
}

static void
lt_vmul_s(uint32_t d[3], const uint32_t a[3], const uint32_t b[3])
{
    for (int i = 0; i < 3; i++)
        d[i] = lt_mul(a[i], b[i]);
}

static void
lt_vadd_s(uint32_t d[3], const uint32_t a[3], const uint32_t b[3])
{
    for (int i = 0; i < 3; i++)
        d[i] = lt_add(a[i], b[i]);
}

/* The lighting unit's three-lane operations four lanes at a time
   (SSE2), lanes 0-2 meaningful: lt_mul() and lt_add() worked out with the
   same integer steps; an infinity or NaN in lanes 0-2 takes the scalar
   code. Every array passed has four words; lane 3 is computed and thrown
   away (stored, but never read as a result). */
#ifdef NV10_XF_SSE2
XF_ALWAYS_INLINE int
xv_special3(__m128i v)
{
    return xv_special(v) & 0xfff;
}

/* lt_mul() (sat 0) on four lanes, no exponent FFh */
XF_ALWAYS_INLINE __m128i
xv_ltmul(__m128i a, __m128i b)
{
    const __m128i ff = _mm_set1_epi32(0xff), m13 = _mm_set1_epi32(0x1fff), one = _mm_set1_epi32(0x2000);
    const __m128i z  = _mm_setzero_si128();
    __m128i       ea = _mm_and_si128(_mm_srli_epi32(a, 23), ff), eb = _mm_and_si128(_mm_srli_epi32(b, 23), ff);
    __m128i       sign = _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi32(0x80000000));
    __m128i       fa = _mm_or_si128(_mm_and_si128(_mm_srli_epi32(a, 10), m13), one);
    __m128i       fb = _mm_or_si128(_mm_and_si128(_mm_srli_epi32(b, 10), m13), one);
    __m128i       fr = _mm_srli_epi32(_mm_madd_epi16(fa, fb), 13); /* 14 x 14 bits, the high halves 0 */
    __m128i       hi = _mm_srli_epi32(fr, 14);
    __m128i       exp = _mm_add_epi32(_mm_sub_epi32(_mm_add_epi32(ea, eb), _mm_set1_epi32(0x7f)), hi);
    __m128i       r;

    fr = xv_blend(_mm_sub_epi32(z, hi), _mm_srli_epi32(fr, 1), fr);
    r  = _mm_or_si128(_mm_or_si128(sign, _mm_slli_epi32(exp, 23)), _mm_slli_epi32(_mm_and_si128(fr, m13), 10));
    r  = xv_blend(_mm_cmplt_epi32(exp, _mm_set1_epi32(1)), sign, r);
    r  = xv_blend(_mm_cmpgt_epi32(exp, _mm_set1_epi32(0xfe)), _mm_or_si128(sign, _mm_set1_epi32(0x7f7ffc00)), r);
    return _mm_andnot_si128(_mm_or_si128(_mm_cmpeq_epi32(ea, z), _mm_cmpeq_epi32(eb, z)), r);
}

/* 2^(31 - s) for s 0-31 (2^31 converts to 80000000h, the unsigned 2^31) */
XF_ALWAYS_INLINE __m128i
xv_pow2_31(__m128i s)
{
    return _mm_cvttps_epi32(_mm_castsi128_ps(_mm_slli_epi32(_mm_sub_epi32(_mm_set1_epi32(127 + 31), s), 23)));
}

/* lt_add() (lt_add3() with a third operand 0) on four lanes, no exponent
   FFh. The sum is below 2^20, so its conversion to float is exact and
   gives the leading bit (the exponent) and the 13 bits below it (the top
   of the fraction): the normalization and the cut to 14 bits at once. */
XF_ALWAYS_INLINE __m128i
xv_ltadd(__m128i a, __m128i b)
{
    const __m128i ff = _mm_set1_epi32(0xff), fm = _mm_set1_epi32(0x7fffff), one = _mm_set1_epi32(FP32_IONE);
    const __m128i z  = _mm_setzero_si128(), c31 = _mm_set1_epi32(31);
    __m128i       ea = _mm_and_si128(_mm_srli_epi32(a, 23), ff), eb = _mm_and_si128(_mm_srli_epi32(b, 23), ff);
    __m128i       emax = xv_blend(_mm_cmpgt_epi32(ea, eb), ea, eb);
    __m128i       fa = _mm_srli_epi32(_mm_or_si128(_mm_and_si128(a, fm), _mm_andnot_si128(_mm_cmpeq_epi32(ea, z), one)), 10);
    __m128i       fb = _mm_srli_epi32(_mm_or_si128(_mm_and_si128(b, fm), _mm_andnot_si128(_mm_cmpeq_epi32(eb, z), one)), 10);
    __m128i       sa = _mm_sub_epi32(emax, ea), sb = _mm_sub_epi32(emax, eb);
    __m128i       ga = _mm_srai_epi32(a, 31), gb = _mm_srai_epi32(b, 31);
    __m128i       res, sr, u, fl, er, r;

    sa  = xv_blend(_mm_cmpgt_epi32(sa, c31), c31, sa);
    sb  = xv_blend(_mm_cmpgt_epi32(sb, c31), c31, sb);
    fa  = XV_MULSHR(_mm_slli_epi32(fa, 5), xv_pow2_31(sa), 31);
    fb  = XV_MULSHR(_mm_slli_epi32(fb, 5), xv_pow2_31(sb), 31);
    res = _mm_add_epi32(_mm_sub_epi32(_mm_xor_si128(fa, ga), ga), _mm_sub_epi32(_mm_xor_si128(fb, gb), gb));
    sr  = _mm_srai_epi32(res, 31);
    u   = _mm_sub_epi32(_mm_xor_si128(res, sr), sr);
    fl  = _mm_castps_si128(_mm_cvtepi32_ps(u));
    /* er = emax + 2 - (20 - h), h the leading bit: fl's exponent - 127 */
    er = _mm_sub_epi32(_mm_add_epi32(emax, _mm_srli_epi32(fl, 23)), _mm_set1_epi32(127 + 18));
    sr = _mm_and_si128(sr, _mm_set1_epi32(0x80000000));
    r  = _mm_or_si128(_mm_or_si128(sr, _mm_slli_epi32(er, 23)), _mm_and_si128(fl, _mm_set1_epi32(0x7ffc00)));
    r  = xv_blend(_mm_cmpgt_epi32(er, _mm_set1_epi32(0xfe)), _mm_or_si128(sr, _mm_set1_epi32(0x7f7ffc00)), r);
    r  = xv_blend(_mm_cmplt_epi32(er, _mm_set1_epi32(1)), sr, r);
    return _mm_andnot_si128(_mm_cmpeq_epi32(u, z), r);
}
#endif

XF_ALWAYS_INLINE void
lt_vmul(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
#ifdef NV10_XF_SSE2
    __m128i va = _mm_loadu_si128((const __m128i *) a), vb = _mm_loadu_si128((const __m128i *) b);

    if (!(xv_special3(va) | xv_special3(vb))) {
        _mm_storeu_si128((__m128i *) d, xv_ltmul(va, vb));
        return;
    }
#endif
    lt_vmul_s(d, a, b);
}

/* d = s * b, lane by lane */
XF_ALWAYS_INLINE void
lt_vsmul(uint32_t d[4], uint32_t s, const uint32_t b[4])
{
#ifdef NV10_XF_SSE2
    __m128i va = _mm_set1_epi32((int) s), vb = _mm_loadu_si128((const __m128i *) b);

    if (!(xv_special3(va) | xv_special3(vb))) {
        _mm_storeu_si128((__m128i *) d, xv_ltmul(va, vb));
        return;
    }
#endif
    for (int k = 0; k < 3; k++)
        d[k] = lt_mul(s, b[k]);
}

XF_ALWAYS_INLINE void
lt_vadd(uint32_t d[4], const uint32_t a[4], const uint32_t b[4])
{
#ifdef NV10_XF_SSE2
    __m128i va = _mm_loadu_si128((const __m128i *) a), vb = _mm_loadu_si128((const __m128i *) b);

    if (!(xv_special3(va) | xv_special3(vb))) {
        _mm_storeu_si128((__m128i *) d, xv_ltadd(va, vb));
        return;
    }
#endif
    lt_vadd_s(d, a, b);
}

/* lt_dp(): the products four lanes at a time, then lt_add3() */
XF_ALWAYS_INLINE uint32_t
lt_dp(const uint32_t a[4], const uint32_t b[4])
{
#ifdef NV10_XF_SSE2
    __m128i va = _mm_loadu_si128((const __m128i *) a), vb = _mm_loadu_si128((const __m128i *) b);

    if (!(xv_special3(va) | xv_special3(vb))) {
        uint32_t t[4];

        _mm_storeu_si128((__m128i *) t, xv_ltmul(va, vb));
        return lt_add3(t);
    }
#endif
    return lt_dp_s(a, b);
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

    memset(x, 0, offsetof(nv10_xf_t, vc_gen));
    /* a new generation empties the vertex cache (0 is never one) */
    if (!++x->vc_gen) {
        memset(x->vc, 0, sizeof(x->vc));
        x->vc_gen = 1;
    }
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

    /* what a vertex needs, from the mode words alone */
    {
        bool tg1 = false, tg4 = false, local = false, was_off = false;

        x->light     = extr(x->misc_b, 29, 1);
        x->weight    = extr(x->misc_a, 27, 1);
        x->fog_mode  = extr(x->misc_a, 16, 2);
        x->eye_local = extr(x->misc_b, 28, 1);
        for (int u = 0; u < 2; u++) {
            uint32_t tconf = extr(x->misc_b, u * 14, 14);

            for (int j = 0; j < 4; j++) {
                uint8_t m = extr(tconf, j * 3 + 3, 3);

                x->tg[u][j] = m;
                tg1 |= (m == 1);
                tg4 |= (m == 4);
                if (((m == 3) && (j < 2)) || (m == 5))
                    x->need_refl = 1;
            }
        }
        /* the lighting loop: lights up to the first disabled one, none
           if a light after it is enabled (nv10_xf_vertex()'s break) */
        for (int i = 0; x->light && (i < 8); i++) {
            int mode = extr(x->misc_a, i * 2, 2);

            if (!mode) {
                was_off = true;
                continue;
            }
            if (was_off)
                break;
            x->li[x->nl]   = i;
            x->lm[x->nl++] = mode;
            local |= (mode >= 2);
        }
        for (int i = 0; i < 8; i++)
            for (int k = 0; k < 4; k++)
                x->spot_k[i][k] = lt_v(x->xfrm[0x2c + i][k]);
        for (int b = 0; b < 9; b++)
            for (int r = 0; r < 4; r++)
                for (int k = 0; k < 4; k++) {
                    x->xt[b][k][r] = x->xfrm[b * 4 + r][k];
                    if (FP32_EXP(x->xt[b][k][r]) == FP32_MAXE)
                        x->xt_special[b] = 1;
                }
        x->need_ev    = x->need_refl || (x->fog_mode == 1) || (x->light && x->eye_local);
        x->need_epos3 = x->need_ev || local || (x->fog_mode >= 2);
        x->need_epos  = x->weight || tg1 || x->need_epos3;
        x->need_nrm   = x->need_refl || tg4 || x->light;
    }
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
nv10_spot(const nv10_xf_t *x, int i, const uint32_t lv[4])
{
    uint32_t s = lt_add(lt_dp(x->spot_k[i], lv), x->spot_k[i][3]);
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

/* One vertex, as envytools' pipe model computes it, but only the parts
   that reach an output under the current modes (nv10_xf_build()'s need_*
   flags): every value computed is computed the same way, so the outputs
   are the model's bit for bit (tests/video/nv10_xf_test.c compares them
   with the model as first ported, nv10_xf_ref.c). */
static void
xf_vertex(const nv10_xf_t *x, const nv10_attr_t *a, nv10_xf_out_t *o)
{
    uint32_t vab[7][4];
    uint32_t mode_a = x->misc_a, mode_b = x->misc_b;
    bool     light  = x->light;
    bool     weight = x->weight;
    uint32_t vwei[4], viwei[4], rw[4], epos[4], cpos[4], nrm[4], ev[4], ed = 0, epos3[4];
    uint32_t rm[4], sm[4];
    uint32_t txc[2][4], fogv[3];

    memcpy(vab[0], a->pos, 16);
    memcpy(vab[1], a->col0, 16);
    memcpy(vab[2], a->col1, 12);
    memcpy(&vab[2][3], &a->fog, 4);
    memcpy(vab[3], a->tex[0], 16);
    memcpy(vab[4], a->tex[1], 16);
    memcpy(vab[5], a->nrm, 12);
    vab[5][3] = 0;

    /* weights */
    if (weight) {
        x_vsmr(vab[6], fb(a->wgt));
        x_vsmr(vwei, vab[6][0]);
        x_vsuba(viwei, x->xfrm[0x3a], vwei);
    }

    /* position: eye and clip, then 1/w and the viewport translate */
    if (weight) {
        uint32_t mepos[2][4], t0[4], t1[4];

        x_mmul_x(x, mepos[0], vab[0], 0, 4);
        x_mmul_x(x, mepos[1], vab[0], 3, 4);
        x_vmula(t0, mepos[0], vwei);
        x_vmula(t1, mepos[1], viwei);
        x_vadda(epos, t0, t1);
        x_mmul_x(x, cpos, epos, 2, 4);
    } else {
        if (x->need_epos)
            x_mmul_x(x, epos, vab[0], 0, 4);
        x_mmul_x(x, cpos, vab[0], 2, 4);
    }
    x_vsmr(rw, xf_rcp(cpos[3], true));
    x_vmula(o->pos, rw, cpos);
    x_vadda(o->pos, o->pos, x->xfrm[0x39]);
    memcpy(o->clip, cpos, sizeof(o->clip));

    /* normal */
    if (x->need_nrm) {
        uint32_t enrm[4];

        if (weight) {
            uint32_t m0[4], m1[4], t0[4], t1[4];

            x_mmul_x(x, m0, vab[5], 1, 3);
            x_mmul_x(x, m1, vab[5], 4, 3);
            x_vmula(t0, m0, vwei);
            x_vmula(t1, m1, viwei);
            x_vadda(enrm, t0, t1);
        } else
            x_mmul_x(x, enrm, vab[5], 1, 3);
        if (extr(mode_b, 30, 1))
            x_vnorm(nrm, enrm);
        else
            memcpy(nrm, enrm, sizeof(nrm));
    }

    /* eye vector */
    if (x->need_epos3) {
        uint32_t rwe[4];

        x_vsmr(rwe, xf_rcp(epos[3], false));
        x_vmul(epos3, epos, rwe);
    }
    if (x->need_ev) {
        uint32_t uev[4];

        x_vsuba(uev, x->xfrm[0x34], epos3);
        ed = uev[3] = x_dp3(uev, uev);
        x_vnorm(ev, uev);
    }

    /* reflection and sphere map */
    if (x->need_refl) {
        uint32_t t[4], dp[4], rs[4], rp[4];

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

    /* texture coordinates: texgen, matrix, divide */
    for (int u = 0; u < 2; u++) {
        uint32_t tconf  = extr(mode_b, u * 14, 14);
        bool     div_en = extr(tconf, 2, 1);
        bool     mat_en = extr(tconf, 1, 1);
        uint32_t ptxc[4], mtxc[4];

        memcpy(ptxc, vab[3 + u], sizeof(ptxc));
        for (int j = 0; j < 4; j++) {
            switch (x->tg[u][j]) {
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

            x_mmul_x(x, mtxc, ptxc, 6 + u * 2, 4);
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

            memcpy(o->texraw[u], mtxc, sizeof(o->texraw[u]));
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
    switch (x->fog_mode) {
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
            if (x->fog_mode == 3) {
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
        bool     lm_s = extr(mode_a, 24, 1), eye_local = x->eye_local;
        uint32_t in_col0[4] = { 0 }, in_col1[4] = { 0 }, in_fog[4] = { 0 }, col0[4], col1[4], alpha;

        for (int i = 0; i < 3; i++) {
            in_col0[i] = lt_v(vab[1][i]);
            in_col1[i] = lt_v(vab[2][i]);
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
            uint32_t in_nrm[4] = { 0 }, evv[4] = { 0 };

            for (int i = 0; i < 3; i++)
                in_nrm[i] = lt_v(nrm[i]);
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
                for (int i = 0; i < 3; i++)
                    evv[i] = lt_v(ev[i]);
            else
                memcpy(evv, x->lv[0x28], sizeof(evv));

            for (int n = 0; n < x->nl; n++) {
                int      i = x->li[n], mode = x->lm[n];
                uint32_t lvl[4] = { 0 }, ca, cd, cs, tmp[4];
                bool     zero = false;

                if (mode == 1) {
                    memcpy(lvl, x->lv[i * 5 + 4], sizeof(lvl));
                    ca = FP32_ONE;
                } else {
                    uint32_t ulv[4], lvv[4], ldv[4] = { 0 }, att, dr;

                    x_vsuba(ulv, x->xfrm[0x24 + i], epos3);
                    ulv[3] = x_dp3(ulv, ulv);
                    x_vnorm(lvv, ulv);
                    ldv[0] = FP32_ONE;
                    ldv[1] = lt_v(lvv[3]);
                    ldv[2] = lt_v(ulv[3]);
                    for (int k = 0; k < 3; k++)
                        lvl[k] = lt_v(lvv[k]);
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
                    uint32_t s = lt_dp(in_nrm, x->lv[i * 5 + 3]);
                    uint32_t t = lts_add(s, x->sb[1]);
                    uint32_t b = lts_add(lts_mul(s, x->sc[1]), x->sd[2]);

                    if (extr(t, 31, 1))
                        zero = true;
                    cs = lts_mul(t, lt_rcp(b));
                } else {
                    uint32_t hi[4], hd, s, ss, t, bl, br, b;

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

                lt_vsmul(tmp, ca, x->lv[i * 5 + 0]);
                if (lm_a)
                    lt_vmul(tmp, tmp, in_col0);
                lt_vadd(col0, col0, tmp);
                lt_vsmul(tmp, cd, x->lv[i * 5 + 1]);
                if (lm_d)
                    lt_vmul(tmp, tmp, in_col0);
                lt_vadd(col0, col0, tmp);
                lt_vsmul(tmp, cs, x->lv[i * 5 + 2]);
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

/* One vertex, from the vertex cache when the same attributes (bit for
   bit) went through since the state was last built (the same vc_gen):
   nothing else goes into xf_vertex()'s result. The cache is the only part of the engine's
   state written here (x points into a nv10_cel_t, never a const object). */
_Static_assert(sizeof(nv10_attr_t) == 25 * 4, "nv10_attr_t is 25 words");

/* the cache entry a vertex's attributes map to */
nv10_xf_vc_t *
nv10_xf_vc_slot(nv10_xf_t *x, const nv10_attr_t *a)
{
    uint32_t w[25], hash;

    memcpy(w, a, sizeof(w));
    /* position, the first texture coordinates and the normal */
    hash = (w[0] * 0x9e3779b1u) ^ (w[1] * 0x85ebca77u) ^ (w[2] * 0xc2b2ae3du) ^ (w[12] * 0x27d4eb2fu)
        ^ (w[13] * 0x165667b1u) ^ (w[20] * 0xd3a2646cu) ^ (w[21] * 0xfd7046c5u) ^ (w[22] * 0xb55a4f09u);
    return &x->vc[(hash ^ (hash >> 15)) % NV10_XF_VCACHE];
}

void
nv10_xf_vertex(const nv10_xf_t *x, const nv10_attr_t *a, nv10_xf_out_t *o)
{
    nv10_xf_vc_t *e = nv10_xf_vc_slot((nv10_xf_t *) x, a);

    if ((e->gen == x->vc_gen) && !e->pend && !memcmp(&e->a, a, sizeof(*a))) {
        *o = e->o;
        return;
    }
    xf_vertex(x, a, o);
    e->a    = *a;
    e->o    = *o;
    e->gen  = x->vc_gen;
    e->pend = 0;
}

/* Beige: the engine's result without the cache: it reads the engine's
   state only, so worker threads run it (nv10_celsius.c's T&L queue) */
void
nv10_xf_compute(const nv10_xf_t *x, const nv10_attr_t *a, nv10_xf_out_t *o)
{
    xf_vertex(x, a, o);
}
