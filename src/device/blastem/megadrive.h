/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Definitions for the Teradrive's Mega Drive.
 *
 *          GNU General Public License version 3 or later, see COPYING.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef BLASTEM_MEGADRIVE_H
#define BLASTEM_MEGADRIVE_H

#include <stdint.h>

#define MD_CLOCK         53693175 /* Hz, master clock, NTSC */
#define MD_CART_MAX      0x800000 /* 8 MB: 16 pages of Sega's mapper */

#define MD_FRAME_WIDTH   347      /* the widest picture, with borders */
#define MD_FRAME_HEIGHT  320

/* Buttons, for megadrive_pad() */
#define MD_UP            0x0001
#define MD_DOWN          0x0002
#define MD_LEFT          0x0004
#define MD_RIGHT         0x0008
#define MD_A             0x0010
#define MD_B             0x0020
#define MD_C             0x0040
#define MD_START         0x0080
#define MD_X             0x0100
#define MD_Y             0x0200
#define MD_Z             0x0400
#define MD_MODE          0x0800

enum {
    MD_PAD_NONE = 0,
    MD_PAD_3BUTTON,
    MD_PAD_6BUTTON
};

typedef struct megadrive_t megadrive_t;

/* A finished picture, 00RRGGBBh pixels. */
typedef struct megadrive_frame_t {
    const uint32_t *pixels;
    int             pitch;  /* in pixels */
    int             width;  /* with borders */
    int             height;
    int             x;      /* what is inside them */
    int             y;
    int             w;
    int             h;
    int             interlace;
    int             field;  /* interlaced: 0 or 1, the lines it goes on */
} megadrive_frame_t;

typedef void (*megadrive_frame_fn)(const megadrive_frame_t *frame, void *priv);

/* The Teradrive around it: AE0000h-AE0003h, AF0000h-BFFFFFh, and
   000000h-7FFFFFh while the cartridge is not there.  A byte, or a word at an
   even address, in the 68000's byte order.  They may add to *wait what the
   cycle takes longer than one to the firmware, in cycles of the master clock;
   the VDP, which reads as well (DMA), waits for nothing: it passes NULL. */
typedef struct megadrive_host_t {
    uint16_t (*read)(uint32_t addr, int word, uint32_t *wait, void *priv);
    void (*write)(uint32_t addr, uint16_t val, int word, uint32_t *wait, void *priv);
    void (*unlock)(int on, void *priv); /* A14000h holds "SEGA", or not any more */
} megadrive_host_t;

/* There can be only one at a time. */
extern megadrive_t *megadrive_init(int sample_rate, megadrive_frame_fn frame, void *priv);
extern void         megadrive_close(megadrive_t *md);

/* The cartridge (NULL: none), as in the chip; resets the machine. */
extern int          megadrive_cart(megadrive_t *md, const uint8_t *data, uint32_t size);
extern void         megadrive_reset(megadrive_t *md);

/* The cartridge's battery-backed RAM: its size in bytes, 0 if there is none.
   *dirty is set when it has been written to since the last call. */
extern uint32_t     megadrive_save_ram(megadrive_t *md, uint8_t **data, int *dirty);

/* With a host the 68000 is held in reset from megadrive_reset() on, and the
   cartridge is not at 0. */
extern void         megadrive_host(megadrive_t *md, const megadrive_host_t *host);
extern void         megadrive_cart_visible(megadrive_t *md, int on);
/* Hold the 68000 in reset, or let it start.  The host may do so in write(). */
extern void         megadrive_hold(megadrive_t *md, int on);

/* A bus cycle of the PC's, only while the 68000 is held: a byte, or a word at
   an even address, in the 68000's byte order.  Returns 0 if nothing answered.
   *wait is by how many cycles of the master clock it ended after the time that
   megadrive_run() had reached. */
extern int          megadrive_bus_read(megadrive_t *md, uint32_t addr, int word, uint16_t *val, uint32_t *wait);
extern int          megadrive_bus_write(megadrive_t *md, uint32_t addr, int word, uint16_t val, uint32_t *wait);

/* The host's processor runs as well: the 68000 goes on with that clock in Hz,
   and of the host only AE0000h-AE0003h (and unlock()) is left; the rest of it
   does not answer.  The host may do so in write(). */
extern void         megadrive_dual(megadrive_t *md, int on, uint32_t clock);

/* Run for that many cycles of the master clock.  Returns how many of them it did
   not, because megadrive_dual() was called in between. */
extern uint32_t     megadrive_run(megadrive_t *md, uint32_t mclks);

/* How far it is past (or before) the end of the last megadrive_run(), or of the
   one that is under way: for the host's functions. */
extern int32_t      megadrive_ahead(const megadrive_t *md);

/* Mix up to that many stereo samples into the buffer; returns how many there were. */
extern int          megadrive_sound(megadrive_t *md, int32_t *buffer, int len);

extern void         megadrive_pad_type(megadrive_t *md, int pad, int type);
extern void         megadrive_pad(megadrive_t *md, int pad, uint16_t buttons);

/* The bus is stuck: nothing answered the 68000. */
extern int          megadrive_frozen(const megadrive_t *md);

/* For tests and the automation connection */
extern uint8_t      megadrive_peek(megadrive_t *md, uint32_t addr); /* ROM and work RAM */
extern uint32_t     megadrive_pc(const megadrive_t *md);
extern uint32_t     megadrive_frames(const megadrive_t *md);

#endif /* BLASTEM_MEGADRIVE_H */
