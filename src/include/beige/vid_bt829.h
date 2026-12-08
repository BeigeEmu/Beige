/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Brooktree Bt829 / Bt829A / Bt829B video decoder on I2C
 *          (vid_bt829.c).
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_BT829_H
#define EMU_VID_BT829_H

#ifdef __cplusplus
extern "C" {
#endif

struct vinput_t;

enum {
    BT829_BT829 = 0, /* ATI's multimedia table: decoder 2 */
    BT829_BT829A,    /* decoder 3 */
    BT829_BT829B,
    BT829_COUNT
};

typedef struct bt829_t bt829_t;

/* addr: the 7-bit I2C address, 44h (I2CCS low, 88h) or 45h (8Ah). */
extern bt829_t *bt829_init(void *i2c, uint8_t addr, int variant);
extern void     bt829_close(bt829_t *dev);
extern void     bt829_reset(bt829_t *dev);

/* The input IFORM's MUXSEL connects: 0-3 for MUX0-MUX3. */
extern int bt829_mux(const bt829_t *dev);
/* CONTROL's COMP: the Y/C (S-Video) input. */
extern int bt829_svideo(const bt829_t *dev);
/* P_IO: OUT[3:0] as programmed, and the levels the board puts on IN[3:0]. */
extern uint8_t bt829_pio_out(const bt829_t *dev);
extern void    bt829_set_pio_in(bt829_t *dev, uint8_t in);
/* The decoder's register (for the board's log and the capture's geometry). */
extern uint8_t bt829_reg(const bt829_t *dev, int reg);

/* What the decoder sees: a signal (sync), its line standard. */
/* Called at every field: odd 1 for the odd (first) field. */
extern void bt829_set_signal(bt829_t *dev, int present, int pal, int odd);
extern int  bt829_is_pal(const bt829_t *dev);

/* A field as the decoder sends it out on its video port: cropped and scaled
   by HDELAY/HACTIVE/HSCALE and VDELAY/VACTIVE/VSCALE, adjusted by
   brightness, contrast, saturation and hue, 4:2:2 YCbCr two bytes a pixel
   (uyvy: Cb Y Cr Y, else Y Cb Y Cr). Fills *w pixels by *h lines into buf
   (pitch bytes a line, at most max_w x max_h); returns 0 when the decoder
   sends nothing for this field (no signal, decimated). */
extern int bt829_field(bt829_t *dev, struct vinput_t *vin, int odd, int uyvy,
                       uint8_t *buf, int pitch, int max_w, int max_h, int *w, int *h);

#ifdef __cplusplus
}
#endif

#endif /*EMU_VID_BT829_H*/
