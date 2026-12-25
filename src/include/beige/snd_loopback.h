/*
 * Beige    A free, cross-platform x86 system emulator, forked from 86Box.
 *
 *          A short stereo ring from one sound stream to another: what a
 *          card plays, taken by its own ADC (a mixer's record loopback), or
 *          what comes in at the ADC's pins, heard on the output. The two
 *          sides run at their own rates; the reader stays a little behind
 *          the writer and reads silence once the writer has stopped.
 */
#ifndef SOUND_LOOPBACK_H
#define SOUND_LOOPBACK_H

#define SND_LOOPBACK_LEN 8192 /* frames, a power of two */
#define SND_LOOPBACK_LAG 1024 /* frames the reader starts behind */

typedef struct snd_loopback_t {
    float    ring[SND_LOOPBACK_LEN][2];
    uint64_t wr;
    double   rd;
    int      rate;    /* the writer's, frames a second */
    int      running; /* the reader has caught up with a running writer */
} snd_loopback_t;

static inline void
snd_loopback_write(snd_loopback_t *lb, double l, double r)
{
    float *f = lb->ring[lb->wr & (SND_LOOPBACK_LEN - 1)];

    f[0] = (float) l;
    f[1] = (float) r;
    lb->wr++;
}

/* The next frame for a reader at out_rate, linearly interpolated. */
static inline void
snd_loopback_read(snd_loopback_t *lb, int out_rate, double *l, double *r)
{
    const uint64_t wr = lb->wr;

    *l = *r = 0.0;
    if ((lb->rate <= 0) || (out_rate <= 0))
        return;

    if (lb->running && (((lb->rd + 1.0) >= (double) wr) || (((double) wr - lb->rd) > (SND_LOOPBACK_LEN / 2))))
        lb->running = 0;
    if (!lb->running) {
        /* Wait for new frames, so that a stopped writer is not replayed. */
        if (lb->rd < (double) wr) {
            if (((double) wr - lb->rd) > (SND_LOOPBACK_LEN / 2))
                lb->rd = (double) (wr - SND_LOOPBACK_LAG);
            if (((double) wr - lb->rd) < SND_LOOPBACK_LAG)
                return;
            lb->running = 1;
        } else
            return;
    }

    const uint64_t i  = (uint64_t) lb->rd;
    const double   fr = lb->rd - (double) i;
    const float   *a  = lb->ring[i & (SND_LOOPBACK_LEN - 1)];
    const float   *b  = lb->ring[(i + 1) & (SND_LOOPBACK_LEN - 1)];

    *l = a[0] + ((b[0] - a[0]) * fr);
    *r = a[1] + ((b[1] - a[1]) * fr);
    lb->rd += (double) lb->rate / (double) out_rate;
}

#endif /*SOUND_LOOPBACK_H*/
