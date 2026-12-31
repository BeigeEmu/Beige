/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A video source for the capture ports of video cards: what a
 *          camera or a VCR would feed the Voodoo3 3500 TV's decoder, the
 *          CL-GD5446 V-Port or the S3 LPB, and what a TV card's tuner and
 *          sockets receive. Interlaced ITU-R BT.601 video, 720 active
 *          pixels, 480 (NTSC, 59.94 fields/s) or 576 (PAL, 50 fields/s)
 *          active lines, as YUYV 4:2:2.
 *
 *          A vinput_t is the port: its standard, its field timing and the
 *          frame now being sent. What fills the frame is a source
 *          (vinput_src_t), opened from a "URL":
 *            bars:      75% colour bars over a grey ramp, with a white box
 *                       that moves one step a frame (so a capture visibly
 *                       runs, and both fields of a frame show it at the
 *                       same place); a 1 kHz tone.
 *            testcard:  a grid, a circle, bars and a grey scale.
 *            blue:      a blue screen ("no signal" of a VCR).
 *            black:     black.
 *            snow:      noise, as an empty channel shows; no sync.
 *            *.yuv/.raw whole frames of YUYV 4:2:2 at the standard's size,
 *                       played in a loop (one frame makes a still); read
 *                       into memory at open, up to 64 MB.
 *            anything else: a file, folder, stream or device opened
 *                       through FFmpeg (vid_vinput_media.c), if built in;
 *                       otherwise the blue screen.
 *          A card's own options (vin_source, vin_standard, vin_file) open
 *          one; a TV card switches between the sources of its channels
 *          (vinput_set_source()).
 *
 *          Time: frames counted since the port opened. A source is drawn
 *          for the port's time, so a file "broadcasts" while no one
 *          watches: tuning back to it finds it further on.
 *
 *          The cards own the timing: each runs a timer at the field rate
 *          while a source is attached, calls vinput_next_field() and reads
 *          the field's lines. With no source (the default) nothing runs.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/plat.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>
#include <beige/vid_vbi.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#define VINPUT_WIDTH     720
#define VINPUT_FILE_MAX  (64 << 20)

enum {
    VSRC_BARS = 0,
    VSRC_TESTCARD,
    VSRC_BLUE,
    VSRC_BLACK,
    VSRC_SNOW,
    VSRC_RAW,
    VSRC_MEDIA
};

struct vinput_src_t {
    int      kind;
    int      pal;
    uint32_t seed;

    uint8_t *file;
    uint32_t file_frames;
    int      file_lines;

    vinput_media_t *media;
    int             users; /* Beige: the picture and the sound may both use it */
    vbi_svc_t      *vbi;   /* teletext / captions in its blanking interval */
};

struct vinput_t {
    int      source;
    int      pal;
    int      lines; /* frame lines */
    int      field;
    uint32_t frame;
    uint8_t *buf; /* the current frame, YUYV */

    vinput_src_t *own; /* opened from the card's options */
    vinput_src_t *cur; /* what is sent */

    vbi_gen_t       *vbi_gen; /* where the port is in its source's VBI services */
    const vbi_svc_t *vbi_svc; /* the services it was in */
    vinput_vbi_t     vbi;     /* the current field's */
    vinput_vbi_t     vbi_prev; /* the field before it */
};

#ifdef ENABLE_VINPUT_LOG
int vinput_do_log = ENABLE_VINPUT_LOG;

static void
vinput_log(const char *fmt, ...)
{
    va_list ap;

    if (vinput_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define vinput_log(fmt, ...)
#endif

/* BT.601 studio range from R'G'B' 0-255. */
void
vinput_rgb_to_yuv(int r, int g, int b, uint8_t *y, uint8_t *u, uint8_t *v)
{
    *y = (uint8_t) (16 + ((67316 * r + 132154 * g + 25665 * b + 131072) >> 18));
    *u = (uint8_t) (128 + ((-38856 * r - 76283 * g + 115139 * b + 131072) >> 18));
    *v = (uint8_t) (128 + ((115139 * r - 96414 * g - 18725 * b + 131072) >> 18));
}

static void
vinput_fill(uint8_t *line, int x0, int x1, uint8_t y, uint8_t u, uint8_t v)
{
    if (x1 > VINPUT_WIDTH)
        x1 = VINPUT_WIDTH;
    for (int x = (x0 < 0 ? 0 : x0) & ~1; x < x1; x += 2) {
        line[x * 2]     = y;
        line[x * 2 + 1] = u;
        line[x * 2 + 2] = y;
        line[x * 2 + 3] = v;
    }
}

static void
vinput_fill_frame(uint8_t *buf, int lines, uint8_t y, uint8_t u, uint8_t v)
{
    for (int l = 0; l < lines; l++)
        vinput_fill(buf + l * VINPUT_WIDTH * 2, 0, VINPUT_WIDTH, y, u, v);
}

static void
vinput_draw_bars(uint8_t *buf, int lines, uint32_t frame)
{
    /* 75% bars: white, yellow, cyan, green, magenta, red, blue */
    static const uint8_t bars[7][3] = {
        { 191, 191, 191 }, { 191, 191, 0 }, { 0, 191, 191 }, { 0, 191, 0 },
        { 191, 0, 191 },   { 191, 0, 0 },   { 0, 0, 191 }
    };
    const int stride = VINPUT_WIDTH * 2;
    const int bar_h  = (lines * 2) / 3;
    const int box    = lines / 6;
    const int span   = VINPUT_WIDTH - box;
    int       pos    = (int) ((frame * 8) % (uint32_t) (span * 2));
    uint8_t   y, u, v;

    if (pos > span)
        pos = span * 2 - pos;
    pos &= ~1;

    for (int l = 0; l < lines; l++) {
        uint8_t *line = buf + l * stride;

        if (l < bar_h) {
            for (int b = 0; b < 7; b++) {
                vinput_rgb_to_yuv(bars[b][0], bars[b][1], bars[b][2], &y, &u, &v);
                vinput_fill(line, (VINPUT_WIDTH * b) / 7, (VINPUT_WIDTH * (b + 1)) / 7, y, u, v);
            }
        } else {
            /* a grey ramp, black to white, with the box on it */
            for (int x = 0; x < VINPUT_WIDTH; x += 2) {
                const uint8_t g = (uint8_t) (16 + (x * 219) / VINPUT_WIDTH);

                vinput_fill(line, x, x + 2, g, 128, 128);
            }
            if ((l >= (bar_h + (lines - bar_h - box) / 2)) && (l < (bar_h + (lines - bar_h + box) / 2))) {
                vinput_fill(line, pos, pos + box, 235, 128, 128);
                vinput_fill(line, pos + 4, pos + box - 4, 41, 240, 110); /* blue inside */
            }
        }
    }
}

/* A test card of our own: a grey field with a white grid, a circle, a band
   of colour bars, a grey scale and a frame counter strip. */
static void
vinput_draw_testcard(uint8_t *buf, int lines, uint32_t frame)
{
    static const uint8_t bars[6][3] = {
        { 191, 191, 0 }, { 0, 191, 191 }, { 0, 191, 0 }, { 191, 0, 191 }, { 191, 0, 0 }, { 0, 0, 191 }
    };
    const int stride = VINPUT_WIDTH * 2;
    const int cx     = VINPUT_WIDTH / 2;
    const int cy     = lines / 2;
    const int r      = (lines * 4) / 10;
    const int cell   = lines / 12;
    uint8_t   y, u, v;

    for (int l = 0; l < lines; l++) {
        uint8_t  *line = buf + l * stride;
        const int dy   = l - cy;
        /* pixels are 0.9 lines wide in 4:3 BT.601 (NTSC) / 1.07 (PAL): near enough round */
        const int in_circle_l = (dy * dy) <= (r * r);

        vinput_fill(line, 0, VINPUT_WIDTH, 126, 128, 128);
        for (int x = 0; x < VINPUT_WIDTH; x += 2) {
            const int dx    = (x - cx) * 9 / 10;
            const int d2    = dx * dx + dy * dy;
            const int grid  = ((x % (cell * 2)) < 2) || ((l % cell) == 0);
            const int ring  = (d2 >= (r - 2) * (r - 2)) && (d2 <= r * r);

            if (in_circle_l && (d2 < (r - 2) * (r - 2))) {
                if ((l >= cy - cell) && (l < cy)) {
                    const int b = ((x - (cx - r)) * 6) / (2 * r);

                    if ((b >= 0) && (b < 6)) {
                        vinput_rgb_to_yuv(bars[b][0], bars[b][1], bars[b][2], &y, &u, &v);
                        vinput_fill(line, x, x + 2, y, u, v);
                        continue;
                    }
                } else if ((l >= cy) && (l < cy + cell)) {
                    const int s = ((x - (cx - r)) * 6) / (2 * r);

                    vinput_fill(line, x, x + 2, (uint8_t) (16 + ((s < 0 ? 0 : (s > 5 ? 5 : s)) * 219) / 5), 128, 128);
                    continue;
                } else if ((l >= cy + cell) && (l < cy + cell + cell / 2)) {
                    /* the strip that runs: a moving dark block */
                    const int p = (int) ((frame * 4) % (uint32_t) (2 * r));

                    vinput_fill(line, x, x + 2, ((x - (cx - r)) / 16 == p / 16) ? 16 : 180, 128, 128);
                    continue;
                }
                vinput_fill(line, x, x + 2, 90, 128, 128);
            }
            if (ring || grid)
                vinput_fill(line, x, x + 2, 235, 128, 128);
        }
    }
}

static void
vinput_draw_snow(uint8_t *buf, int lines, uint32_t *seed)
{
    uint32_t s = *seed;

    for (int i = 0; i < VINPUT_WIDTH * lines; i++) {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        buf[i * 2]     = (uint8_t) (16 + ((s & 0xff) * 219) / 255);
        buf[i * 2 + 1] = (uint8_t) (120 + ((s >> 8) & 0x0f));
    }
    *seed = s;
}

/* --- Sources ------------------------------------------------------------- */

static int
vinput_ends_with(const char *s, const char *ext)
{
    const size_t ls = strlen(s);
    const size_t le = strlen(ext);

    if (ls < le)
        return 0;
    for (size_t i = 0; i < le; i++) {
        char c = s[ls - le + i];

        if ((c >= 'A') && (c <= 'Z'))
            c += 32;
        if (c != ext[i])
            return 0;
    }
    return 1;
}

static void
vinput_load_raw(vinput_src_t *src, const char *fn)
{
    const int      lines = src->pal ? 576 : 480;
    const uint32_t size  = VINPUT_WIDTH * 2 * lines;
    FILE          *fp;
    long           len;

    fp = plat_fopen(fn, "rb");
    if (!fp) {
        pclog("Video input: cannot open %s\n", fn);
        return;
    }
    fseek(fp, 0, SEEK_END);
    len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (len > VINPUT_FILE_MAX)
        len = VINPUT_FILE_MAX;
    src->file_frames = (len > 0) ? ((uint32_t) len / size) : 0;
    if (!src->file_frames) {
        pclog("Video input: %s holds no whole %ix%i YUYV frame\n", fn, VINPUT_WIDTH, lines);
        fclose(fp);
        return;
    }
    src->file       = malloc((size_t) src->file_frames * size);
    src->file_lines = lines;
    if (src->file && (fread(src->file, size, src->file_frames, fp) != src->file_frames)) {
        free(src->file);
        src->file = NULL;
    }
    fclose(fp);
    vinput_log("Video input: %s, %u frames\n", fn, src->file_frames);
}

vinput_src_t *
vinput_src_open(const char *url, int pal)
{
    vinput_src_t *src = calloc(1, sizeof(vinput_src_t));

    src->pal  = pal;
    src->seed = 0x12345678u;

    if (!url || !url[0] || !strcmp(url, "bars:"))
        src->kind = VSRC_BARS;
    else if (!strcmp(url, "testcard:"))
        src->kind = VSRC_TESTCARD;
    else if (!strcmp(url, "blue:"))
        src->kind = VSRC_BLUE;
    else if (!strcmp(url, "black:"))
        src->kind = VSRC_BLACK;
    else if (!strcmp(url, "snow:"))
        src->kind = VSRC_SNOW;
    else if (vinput_ends_with(url, ".yuv") || vinput_ends_with(url, ".raw")) {
        src->kind = VSRC_RAW;
        vinput_load_raw(src, url);
        if (!src->file)
            src->kind = VSRC_BLUE;
    } else {
        src->kind  = VSRC_MEDIA;
        src->media = vinput_media_open(url, pal);
        if (!src->media) {
            pclog("Video input: cannot open %s, showing a blue screen\n", url);
            src->kind = VSRC_BLUE;
        }
    }
    /* a picture carries the built-in VBI services until a channel list
       says otherwise (vinput_src_set_vbi()) */
    if ((src->kind != VSRC_BLUE) && (src->kind != VSRC_BLACK) && (src->kind != VSRC_SNOW))
        src->vbi = vbi_svc_open(NULL, NULL, NULL);
    return src;
}

void
vinput_src_set_vbi(vinput_src_t *src, const char *name, const char *teletext, const char *captions)
{
    if (!src || (src->kind == VSRC_BLUE) || (src->kind == VSRC_SNOW))
        return;
    vbi_svc_close(src->vbi);
    src->vbi = vbi_svc_open(name, teletext, captions);
}

void
vinput_src_close(vinput_src_t *src)
{
    if (!src)
        return;
    if (src->media)
        vinput_media_close(src->media);
    vbi_svc_close(src->vbi);
    free(src->file);
    free(src);
}

int
vinput_src_has_signal(const vinput_src_t *src)
{
    if (!src || (src->kind == VSRC_SNOW))
        return 0;
    if (src->kind == VSRC_MEDIA)
        return vinput_media_has_signal(src->media);
    return 1;
}

void
vinput_src_activate(vinput_src_t *src, int on)
{
    if (!src)
        return;
    if (on) {
        if (src->users++ == 0 && src->media)
            vinput_media_activate(src->media, 1);
    } else if (src->users > 0) {
        if (--src->users == 0 && src->media)
            vinput_media_activate(src->media, 0);
    }
}

void
vinput_src_audio_info(const vinput_src_t *src, int *stereo, int *bilingual)
{
    *stereo    = 0;
    *bilingual = 0;
    if (src && src->media)
        vinput_media_audio_info(src->media, stereo, bilingual);
    else if (src && (src->kind == VSRC_BARS))
        *stereo = 1;
}

/* Audio at 48 kHz, stereo frames (L, R; for a bilingual source language 1
   on L and 2 on R), for the frames that follow the source's last call. */
int
vinput_src_audio(vinput_src_t *src, int16_t *buf, int frames, uint64_t t_us)
{
    if (!src) {
        memset(buf, 0, frames * 4);
        return frames;
    }
    if (src->media)
        return vinput_media_audio(src->media, buf, frames, t_us);
    if (src->kind == VSRC_BARS) {
        /* 1 kHz at -20 dBFS, left and right */
        const uint64_t t0 = (t_us * 48000) / 1000000;

        for (int i = 0; i < frames; i++) {
            const int16_t s = (int16_t) (3277.0 * sin(2.0 * M_PI * 1000.0 * (double) (t0 + i) / 48000.0));

            buf[i * 2]     = s;
            buf[i * 2 + 1] = s;
        }
        return frames;
    }
    memset(buf, 0, frames * 4);
    return frames;
}

static void
vinput_src_frame(vinput_src_t *src, uint8_t *buf, int lines, uint32_t frame, uint64_t t_us)
{
    switch (src->kind) {
        case VSRC_BARS:
            vinput_draw_bars(buf, lines, frame);
            break;
        case VSRC_TESTCARD:
            vinput_draw_testcard(buf, lines, frame);
            break;
        case VSRC_BLUE:
            vinput_fill_frame(buf, lines, 41, 240, 110);
            break;
        case VSRC_SNOW:
            vinput_draw_snow(buf, lines, &src->seed);
            break;
        case VSRC_RAW:
            if (src->file_lines == lines) {
                const uint32_t size = VINPUT_WIDTH * 2 * lines;

                memcpy(buf, src->file + (frame % src->file_frames) * size, size);
            } else
                vinput_fill_frame(buf, lines, 41, 240, 110);
            break;
        case VSRC_MEDIA:
            vinput_media_frame(src->media, buf, VINPUT_WIDTH, lines, t_us);
            break;
        case VSRC_BLACK:
        default:
            vinput_fill_frame(buf, lines, 16, 128, 128);
            break;
    }
}

/* --- The port ------------------------------------------------------------ */

uint64_t
vinput_time_us(const vinput_t *vin)
{
    return vin->pal ? ((uint64_t) vin->frame * 40000) : (((uint64_t) vin->frame * 1001000) / 30);
}

static void
vinput_render(vinput_t *vin)
{
    if (vin->cur)
        vinput_src_frame(vin->cur, vin->buf, vin->lines, vin->frame, vinput_time_us(vin));
    else
        vinput_fill_frame(vin->buf, vin->lines, 16, 128, 128);
}

static vinput_t *
vinput_alloc(int pal)
{
    vinput_t *vin = calloc(1, sizeof(vinput_t));

    vin->pal   = !!pal;
    vin->lines = vin->pal ? 576 : 480;
    vin->buf   = calloc(VINPUT_WIDTH * 2, vin->lines);
    vin->vbi_gen = vbi_gen_new();
    return vin;
}

vinput_t *
vinput_init(void)
{
    const int source = device_get_config_int("vin_source");
    vinput_t *vin;

    if ((source != VINPUT_BARS) && (source != VINPUT_FILE))
        return NULL;

    vin         = vinput_alloc(device_get_config_int("vin_standard"));
    vin->source = source;
    if (source == VINPUT_FILE) {
        const char *fn = device_get_config_string("vin_file");

        vin->own = vinput_src_open((fn && fn[0]) ? fn : "bars:", vin->pal);
        if (vin->own->kind == VSRC_BLUE) {
            /* as before: a file that cannot be read gives the test pattern */
            vinput_src_close(vin->own);
            vin->own = vinput_src_open("bars:", vin->pal);
        }
    } else
        vin->own = vinput_src_open("bars:", vin->pal);
    vin->cur = vin->own;
    vinput_render(vin);

    return vin;
}

vinput_t *
vinput_init_port(int pal)
{
    vinput_t *vin = vinput_alloc(pal);

    vin->source = VINPUT_BARS;
    vinput_render(vin);
    return vin;
}

void
vinput_set_source(vinput_t *vin, vinput_src_t *src)
{
    if (vin->cur == src)
        return;
    if (vin->cur && vin->cur->media)
        vinput_media_picture_off(vin->cur->media);
    if (vin->cur && (vin->cur != vin->own))
        vinput_src_activate(vin->cur, 0);
    vin->cur = src;
    if (src)
        vinput_src_activate(src, 1);
    vinput_render(vin);
}

vinput_src_t *
vinput_get_source(const vinput_t *vin)
{
    return vin->cur;
}

int
vinput_has_signal(const vinput_t *vin)
{
    return vin->cur && vinput_src_has_signal(vin->cur);
}

int
vinput_is_snow(const vinput_t *vin)
{
    return vin->cur && (vin->cur->kind == VSRC_SNOW);
}

void
vinput_close(vinput_t *vin)
{
    if (!vin)
        return;
    vinput_src_close(vin->own);
    vbi_gen_free(vin->vbi_gen);
    free(vin->buf);
    free(vin);
}

int
vinput_is_pal(const vinput_t *vin)
{
    return vin->pal;
}

int
vinput_width(UNUSED(const vinput_t *vin))
{
    return VINPUT_WIDTH;
}

int
vinput_field_lines(const vinput_t *vin)
{
    return vin->lines >> 1;
}

double
vinput_field_period(const vinput_t *vin)
{
    return vin->pal ? 20000.0 : (1001000.0 / 60.0);
}

void
vinput_next_field(vinput_t *vin)
{
    if (!vin->field)
        vin->field = 1;
    else {
        vin->field = 0;
        vin->frame++;
        vinput_render(vin);
    }

    /* the field's blanking interval: the source's services, if it has a
       picture now */
    {
        const vbi_svc_t *svc = (vin->cur && vinput_src_has_signal(vin->cur)) ? vin->cur->vbi : NULL;

        if (svc != vin->vbi_svc) {
            vbi_gen_reset(vin->vbi_gen);
            vin->vbi_svc = svc;
        }
        vin->vbi_prev = vin->vbi;
        vbi_gen_field(vin->vbi_gen, svc, vin->pal, vin->field, &vin->vbi);
    }
}

const vinput_vbi_t *
vinput_vbi(const vinput_t *vin)
{
    return &vin->vbi;
}

int
vinput_vbi_raw(const vinput_t *vin, int prev, int line, uint8_t *out, int n, double rate_hz, double t0_us, int blank,
               int white)
{
    return vbi_raw_line(prev ? &vin->vbi_prev : &vin->vbi, vin->pal, line, out, n, rate_hz, t0_us, blank, white);
}

int
vinput_field(const vinput_t *vin)
{
    return vin->field;
}

const uint8_t *
vinput_line(const vinput_t *vin, int line)
{
    if (line < 0)
        line = 0;
    else if (line >= (vin->lines >> 1))
        line = (vin->lines >> 1) - 1;
    return vin->buf + ((line << 1) + vin->field) * VINPUT_WIDTH * 2;
}

/* The bar as the Bt848's (from 86Box): 9 lines, 28 levels darker, 4 lines
   further down each field. */
const uint8_t *
vinput_line_hum(const vinput_t *vin, int line, uint8_t *buf)
{
    const uint8_t *src = vinput_line(vin, line);
    const unsigned n   = (unsigned) vin->lines >> 1;
    const unsigned bar = ((vin->frame * 2u + (unsigned) vin->field) * 4u) % n;

    if (!vinput_is_snow(vin) || (line < 0) || (((((unsigned) line) + n - bar) % n) >= 9u))
        return src;
    for (int x = 0; x < VINPUT_WIDTH * 2; x += 2) {
        buf[x]     = (src[x] > (16 + 28)) ? (uint8_t) (src[x] - 28) : 16;
        buf[x + 1] = src[x + 1];
    }
    return buf;
}
