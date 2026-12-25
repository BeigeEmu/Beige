/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Weitek Power 9000 core (vid_p9100.c), for the cards that put a
 *          VGA chip beside it.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef VIDEO_P9000_H
#define VIDEO_P9000_H

/* The Power 9000 with vram_size bytes of VRAM, shown through disp (the VGA chip's svga). */
extern void *p9000_core_init(svga_t *disp, uint32_t vram_size);
extern void  p9000_core_close(void *priv);
/* The 4 MB window the card decodes for it, 0 for none. */
extern void p9000_core_set_base(void *priv, uint32_t base);
/* The 64 KB at offset in its 4 MB shown at A0000h over the VGA's memory, 0 for none. */
extern void p9000_core_set_window(void *priv, uint32_t offset);
/* Whether the card shows the Power 9000's video rather than the VGA's. */
extern void p9000_core_set_shown(void *priv, int shown);
extern int  p9000_core_shown(void *priv);
extern void p9000_core_vblank(void *priv);
/* From the VGA chip's recalctimings: puts the Power 9000's timing and scan-out in
   place while it is shown (returns 1), pixclock being the RAMDAC's dot clock. */
extern int p9000_core_recalctimings(void *priv, svga_t *svga, double pixclock);
extern int p9000_core_vgacore_timing(void *priv, svga_t *svga, double pixclock);

#endif /*VIDEO_P9000_H*/
