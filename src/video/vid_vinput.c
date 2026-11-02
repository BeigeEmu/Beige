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
 *          CL-GD5446 V-Port or the S3 LPB. Interlaced ITU-R BT.601 video,
 *          720 active pixels, 480 (NTSC, 59.94 fields/s) or 576 (PAL,
 *          50 fields/s) active lines, as YUYV 4:2:2.
 *
 *          The test pattern is 75% colour bars over a grey ramp, with a
 *          white box that moves one step a frame (so a capture visibly
 *          runs, and both fields of a frame show it at the same place).
 *          A raw file holds whole frames of YUYV 4:2:2 at the standard's
 *          size, played in a loop (one frame makes a still); it is read
 *          into memory at start, up to 64 MB.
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
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/plat.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>

#define VINPUT_WIDTH     720
#define VINPUT_FILE_MAX  (64 << 20)

struct vinput_t {
    int      source;
    int      pal;
    int      lines; /* frame lines */
    int      field;
    uint32_t frame;
    uint8_t *buf; /* the current frame, YUYV */

    uint8_t *file;
    uint32_t file_frames;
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
static void
vinput_rgb_to_yuv(int r, int g, int b, uint8_t *y, uint8_t *u, uint8_t *v)
{
    *y = (uint8_t) (16 + ((67316 * r + 132154 * g + 25665 * b + 131072) >> 18));
    *u = (uint8_t) (128 + ((-38856 * r - 76283 * g + 115139 * b + 131072) >> 18));
    *v = (uint8_t) (128 + ((115139 * r - 96414 * g - 18725 * b + 131072) >> 18));
}

static void
vinput_fill(uint8_t *line, int x0, int x1, uint8_t y, uint8_t u, uint8_t v)
{
    for (int x = x0 & ~1; x < x1; x += 2) {
        line[x * 2]     = y;
        line[x * 2 + 1] = u;
        line[x * 2 + 2] = y;
        line[x * 2 + 3] = v;
    }
}

static void
vinput_draw_bars(vinput_t *vin)
{
    /* 75% bars: white, yellow, cyan, green, magenta, red, blue */
    static const uint8_t bars[7][3] = {
        { 191, 191, 191 }, { 191, 191, 0 }, { 0, 191, 191 }, { 0, 191, 0 },
        { 191, 0, 191 },   { 191, 0, 0 },   { 0, 0, 191 }
    };
    const int stride = VINPUT_WIDTH * 2;
    const int bar_h  = (vin->lines * 2) / 3;
    const int box    = vin->lines / 6;
    const int span   = VINPUT_WIDTH - box;
    int       pos    = (int) ((vin->frame * 8) % (uint32_t) (span * 2));
    uint8_t   y, u, v;

    if (pos > span)
        pos = span * 2 - pos;
    pos &= ~1;

    for (int l = 0; l < vin->lines; l++) {
        uint8_t *line = vin->buf + l * stride;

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
            if ((l >= (bar_h + (vin->lines - bar_h - box) / 2)) && (l < (bar_h + (vin->lines - bar_h + box) / 2))) {
                vinput_fill(line, pos, pos + box, 235, 128, 128);
                vinput_fill(line, pos + 4, pos + box - 4, 41, 240, 110); /* blue inside */
            }
        }
    }
}

static void
vinput_render(vinput_t *vin)
{
    const uint32_t size = VINPUT_WIDTH * 2 * vin->lines;

    if ((vin->source == VINPUT_FILE) && vin->file)
        memcpy(vin->buf, vin->file + (vin->frame % vin->file_frames) * size, size);
    else
        vinput_draw_bars(vin);
}

static void
vinput_load_file(vinput_t *vin, const char *fn)
{
    const uint32_t size = VINPUT_WIDTH * 2 * vin->lines;
    FILE          *fp;
    long           len;

    if (!fn || !fn[0])
        return;
    fp = plat_fopen(fn, "rb");
    if (!fp) {
        pclog("Video input: cannot open %s, showing the test pattern\n", fn);
        return;
    }
    fseek(fp, 0, SEEK_END);
    len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (len > VINPUT_FILE_MAX)
        len = VINPUT_FILE_MAX;
    vin->file_frames = (len > 0) ? ((uint32_t) len / size) : 0;
    if (!vin->file_frames) {
        pclog("Video input: %s holds no whole %ix%i YUYV frame, showing the test pattern\n",
              fn, VINPUT_WIDTH, vin->lines);
        fclose(fp);
        return;
    }
    vin->file = malloc((size_t) vin->file_frames * size);
    if (vin->file && (fread(vin->file, size, vin->file_frames, fp) != vin->file_frames)) {
        free(vin->file);
        vin->file = NULL;
    }
    fclose(fp);
    vinput_log("Video input: %s, %u frames\n", fn, vin->file_frames);
}

vinput_t *
vinput_init(void)
{
    const int source = device_get_config_int("vin_source");
    vinput_t *vin;

    if ((source != VINPUT_BARS) && (source != VINPUT_FILE))
        return NULL;

    vin         = calloc(1, sizeof(vinput_t));
    vin->source = source;
    vin->pal    = !!device_get_config_int("vin_standard");
    vin->lines  = vin->pal ? 576 : 480;
    vin->buf    = calloc(VINPUT_WIDTH * 2, vin->lines);
    if (source == VINPUT_FILE)
        vinput_load_file(vin, device_get_config_string("vin_file"));
    vinput_render(vin);

    return vin;
}

void
vinput_close(vinput_t *vin)
{
    if (!vin)
        return;
    free(vin->file);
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
