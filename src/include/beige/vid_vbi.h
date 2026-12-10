/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          VBI data services of the video sources (vid_vbi.c): World
 *          System Teletext packets on 625-line sources, EIA-608 line 21
 *          captions on 525-line ones, and the raw waveform of a line as a
 *          card's VBI capture samples it.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_VBI_H
#define EMU_VID_VBI_H

#define VBI_TTX_MAX 16 /* teletext packets a field at most (lines 7-22) */

/* What a field carries in its blanking interval. Lines are the field's own
   (1-based, as broadcast: line 320 of a 625-line frame is line 7 of the
   second field, line 284 of a 525-line frame line 21 of the second). */
typedef struct vinput_vbi_t {
    int     ttx_n;                  /* teletext packets */
    uint8_t ttx_line[VBI_TTX_MAX];  /* the line each one is on */
    uint8_t ttx[VBI_TTX_MAX][42];   /* the packet after the framing code: 2 address bytes + 40 */
    int     cc_line;                /* 21 when the field carries a caption pair, else 0 */
    uint8_t cc[2];                  /* the pair as sent (odd parity) */
} vinput_vbi_t;

typedef struct vbi_svc_t vbi_svc_t; /* a source's services (shared by the ports showing it) */
typedef struct vbi_gen_t vbi_gen_t; /* a port's place in them */

/* name: the channel's name for the pages and captions. teletext: NULL or ""
   for the built-in pages, "none" for no teletext, else a .t42 file (42-byte
   packets, played in a loop). captions: NULL or "" for the built-in
   captions, "none", or a text file (one caption a line). */
extern vbi_svc_t *vbi_svc_open(const char *name, const char *teletext, const char *captions);
extern void       vbi_svc_close(vbi_svc_t *svc);

extern vbi_gen_t *vbi_gen_new(void);
extern void       vbi_gen_free(vbi_gen_t *gen);
extern void       vbi_gen_reset(vbi_gen_t *gen);
/* The next field's data (field: 0 the first, 1 the second); svc NULL gives
   an empty blanking interval. */
extern void vbi_gen_field(vbi_gen_t *gen, const vbi_svc_t *svc, int pal, int field, vinput_vbi_t *out);

/* The waveform of a line of the field, sampled n times at rate_hz from t0_us
   after the line's 0H; blank and white are the card's sample values for
   blanking and peak white. Returns 1 if the line carries data. */
extern int vbi_raw_line(const vinput_vbi_t *d, int pal, int line, uint8_t *out, int n, double rate_hz, double t0_us,
                        int blank, int white);

/* Hamming 8/4 (ETS 300 706 8.2): the nibble, or -1 for a double error. */
extern int     vbi_unham84(uint8_t b);
extern uint8_t vbi_ham84(int nibble);
extern uint8_t vbi_odd_parity(uint8_t c);

#endif /*EMU_VID_VBI_H*/
