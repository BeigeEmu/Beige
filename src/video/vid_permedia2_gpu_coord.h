/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          3Dlabs Permedia 2 GPU lane: the texture unit's S and T as
 *          p2_texture_3d() (vid_permedia2.c) computes them with doubles,
 *          in 64-bit integers only. Compiled as C (the test,
 *          tests/video/permedia2_gpu_coord_test.c) and as GLSL (the
 *          lane's shader, vid_permedia2_gpu.comp, with P2M_GLSL), so
 *          the test checks the very code the GPU runs.
 *
 *          The CPU: s = ss * 1024.0 / qq (perspective) or ss / 2^20,
 *          clamped to +-2^20; nearest takes floor(s); bilinear takes
 *          fs = s - 0.5, s0 = floor(fs), ws = (int) ((fs - s0) * 256).
 *          Every step is a correctly rounded double, so the integers
 *          here round where the doubles round: the division to 53 bits
 *          (ties to even), s - 0.5 near zero (where s has bits below
 *          s - 0.5's last one) and fs - s0 for fs in (-0.5, 0) (fs + 1
 *          has one bit less), which can even make ws 256.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef P2M_GPU_COORD_H
#define P2M_GPU_COORD_H

#ifdef P2M_GLSL
#    define P2M_FN
#    define P2M_I64(x)   int64_t(x)
#    define P2M_U64(x)   uint64_t(x)
#    define P2M_I32(x)   int(x)
#    define P2M_U32(x)   uint(x)
#    define p2m_u32      uint
#    define p2m_msb32(x) findMSB(x)
#    define p2m_min(a, b) min(a, b)
#else
#    include <stdint.h>
#    define P2M_FN       static inline
#    define P2M_I64(x)   ((int64_t) (x))
#    define P2M_U64(x)   ((uint64_t) (x))
#    define P2M_I32(x)   ((int) (x))
#    define P2M_U32(x)   ((uint32_t) (x))
#    define p2m_u32      uint32_t
#    define p2m_msb32(x) (31 - __builtin_clz(x))
#    define p2m_min(a, b) (((a) < (b)) ? (a) : (b))
#endif

/* Bits in v: 0 for 0. */
P2M_FN int
p2m_bitlen64(uint64_t v)
{
    const p2m_u32 hi = P2M_U32(v >> 32);
    const p2m_u32 lo = P2M_U32(v & P2M_U64(0xffffffffu));

    if (hi != 0u)
        return 33 + p2m_msb32(hi);
    if (lo != 0u)
        return 1 + p2m_msb32(lo);
    return 0;
}

/* floor(sign * m * 2^-sh) for m >= 0, sh >= 0. */
P2M_FN int64_t
p2m_floor_shift(int neg, uint64_t m, int sh)
{
    uint64_t q;
    int      frac;

    if (sh >= 63) {
        q    = P2M_U64(0);
        frac = (m != P2M_U64(0)) ? 1 : 0;
    } else {
        q    = m >> sh;
        frac = ((m & ((P2M_U64(1) << sh) - P2M_U64(1))) != P2M_U64(0)) ? 1 : 0;
    }
    if (neg != 0)
        return -(P2M_I64(q) + P2M_I64(frac));
    return P2M_I64(q);
}

/* The texture coordinate: floor(s) for nearest sampling, else
   s0 * 512 + ws (s0 = value >> 9, ws = value & 511, 0..256).
   |ss| and |qq| below 2^53 (the lane checks a span's ends). */
P2M_FN int64_t
p2m_coord(int64_t ss, int64_t qq, int persp, int bilinear)
{
    const int64_t lim = P2M_I64(1) << 40;
    int64_t       n_s;
    int64_t       d_s;
    uint64_t      n;
    uint64_t      d;
    uint64_t      m;
    int           e;
    int           neg;

    if (persp == 0) {
        /* ss / 2^20: exact, and so is s - 0.5. */
        if (ss > lim)
            ss = lim;
        if (ss < -lim)
            ss = -lim;
        if (bilinear == 0)
            return ss >> 20;
        {
            const int64_t kf = (ss - (P2M_I64(1) << 19)) >> 12;

            return (kf >> 8) * P2M_I64(512) + (kf & P2M_I64(255));
        }
    }

    /* s = RN(ss * 1024 / qq) as +-m * 2^e, m 53 bits (0 for 0). */
    n_s = ss * P2M_I64(1024);
    d_s = (qq == P2M_I64(0)) ? P2M_I64(1) : qq;
    if (d_s < P2M_I64(0)) {
        n_s = -n_s;
        d_s = -d_s;
    }
    neg = (n_s < P2M_I64(0)) ? 1 : 0;
    n   = P2M_U64((neg != 0) ? -n_s : n_s);
    d   = P2M_U64(d_s);
    if (n == P2M_U64(0)) {
        m   = P2M_U64(0);
        e   = -60;
        neg = 0;
    } else {
        uint64_t q = n / d;
        uint64_t r = n - q * d;

        if (q >= (P2M_U64(1) << 20)) {
            /* |s| >= 2^20: clamped. */
            m = P2M_U64(1) << 52;
            e = -32;
        } else {
            const int dl = p2m_bitlen64(d);
            int       f  = 0;
            uint64_t  g;
            int       up;

            /* 55 bits of quotient (53, a guard and a round bit), the
               remainder the sticky bit. */
            for (int it = 0; (it < 40) && (p2m_bitlen64(q) < 55); it++) {
                const int c  = p2m_min(55 - p2m_bitlen64(q), 63 - dl);
                uint64_t  dg;

                r <<= c;
                dg = r / d;
                r -= dg * d;
                q = (q << c) | dg;
                f += c;
            }
            g  = q & P2M_U64(3);
            m  = q >> 2;
            up = ((g == P2M_U64(3)) || ((g == P2M_U64(2)) && ((r != P2M_U64(0)) || ((m & P2M_U64(1)) != P2M_U64(0))))) ? 1 : 0;
            m += P2M_U64(up);
            e = 2 - f;
            if (m == (P2M_U64(1) << 53)) {
                m = P2M_U64(1) << 52;
                e++;
            }
        }
    }

    if (bilinear == 0)
        return p2m_floor_shift(neg, m, -e);

    {
        /* K = floor(256 * s); fs = RN(s - 0.5). */
        const int     sh = -e - 8;
        const int64_t k  = p2m_floor_shift(neg, m, sh);

        if ((neg == 0) && (k < P2M_I64(128))) {
            /* 0 <= s < 0.5: fs in [-0.5, 0), a multiple of 2^-54, s0 -1
               and ws from RN(fs + 1) (one bit less: it may round up to a
               new 1/256, or to 1.0). */
            const int ks = -(e + 54);
            uint64_t  x;
            uint64_t  w;
            uint64_t  w2;

            if (m == P2M_U64(0))
                x = P2M_U64(0);
            else if (ks <= 0)
                x = m << (-ks);
            else if (ks >= 63)
                x = P2M_U64(0);
            else {
                const uint64_t q    = m >> ks;
                const uint64_t rem  = m & ((P2M_U64(1) << ks) - P2M_U64(1));
                const uint64_t hlf = P2M_U64(1) << (ks - 1);

                x = q + (((rem > hlf) || ((rem == hlf) && ((q & P2M_U64(1)) != P2M_U64(0)))) ? P2M_U64(1) : P2M_U64(0));
            }
            /* fs * 2^54 = x - 2^53; (fs + 1) * 2^54 = x + 2^53. */
            w  = x + (P2M_U64(1) << 53);
            w2 = (w >> 1) + (w & (w >> 1) & P2M_U64(1));
            return P2M_I64(-512) + P2M_I64(w2 >> 45);
        }

        {
            /* fs - s0 is exact here: only s - 0.5 rounds, up onto the
               next 1/256 (G / 256) when within hlf its lower gap. */
            const int64_t a     = k + P2M_I64(1);
            const int64_t gg    = k - P2M_I64(127);
            const int64_t sm    = (neg != 0) ? -P2M_I64(m) : P2M_I64(m);
            int           round = 0;

            if (gg != P2M_I64(0)) {
                const uint64_t aa = P2M_U64((a < P2M_I64(0)) ? -a : a);

                if ((a == P2M_I64(0)) || ((p2m_bitlen64(aa) + sh) <= 62)) {
                    const int64_t  dp   = ((a == P2M_I64(0)) ? P2M_I64(0) : (a * (P2M_I64(1) << sh))) - sm;
                    const uint64_t ag   = P2M_U64((gg < P2M_I64(0)) ? -gg : gg);
                    const int      pow2 = ((gg > P2M_I64(0)) && ((ag & (ag - P2M_U64(1))) == P2M_U64(0))) ? 1 : 0;
                    const int      t    = (p2m_bitlen64(ag) - 9) - 53 - pow2 - e;

                    if (t >= 63)
                        round = 1;
                    else if (t >= 0)
                        round = (dp <= (P2M_I64(1) << t)) ? 1 : 0;
                }
            }
            {
                const int64_t kf = k - P2M_I64(128) + P2M_I64(round);

                return (kf >> 8) * P2M_I64(512) + (kf & P2M_I64(255));
            }
        }
    }
}

#endif
