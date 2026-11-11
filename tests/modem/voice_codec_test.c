/*
 * Beige: the modems' voice codecs (src/char/modem_voice.c): mu-law and
 * A-law, the rate converter, and Rockwell ADPCM pinned to what vgetty's
 * rockwell.c -- which matches Rockwell's own coder -- makes of the same
 * signal.  (Voice calls over Beige ISP's telephone network are tested in its
 * own project, BeigeEmu/Beige-ISP.)
 *
 * No test framework; non-zero on failure.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/modem_voice.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

/* --------------------------------------------------------------- helpers */

static int  failures;
static char last_tone[128]; /* what loudest() measured last, shown with a failure */

static void
check(const char *what, int ok)
{
    if (!ok)
        failures++;
    printf("  %-66s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok && last_tone[0])
        printf("      (%s)\n", last_tone);
    last_tone[0] = '\0';
    fflush(stdout);
}

/* How much of a frequency is in a signal: Goertzel's power, normalised. */
static double
tone_level(const int16_t *s, size_t n, double rate, double hz)
{
    const double c = 2.0 * cos(2.0 * M_PI * hz / rate);
    double       q1 = 0.0, q2 = 0.0;

    if (n == 0)
        return 0.0;
    for (size_t i = 0; i < n; i++) {
        const double q0 = c * q1 - q2 + s[i];

        q2 = q1;
        q1 = q0;
    }
    return sqrt(q1 * q1 + q2 * q2 - c * q1 * q2) / (double) n;
}

/* The frequency, of a few, that is loudest -- and by how much. */
static double
loudest(const int16_t *s, size_t n, double rate, const double *hz, int k, double *margin)
{
    double best = 0.0, second = 0.0, f = 0.0;

    for (int i = 0; i < k; i++) {
        const double l = tone_level(s, n, rate, hz[i]);

        if (l > best) {
            second = best;
            best   = l;
            f      = hz[i];
        } else if (l > second)
            second = l;
    }
    if (margin != NULL)
        *margin = (second > 0.0) ? (best / second) : 1e9;
    snprintf(last_tone, sizeof(last_tone), "%zu samples, loudest %.0f Hz at %.1f, next %.1f", n, f, best, second);
    return f;
}

static uint32_t
crc32(const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *) p;
    uint32_t       c = 0xffffffffu;

    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}

/* ------------------------------------------------------------- the codecs */

/* A DTMF pair, noise, and loud stretches that reach the coder's clips. */
static void
test_signal(int16_t *s, int n)
{
    unsigned rng = 1;

    for (int i = 0; i < n; i++) {
        double v = 7000.0 * sin(2 * M_PI * 697.0 * i / 7200.0) + 7000.0 * sin(2 * M_PI * 1336.0 * i / 7200.0);

        rng = rng * 1103515245u + 12345u;
        v += (double) ((int) ((rng >> 16) & 0x7ff) - 1024);
        if ((i % 1800) < 120)
            v *= 3.0;
        if (v > 32767.0)
            v = 32767.0;
        if (v < -32768.0)
            v = -32768.0;
        s[i] = (int16_t) v;
    }
}

static void
codec_tests(void)
{
    /* What vgetty's rockwell.c makes of test_signal(7200 samples): coded
       bytes, and the samples decoded from them (as little-endian int16). */
    static const struct {
        int      bps;
        size_t   bytes;
        uint32_t enc, dec;
    } pinned[] = {
        { 2, 1800, 0xb16a751c, 0xaa9c7e3b },
        { 3, 2700, 0x08136fa4, 0xfcbc9bd4 },
        { 4, 3600, 0xae67508d, 0xe24f9129 }
    };
    static int16_t sig[7200], dec[7200];
    static uint8_t enc[7200];
    char           what[96];

    printf("== the codecs ==\n");
    test_signal(sig, 7200);
    for (int k = 0; k < 3; k++) {
        rv_adpcm_t s;
        size_t     n, d;

        rv_adpcm_init(&s, pinned[k].bps);
        n = rv_adpcm_encode(&s, sig, 7200, enc, sizeof(enc));
        n += rv_adpcm_flush(&s, enc + n, sizeof(enc) - n);
        snprintf(what, sizeof(what), "Rockwell ADPCM, %d bits: coded as Rockwell codes it", pinned[k].bps);
        check(what, (n == pinned[k].bytes) && (crc32(enc, n) == pinned[k].enc));
        rv_adpcm_init(&s, pinned[k].bps);
        d = rv_adpcm_decode(&s, enc, n, dec, 7200);
        snprintf(what, sizeof(what), "...and decoded as Rockwell decodes it");
        check(what, (d == 7200) && (crc32(dec, d * 2) == pinned[k].dec));
    }
    {
        /* A tone through 4-bit ADPCM is still that tone. */
        static const double hz[] = { 500, 1000, 1500, 2000 };
        double              margin;
        rv_adpcm_t          s;

        for (int i = 0; i < 7200; i++)
            sig[i] = (int16_t) (10000.0 * sin(2 * M_PI * 1000.0 * i / 7200.0));
        rv_adpcm_init(&s, 4);
        (void) rv_adpcm_encode(&s, sig, 7200, enc, sizeof(enc));
        rv_adpcm_init(&s, 4);
        (void) rv_adpcm_decode(&s, enc, 3600, dec, 7200);
        check("a 1 kHz tone through 4-bit ADPCM is 1 kHz", (loudest(dec + 400, 6800, 7200, hz, 4, &margin) == 1000) && (margin > 10));
    }
    {
        int worst = 0;

        for (int x = -32768; x <= 32767; x += 7) {
            const int e = abs(voice_ulaw_decode(voice_ulaw_encode((int16_t) x)) - x);

            if (e > (abs(x) / 16 + 16))
                worst = 1;
        }
        check("mu-law: every level comes back within its step", !worst && (voice_ulaw_decode(voice_ulaw_encode(0)) == 0));
        worst = 0;
        for (int x = -32768; x <= 32767; x += 7) {
            const int e = abs(voice_alaw_decode(voice_alaw_encode((int16_t) x)) - x);

            if (e > (abs(x) / 16 + 16))
                worst = 1;
        }
        check("A-law: every level comes back within its step", !worst && (voice_alaw_encode(0) == 0xd5) &&
                                                                (voice_alaw_encode(-1) == 0x55));
    }
    {
        static const double hz[] = { 300, 440, 600 };
        voice_resampler_t   r;
        static int16_t      out[9000];
        double              margin;
        size_t              n;

        for (int i = 0; i < 7200; i++)
            sig[i] = (int16_t) (10000.0 * sin(2 * M_PI * 440.0 * i / 7200.0));
        voice_resampler_init(&r, 7200, 8000);
        n = voice_resample(&r, sig, 7200, out, 9000);
        check("7200 Hz to 8000 Hz: a second is a second", (n >= 7995) && (n <= 8000));
        check("...and 440 Hz is still 440 Hz", (loudest(out, n, 8000, hz, 3, &margin) == 440) && (margin > 10));
    }
}

int
main(void)
{
    codec_tests();
    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "all checks passed", failures, (failures == 1) ? "" : "s");
    return failures ? 1 : 0;
}
