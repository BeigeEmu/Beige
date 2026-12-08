/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Video input from media: files, folders of files, streams and
 *          capture devices, decoded by FFmpeg (built with VINPUT_FFMPEG).
 *          Without FFmpeg every open fails and the port shows its blue
 *          screen.
 *
 *          Files and folders are "broadcast": what they show follows the
 *          emulated time the port asks for (modulo the length of the
 *          whole), whether or not the channel was watched in between, so
 *          a run is repeatable. Streams and capture devices are live:
 *          opened when the channel is tuned, closed when it is left, and
 *          played at the host's pace.
 *
 *          Each source decodes on a thread of its own, started while the
 *          channel is tuned and stopped when it is left. Pictures are
 *          scaled (letterboxed to 4:3) to 720 x 480/576 YUYV there, audio
 *          resampled to 48 kHz stereo.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <beige/vid_vinput.h>

#ifndef VINPUT_FFMPEG

int
vinput_media_available(void)
{
    return 0;
}

vinput_media_t *
vinput_media_open(const char *url, int pal)
{
    (void) url;
    (void) pal;
    return NULL;
}

void
vinput_media_close(vinput_media_t *m)
{
    (void) m;
}

int
vinput_media_has_signal(const vinput_media_t *m)
{
    (void) m;
    return 0;
}

void
vinput_media_activate(vinput_media_t *m, int on)
{
    (void) m;
    (void) on;
}

void
vinput_media_frame(vinput_media_t *m, uint8_t *buf, int width, int lines, uint64_t t_us)
{
    (void) m;
    (void) t_us;
    memset(buf, 0, (size_t) width * 2 * lines);
}

void
vinput_media_picture_off(vinput_media_t *m)
{
    (void) m;
}

void
vinput_media_audio_info(const vinput_media_t *m, int *stereo, int *bilingual)
{
    (void) m;
    *stereo    = 0;
    *bilingual = 0;
}

int
vinput_media_audio(vinput_media_t *m, int16_t *buf, int frames, uint64_t t_us)
{
    (void) m;
    (void) t_us;
    memset(buf, 0, (size_t) frames * 4);
    return frames;
}

#else

#    include <stdarg.h>
#    include <stdlib.h>
#    include <ctype.h>
#    include <dirent.h>
#    include <libavformat/avformat.h>
#    include <libavcodec/avcodec.h>
#    include <libavdevice/avdevice.h>
#    include <libswscale/swscale.h>
#    include <libswresample/swresample.h>
#    include <libavutil/channel_layout.h>
#    include <libavutil/imgutils.h>
#    include <libavutil/time.h>
#    define HAVE_STDARG_H
#    include <beige/beige.h>
#    include <beige/plat.h>
#    include <beige/thread.h>

#    define MEDIA_WIDTH    720
#    define MEDIA_QUEUE    6                 /* decoded pictures held ahead */
#    define MEDIA_ARATE    48000
#    define MEDIA_ARING    (MEDIA_ARATE * 2) /* 2 s of stereo frames */
#    define MEDIA_STILL_US 10000000          /* a picture shows 10 s */

typedef struct {
    char   *path;
    int64_t dur_us;
    int     still;
} media_item_t;

typedef struct {
    int64_t  t;
    uint8_t *yuyv;
} media_pic_t;

struct vinput_media_t {
    char                *url;
    char                *open_url; /* what FFmpeg opens */
    const AVInputFormat *ifmt;     /* a capture device's input format */
    int                  live;
    int                  pal;
    int                  lines;

    media_item_t *items;
    int           n_items;
    int64_t       total_us;
    int           stereo;
    int           bilingual; /* two sound tracks: language 1 on L, 2 on R */

    thread_t *thr;
    mutex_t  *mtx;
    event_t  *wake;
    volatile int stop;
    volatile int failed;
    int          active;

    /* Under mtx: */
    media_pic_t q[MEDIA_QUEUE];
    int         q_head;
    int         q_count;
    uint8_t    *shown;
    int         have_shown;
    int64_t     want_us;
    int         want_valid;
    int         pic_reader; /* the picture is asked for (else sound only: a radio station) */

    int16_t *aring;
    int      a_rd;
    int      a_count;
    int64_t  a_end_us; /* broadcast time just after the last frame queued */
};

#    ifdef ENABLE_VINPUT_MEDIA_LOG
int vinput_media_do_log = ENABLE_VINPUT_MEDIA_LOG;

static void
media_log(const char *fmt, ...)
{
    va_list ap;

    if (vinput_media_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#    else
#        define media_log(fmt, ...)
#    endif

static void
media_black(uint8_t *p, int lines)
{
    for (int i = 0; i < (MEDIA_WIDTH * lines); i++) {
        p[i * 2]     = 16;
        p[i * 2 + 1] = 128;
    }
}

static int
media_ends_with(const char *s, const char *ext)
{
    const size_t ls = strlen(s);
    const size_t le = strlen(ext);

    if (ls < le)
        return 0;
    for (size_t i = 0; i < le; i++) {
        if (tolower((unsigned char) s[ls - le + i]) != tolower((unsigned char) ext[i]))
            return 0;
    }
    return 1;
}

static int
media_is_picture_name(const char *s)
{
    static const char *ext[] = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", NULL };

    for (int i = 0; ext[i]; i++)
        if (media_ends_with(s, ext[i]))
            return 1;
    return 0;
}

static int
media_is_media_name(const char *s)
{
    static const char *ext[] = { ".mp4", ".m4v", ".mov", ".mkv", ".webm", ".avi", ".mpg", ".mpeg", ".m2v",
                                 ".ts", ".m2ts", ".vob", ".flv", ".wmv", ".asf", ".ogv", ".ogg", ".dv",
                                 ".mp3", ".m4a", ".aac", ".ac3", ".wav", ".flac", ".opus", ".wma", ".mka",
                                 ".h264", ".264", ".hevc", NULL };

    if (media_is_picture_name(s))
        return 1;
    for (int i = 0; ext[i]; i++)
        if (media_ends_with(s, ext[i]))
            return 1;
    return 0;
}

static int
media_interrupt(void *opaque)
{
    const vinput_media_t *m = (const vinput_media_t *) opaque;

    return m->stop;
}

/* --- Opening ------------------------------------------------------------- */

static AVFormatContext *
media_open_input(vinput_media_t *m, const char *url, int probe)
{
    AVFormatContext *fc   = avformat_alloc_context();
    AVDictionary    *opts = NULL;

    if (!fc)
        return NULL;
    fc->interrupt_callback.callback = media_interrupt;
    fc->interrupt_callback.opaque   = m;
    if (m->live && !m->ifmt) {
        av_dict_set(&opts, "rw_timeout", "10000000", 0);
        av_dict_set(&opts, "reconnect", "1", 0);
        av_dict_set(&opts, "reconnect_streamed", "1", 0);
    }
    if (m->ifmt)
        av_dict_set(&opts, "rtbufsize", "16M", 0);
    if (avformat_open_input(&fc, url, m->ifmt, &opts) < 0) {
        av_dict_free(&opts);
        return NULL;
    }
    av_dict_free(&opts);
    (void) probe;
    if (avformat_find_stream_info(fc, NULL) < 0) {
        avformat_close_input(&fc);
        return NULL;
    }
    return fc;
}

static int
media_is_still(const AVFormatContext *fc, int vs)
{
    const char *name = fc->iformat ? fc->iformat->name : "";

    if (vs < 0)
        return 0;
    if (strstr(name, "image2") || strstr(name, "_pipe"))
        return 1;
    return 0;
}

/* A file's second sound track (another audio stream than the best one,
   cover art aside), or -1: with one, the channel is bilingual. */
static int
media_second_audio(AVFormatContext *fc, int as)
{
    for (unsigned i = 0; i < fc->nb_streams; i++) {
        if (((int) i != as) && (fc->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO))
            return (int) i;
    }
    return -1;
}

/* Probe a file for the playlist: its length, whether it is a picture. */
static int
media_probe_item(vinput_media_t *m, media_item_t *it)
{
    AVFormatContext *fc = media_open_input(m, it->path, 1);
    int              vs;
    int              as;

    if (!fc)
        return 0;
    vs = av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    as = av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if ((vs < 0) && (as < 0)) {
        avformat_close_input(&fc);
        return 0;
    }
    if (vs >= 0 && (fc->streams[vs]->disposition & AV_DISPOSITION_ATTACHED_PIC) && (as >= 0))
        vs = -1; /* cover art of a sound file */
    it->still = media_is_still(fc, vs);
    if (it->still)
        it->dur_us = MEDIA_STILL_US;
    else if (fc->duration > 0)
        it->dur_us = fc->duration;
    else
        it->dur_us = 0;
    if ((as >= 0) && (fc->streams[as]->codecpar->ch_layout.nb_channels >= 2))
        m->stereo = 1;
    if ((as >= 0) && (media_second_audio(fc, as) >= 0))
        m->bilingual = 1;
    avformat_close_input(&fc);
    return it->dur_us > 0;
}

static int
media_cmp_names(const void *a, const void *b)
{
    return strcmp(*(char *const *) a, *(char *const *) b);
}

static void
media_add_item(vinput_media_t *m, const char *path)
{
    media_item_t it = { 0 };

    it.path = strdup(path);
    if (!media_probe_item(m, &it)) {
        pclog("Video input: %s is not playable, left out\n", path);
        free(it.path);
        return;
    }
    m->items                = realloc(m->items, sizeof(media_item_t) * (m->n_items + 1));
    m->items[m->n_items++] = it;
    m->total_us += it.dur_us;
}

static void
media_add_folder(vinput_media_t *m, const char *dir)
{
    DIR           *d = opendir(dir);
    struct dirent *de;
    char         **names = NULL;
    int            n     = 0;

    if (!d)
        return;
    while ((de = readdir(d))) {
        if ((de->d_name[0] == '.') || !media_is_media_name(de->d_name))
            continue;
        names        = realloc(names, sizeof(char *) * (n + 1));
        names[n]     = malloc(strlen(dir) + strlen(de->d_name) + 2);
        sprintf(names[n], "%s/%s", dir, de->d_name);
        n++;
    }
    closedir(d);
    if (n)
        qsort(names, n, sizeof(char *), media_cmp_names);
    for (int i = 0; i < n; i++) {
        media_add_item(m, names[i]);
        free(names[i]);
    }
    free(names);
}

/* --- Pictures and sound ---------------------------------------------------- */

typedef struct {
    AVFormatContext   *fc;
    AVCodecContext    *vc;
    AVCodecContext    *ac;
    int                vs;
    int                as;
    struct SwsContext *sws;
    int                sws_w, sws_h, sws_fmt, sws_fields;
    SwrContext        *swr;
    /* a bilingual file's second track: decoded to mono into b2, which the
       first track's samples take their right channel from */
    int                as2;
    AVCodecContext    *ac2;
    SwrContext        *swr2;
    int16_t           *b2;
    int                b2_n;
    AVFrame           *frame;
    AVPacket          *pkt;
    int64_t            base_us; /* broadcast time of the item's time 0 */
    int64_t            start;   /* the stream's start time, us */
    /* live pacing */
    int64_t            clock_pts;
    int64_t            clock_wall;
} media_dec_t;

static AVCodecContext *
media_open_codec(AVFormatContext *fc, int s)
{
    const AVCodec  *codec;
    AVCodecContext *c;

    if (s < 0)
        return NULL;
    codec = avcodec_find_decoder(fc->streams[s]->codecpar->codec_id);
    if (!codec)
        return NULL;
    c = avcodec_alloc_context3(codec);
    if (!c)
        return NULL;
    if ((avcodec_parameters_to_context(c, fc->streams[s]->codecpar) < 0) || (avcodec_open2(c, codec, NULL) < 0)) {
        avcodec_free_context(&c);
        return NULL;
    }
    c->pkt_timebase = fc->streams[s]->time_base;
    return c;
}

static void
media_dec_close(media_dec_t *d)
{
    sws_freeContext(d->sws);
    swr_free(&d->swr);
    avcodec_free_context(&d->vc);
    avcodec_free_context(&d->ac);
    swr_free(&d->swr2);
    avcodec_free_context(&d->ac2);
    free(d->b2);
    av_frame_free(&d->frame);
    av_packet_free(&d->pkt);
    if (d->fc)
        avformat_close_input(&d->fc);
    memset(d, 0, sizeof(media_dec_t));
}

static int
media_dec_open(vinput_media_t *m, media_dec_t *d, const char *url)
{
    memset(d, 0, sizeof(media_dec_t));
    d->fc = media_open_input(m, url, 0);
    if (!d->fc)
        return 0;
    d->vs = av_find_best_stream(d->fc, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    d->as = av_find_best_stream(d->fc, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if ((d->vs >= 0) && (d->fc->streams[d->vs]->disposition & AV_DISPOSITION_ATTACHED_PIC) && (d->as >= 0))
        d->vs = -1;
    d->vc = media_open_codec(d->fc, d->vs);
    d->ac = media_open_codec(d->fc, d->as);
    if (!d->vc)
        d->vs = -1;
    if (!d->ac)
        d->as = -1;
    d->as2 = (d->as >= 0) ? media_second_audio(d->fc, d->as) : -1;
    if (d->as2 >= 0) {
        d->ac2 = media_open_codec(d->fc, d->as2);
        d->b2  = d->ac2 ? calloc(MEDIA_ARATE * 2, sizeof(int16_t)) : NULL;
        if (!d->ac2 || !d->b2)
            d->as2 = -1;
        else
            m->bilingual = 1;
    }
    if ((d->vs < 0) && (d->as < 0)) {
        media_dec_close(d);
        return 0;
    }
    for (unsigned i = 0; i < d->fc->nb_streams; i++)
        d->fc->streams[i]->discard = ((int) i == d->vs || (int) i == d->as || (int) i == d->as2) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    if ((d->as >= 0) && (d->ac->ch_layout.nb_channels >= 2))
        m->stereo = 1;
    d->start      = (d->fc->start_time != AV_NOPTS_VALUE) ? d->fc->start_time : 0;
    d->frame      = av_frame_alloc();
    d->pkt        = av_packet_alloc();
    d->clock_pts  = AV_NOPTS_VALUE;
    return 1;
}

static int64_t
media_frame_us(media_dec_t *d, int s, const AVFrame *f)
{
    int64_t pts = f->best_effort_timestamp;

    if (pts == AV_NOPTS_VALUE)
        pts = f->pts;
    if (pts == AV_NOPTS_VALUE)
        return AV_NOPTS_VALUE;
    return av_rescale_q(pts, d->fc->streams[s]->time_base, AV_TIME_BASE_Q) - d->start;
}

/* Scale a picture into a 720 x lines YUYV frame, letterboxed to 4:3. */
static void
media_scale(vinput_media_t *m, media_dec_t *d, const AVFrame *f, uint8_t *dst)
{
    const AVRational sar = av_guess_sample_aspect_ratio(d->fc, d->fc->streams[d->vs], (AVFrame *) f);
    double           dar = (double) f->width / (double) f->height;
    int              w   = MEDIA_WIDTH;
    int              h   = m->lines;
    int              x0, y0;
    uint8_t         *data[4];
    int              stride[4] = { MEDIA_WIDTH * 2, 0, 0, 0 };
    int              fields;

    if (sar.num > 0 && sar.den > 0)
        dar *= (double) sar.num / (double) sar.den;
    if (dar > (4.0 / 3.0) + 0.01)
        h = ((int) (m->lines * (4.0 / 3.0) / dar)) & ~1;
    else if (dar < (4.0 / 3.0) - 0.01)
        w = ((int) (MEDIA_WIDTH * dar / (4.0 / 3.0))) & ~1;
    if (w < 2)
        w = 2;
    if (h < 2)
        h = 2;
    x0 = ((MEDIA_WIDTH - w) / 2) & ~1;
    y0 = ((m->lines - h) / 2) & ~1; /* even: the fields keep their parity */

    /* An interlaced picture scaled to another height has each field scaled
       on its own into the lines of the same parity: scaling the frame whole
       would blend the two fields' moments. */
    fields = (f->flags & AV_FRAME_FLAG_INTERLACED) && (f->height != h) && !(f->height & 1) && !(h & 1);
    if (!d->sws || (d->sws_w != f->width) || (d->sws_h != f->height) || (d->sws_fmt != f->format) || (d->sws_fields != fields)) {
        const int full = (f->color_range == AVCOL_RANGE_JPEG) || (f->format == AV_PIX_FMT_YUVJ420P) || (f->format == AV_PIX_FMT_YUVJ422P) || (f->format == AV_PIX_FMT_YUVJ444P);
        const int cs   = (f->colorspace == AVCOL_SPC_BT709) ? SWS_CS_ITU709 : SWS_CS_ITU601;

        sws_freeContext(d->sws);
        d->sws = sws_getContext(f->width, fields ? (f->height / 2) : f->height, f->format, w, fields ? (h / 2) : h, AV_PIX_FMT_YUYV422, SWS_BICUBIC, NULL, NULL, NULL);
        if (!d->sws)
            return;
        sws_setColorspaceDetails(d->sws, sws_getCoefficients(cs), full, sws_getCoefficients(SWS_CS_ITU601), 0, 0, 1 << 16, 1 << 16);
        d->sws_w   = f->width;
        d->sws_h   = f->height;
        d->sws_fmt = f->format;
        d->sws_fields = fields;
    }
    media_black(dst, m->lines);
    data[0] = dst + ((size_t) y0 * MEDIA_WIDTH + x0) * 2;
    data[1] = data[2] = data[3] = NULL;
    if (fields) {
        for (int p = 0; p < 2; p++) {
            const uint8_t *src[4];
            int            sstride[4];
            uint8_t       *dst2[4] = { data[0] + (size_t) p * MEDIA_WIDTH * 2, NULL, NULL, NULL };
            int            dstride[4] = { MEDIA_WIDTH * 4, 0, 0, 0 };

            /* every other line of each plane (subsampled chroma lines
               alternate between the fields as the luma lines do) */
            for (int k = 0; k < 4; k++) {
                src[k]     = f->data[k] ? (f->data[k] + (size_t) p * f->linesize[k]) : NULL;
                sstride[k] = f->linesize[k] * 2;
            }
            sws_scale(d->sws, src, sstride, 0, f->height / 2, dst2, dstride);
        }
    } else
        sws_scale(d->sws, (const uint8_t *const *) f->data, f->linesize, 0, f->height, data, stride);
}

/* Wait until the picture queue has room (or the source must reposition):
   returns 0 to go on, 1 if stopping, 2 if the wanted time moved away. */
static int
media_wait_room(vinput_media_t *m, int64_t t)
{
    for (;;) {
        int full;
        int moved = 0;

        if (m->stop)
            return 1;
        thread_wait_mutex(m->mtx);
        full = (m->q_count >= MEDIA_QUEUE);
        if (!m->live && m->want_valid && (t != AV_NOPTS_VALUE)) {
            /* far behind what is wanted, or the time went back */
            if ((t + 2000000 < m->want_us) || (t > m->want_us + 5000000))
                moved = 1;
        }
        thread_release_mutex(m->mtx);
        if (moved)
            return 2;
        /* with nobody reading pictures (a radio station's sound) the
           oldest is dropped instead of waiting */
        if (!full || m->live || !m->pic_reader)
            return 0;
        thread_wait_event(m->wake, 20);
        thread_reset_event(m->wake);
    }
}

static void
media_push_pic(vinput_media_t *m, media_dec_t *d, const AVFrame *f, int64_t t)
{
    media_pic_t *p;
    uint8_t     *buf;

    thread_wait_mutex(m->mtx);
    if (m->q_count >= MEDIA_QUEUE) { /* live: drop the oldest */
        m->q_head = (m->q_head + 1) % MEDIA_QUEUE;
        m->q_count--;
    }
    p   = &m->q[(m->q_head + m->q_count) % MEDIA_QUEUE];
    buf = p->yuyv;
    thread_release_mutex(m->mtx);

    media_scale(m, d, f, buf);

    thread_wait_mutex(m->mtx);
    p->t = t;
    m->q_count++;
    thread_release_mutex(m->mtx);
}

static void
media_push_audio(vinput_media_t *m, media_dec_t *d, const AVFrame *f, int64_t t)
{
    int16_t  tmp[MEDIA_ARATE / 5 * 2];
    uint8_t *out = (uint8_t *) tmp;
    int      n;

    if (!d->swr) {
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        AVChannelLayout mono   = AV_CHANNEL_LAYOUT_MONO;

        if (swr_alloc_set_opts2(&d->swr, (d->as2 >= 0) ? &mono : &stereo, AV_SAMPLE_FMT_S16, MEDIA_ARATE, &f->ch_layout, f->format, f->sample_rate, 0, NULL) < 0)
            return;
        if (swr_init(d->swr) < 0) {
            swr_free(&d->swr);
            return;
        }
    }
    n = swr_convert(d->swr, &out, MEDIA_ARATE / 5, (const uint8_t **) f->extended_data, f->nb_samples);
    if (n <= 0)
        return;
    if (d->as2 >= 0) {
        /* bilingual: track 1 on L, track 2 (from b2) on R */
        int k = (n < d->b2_n) ? n : d->b2_n;

        for (int i = n - 1; i >= 0; i--) {
            tmp[i * 2]     = tmp[i];
            tmp[i * 2 + 1] = 0;
        }
        for (int i = 0; i < k; i++)
            tmp[i * 2 + 1] = d->b2[i];
        memmove(d->b2, d->b2 + k, (size_t) (d->b2_n - k) * sizeof(int16_t));
        d->b2_n -= k;
    }

    thread_wait_mutex(m->mtx);
    if (!m->live && (t != AV_NOPTS_VALUE)) {
        /* follow the stream's time: a gap is silence, an overlap restarts */
        const int64_t gap = t - m->a_end_us;

        if ((m->a_count == 0) || (gap < -100000) || (gap > 1000000)) {
            m->a_rd    = 0;
            m->a_count = 0;
            m->a_end_us = t;
        } else if (gap > 20000) {
            int sil = (int) (gap * MEDIA_ARATE / 1000000);

            while (sil-- > 0 && m->a_count < MEDIA_ARING) {
                const int w = (m->a_rd + m->a_count) % MEDIA_ARING;

                m->aring[w * 2] = m->aring[w * 2 + 1] = 0;
                m->a_count++;
            }
            m->a_end_us = t;
        }
    }
    for (int i = 0; i < n; i++) {
        int w;

        if (m->a_count >= MEDIA_ARING) {
            m->a_rd = (m->a_rd + 1) % MEDIA_ARING;
            m->a_count--;
        }
        w               = (m->a_rd + m->a_count) % MEDIA_ARING;
        m->aring[w * 2]     = tmp[i * 2];
        m->aring[w * 2 + 1] = tmp[i * 2 + 1];
        m->a_count++;
    }
    m->a_end_us += (int64_t) n * 1000000 / MEDIA_ARATE;
    thread_release_mutex(m->mtx);
}

/* A bilingual file's second track: mono at 48 kHz into b2 (2 s; the oldest
   goes when the first track falls behind). */
static void
media_push_audio2(media_dec_t *d, AVPacket *pkt, int64_t from_us)
{
    int16_t  tmp[MEDIA_ARATE / 5];
    uint8_t *out = (uint8_t *) tmp;

    avcodec_send_packet(d->ac2, pkt);
    while (avcodec_receive_frame(d->ac2, d->frame) >= 0) {
        const int64_t rel = media_frame_us(d, d->as2, d->frame);
        int           n;

        if ((rel != AV_NOPTS_VALUE) && (d->base_us + rel < from_us - 50000)) {
            av_frame_unref(d->frame);
            continue; /* before the point sought, as the first track */
        }
        if (!d->swr2) {
            AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;

            if ((swr_alloc_set_opts2(&d->swr2, &mono, AV_SAMPLE_FMT_S16, MEDIA_ARATE, &d->frame->ch_layout, d->frame->format, d->frame->sample_rate, 0, NULL) < 0) || (swr_init(d->swr2) < 0)) {
                swr_free(&d->swr2);
                av_frame_unref(d->frame);
                continue;
            }
        }
        n = swr_convert(d->swr2, &out, MEDIA_ARATE / 5, (const uint8_t **) d->frame->extended_data, d->frame->nb_samples);
        av_frame_unref(d->frame);
        if (n <= 0)
            continue;
        if (d->b2_n + n > MEDIA_ARATE * 2) {
            const int drop = d->b2_n + n - MEDIA_ARATE * 2;

            memmove(d->b2, d->b2 + drop, (size_t) (d->b2_n - drop) * sizeof(int16_t));
            d->b2_n -= drop;
        }
        memcpy(d->b2 + d->b2_n, tmp, (size_t) n * sizeof(int16_t));
        d->b2_n += n;
    }
}

/* Live sources are played at the host's pace: wait for a frame's time. */
static void
media_pace(vinput_media_t *m, media_dec_t *d, int64_t t)
{
    int64_t now;
    int64_t due;

    if (t == AV_NOPTS_VALUE)
        return;
    now = av_gettime_relative();
    if (d->clock_pts == AV_NOPTS_VALUE) {
        d->clock_pts  = t;
        d->clock_wall = now;
        return;
    }
    due = d->clock_wall + (t - d->clock_pts);
    if ((due - now > 2000000) || (now - due > 2000000)) { /* a jump: start again */
        d->clock_pts  = t;
        d->clock_wall = now;
        return;
    }
    while (!m->stop && (due - now > 0)) {
        av_usleep((unsigned) ((due - now > 20000) ? 20000 : (due - now)));
        now = av_gettime_relative();
    }
}

/* Decode until the end of the input, a stop or a reposition.
   Returns 0 at the end, 1 on stop, 2 on reposition. */
static int
media_decode(vinput_media_t *m, media_dec_t *d, int64_t from_us, int64_t limit_us)
{
    int ret;

    for (;;) {
        if (m->stop)
            return 1;
        ret = av_read_frame(d->fc, d->pkt);
        if (ret < 0) {
            if (d->vc)
                avcodec_send_packet(d->vc, NULL);
            if (d->ac)
                avcodec_send_packet(d->ac, NULL);
        } else if ((d->as2 >= 0) && (d->pkt->stream_index == d->as2)) {
            media_push_audio2(d, d->pkt, m->live ? INT64_MIN + 50000 : from_us);
            av_packet_unref(d->pkt);
            continue;
        } else if ((d->pkt->stream_index != d->vs) && (d->pkt->stream_index != d->as)) {
            av_packet_unref(d->pkt);
            continue;
        }

        for (int s = 0; s < 2; s++) {
            AVCodecContext *c  = s ? d->ac : d->vc;
            const int       si = s ? d->as : d->vs;

            if (!c || ((ret >= 0) && (d->pkt->stream_index != si)))
                continue;
            if (ret >= 0)
                avcodec_send_packet(c, d->pkt);
            while (avcodec_receive_frame(c, d->frame) >= 0) {
                const int64_t rel = media_frame_us(d, si, d->frame);
                int64_t       t   = (rel == AV_NOPTS_VALUE) ? AV_NOPTS_VALUE : d->base_us + rel;
                int           w;

                if (!m->live && (limit_us > 0) && (rel != AV_NOPTS_VALUE) && (rel >= limit_us)) {
                    av_frame_unref(d->frame);
                    continue; /* past the item's length */
                }
                if (m->live) {
                    media_pace(m, d, rel);
                    if (m->stop) {
                        av_frame_unref(d->frame);
                        av_packet_unref(d->pkt);
                        return 1;
                    }
                } else if ((t != AV_NOPTS_VALUE) && (t < from_us - 50000) && !s) {
                    av_frame_unref(d->frame);
                    continue; /* before the point sought */
                }
                if (s) {
                    if (m->live || (t == AV_NOPTS_VALUE) || (t >= from_us - 50000))
                        media_push_audio(m, d, d->frame, t);
                } else {
                    w = media_wait_room(m, t);
                    if (w) {
                        av_frame_unref(d->frame);
                        av_packet_unref(d->pkt);
                        return w;
                    }
                    if (m->pic_reader)
                        media_push_pic(m, d, d->frame, t);
                    m->failed = 0;
                }
                av_frame_unref(d->frame);
            }
        }
        if (ret < 0)
            return 0;
        av_packet_unref(d->pkt);

        /* sound only (no picture stream, or nobody reading pictures):
           keep within a second of the wanted time */
        if ((!d->vc || !m->pic_reader) && !m->live) {
            for (;;) {
                int ahead;
                int moved;

                if (m->stop)
                    return 1;
                thread_wait_mutex(m->mtx);
                ahead = m->want_valid && (m->a_end_us > m->want_us + 1000000);
                /* only once there is sound: before the first, a_end_us means nothing */
                moved = m->want_valid && m->a_count && ((m->a_end_us + 2000000 < m->want_us) || (m->a_end_us > m->want_us + 5000000));
                thread_release_mutex(m->mtx);
                if (moved)
                    return 2;
                if (!ahead)
                    break;
                thread_wait_event(m->wake, 20);
                thread_reset_event(m->wake);
            }
        }
    }
}

static void
media_flush(vinput_media_t *m)
{
    thread_wait_mutex(m->mtx);
    m->q_count  = 0;
    m->a_count  = 0;
    m->a_rd     = 0;
    m->a_end_us = 0;
    thread_release_mutex(m->mtx);
}

static void
media_thread_live(vinput_media_t *m)
{
    media_dec_t d;

    while (!m->stop) {
        if (!media_dec_open(m, &d, m->open_url)) {
            if (!m->stop) {
                pclog("Video input: cannot open %s\n", m->url);
                m->failed = 1;
            }
            for (int i = 0; (i < 100) && !m->stop; i++)
                av_usleep(20000);
            continue;
        }
        media_log("Video input: %s opened (%s)\n", m->url, d.fc->iformat->name);
        m->failed = 0;
        media_decode(m, &d, 0, 0);
        media_dec_close(&d);
        if (!m->stop)
            pclog("Video input: %s ended, opening it again\n", m->url);
        for (int i = 0; (i < 50) && !m->stop; i++)
            av_usleep(20000);
    }
}

static void
media_thread_playlist(vinput_media_t *m)
{
    media_dec_t d;
    int64_t     pos;

    /* wait for the port to say what time it is */
    for (;;) {
        int valid;

        if (m->stop)
            return;
        thread_wait_mutex(m->mtx);
        valid = m->want_valid;
        pos   = m->want_us;
        thread_release_mutex(m->mtx);
        if (valid)
            break;
        thread_wait_event(m->wake, 20);
        thread_reset_event(m->wake);
    }

    while (!m->stop) {
        const int64_t loop  = (pos >= 0) ? (pos / m->total_us) : 0;
        int64_t       off   = (pos >= 0) ? (pos % m->total_us) : 0;
        int64_t       start = 0;
        int           i;
        int           r;

        for (i = 0; i < m->n_items - 1; i++) {
            if (off < start + m->items[i].dur_us)
                break;
            start += m->items[i].dur_us;
        }
        off -= start;

        if (!media_dec_open(m, &d, m->items[i].path)) {
            pclog("Video input: cannot open %s\n", m->items[i].path);
            pos = loop * m->total_us + start + m->items[i].dur_us;
            for (int k = 0; (k < 25) && !m->stop; k++)
                av_usleep(20000);
            continue;
        }
        d.base_us = loop * m->total_us + start;
        if ((off > 500000) && !m->items[i].still) {
            const int64_t ts = d.start + off;

            avformat_seek_file(d.fc, -1, INT64_MIN, ts, ts, 0);
        }
        media_log("Video input: %s at %lli ms\n", m->items[i].path, (long long) (off / 1000));
        r = media_decode(m, &d, d.base_us + off, m->items[i].dur_us);
        media_dec_close(&d);
        if (r == 1)
            break;
        if (r == 2) {
            media_flush(m);
            thread_wait_mutex(m->mtx);
            pos = m->want_us;
            thread_release_mutex(m->mtx);
            continue;
        }
        /* the next item, at its start */
        pos = loop * m->total_us + start + m->items[i].dur_us;
        if (pos < 0)
            pos = 0;
    }
}

static void
media_thread(void *param)
{
    vinput_media_t *m = (vinput_media_t *) param;

    if (m->live)
        media_thread_live(m);
    else
        media_thread_playlist(m);
}

/* --- The API ------------------------------------------------------------- */

int
vinput_media_available(void)
{
    return 1;
}

vinput_media_t *
vinput_media_open(const char *url, int pal)
{
    static int      registered = 0;
    vinput_media_t *m;

    if (!url || !url[0])
        return NULL;
    if (!registered) {
        avdevice_register_all();
        avformat_network_init();
        av_log_set_level(AV_LOG_ERROR);
        registered = 1;
    }

    m        = calloc(1, sizeof(vinput_media_t));
    m->url   = strdup(url);
    m->pal   = pal;
    m->lines = pal ? 576 : 480;

    if (!strncmp(url, "dshow:", 6) || !strncmp(url, "v4l2:", 5)) {
        const char *dev = strchr(url, ':') + 1;

        m->live     = 1;
        m->ifmt     = av_find_input_format((url[0] == 'd') ? "dshow" : "video4linux2");
        m->open_url = strdup(dev);
        if (!m->ifmt) {
            pclog("Video input: no %s input in this build\n", (url[0] == 'd') ? "DirectShow" : "V4L2");
            vinput_media_close(m);
            return NULL;
        }
    } else if (strstr(url, "://") && strncmp(url, "file://", 7)) {
        m->live     = 1;
        m->open_url = strdup(url);
    } else {
        const char *path = strncmp(url, "file://", 7) ? url : (url + 7);

        m->open_url = strdup(path);
        if (plat_dir_check((char *) path))
            media_add_folder(m, path);
        else
            media_add_item(m, path);
        if (!m->n_items || (m->total_us <= 0)) {
            vinput_media_close(m);
            return NULL;
        }
        media_log("Video input: %s, %i item(s), %lli s\n", url, m->n_items, (long long) (m->total_us / 1000000));
    }

    m->mtx  = thread_create_mutex();
    m->wake = thread_create_event();
    for (int i = 0; i < MEDIA_QUEUE; i++)
        m->q[i].yuyv = malloc(MEDIA_WIDTH * 2 * m->lines);
    m->shown = malloc(MEDIA_WIDTH * 2 * m->lines);
    media_black(m->shown, m->lines);
    m->aring = calloc(MEDIA_ARING * 2, sizeof(int16_t));
    return m;
}

void
vinput_media_activate(vinput_media_t *m, int on)
{
    if (!m || (on == m->active))
        return;
    m->active = on;
    if (on) {
        m->stop = 0;
        media_flush(m);
        thread_wait_mutex(m->mtx);
        m->want_valid = 0;
        m->pic_reader = 0;
        m->have_shown = 0;
        media_black(m->shown, m->lines);
        thread_release_mutex(m->mtx);
        m->thr = thread_create(media_thread, m);
    } else if (m->thr) {
        m->stop = 1;
        thread_set_event(m->wake);
        thread_wait(m->thr);
        m->thr = NULL;
        media_flush(m);
    }
}

void
vinput_media_close(vinput_media_t *m)
{
    if (!m)
        return;
    vinput_media_activate(m, 0);
    for (int i = 0; i < m->n_items; i++)
        free(m->items[i].path);
    free(m->items);
    for (int i = 0; i < MEDIA_QUEUE; i++)
        free(m->q[i].yuyv);
    free(m->shown);
    free(m->aring);
    if (m->wake)
        thread_destroy_event(m->wake);
    if (m->mtx)
        thread_close_mutex(m->mtx);
    free(m->open_url);
    free(m->url);
    free(m);
}

int
vinput_media_has_signal(const vinput_media_t *m)
{
    return m && !m->failed;
}

void
vinput_media_frame(vinput_media_t *m, uint8_t *buf, int width, int lines, uint64_t t_us)
{
    const size_t size = (size_t) MEDIA_WIDTH * 2 * m->lines;
    int          took = 0;

    if ((width != MEDIA_WIDTH) || (lines != m->lines)) {
        memset(buf, 0, (size_t) width * 2 * lines);
        return;
    }

    thread_wait_mutex(m->mtx);
    m->pic_reader = 1;
    if (!m->live) {
        m->want_us    = (int64_t) t_us;
        m->want_valid = 1;
    }
    while (m->q_count) {
        media_pic_t *p = &m->q[m->q_head];
        uint8_t     *t;

        if (!m->live && (p->t != AV_NOPTS_VALUE) && (p->t > (int64_t) t_us + 10000))
            break;
        t          = m->shown;
        m->shown   = p->yuyv;
        p->yuyv    = t;
        m->q_head  = (m->q_head + 1) % MEDIA_QUEUE;
        m->q_count--;
        took       = 1;
    }
    if (took)
        m->have_shown = 1;
    memcpy(buf, m->shown, size);
    thread_release_mutex(m->mtx);
    if (took || !m->live)
        thread_set_event(m->wake);
}

/* The port no longer shows this source's picture (the decoder switched
   inputs) but its sound may still be used, as a tuner's while a composite
   picture shows: from now on the sound keeps the time and pictures are
   dropped, as for a radio station, until the picture is asked for again */
void
vinput_media_picture_off(vinput_media_t *m)
{
    if (!m)
        return;
    thread_wait_mutex(m->mtx);
    m->pic_reader = 0;
    thread_release_mutex(m->mtx);
    thread_set_event(m->wake);
}

void
vinput_media_audio_info(const vinput_media_t *m, int *stereo, int *bilingual)
{
    *stereo    = m ? m->stereo : 0;
    *bilingual = m ? m->bilingual : 0;
}

int
vinput_media_audio(vinput_media_t *m, int16_t *buf, int frames, uint64_t t_us)
{
    int i = 0;

    thread_wait_mutex(m->mtx);
    if (!m->live && !m->pic_reader) {
        /* sound only: the sound says what time it is */
        const int first = !m->want_valid;

        m->want_us    = (int64_t) t_us;
        m->want_valid = 1;
        if (first)
            thread_set_event(m->wake);
    }
    if (!m->live && m->a_count) {
        /* line the ring up with the time asked for */
        const int64_t rd_us = m->a_end_us - (int64_t) m->a_count * 1000000 / MEDIA_ARATE;
        const int64_t d     = (int64_t) t_us - rd_us;

        if (d > 40000) {
            int skip = (int) (d * MEDIA_ARATE / 1000000);

            if (skip > m->a_count)
                skip = m->a_count;
            m->a_rd = (m->a_rd + skip) % MEDIA_ARING;
            m->a_count -= skip;
        } else if (d < -40000) {
            int sil = (int) (-d * MEDIA_ARATE / 1000000);

            for (; (i < frames) && sil; i++, sil--)
                buf[i * 2] = buf[i * 2 + 1] = 0;
        }
    } else if (m->live && (m->a_count > MEDIA_ARATE / 2)) {
        /* keep the delay of a live source short */
        const int skip = m->a_count - MEDIA_ARATE / 5;

        m->a_rd = (m->a_rd + skip) % MEDIA_ARING;
        m->a_count -= skip;
    }
    for (; (i < frames) && m->a_count; i++) {
        buf[i * 2]     = m->aring[m->a_rd * 2];
        buf[i * 2 + 1] = m->aring[m->a_rd * 2 + 1];
        m->a_rd        = (m->a_rd + 1) % MEDIA_ARING;
        m->a_count--;
    }
    thread_release_mutex(m->mtx);
    for (; i < frames; i++)
        buf[i * 2] = buf[i * 2 + 1] = 0;
    return frames;
}

#endif
