/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 Savage GPU lane -- arithmetic shared by the Vulkan kernel
 *          (vid_s3_savage_gpu.comp, which includes this file as GLSL) and
 *          the host (vid_s3_savage_gpu.c and tests/video, which include it
 *          as C).
 *
 *          The CPU renderer (vid_s3_savage.c) works its edge functions,
 *          barycentrics, Z and perspective texture coordinates in C
 *          doubles, and takes each pixel's level of detail from the host
 *          C library's log2f. The kernel must give the same bits. It uses
 *          the device's binary64 (SAVAGE_GPU_GLSL_F64, shaderFloat64),
 *          whose divide Vulkan promises no rounding: sg_ddiv() checks and
 *          corrects it. A device without shaderFloat64 doesn't get the
 *          lane.
 *
 *          The software binary64 on uint64 words came first and is kept
 *          for the unit test: add, subtract, multiply, divide and the
 *          conversions, each the IEEE round-to-nearest-even result
 *          (SoftFloat 3e's algorithms; the divide is long division). Its
 *          NaN results are a quiet NaN with the operand's payload where
 *          x86 keeps one, x86's default NaN otherwise.
 *
 *          log2f: the host's (Windows: ucrtbase.dll's) is not correctly
 *          rounded and cannot be reproduced from a formula. sg_log2_base()
 *          is a binary64 series that agrees with it on all but about
 *          0.015% of floats; the lane lists the others at start-up (an
 *          exceptions table, cached on disk) and the kernel looks them up.
 *
 *          The dialect: types and casts through the SG_* macros, no
 *          pointers, no overloading, functions SG_FN. `dbl` is a double
 *          and the D* operations are the hardware's, in the kernel and in
 *          C. With SAVAGE_GPU_SOFT64 in C, or in GLSL without
 *          SAVAGE_GPU_GLSL_F64, `dbl` is a uint64 bit pattern and they are
 *          the software ones (the same results: the unit test checks them
 *          against the hardware). The C users must build with
 *          -ffp-contract=off.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef SAVAGE_GPU_MATH_H
#define SAVAGE_GPU_MATH_H

#ifdef SAVAGE_GPU_GLSL
#    define SG_FN
#    define sg_u32    uint
#    define sg_i32    int
#    define sg_u64    uint64_t
#    define sg_i64    int64_t
#    define SG_U32(x) uint(x)
#    define SG_I32(x) int(x)
#    define SG_U64(x) uint64_t(x)
#    define SG_I64(x) int64_t(x)
#    define SG_F32(x) float(x)
#    define SG_PRECISE precise
#    define sg_f2u_bits(f) floatBitsToUint(f)
#    define sg_u2f_bits(u) uintBitsToFloat(u)
#    define sg_msb32(x)    findMSB(x)
#else
#    include <stdint.h>
#    include <string.h>
#    include <stdbool.h>
#    define SG_FN     static inline
#    define sg_u32    uint32_t
#    define sg_i32    int32_t
#    define sg_u64    uint64_t
#    define sg_i64    int64_t
#    define SG_U32(x) ((uint32_t) (x))
#    define SG_I32(x) ((int32_t) (x))
#    define SG_U64(x) ((uint64_t) (x))
#    define SG_I64(x) ((int64_t) (x))
#    define SG_F32(x) ((float) (x))
#    define SG_PRECISE
static inline uint32_t
sg_f2u_bits(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
static inline float
sg_u2f_bits(uint32_t u)
{
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static inline int
sg_msb32(uint32_t x)
{
    return x ? (31 - __builtin_clz(x)) : -1;
}
#endif

/* ---------------------------------------------------------------- */
/* Software binary64 on uint64 bit patterns                         */
/* ---------------------------------------------------------------- */

#define SG_D_SIGN  0x8000000000000000UL
#define SG_D_FRAC  0x000fffffffffffffUL
#define SG_D_QNAN  0xfff8000000000000UL /* x86's default NaN */
#define SG_D_ONE   0x3ff0000000000000UL

SG_FN int
sg_clz64(sg_u64 a)
{
    sg_u32 hi = SG_U32(a >> 32);
    sg_u32 lo = SG_U32(a & 0xffffffffUL);

    if (hi != 0u)
        return 31 - sg_msb32(hi);
    return 63 - sg_msb32(lo); /* 64 for 0 */
}

SG_FN sg_u64
sg_jam64(sg_u64 a, int dist)
{
    if (dist <= 0)
        return a;
    if (dist < 63)
        return (a >> dist) | (((a << (64 - dist)) != SG_U64(0)) ? SG_U64(1) : SG_U64(0));
    return (a != SG_U64(0)) ? SG_U64(1) : SG_U64(0);
}

SG_FN sg_u64
sg_pack64(sg_u32 sign, int exp, sg_u64 sig)
{
    return (SG_U64(sign) << 63) + (SG_U64(SG_U32(exp)) << 52) + sig;
}

/* sig: the leading 1 at bit 62 (or below for subnormals), 10 round bits;
   exp: the biased exponent less one. */
SG_FN sg_u64
sg_round_pack64(sg_u32 sign, int exp, sg_u64 sig)
{
    sg_u32 rbits = SG_U32(sig & SG_U64(0x3ffu));

    if (SG_U32(exp) >= 0x7fdu) {
        if (exp < 0) {
            sig   = sg_jam64(sig, -exp);
            exp   = 0;
            rbits = SG_U32(sig & SG_U64(0x3ffu));
        } else if ((exp > 0x7fd) || ((sig + SG_U64(0x200u)) >= 0x8000000000000000UL))
            return (SG_U64(sign) << 63) | 0x7ff0000000000000UL;
    }
    sig = (sig + SG_U64(0x200u)) >> 10;
    if (rbits == 0x200u)
        sig &= ~SG_U64(1);
    if (sig == SG_U64(0))
        exp = 0;
    return sg_pack64(sign, exp, sig);
}

SG_FN sg_u64
sg_norm_round_pack64(sg_u32 sign, int exp, sg_u64 sig)
{
    int sh = sg_clz64(sig) - 1;

    exp -= sh;
    if ((sh >= 10) && (SG_U32(exp) < 0x7fdu))
        return sg_pack64(sign, (sig != SG_U64(0)) ? exp : 0, sig << (sh - 10));
    return sg_round_pack64(sign, exp, sig << sh);
}

SG_FN sg_u64
sg_nan64(sg_u64 a, sg_u64 b)
{
    /* x86: the first NaN operand, made quiet; else the default NaN */
    if ((a & ~SG_D_SIGN) > 0x7ff0000000000000UL)
        return a | 0x0008000000000000UL;
    if ((b & ~SG_D_SIGN) > 0x7ff0000000000000UL)
        return b | 0x0008000000000000UL;
    return SG_D_QNAN;
}

SG_FN sg_u64
sg_add_mags(sg_u64 a, sg_u64 b, sg_u32 signz)
{
    int    expa = SG_I32((a >> 52) & SG_U64(0x7ffu));
    int    expb = SG_I32((b >> 52) & SG_U64(0x7ffu));
    sg_u64 siga = a & SG_D_FRAC;
    sg_u64 sigb = b & SG_D_FRAC;
    int    diff = expa - expb;
    int    expz;
    sg_u64 sigz;

    if (diff == 0) {
        if (expa == 0)
            return a + sigb;
        if (expa == 0x7ff) {
            if ((siga | sigb) != SG_U64(0))
                return sg_nan64(a, b);
            return a;
        }
        expz = expa;
        sigz = (0x0020000000000000UL + siga + sigb) << 9;
    } else {
        siga <<= 9;
        sigb <<= 9;
        if (diff < 0) {
            if (expb == 0x7ff) {
                if (sigb != SG_U64(0))
                    return sg_nan64(a, b);
                return sg_pack64(signz, 0x7ff, SG_U64(0));
            }
            expz = expb;
            if (expa != 0)
                siga += 0x2000000000000000UL;
            else
                siga <<= 1;
            siga = sg_jam64(siga, -diff);
        } else {
            if (expa == 0x7ff) {
                if (siga != SG_U64(0))
                    return sg_nan64(a, b);
                return a;
            }
            expz = expa;
            if (expb != 0)
                sigb += 0x2000000000000000UL;
            else
                sigb <<= 1;
            sigb = sg_jam64(sigb, diff);
        }
        sigz = 0x2000000000000000UL + siga + sigb;
        if (sigz < 0x4000000000000000UL) {
            expz--;
            sigz <<= 1;
        }
    }
    return sg_round_pack64(signz, expz, sigz);
}

SG_FN sg_u64
sg_sub_mags(sg_u64 a, sg_u64 b, sg_u32 signz)
{
    int    expa = SG_I32((a >> 52) & SG_U64(0x7ffu));
    int    expb = SG_I32((b >> 52) & SG_U64(0x7ffu));
    sg_u64 siga = a & SG_D_FRAC;
    sg_u64 sigb = b & SG_D_FRAC;
    int    diff = expa - expb;
    int    expz;
    sg_u64 sigz;

    if (diff == 0) {
        sg_i64 sd;
        int    sh;

        if (expa == 0x7ff) {
            if ((siga | sigb) != SG_U64(0))
                return sg_nan64(a, b);
            return SG_D_QNAN; /* inf - inf */
        }
        sd = SG_I64(siga) - SG_I64(sigb);
        if (sd == SG_I64(0))
            return SG_U64(0); /* +0 rounding to nearest */
        if (expa != 0)
            expa--;
        if (sd < SG_I64(0)) {
            signz ^= 1u;
            sd = -sd;
        }
        sh   = sg_clz64(SG_U64(sd)) - 11;
        expz = expa - sh;
        if (expz < 0) {
            sh   = expa;
            expz = 0;
        }
        return sg_pack64(signz, expz, SG_U64(sd) << sh);
    }
    siga <<= 10;
    sigb <<= 10;
    if (diff < 0) {
        signz ^= 1u;
        if (expb == 0x7ff) {
            if (sigb != SG_U64(0))
                return sg_nan64(a, b);
            return sg_pack64(signz, 0x7ff, SG_U64(0));
        }
        siga += (expa != 0) ? 0x4000000000000000UL : siga;
        siga = sg_jam64(siga, -diff);
        sigb |= 0x4000000000000000UL;
        expz = expb;
        sigz = sigb - siga;
    } else {
        if (expa == 0x7ff) {
            if (siga != SG_U64(0))
                return sg_nan64(a, b);
            return a;
        }
        sigb += (expb != 0) ? 0x4000000000000000UL : sigb;
        sigb = sg_jam64(sigb, diff);
        siga |= 0x4000000000000000UL;
        expz = expa;
        sigz = siga - sigb;
    }
    return sg_norm_round_pack64(signz, expz - 1, sigz);
}

SG_FN sg_u64
sf64_add(sg_u64 a, sg_u64 b)
{
    sg_u32 sa = SG_U32(a >> 63);
    sg_u32 sb = SG_U32(b >> 63);

    if (sa == sb)
        return sg_add_mags(a, b, sa);
    return sg_sub_mags(a, b, sa);
}

SG_FN sg_u64
sf64_sub(sg_u64 a, sg_u64 b)
{
    if (((a & ~SG_D_SIGN) > 0x7ff0000000000000UL) || ((b & ~SG_D_SIGN) > 0x7ff0000000000000UL))
        return sg_nan64(a, b);
    return sf64_add(a, b ^ SG_D_SIGN);
}

/* 64x64 -> the high 64 bits, the low ones folded into bit 0 */
SG_FN sg_u64
sg_mul64_jam(sg_u64 a, sg_u64 b)
{
    sg_u64 a0 = a & 0xffffffffUL, a1 = a >> 32;
    sg_u64 b0 = b & 0xffffffffUL, b1 = b >> 32;
    sg_u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    sg_u64 mid = (p00 >> 32) + (p01 & 0xffffffffUL) + (p10 & 0xffffffffUL);
    sg_u64 lo  = (p00 & 0xffffffffUL) | (mid << 32);
    sg_u64 hi  = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);

    return hi | ((lo != SG_U64(0)) ? SG_U64(1) : SG_U64(0));
}

SG_FN sg_u64
sf64_mul(sg_u64 a, sg_u64 b)
{
    sg_u32 signz = SG_U32((a ^ b) >> 63);
    int    expa  = SG_I32((a >> 52) & SG_U64(0x7ffu));
    int    expb  = SG_I32((b >> 52) & SG_U64(0x7ffu));
    sg_u64 siga  = a & SG_D_FRAC;
    sg_u64 sigb  = b & SG_D_FRAC;
    int    expz;
    sg_u64 sigz;

    if (expa == 0x7ff) {
        if ((siga != SG_U64(0)) || ((expb == 0x7ff) && (sigb != SG_U64(0))))
            return sg_nan64(a, b);
        if ((SG_U64(SG_U32(expb)) | sigb) == SG_U64(0))
            return SG_D_QNAN;
        return sg_pack64(signz, 0x7ff, SG_U64(0));
    }
    if (expb == 0x7ff) {
        if (sigb != SG_U64(0))
            return sg_nan64(a, b);
        if ((SG_U64(SG_U32(expa)) | siga) == SG_U64(0))
            return SG_D_QNAN;
        return sg_pack64(signz, 0x7ff, SG_U64(0));
    }
    if (expa == 0) {
        int sh;

        if (siga == SG_U64(0))
            return SG_U64(signz) << 63;
        sh   = sg_clz64(siga) - 11;
        expa = 1 - sh;
        siga <<= sh;
    }
    if (expb == 0) {
        int sh;

        if (sigb == SG_U64(0))
            return SG_U64(signz) << 63;
        sh   = sg_clz64(sigb) - 11;
        expb = 1 - sh;
        sigb <<= sh;
    }
    expz = expa + expb - 0x3ff;
    siga = (siga | 0x0010000000000000UL) << 10;
    sigb = (sigb | 0x0010000000000000UL) << 11;
    sigz = sg_mul64_jam(siga, sigb);
    if (sigz < 0x4000000000000000UL) {
        expz--;
        sigz <<= 1;
    }
    return sg_round_pack64(signz, expz, sigz);
}

SG_FN sg_u64
sf64_div(sg_u64 a, sg_u64 b)
{
    sg_u32 signz = SG_U32((a ^ b) >> 63);
    int    expa  = SG_I32((a >> 52) & SG_U64(0x7ffu));
    int    expb  = SG_I32((b >> 52) & SG_U64(0x7ffu));
    sg_u64 siga  = a & SG_D_FRAC;
    sg_u64 sigb  = b & SG_D_FRAC;
    int    expz;
    sg_u64 rem, q;

    if (expa == 0x7ff) {
        if (siga != SG_U64(0))
            return sg_nan64(a, b);
        if (expb == 0x7ff) {
            if (sigb != SG_U64(0))
                return sg_nan64(a, b);
            return SG_D_QNAN;
        }
        return sg_pack64(signz, 0x7ff, SG_U64(0));
    }
    if (expb == 0x7ff) {
        if (sigb != SG_U64(0))
            return sg_nan64(a, b);
        return SG_U64(signz) << 63;
    }
    if (expb == 0) {
        int sh;

        if (sigb == SG_U64(0)) {
            if ((SG_U64(SG_U32(expa)) | siga) == SG_U64(0))
                return SG_D_QNAN;
            return sg_pack64(signz, 0x7ff, SG_U64(0));
        }
        sh   = sg_clz64(sigb) - 11;
        expb = 1 - sh;
        sigb <<= sh;
    }
    if (expa == 0) {
        int sh;

        if (siga == SG_U64(0))
            return SG_U64(signz) << 63;
        sh   = sg_clz64(siga) - 11;
        expa = 1 - sh;
        siga <<= sh;
    }
    expz = expa - expb + 0x3fe;
    siga |= 0x0010000000000000UL;
    sigb |= 0x0010000000000000UL;
    if (siga < sigb) {
        expz--;
        siga <<= 1;
    }
    /* 63 quotient bits, the first (always 1) at bit 62, then the sticky */
    rem = siga;
    q   = SG_U64(0);
    for (int i = 0; i < 63; i++) {
        q <<= 1;
        if (rem >= sigb) {
            rem -= sigb;
            q |= SG_U64(1);
        }
        rem <<= 1;
    }
    if (rem != SG_U64(0))
        q |= SG_U64(1);
    return sg_round_pack64(signz, expz, q);
}

/* float -> binary64, exact */
SG_FN sg_u64
sf64_from_f32(float f)
{
    sg_u32 u    = sg_f2u_bits(f);
    sg_u32 sign = u >> 31;
    int    exp  = SG_I32((u >> 23) & 0xffu);
    sg_u32 frac = u & 0x7fffffu;

    if (exp == 0xff) {
        if (frac != 0u)
            return (SG_U64(sign) << 63) | 0x7ff8000000000000UL | (SG_U64(frac) << 29);
        return (SG_U64(sign) << 63) | 0x7ff0000000000000UL;
    }
    if (exp == 0) {
        int sh;

        if (frac == 0u)
            return SG_U64(sign) << 63;
        sh   = (31 - sg_msb32(frac)) - 8;
        frac = (frac << sh) & 0x7fffffu;
        exp  = 1 - sh;
    }
    return (SG_U64(sign) << 63) | (SG_U64(SG_U32(exp + 0x380)) << 52) | (SG_U64(frac) << 29);
}

/* int -> binary64, exact */
SG_FN sg_u64
sf64_from_i32(int i)
{
    sg_u32 sign = (i < 0) ? 1u : 0u;
    sg_u64 m    = (i < 0) ? SG_U64(-SG_I64(i)) : SG_U64(i);
    int    sh;

    if (m == SG_U64(0))
        return SG_U64(0);
    sh = sg_clz64(m) - 11; /* the leading 1 to bit 52 */
    m <<= sh;
    return (SG_U64(sign) << 63) | (SG_U64(SG_U32(1075 - sh)) << 52) | (m & SG_D_FRAC);
}

SG_FN sg_u32
sg_jam32(sg_u32 a, int dist)
{
    if (dist < 31)
        return (a >> dist) | (((a << (32 - dist)) != 0u) ? 1u : 0u);
    return (a != 0u) ? 1u : 0u;
}

/* binary64 -> float, rounded to nearest even */
SG_FN float
sf64_to_f32(sg_u64 a)
{
    sg_u32 sign = SG_U32(a >> 63);
    int    exp  = SG_I32((a >> 52) & SG_U64(0x7ffu));
    sg_u64 frac = a & SG_D_FRAC;
    sg_u32 sig, rbits;

    if (exp == 0x7ff) {
        if (frac != SG_U64(0))
            return sg_u2f_bits((sign << 31) | 0x7fc00000u | SG_U32(frac >> 29));
        return sg_u2f_bits((sign << 31) | 0x7f800000u);
    }
    sig = SG_U32(frac >> 22) | (((frac & SG_U64(0x3fffffu)) != SG_U64(0)) ? 1u : 0u);
    if ((exp == 0) && (sig == 0u))
        return sg_u2f_bits(sign << 31);
    exp -= 0x381;
    sig |= 0x40000000u;
    rbits = sig & 0x7fu;
    if (SG_U32(exp) >= 0xfdu) {
        if (exp < 0) {
            sig   = sg_jam32(sig, -exp);
            exp   = 0;
            rbits = sig & 0x7fu;
        } else if ((exp > 0xfd) || ((sig + 0x40u) >= 0x80000000u))
            return sg_u2f_bits((sign << 31) | 0x7f800000u);
    }
    sig = (sig + 0x40u) >> 7;
    if (rbits == 0x40u)
        sig &= ~1u;
    if (sig == 0u)
        exp = 0;
    return sg_u2f_bits((sign << 31) + (SG_U32(exp) << 23) + sig);
}

SG_FN bool
sf64_lt0(sg_u64 a) /* a < 0.0 */
{
    return ((a >> 63) != SG_U64(0)) && ((a & ~SG_D_SIGN) != SG_U64(0)) && ((a & ~SG_D_SIGN) <= 0x7ff0000000000000UL);
}

SG_FN bool
sf64_eq0(sg_u64 a) /* a == 0.0 */
{
    return (a & ~SG_D_SIGN) == SG_U64(0);
}

/* ---------------------------------------------------------------- */
/* The binary64 operations the lane's arithmetic is written in       */
/* (SAVAGE_GPU_SOFT64: the software ones under C too, for the tests) */
/* ---------------------------------------------------------------- */

#if defined(SAVAGE_GPU_GLSL) && defined(SAVAGE_GPU_GLSL_F64)
/* The device's binary64 (shaderFloat64). Add, subtract and multiply are
   correctly rounded in Vulkan, kept apart (precise: never fused). Vulkan
   promises the divide no rounding, so the quotient is checked: the
   residual a - q b, exact through fma, against the neighbour on the side
   the true quotient lies, the nearer kept (ties to even). Outside the
   exponents where the residual is exact the device's quotient stands.
   Drivers inline the software binary64 at every call (NVIDIA's took
   minutes and gigabytes to build the pipeline), hence this path. */
#    define dbl double
double
sg_dadd(double a, double b)
{
    precise double r = a + b;
    return r;
}
double
sg_dsub(double a, double b)
{
    precise double r = a - b;
    return r;
}
double
sg_dmul(double a, double b)
{
    precise double r = a * b;
    return r;
}
double
sg_ddiv(double a, double b)
{
    precise double q  = a / b;
    uint64_t       qb = doubleBitsToUint64(q);
    uint64_t       bb = doubleBitsToUint64(b);
    uint           qe = uint((qb >> 52) & 0x7fful);
    uint           be = uint((bb >> 52) & 0x7fful);
    uint           ae = uint((doubleBitsToUint64(a) >> 52) & 0x7fful);

    if ((qe < 120u) || (qe > 1900u) || (be < 120u) || (be > 1900u) || (ae < 120u) || (ae > 1900u))
        return q;
    precise double r = fma(-q, b, a);
    if (r == 0.0LF)
        return q;
    bool           up = (r > 0.0LF) == (b > 0.0LF); /* the quotient lies above q */
    uint64_t       nb = ((q > 0.0LF) == up) ? (qb + 1ul) : (qb - 1ul);
    double         qn = uint64BitsToDouble(nb);
    precise double rn = fma(-qn, b, a);

    if ((abs(rn) < abs(r)) || ((abs(rn) == abs(r)) && ((nb & 1ul) == 0ul)))
        return qn;
    return q;
}
#    define DK(bits)     uint64BitsToDouble(bits)
#    define DADD(a, b)   sg_dadd(a, b)
#    define DSUB(a, b)   sg_dsub(a, b)
#    define DMUL(a, b)   sg_dmul(a, b)
#    define DDIV(a, b)   sg_ddiv(a, b)
#    define DF(f)        double(f)
#    define DI(i)        double(i)
#    define D2F(a)       float(a)
#    define DLT0(a)      ((a) < 0.0LF)
#    define DEQ0(a)      ((a) == 0.0LF)
#    define DNEG(a)      (-(a))
#    define DBITS(a)     doubleBitsToUint64(a)
#    define DFROMBITS(u) uint64BitsToDouble(u)
#elif defined(SAVAGE_GPU_GLSL) || defined(SAVAGE_GPU_SOFT64)
#    define dbl          sg_u64
#    define DNEG(a)      ((a) ^ SG_D_SIGN)
#    define DK(bits)     (bits)
#    define DADD(a, b)   sf64_add(a, b)
#    define DSUB(a, b)   sf64_sub(a, b)
#    define DMUL(a, b)   sf64_mul(a, b)
#    define DDIV(a, b)   sf64_div(a, b)
#    define DF(f)        sf64_from_f32(f)
#    define DI(i)        sf64_from_i32(i)
#    define D2F(a)       sf64_to_f32(a)
#    define DLT0(a)      sf64_lt0(a)
#    define DEQ0(a)      sf64_eq0(a)
#    define DBITS(a)     (a)
#    define DFROMBITS(u) (u)
#else
#    define dbl double
static inline double
sg_bits_d(uint64_t u)
{
    double d;
    memcpy(&d, &u, 8);
    return d;
}
static inline uint64_t
sg_d_bits(double d)
{
    uint64_t u;
    memcpy(&u, &d, 8);
    return u;
}
#    define DK(bits)     sg_bits_d(bits)
#    define DADD(a, b)   ((a) + (b))
#    define DSUB(a, b)   ((a) - (b))
#    define DMUL(a, b)   ((a) * (b))
#    define DDIV(a, b)   ((a) / (b))
#    define DF(f)        ((double) (f))
#    define DI(i)        ((double) (i))
#    define D2F(a)       ((float) (a))
#    define DLT0(a)      ((a) < 0.0)
#    define DNEG(a)      (-(a))
#    define DEQ0(a)      ((a) == 0.0)
#    define DBITS(a)     sg_d_bits(a)
#    define DFROMBITS(u) sg_bits_d(u)
#endif

/* The level of detail's log2 before the exceptions: binary64
   log2(x) = e + 2 atanh((m - 1) / (m + 1)) / ln 2, m in [sqrt(1/2),
   sqrt(2)). For x > 0 (and +inf). */
SG_FN float
sg_log2_base(float x)
{
    sg_u32 u    = sg_f2u_bits(x);
    int    ex   = SG_I32((u >> 23) & 0xffu);
    sg_u32 mant = u & 0x7fffffu;
    int    e;
    dbl    m, f, s, s2, p, t, ln, r;

    if (u >= 0x7f800000u)
        return x;
    if (u == 0u)
        return sg_u2f_bits(0xff800000u);
    if (ex == 0) {
        int sh = (31 - sg_msb32(mant)) - 8;

        mant = (mant << sh) & 0x7fffffu;
        e    = 1 - 127 - sh;
    } else
        e = ex - 127;
    if (mant >= 0x3504f4u) { /* m > sqrt(2): halve it */
        m = DFROMBITS(0x3fe0000000000000UL | (SG_U64(mant) << 29));
        e++;
    } else
        m = DFROMBITS(0x3ff0000000000000UL | (SG_U64(mant) << 29));
    f  = DSUB(m, DK(0x3ff0000000000000UL));
    s  = DDIV(f, DADD(m, DK(0x3ff0000000000000UL)));
    s2 = DMUL(s, s);
    p  = DK(0x3fa8618618618618UL);                     /* 1/21 */
    p  = DADD(DK(0x3faaf286bca1af28UL), DMUL(s2, p)); /* 1/19 */
    p  = DADD(DK(0x3fae1e1e1e1e1e1eUL), DMUL(s2, p)); /* 1/17 */
    p  = DADD(DK(0x3fb1111111111111UL), DMUL(s2, p)); /* 1/15 */
    p  = DADD(DK(0x3fb3b13b13b13b14UL), DMUL(s2, p)); /* 1/13 */
    p  = DADD(DK(0x3fb745d1745d1746UL), DMUL(s2, p)); /* 1/11 */
    p  = DADD(DK(0x3fbc71c71c71c71cUL), DMUL(s2, p)); /* 1/9 */
    p  = DADD(DK(0x3fc2492492492492UL), DMUL(s2, p)); /* 1/7 */
    p  = DADD(DK(0x3fc999999999999aUL), DMUL(s2, p)); /* 1/5 */
    p  = DADD(DK(0x3fd5555555555555UL), DMUL(s2, p)); /* 1/3 */
    t  = DMUL(DK(0x4000000000000000UL), s);            /* 2s */
    ln = DADD(t, DMUL(t, DMUL(s2, p)));
    r  = DADD(DI(e), DMUL(ln, DK(0x3ff71547652b82feUL))); /* 1/ln 2 */
    return D2F(r);
}

/* x86's truncating conversions: out of range (and NaN) a float gives
   80000000h as an int, and as a uint32_t the low half of 8000000000000000h,
   0 (gcc converts through a 64-bit integer). */
SG_FN int
sg_f2i(float f)
{
    if (!((f >= -2147483648.0) && (f < 2147483648.0)))
        return SG_I32(0x80000000u);
    return SG_I32(f);
}

SG_FN sg_u32
sg_f2u(float f)
{
    if (!((f > -9223372036854775808.0) && (f < 9223372036854775808.0)))
        return 0u;
    if ((f >= -2147483648.0) && (f < 2147483648.0))
        return SG_U32(SG_I32(f));
    return SG_U32(SG_U64(SG_I64(f)) & 0xffffffffUL);
}

#endif
