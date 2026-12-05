/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the S3 Savage GPU lane's shared arithmetic
 *          (vid_s3_savage_gpu_math.h): the software binary64 the Vulkan
 *          kernel uses against the host's hardware doubles -- add,
 *          subtract, multiply, divide and the conversions, on special
 *          values (zeros, subnormals, infinities, NaN, overflow and
 *          underflow edges) and millions of random operands -- and the
 *          level of detail's log2 series run on the software doubles
 *          against the same series on hardware doubles, which is what the
 *          lane's exceptions table is built from. Bit for bit.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../../src/video/vid_s3_savage_gpu_math.h"

extern float savage_test_log2_soft(float x);

static int      failures;
static uint64_t rng = 0x9e3779b97f4a7c15ULL;

static uint64_t
rnd64(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static uint64_t
dbits(double d)
{
    uint64_t u;
    memcpy(&u, &d, 8);
    return u;
}

static double
bitsd(uint64_t u)
{
    double d;
    memcpy(&d, &u, 8);
    return d;
}

static uint32_t
fbits(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static float
bitsf(uint32_t u)
{
    float f;
    memcpy(&f, &u, 4);
    return f;
}

/* Hardware NaN payloads are x86's; the kernel's NaNs only have to be NaNs
   of the same quietness where x86 keeps the operand's -- compare exactly
   but for that. */
static int
same64(uint64_t a, uint64_t b)
{
    return a == b;
}

static void
check2(const char *op, uint64_t a, uint64_t b, uint64_t soft, uint64_t hard)
{
    if (!same64(soft, hard)) {
        if (failures < 30)
            fprintf(stderr, "%s(%016llx, %016llx): soft %016llx, hardware %016llx\n", op, (unsigned long long) a,
                    (unsigned long long) b, (unsigned long long) soft, (unsigned long long) hard);
        failures++;
    }
}

static void
test_pair(uint64_t a, uint64_t b)
{
    double x = bitsd(a), y = bitsd(b);
    volatile double r;

    r = x + y;
    check2("add", a, b, sf64_add(a, b), dbits(r));
    r = x - y;
    check2("sub", a, b, sf64_sub(a, b), dbits(r));
    r = x * y;
    check2("mul", a, b, sf64_mul(a, b), dbits(r));
    r = x / y;
    check2("div", a, b, sf64_div(a, b), dbits(r));
}

/* an operand: random bits, or a random value near a few exponents that
   make the cases (same exponent, subnormal, near overflow) */
static uint64_t
operand(void)
{
    uint64_t r = rnd64();

    switch (rnd64() & 7) {
        case 0:
            return r;
        case 1: /* subnormal */
            return (r & 0x800fffffffffffffULL);
        case 2: /* near 1 */
            return (r & 0x800fffffffffffffULL) | (0x3fe0000000000000ULL + ((rnd64() & 3) << 52));
        case 3: /* screen-like float values */
            {
                float f = (float) ((int) (rnd64() % 4096) - 2048) + (float) (rnd64() & 0xffff) / 65536.0f;
                double d = f;
                return dbits(d);
            }
        case 4: /* near overflow */
            return (r & 0x800fffffffffffffULL) | 0x7fe0000000000000ULL;
        case 5: /* short mantissas: exact sums and ties */
            return r & 0xfff0000000000000ULL ? (r & 0xffffff0000000000ULL) : r;
        default:
            return (r & 0x800fffffffffffffULL) | ((uint64_t) (0x3ff + (int) (rnd64() % 200) - 100) << 52);
    }
}

int
main(int argc, char **argv)
{
    static const uint64_t special[] = {
        0x0000000000000000ULL, 0x8000000000000000ULL, 0x0000000000000001ULL, 0x8000000000000001ULL,
        0x000fffffffffffffULL, 0x0010000000000000ULL, 0x3ff0000000000000ULL, 0xbff0000000000000ULL,
        0x7fefffffffffffffULL, 0xffefffffffffffffULL, 0x7ff0000000000000ULL, 0xfff0000000000000ULL,
        0x7ff8000000000000ULL, 0x3fe0000000000000ULL, 0x4000000000000000ULL, 0x3ff0000000000001ULL,
        0x3cb0000000000000ULL, 0x3ca0000000000000ULL, 0x001fffffffffffffULL, 0x4340000000000000ULL
    };
    long     n = (argc > 1) ? atol(argv[1]) : 3000000;
    int      ns = (int) (sizeof(special) / sizeof(special[0]));
    uint32_t step;

    for (int i = 0; i < ns; i++)
        for (int j = 0; j < ns; j++)
            test_pair(special[i], special[j]);
    for (long i = 0; i < n; i++)
        test_pair(operand(), operand());
    printf("binary64 add/sub/mul/div: %ld random pairs\n", n);

    /* conversions: every float exponent, random mantissas */
    for (long i = 0; i < n; i++) {
        uint32_t u = (uint32_t) rnd64();
        float    f = bitsf(u);
        double   d = f;
        uint64_t s = sf64_from_f32(f);

        if ((s != dbits(d)) && !(isnan(d) && isnan(bitsd(s)))) {
            if (failures < 30)
                fprintf(stderr, "from_f32(%08x): %016llx, hardware %016llx\n", u, (unsigned long long) s,
                        (unsigned long long) dbits(d));
            failures++;
        }
    }
    for (long i = 0; i < n; i++) {
        uint64_t a = operand();
        volatile float h = (float) bitsd(a);
        float    s = sf64_to_f32(a);

        if (fbits(s) != fbits(h)) {
            if (failures < 30)
                fprintf(stderr, "to_f32(%016llx): %08x, hardware %08x\n", (unsigned long long) a, fbits(s), fbits(h));
            failures++;
        }
    }
    for (long i = 0; i < n; i++) {
        int32_t v = (int32_t) rnd64();
        double  d = v;

        if ((i & 1))
            v >>= (int) (rnd64() & 31);
        d = v;
        if (sf64_from_i32(v) != dbits(d)) {
            if (failures < 30)
                fprintf(stderr, "from_i32(%d)\n", v);
            failures++;
        }
    }
    printf("conversions: %ld each\n", n);

    /* The log2 series, soft against hardware: every 97th positive float,
       every subnormal near the bottom and the floats around 1 and 2. */
    step = (argc > 2) ? (uint32_t) atol(argv[2]) : 97;
    {
        long checked = 0;

        for (uint32_t u = 1; u < 0x7f800000u; u += step) {
            float f = bitsf(u);

            if (fbits(savage_test_log2_soft(f)) != fbits(sg_log2_base(f))) {
                if (failures < 30)
                    fprintf(stderr, "log2_base(%08x): soft %08x, hardware %08x\n", u, fbits(savage_test_log2_soft(f)),
                            fbits(sg_log2_base(f)));
                failures++;
            }
            checked++;
        }
        for (uint32_t u = 0x3f700000u; u < 0x40100000u; u++) {
            float f = bitsf(u);

            if (fbits(savage_test_log2_soft(f)) != fbits(sg_log2_base(f))) {
                if (failures < 30)
                    fprintf(stderr, "log2_base(%08x): soft %08x, hardware %08x\n", u, fbits(savage_test_log2_soft(f)),
                            fbits(sg_log2_base(f)));
                failures++;
            }
            checked++;
        }
        printf("log2 series: %ld floats\n", checked);
    }

    /* x86 conversions */
    {
        static const float fs[] = { 0.0f, -0.0f, 1.5f, -1.5f, 2147483520.0f, 2147483648.0f, -2147483648.0f,
                                    4294967296.0f, -3e9f, 1e19f, -1e19f, 9.3e18f };
        for (int i = 0; i < (int) (sizeof(fs) / sizeof(fs[0])); i++) {
            volatile float v = fs[i];
            int32_t  hi = (int32_t) (int64_t) 0;
            uint32_t hu;

            /* what gcc emits for (int) and (uint32_t) on x86-64 */
            __asm__("cvttss2si %1, %0" : "=r"(hi) : "x"((float) v));
            {
                int64_t t;
                __asm__("cvttss2si %1, %0" : "=r"(t) : "x"((float) v));
                hu = (uint32_t) t;
            }
            if ((sg_f2i(v) != hi) || (sg_f2u(v) != hu)) {
                fprintf(stderr, "f2i/f2u(%g): %d/%u, hardware %d/%u\n", (double) v, sg_f2i(v), sg_f2u(v), hi, hu);
                failures++;
            }
        }
        {
            volatile float nan = bitsf(0x7fc00000u);
            if ((sg_f2i(nan) != (int32_t) 0x80000000u) || (sg_f2u(nan) != 0u)) {
                fprintf(stderr, "f2i/f2u(NaN)\n");
                failures++;
            }
        }
    }

    if (failures)
        printf("%d failures\n", failures);
    else
        printf("all passed\n");
    return failures ? 1 : 0;
}
