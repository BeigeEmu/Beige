/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          What the Local Peripheral Buses of the S3 Trio64V2 and the ViRGE
 *          family have in common.
 */
#ifndef VIDEO_S3_LPB_H
#define VIDEO_S3_LPB_H

#include <stdint.h>

#define S3_LPB_NEW_HDECIM (1 << 7) /* MMFF00 */

/* MMFF00 bit 7 = 1: each bit of MMFF2C masks one pixel of a YUYV line, not one byte or clock (1 drops its Y, 0 keeps
   it). The pixels that are left are paired again, each pair with the U and V its first pixel had.
   Takes `width` bytes from line + hoff on, never past linelen; returns the bytes written to out. */
static inline int
s3_lpb_new_hdecim(const uint8_t *line, int hoff, int width, int linelen, uint32_t hmask, uint8_t *out)
{
    uint8_t last_u = ((hoff >= 2) && (hoff & 2)) ? line[hoff - 1] : 0x80;
    uint8_t last_v = 0x80;
    uint8_t pair_v = 0x80;
    int     have_v = 0;
    int     n      = 0;

    for (int p = 0; ((p * 2 + 1) < width) && ((hoff + p * 2 + 1) < linelen); p++) {
        const int     idx  = hoff + p * 2;
        const int     is_v = !!(idx & 2);
        const uint8_t c    = line[idx + 1];

        if (is_v)
            last_v = c;
        else
            last_u = c;

        if ((hmask >> (p & 31)) & 1)
            continue;
        out[n] = line[idx];
        if (n & 2)
            out[n + 1] = have_v ? pair_v : last_v;
        else {
            out[n + 1] = last_u;
            have_v     = is_v;
            pair_v     = c;
        }
        n += 2;
    }
    return n;
}

#endif /*VIDEO_S3_LPB_H*/
