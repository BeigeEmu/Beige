/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A video source for the capture ports of video cards (Voodoo3
 *          3500 TV VMI, CL-GD5446 V-Port, S3 LPB): a generated test
 *          pattern or a looping raw file, interlaced, NTSC or PAL.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_VINPUT_H
#define EMU_VID_VINPUT_H

#define VINPUT_NONE  0 /* no signal: the capture port sees nothing */
#define VINPUT_BARS  1 /* colour bars and a moving box */
#define VINPUT_FILE  2 /* raw YUYV 4:2:2 frames, looped */

#define VINPUT_FILE_FILTER "Raw YUYV 4:2:2 video (*.yuv *.raw)|*.yuv,*.raw"

/* The device options every capture-capable card adds to its configuration.
   The defaults (no signal) keep a card as it was before it had a source. */
#define VINPUT_CONFIG                                                                       \
    {                                                                                       \
        .name           = "vin_source",                                                     \
        .description    = "Video input",                                                    \
        .type           = CONFIG_SELECTION,                                                 \
        .default_string = NULL,                                                             \
        .default_int    = VINPUT_NONE,                                                      \
        .file_filter    = NULL,                                                             \
        .spinner        = { 0 },                                                            \
        .selection      = {                                                                 \
            { .description = "None (no signal)",              .value = VINPUT_NONE },      \
            { .description = "Test pattern (colour bars)",    .value = VINPUT_BARS },      \
            { .description = "Raw YUYV 4:2:2 file (looped)", .value = VINPUT_FILE },      \
            { .description = ""                                                     }      \
        },                                                                                  \
        .bios           = { { 0 } }                                                         \
    },                                                                                      \
    {                                                                                       \
        .name           = "vin_standard",                                                   \
        .description    = "Video input standard",                                           \
        .type           = CONFIG_SELECTION,                                                 \
        .default_string = NULL,                                                             \
        .default_int    = 0,                                                                \
        .file_filter    = NULL,                                                             \
        .spinner        = { 0 },                                                            \
        .selection      = {                                                                 \
            { .description = "NTSC (720x480, 59.94 fields/s)", .value = 0 },               \
            { .description = "PAL (720x576, 50 fields/s)",     .value = 1 },               \
            { .description = ""                                          }                 \
        },                                                                                  \
        .bios           = { { 0 } }                                                         \
    },                                                                                      \
    {                                                                                       \
        .name           = "vin_file",                                                       \
        .description    = "Video input file",                                               \
        .type           = CONFIG_FNAME,                                                     \
        .default_string = NULL,                                                             \
        .default_int    = 0,                                                                \
        .file_filter    = VINPUT_FILE_FILTER,                                               \
        .spinner        = { 0 },                                                            \
        .selection      = { { 0 } },                                                        \
        .bios           = { { 0 } }                                                         \
    }

typedef struct vinput_t vinput_t;

/* Opens the source the current device's options choose; NULL for none.
   Called from a device's init, so device_get_config_*() reads its options. */
extern vinput_t *vinput_init(void);
extern void      vinput_close(vinput_t *vin);

extern int    vinput_is_pal(const vinput_t *vin);
extern int    vinput_width(const vinput_t *vin);       /* active pixels per line: 720 */
extern int    vinput_field_lines(const vinput_t *vin); /* active lines per field: 240 or 288 */
extern double vinput_field_period(const vinput_t *vin); /* microseconds */

/* Moves on to the next field (odd, even, odd...); a new frame starts with
   each odd field. */
extern void vinput_next_field(vinput_t *vin);
/* The field now being sent: 0 = odd (the frame's first, top line), 1 = even. */
extern int vinput_field(const vinput_t *vin);
/* A line of the current field, YUYV (Y0 U Y1 V): width * 2 bytes. */
extern const uint8_t *vinput_line(const vinput_t *vin, int line);

/* --- Sources (TV cards) -------------------------------------------------- */

typedef struct vinput_src_t   vinput_src_t;
typedef struct vinput_media_t vinput_media_t;

/* A port with no source of its own (black until one is set). */
extern vinput_t *vinput_init_port(int pal);
/* "bars:", "testcard:", "blue:", "black:", "snow:", a .yuv/.raw file, or
   a file, folder, stream or device for FFmpeg. Never NULL: what cannot be
   opened is a blue screen. */
extern vinput_src_t *vinput_src_open(const char *url, int pal);
extern void          vinput_src_close(vinput_src_t *src);
extern int           vinput_src_has_signal(const vinput_src_t *src);
extern void          vinput_src_activate(vinput_src_t *src, int on);
extern void          vinput_src_audio_info(const vinput_src_t *src, int *stereo, int *bilingual);
extern int           vinput_src_audio(vinput_src_t *src, int16_t *buf, int frames, uint64_t t_us);
/* What the port sends (the caller keeps ownership); NULL for black. */
extern void          vinput_set_source(vinput_t *vin, vinput_src_t *src);
extern vinput_src_t *vinput_get_source(const vinput_t *vin);
extern int           vinput_has_signal(const vinput_t *vin);
/* The port carries the snow of an empty channel (no signal, but noise). */
extern int           vinput_is_snow(const vinput_t *vin);
/* A snow line of the current field with the hum bar that drifts down an
   empty channel's picture, in buf (width * 2 bytes); any other source's line
   as vinput_line() has it. */
extern const uint8_t *vinput_line_hum(const vinput_t *vin, int line, uint8_t *buf);
extern uint64_t      vinput_time_us(const vinput_t *vin);
extern void          vinput_rgb_to_yuv(int r, int g, int b, uint8_t *y, uint8_t *u, uint8_t *v);

/* VBI data (vid_vbi.c, vid_vbi.h): a source with a picture carries the
   built-in teletext pages (625 lines) and captions (525) until its channel
   names others ("none" for nothing; a .t42 file; a captions text file). */
struct vinput_vbi_t;
extern void vinput_src_set_vbi(vinput_src_t *src, const char *name, const char *teletext, const char *captions);
/* The current field's packets and caption pair (never NULL). */
extern const struct vinput_vbi_t *vinput_vbi(const vinput_t *vin);
/* A line of the current field (prev: of the field before it, the other
   parity) as a VBI capture samples it: field line `line`, n samples at
   rate_hz from t0_us after 0H, the card's blanking and white sample values.
   1 if it carries data. */
extern int vinput_vbi_raw(const vinput_t *vin, int prev, int line, uint8_t *out, int n, double rate_hz, double t0_us,
                          int blank, int white);

/* FFmpeg media (vid_vinput_media.c; without FFmpeg, open returns NULL). */
extern int             vinput_media_available(void);
extern vinput_media_t *vinput_media_open(const char *url, int pal);
extern void            vinput_media_close(vinput_media_t *m);
extern int             vinput_media_has_signal(const vinput_media_t *m);
extern void            vinput_media_activate(vinput_media_t *m, int on);
extern void            vinput_media_frame(vinput_media_t *m, uint8_t *buf, int width, int lines, uint64_t t_us);
extern void            vinput_media_picture_off(vinput_media_t *m);
extern void            vinput_media_audio_info(const vinput_media_t *m, int *stereo, int *bilingual);
extern int             vinput_media_audio(vinput_media_t *m, int16_t *buf, int frames, uint64_t t_us);

#endif /*EMU_VID_VINPUT_H*/
