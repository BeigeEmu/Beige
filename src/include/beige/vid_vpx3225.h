/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Micronas (ITT Intermetall) VPX 3225D video pixel decoder, on
 *          an I2C bus, fed by vid_vinput.c: the Hercules Thriller 3D's
 *          capture decoder, in front of the Rendition V2200's video input.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_VPX3225_H
#define EMU_VID_VPX3225_H

#define VPX3225_I2C_ADDR     0x43 /* 86h/87h: pin OE low at reset */
#define VPX3225_I2C_ADDR_ALT 0x47 /* 8Eh/8Fh: pin OE high at reset */

#define VPX_3225D 0
#define VPX_3220A 1 /* older part: other FP subaddresses, part 4680h */

#define VPX3225_MAX_LINE 1728 /* bytes: 864 pixels, 4:2:2 */

typedef struct vpx3225_t vpx3225_t;

#ifdef EMU_VID_VINPUT_H
/* `src` (may be NULL: no signal) stays the caller's. */
extern vpx3225_t *vpx3225_init(void *i2c, uint8_t addr, vinput_t *src);
extern vpx3225_t *vpx32xx_init(void *i2c, uint8_t addr, vinput_t *src, int chip);
extern void       vpx3225_set_source(vpx3225_t *dev, vinput_t *src);
#endif
/* A source is attached and has a signal. */
extern int vpx3225_has_signal(const vpx3225_t *dev);
/* The input the driver selected: FP 021h's luma selector (0 VIN3, 1 VIN2,
   2 VIN1), *svhs FP 020h's S-VHS mode. */
extern int vpx3225_input(const vpx3225_t *dev, int *svhs);
/* VPX 3220A: its window 1 (0: none): the active line scaled to npix
   pixels, hlen of them sent from hbeg; lines in and out from the window's
   first line, lead of them above the picture; fields: 0 both, 2 odd only,
   1 even only, 3 none. */
typedef struct vpx_window_t {
    int npix, hbeg, hlen, lin, lout, lead, fields;
} vpx_window_t;
extern int vpx3220_window(const vpx3225_t *dev, vpx_window_t *w);
extern void vpx3225_close(vpx3225_t *dev);

/* Moves the decoder (and its source) on to the next field. */
extern void vpx3225_next_field(vpx3225_t *dev);
/* The field now output: 0 = odd (first), 1 = even. */
extern int vpx3225_field(const vpx3225_t *dev);
/* The lines the decoder outputs (VACT asserted) in the current field, and
   one of them as the byte stream the video port carries while VACT is
   asserted (8-bit port, double clock: two bytes a pixel); returns its
   length in bytes. */
extern int vpx3225_field_lines(vpx3225_t *dev);
/* The video port drives data (not in a low power mode); with it
   tri-stated, a capture port sees no fields. */
extern int vpx3225_port_active(const vpx3225_t *dev);
extern int vpx3225_line(vpx3225_t *dev, int line, uint8_t *dst);
/* The scan line of the field (from the end of VREF) an output line comes
   on: a capture port's line counter runs through the blank lines too. */
extern int vpx3225_line_row(vpx3225_t *dev, int line);

#endif /*EMU_VID_VPX3225_H*/
