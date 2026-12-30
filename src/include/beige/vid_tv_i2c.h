/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Register stubs of the I2C TV chips of TV-in/TV-out boards.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_TV_I2C_H
#define EMU_VID_TV_I2C_H

#define SAA7114_I2C_ADDR 0x21 /* 42h/43h, pin RTCO low (default) */
#define BT868_I2C_ADDR   0x44 /* 88h/89h, pin ALTADDR low */

#define BT868_ID_BT868   0
#define BT868_ID_BT869   1

extern void *saa7114_init(void *i2c, uint8_t addr);
extern void  saa7114_close(void *priv);
#ifdef EMU_VID_VINPUT_H
extern void saa7114_set_source(void *priv, vinput_t *src);
#endif
extern void saa7114_output_size(void *priv, int *w, int *h);
extern void saa7114_output_line(void *priv, int line, int w, int h, uint8_t *dst);

extern void *bt868_init(void *i2c, uint8_t addr, uint8_t id);
extern void  bt868_close(void *priv);

/* Philips SAA7110A/7111/7111A/7113 video decoders: the digitizers that fed
   the video ports of graphics cards (S3 LPB, Cirrus V-Port, ...). */
#define SAA711X_NONE    0
#define SAA711X_7110A   1 /* OCF1: 9Ch/9Dh (RTCO low) */
#define SAA711X_7111    2 /* VIP: 48h/49h (IICSA low) */
#define SAA711X_7111A   3 /* EVIP: 48h/49h (IICSA low) */
#define SAA711X_7113    4 /* V9: 4Ah/4Bh (RTS0 not strapped) */
#define SAA711X_7110A_9E 5 /* OCF1 at 9Eh/9Fh (RTCO high): S3's RFMK2V boards */
/* Not Philips, but on the same option: the ITT/Micronas VPX decoders
   (vid_vpx3225.c) at 86h/87h. */
#define SAA711X_VPX3220A 6 /* Diamond DTV 1100 on the Stealth64 Video 2001 */
#define SAA711X_VPX3225D 7 /* Prolink PixelView ComboTV boards (Cirrus V-Port) */

#define SAA7110_I2C_ADDR 0x4e
#define SAA7111_I2C_ADDR 0x24
#define SAA7113_I2C_ADDR 0x25

/* The option a card with a video port adds to choose its decoder: none
   (the default unless the real board had one: video arrives on the port
   with no chip to program), or one of the SAA711x on the card's I2C bus. */
#define SAA711X_DECODER_CONFIG(def)                                                       \
    {                                                                                     \
        .name           = "vin_decoder",                                                  \
        .description    = "Video input decoder (I2C)",                                    \
        .type           = CONFIG_SELECTION,                                               \
        .default_string = NULL,                                                           \
        .default_int    = (def),                                                          \
        .file_filter    = NULL,                                                           \
        .spinner        = { 0 },                                                          \
        .selection      = {                                                               \
            { .description = "None",                .value = SAA711X_NONE  },             \
            { .description = "Philips SAA7110A",    .value = SAA711X_7110A },             \
            { .description = "Philips SAA7111",     .value = SAA711X_7111  },             \
            { .description = "Philips SAA7111A",    .value = SAA711X_7111A },             \
            { .description = "Philips SAA7113",     .value = SAA711X_7113  },                         { .description = "Philips SAA7110A (9Eh)", .value = SAA711X_7110A_9E },                   { .description = "ITT VPX 3220A",       .value = SAA711X_VPX3220A },                      { .description = "Micronas VPX 3225D",  .value = SAA711X_VPX3225D },          \
            { .description = ""                                            }              \
        },                                                                                \
        .bios           = { { 0 } }                                                       \
    }

/* A decoder of that type at its default address; NULL for SAA711X_NONE. */
extern void *saa711x_init(void *i2c, int type);
/* The decoder the current device's "vin_decoder" option chooses (from a
   device's init), NULL for none. */
extern void *saa711x_init_config(void *i2c);
extern void  saa711x_close(void *priv);
extern void  saa711x_reset(void *priv);
#ifdef EMU_VID_VINPUT_H
/* The port the decoder digitizes; NULL: nothing connected (no signal). */
extern void saa711x_set_source(void *priv, vinput_t *src);
#endif
/* Called with the analog input the MODE bits select (0-9) when a driver
   changes it, so a TV card can switch the port between its sockets. */
extern void saa711x_set_input_handler(void *priv, void (*cb)(void *p, int input), void *p);
extern int  saa711x_input(void *priv);
/* Whether the decoder now sends a picture on its output port: locked to a
   signal and (SAA7111/7113) the YUV outputs enabled by OEYC. An empty
   channel's snow comes out as well while the outputs are on: the decoder
   runs free, unlocked. A card's capture takes fields only while this is 1. */
extern int saa711x_output_ready(void *priv);
/* The SAA7110A's general purpose switch output (0Eh bit 0): S3's TV tuner
   board (S3 Live) selects the tuner (0) or the composite socket (1) with it. */
extern int saa711x_gpsw(void *priv);
/* The SAA7110A's output line from a 720-pixel one: square pixels, 640 wide at
   60 Hz and 768 at 50 Hz, with its contrast, brightness, saturation and hue
   (13h, 19h, 12h, 07h). */
#define SAA7110_MAX_WIDTH 768
#ifdef EMU_VID_VINPUT_H
extern int  saa7110_width(void *priv);
extern void saa7110_line(void *priv, const uint8_t *src, uint8_t *dst);
#endif
/* The MODE bits select a Y/C (S-Video) input. */
extern int saa711x_input_svideo(void *priv);
/* A decoder that windows and scales its output (the VPX 3220A): 1 and its
   window (vid_vpx3225.h's vpx_window_t), 0 for the source's own lines. */
struct vpx_window_t;
extern int saa711x_window(void *priv, struct vpx_window_t *w);

/* Philips TDA8425 stereo audio processor: a register stub (write-only). */
#define TDA8425_I2C_ADDR 0x41 /* 82h */
extern void *tda8425_init(void *i2c);
/* Cirrus CL-PX0002 TV board controller (TVTap boards): 8Eh. */
#define PX0002_I2C_ADDR 0x47
extern void *px0002_init(void *i2c, uint8_t board_id);
extern void  px0002_close(void *priv);
/* Philips PCF8574 I/O expander (no registers: one port byte). */
extern void *pcf8574_init(void *i2c, uint8_t addr);
extern void  pcf8574_close(void *priv);
extern void  tda8425_close(void *priv);
/* Philips TEA6320 sound fader control: 80h. tea6320_output() gives the left
   front gain (0 muted) and the right one in *right, and the selected input
   in *input (0 = A .. 3 = D, 4 the mono input, -1 muted). */
#define TEA6320_I2C_ADDR 0x40
extern void  *tea6320_init(void *i2c);
extern void   tea6320_close(void *priv);
extern double tea6320_output(void *priv, int *input, double *right);

#endif /*EMU_VID_TV_I2C_H*/
