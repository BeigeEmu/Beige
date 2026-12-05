/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the Permedia 2 GPU lane's texture coordinates
 *          (src/video/vid_permedia2_gpu_coord.h, the code its shader
 *          includes) against p2_texture_3d()'s doubles: nearest and
 *          bilinear, with and without perspective, on random values,
 *          on values placed next to every rounding the doubles make
 *          (1/256 steps of s, of s - 0.5 and of fs + 1, near zero, at
 *          powers of two, at the clamp) and on the extremes. No GPU.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_permedia2_gpu_coord.h"

static int      failures;
static uint64_t checked;

/* p2_texture_3d()'s coordinate, as vid_permedia2.c computes it. */
static int64_t
ref_coord(int64_t ss, int64_t qq, int persp, int bilinear)
{
    double s;

    if (persp) {
        if (!qq)
            qq = 1;
        s = (double) ss * 1024.0 / (double) qq;
    } else
        s = (double) ss / 1048576.0;
    s = fmax(-1048576.0, fmin(1048576.0, s));
    if (bilinear) {
        const double  fs = s - 0.5;
        const int64_t s0 = (int64_t) floor(fs);
        const int     ws = (int) ((fs - (double) s0) * 256.0);

        return s0 * 512 + ws;
    }
    return (int64_t) floor(s);
}

static void
check(int64_t ss, int64_t qq, int persp, int bilinear)
{
    const int64_t lim = (int64_t) 1 << 52;
    int64_t       want;
    int64_t       got;

    if ((ss >= lim) || (ss <= -lim) || (qq >= lim) || (qq <= -lim))
        return;
    want = ref_coord(ss, qq, persp, bilinear);
    got  = p2m_coord(ss, qq, persp, bilinear);
    checked++;
    if (want != got) {
        if (failures < 40)
            fprintf(stderr, "ss %lld qq %lld persp %d bilinear %d: want %lld (s0 %lld ws %lld), got %lld (s0 %lld ws %lld)\n",
                    (long long) ss, (long long) qq, persp, bilinear, (long long) want, (long long) (want >> 9),
                    (long long) (want & 511), (long long) got, (long long) (got >> 9), (long long) (got & 511));
        failures++;
    }
}

static void
check_all(int64_t ss, int64_t qq)
{
    for (int p = 0; p < 2; p++)
        for (int b = 0; b < 2; b++)
            check(ss, qq, p, b);
}

static uint64_t rng = 0x9e3779b97f4a7c15ull;

static uint64_t
rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

/* A random value of about <bits> bits, either sign. */
static int64_t
rnd_bits(int bits)
{
    int64_t v;

    if (bits <= 0)
        return 0;
    if (bits > 52)
        bits = 52;
    v = (int64_t) (rnd() & (((uint64_t) 1 << bits) - 1));
    return (rnd() & 1) ? -v : v;
}

/* ss for which ss * 1024 / qq lies next to target / 2^k. */
static void
near_target(int64_t qq, double target)
{
    const double  c  = target * (double) qq / 1024.0;
    const int64_t s0 = (int64_t) floor(c);

    for (int64_t d = -3; d <= 3; d++)
        check_all(s0 + d, qq);
}

int
main(void)
{
    /* Random magnitudes. */
    for (int i = 0; i < 4000000; i++)
        check_all(rnd_bits((int) (rnd() % 54)), rnd_bits((int) (rnd() % 54)));

    /* Typical: S, T at bit 20 of texels up to 2^11, Q about 1 at bit 30. */
    for (int i = 0; i < 2000000; i++) {
        const int64_t q = ((int64_t) 1 << 30) + rnd_bits(29);

        check_all(rnd_bits(31) * (int64_t) (rnd() % 2048 + 1) / 64, q);
        check_all(rnd_bits(20), q);
    }

    /* Next to every rounding: grid steps of s and of s - 0.5, near 0,
       powers of two and the clamp, for many divisors. */
    for (int i = 0; i < 20000; i++) {
        int64_t qq = rnd_bits(1 + (int) (rnd() % 52));

        if (!qq)
            qq = 1;
        for (int k = -300; k <= 300; k++)
            near_target(qq, k / 256.0);
        for (int k = -60; k <= 21; k++) {
            near_target(qq, ldexp(1.0, k));
            near_target(qq, -ldexp(1.0, k));
            near_target(qq, ldexp(1.0, k) + 0.5);
            near_target(qq, -ldexp(1.0, k) + 0.5);
        }
        near_target(qq, 1048576.0);
        near_target(qq, -1048576.0);
        near_target(qq, 1048575.5);
        near_target(qq, -1048575.5);
    }

    /* Exhaustive small cases. */
    for (int64_t q = -300; q <= 300; q++)
        for (int64_t s = -3000; s <= 3000; s++)
            check_all(s, q);

    printf("Permedia 2 GPU coordinates: %llu checked, %d failures\n", (unsigned long long) checked, failures);
    return failures ? 1 : 0;
}
