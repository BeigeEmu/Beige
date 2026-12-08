/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The MGA-G100/G200 video-in port (VIN, 3E00h-3E1Ch), CODEC
 *          interface (3E40h-3E50h) and video interrupts (VSTATUS, VICLEAR,
 *          VIEN), and the Matrox Rainbow Runner G-series add-on that plugs
 *          onto them (vid_mga_rrg.c).
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_MGA_RRG_H
#define EMU_VID_MGA_RRG_H

#define MGA_RRG_NONE 0 /* nothing on the video-in/CODEC connectors */
#define MGA_RRG_RRG  1 /* Matrox Rainbow Runner G-series (763-04) */

#define MGA_RRG_AOUT_NONE 0 /* the audio-out jack has no cable */
#define MGA_RRG_AOUT_LINE 1 /* cabled to the sound card's line input */
#define MGA_RRG_AOUT_CD   2 /* cabled to the sound card's CD input */
#define MGA_RRG_AOUT_HOST 3 /* straight to the host's speakers */

typedef struct mga_vin_t mga_vin_t;

/* What the port needs of its graphics chip. */
typedef struct mga_vin_host_t {
    svga_t *svga;
    void   *priv;
    int     g200;                                              /* VIEN readable */
    int     board;                                             /* MGA_RRG_*: what is plugged on */
    void  (*irq_update)(void *priv);                           /* VSTATUS & VIEN changed */
    void  (*vram_access)(void *priv, uint32_t addr, int write); /* before the port touches VRAM; may be NULL */
} mga_vin_host_t;

/* Called from the card's init; with a board, device_get_config_*() reads
   its options "tv_channels", "tv_plan", "tv_audio_out". */
extern mga_vin_t *mga_vin_init(const mga_vin_host_t *host);
extern void       mga_vin_close(mga_vin_t *v);
extern void       mga_vin_reset(mga_vin_t *v);

/* MGABASE1 + 3E00h-3EFFh, byte access (addr & 0xff). */
extern uint8_t mga_vin_read(mga_vin_t *v, uint32_t addr);
extern void    mga_vin_write(mga_vin_t *v, uint32_t addr, uint8_t val);
extern int     mga_vin_irq(const mga_vin_t *v);

/* The add-on's I2C bus on the DAC's MISC<1:0> pins (XGENIOCTRL/XGENIODATA
   bits 5:4): 1 if an add-on drives them. */
extern int     mga_vin_has_misc_bus(const mga_vin_t *v);
extern void    mga_vin_misc_set(mga_vin_t *v, uint8_t genioctrl, uint8_t geniodata);
extern uint8_t mga_vin_misc_get(const mga_vin_t *v); /* bits 5:4 as the pins read */

#endif /*EMU_VID_MGA_RRG_H*/
