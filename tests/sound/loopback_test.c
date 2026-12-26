/* Beige: snd_loopback.h, the ring between a card's output and its ADC: the
   samples come through in order and at the reader's rate, the reader survives
   a stopped writer without replaying, and catches up after not being read. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <beige/snd_loopback.h>

static unsigned checks, failures;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

static snd_loopback_t lb;

int
main(void)
{
    double l;
    double r;
    double prev = -1.0;
    int    bad  = 0;

    /* Nothing written: silence. */
    snd_loopback_read(&lb, 48000, &l, &r);
    CHECK((l == 0.0) && (r == 0.0));

    /* A ramp at 24000 Hz read at 48000 Hz: half steps, in order. */
    lb.rate = 24000;
    for (int i = 0; i < 40000; i++) {
        snd_loopback_write(&lb, i + 1, -(i + 1));
        for (int k = 0; k < 2; k++) {
            snd_loopback_read(&lb, 48000, &l, &r);
            if (l == 0.0) /* before the lag is filled */
                continue;
            if ((prev >= 0.0) && (fabs((l - prev) - 0.5) > 1e-6))
                bad++;
            if (l != -r)
                bad++;
            prev = l;
        }
    }
    CHECK(bad == 0);
    CHECK((40000.0 - prev) < (SND_LOOPBACK_LAG + 2));
    CHECK((40000.0 - prev) > (SND_LOOPBACK_LAG - 2));

    /* The writer stops: the rest is played once, then silence. */
    int n = 0;
    for (int i = 0; i < 20000; i++) {
        snd_loopback_read(&lb, 48000, &l, &r);
        n += (l != 0.0);
    }
    CHECK((n > (2 * SND_LOOPBACK_LAG - 8)) && (n <= (2 * SND_LOOPBACK_LAG)));

    /* Not read for a long time: the next reads are recent samples. */
    for (int i = 0; i < 100000; i++)
        snd_loopback_write(&lb, i, i);
    snd_loopback_read(&lb, 48000, &l, &r);
    CHECK(l >= (100000 - SND_LOOPBACK_LAG - 1));

    return failures ? 1 : 0;
}
