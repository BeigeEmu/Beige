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

#endif /*EMU_VID_VINPUT_H*/
