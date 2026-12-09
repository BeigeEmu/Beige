/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Oak Spitfire family: the video side -- the multimedia port that
 *          takes the board's SAA7110A/SAA7111 into the frame buffer and the
 *          hardware window that shows it -- and the TV parts on the I2C bus.
 *
 *          The registers are the OTI-64107 specification's 7.4.6 (memory
 *          mapped 80h-A3h, shared with the hardware cursor): window position
 *          80h/82h, size 84h (dwords)/86h (lines), control 96h (enable,
 *          input scaling, YUV/RGB, mask map), control 2 97h (signal
 *          polarities, bit 7 interlaced input), mask map 98h-9Bh, buffer
 *          9Ch-9Eh with its line offset 9Fh, input width A0h (16-bit
 *          transfers - 1) and height A2h (lines - 1). The 64111's own
 *          additions are not documented: what the drivers do beyond these is
 *          logged (BEIGE_SPITFIRE_LOG=3).
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/i2c.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>
#include <beige/vid_tv_i2c.h>
#include "vid_oak_spitfire.h"

#define MM16(o) ((uint16_t) (spf->mm[(o)] | (spf->mm[(o) + 1] << 8)))
#define MM24(o) ((uint32_t) (spf->mm[(o)] | (spf->mm[(o) + 1] << 8) | (spf->mm[(o) + 2] << 16)))

/* The window's line pitch: 9Fh is in words by the 64107's book, too short for
   a 320-pixel line at 16 bpp (640 bytes); taken as quadwords then (a guess,
   to be settled by what the drivers program). */
static int
win_pitch(spitfire_t *spf)
{
    const int words = spf->mm[0x9f];
    const int line  = (MM16(0x84) + 1) * 4;

    if (!words)
        return line;
    if (words * 2 >= line)
        return words * 2;
    return words * 8;
}

static void
spitfire_video_update(spitfire_t *spf)
{
    svga_t *svga = &spf->svga;

    if (spf->mm[0x96] & 0x01) {
        svga->overlay.ena       = 1;
        svga->overlay.x         = (int16_t) MM16(0x80);
        svga->overlay.y         = (int16_t) MM16(0x82);
        svga->overlay.cur_xsize = MM16(0x84) * 2; /* YUV 4:2:2: two pixels a dword */
        svga->overlay.cur_ysize = MM16(0x86);
        svga->overlay.xoff      = 0;
        svga->overlay.yoff      = 0;
        if (svga->overlay.y < 0) {
            svga->overlay.yoff = -svga->overlay.y;
            svga->overlay.y    = 0;
        }
        svga->overlay.addr  = MM24(0x9c);
        spf->win_pitch      = win_pitch(spf);
        svga->overlay.pitch = spf->win_pitch;
    } else
        svga->overlay.ena = 0;
}

void
spitfire_video_mm_write(spitfire_t *spf, uint8_t addr, uint8_t val)
{
    spf->vid_regs[addr] = val;
    spf->mm[addr]       = val;
    if ((addr <= 0x87) || (addr == 0x96) || ((addr >= 0x9c) && (addr <= 0x9f)))
        spitfire_video_update(spf);
    if ((addr == 0x96) && !spf->cap_logged && (val & 1)) {
        spf->cap_logged = 1;
        spitfire_log(1, "Spitfire: video window on: %d,%d %dx%d at %06x pitch %d, input %dx%d, 96h %02x 97h %02x\n",
                     (int16_t) MM16(0x80), (int16_t) MM16(0x82), MM16(0x84) * 2, MM16(0x86), MM24(0x9c),
                     spf->win_pitch, (MM16(0xa0) & 0x7ff) + 1, (MM16(0xa2) & 0x7ff) + 1, spf->mm[0x96], spf->mm[0x97]);
    }
}

uint8_t
spitfire_video_mm_read(spitfire_t *spf, uint8_t addr)
{
    if (addr == 0x95) {
        /* bit 0 MMVRSETn (low in the decoder's vertical reset: taken as the
           display's blanking), bit 1 the field the decoder sends now */
        uint8_t ret = spf->mm[0x95] & 0xc0;

        if (spf->cap_field)
            ret |= 0x02;
        if (spf->svga.dispon)
            ret |= 0x01;
        return ret;
    }
    return spf->mm[addr];
}

static inline uint32_t
yuv_rgb(int y, int u, int v)
{
    const int c = (y - 16) * 298;
    const int d = u - 128;
    const int e = v - 128;
    int       r = (c + 409 * e + 128) >> 8;
    int       g = (c - 100 * d - 208 * e + 128) >> 8;
    int       b = (c + 516 * d + 128) >> 8;

    r = (r < 0) ? 0 : ((r > 255) ? 255 : r);
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    b = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    return (r << 16) | (g << 8) | b;
}

void
spitfire_overlay_draw(svga_t *svga, int displine)
{
    spitfire_t    *spf  = (spitfire_t *) svga->priv;
    const int      row  = svga->overlay_latch.yoff + (displine - svga->y_add - svga->overlay_latch.y);
    const uint32_t mask = svga->vram_mask;
    uint32_t       addr = svga->overlay_latch.addr + (uint32_t) row * svga->overlay_latch.pitch;
    int            x    = svga->overlay_latch.x;
    int            w    = svga->overlay_latch.cur_xsize;
    uint32_t      *p;

    if ((row < 0) || (displine < 0) || !svga->monitor->target_buffer)
        return;
    if (x < 0) {
        addr += (uint32_t) (-x) * 2;
        w += x;
        x = 0;
    }
    if (x + w > svga->hdisp)
        w = svga->hdisp - x;
    if (w <= 0)
        return;
    p = &((uint32_t *) svga->monitor->target_buffer->line[displine])[x + svga->x_add];

    if (spf->mm[0x96] & 0x40) {
        /* RGB input: 5:6:5 */
        for (int i = 0; i < w; i++, addr += 2) {
            const uint16_t c = svga->vram[addr & mask] | (svga->vram[(addr + 1) & mask] << 8);
            p[i]             = video_16to32[c];
        }
        return;
    }
    for (int i = 0; i < w; i += 2, addr += 4) {
        const int y0 = svga->vram[addr & mask];
        const int u  = svga->vram[(addr + 1) & mask];
        const int y1 = svga->vram[(addr + 2) & mask];
        const int v  = svga->vram[(addr + 3) & mask];

        p[i] = yuv_rgb(y0, u, v);
        if (i + 1 < w)
            p[i + 1] = yuv_rgb(y1, u, v);
    }
}

void
spitfire_video_vblank(spitfire_t *spf)
{
    (void) spf;
}

static void
spitfire_tv_update(spitfire_t *spf)
{
    const int input = saa711x_input(spf->decoder);

    if (!spf->tv)
        return;
    if (input == 0)
        tv_module_update(spf->tv, TV_INPUT_TUNER);
    else
        tv_module_update(spf->tv, saa711x_input_svideo(spf->decoder) ? TV_INPUT_SVIDEO : TV_INPUT_COMPOSITE);
}

/* A field from the decoder arrives on the multimedia port: written into the
   window's buffer, scaled down by 96h, under the mask map if 96h bit 7. */
static void
spitfire_cap_timer(void *priv)
{
    spitfire_t    *spf  = (spitfire_t *) priv;
    svga_t        *svga = &spf->svga;
    const uint32_t mask = svga->vram_mask;
    int            hsc, vsc, odd_sel, width, height, lines, srcw, pitch, il, written = 0;
    uint32_t       base;

    timer_on_auto(&spf->cap_timer, vinput_field_period(spf->vin));
    spitfire_tv_update(spf);
    vinput_next_field(spf->vin);
    spf->cap_field = vinput_field(spf->vin);

    if (!(spf->mm[0xa0] | spf->mm[0xa1]) || !(spf->mm[0xa2] | spf->mm[0xa3]))
        return; /* no input window programmed */
    if (!saa711x_output_ready(spf->decoder))
        return;

    hsc     = 1 << ((spf->mm[0x96] >> 1) & 3);
    vsc     = 1 << ((spf->mm[0x96] >> 3) & 3);
    odd_sel = (spf->mm[0x96] >> 5) & 1;
    width   = ((MM16(0xa0) & 0x7ff) + 1) * 2; /* bytes */
    height  = (MM16(0xa2) & 0x7ff) + 1;
    lines   = vinput_field_lines(spf->vin);
    srcw    = vinput_width(spf->vin);
    pitch   = win_pitch(spf);
    il      = !!(spf->mm[0x97] & 0x80);
    base    = MM24(0x9c);

    for (int l = 0; l < lines; l++) {
        const uint8_t *src;
        uint32_t       dst;
        int            out;

        if (vsc > 1) {
            if ((l % vsc) != (odd_sel % vsc))
                continue;
            out = l / vsc;
        } else
            out = l;
        if (il)
            out = out * 2 + (spf->cap_field ? 0 : 1);
        if (out >= height)
            break;
        src = vinput_line(spf->vin, l);
        dst = base + (uint32_t) out * pitch;
        for (int b = 0; b < width; b += 4) {
            const int      px = b >> 1;                /* first pixel of the pair */
            const int      sp = (px * hsc) & ~1;       /* source pixel pair */
            const uint32_t a  = dst + b;

            if (sp + 1 >= srcw)
                break;
            if (spf->mm[0x96] & 0x80) {
                /* multimedia mask map: a bit a pixel, its lines 9Bh quadwords apart */
                const uint32_t ma = MM24(0x98) + (uint32_t) out * spf->mm[0x9b] * 8 + (px >> 3);

                if (!((svga->vram[ma & mask] >> (px & 7)) & 1))
                    continue;
            }
            svga->vram[a & mask]                = src[sp * 2];
            svga->vram[(a + 1) & mask]          = src[sp * 2 + 1];
            svga->vram[(a + 2) & mask]          = src[sp * 2 + 2];
            svga->vram[(a + 3) & mask]          = src[sp * 2 + 3];
            svga->changedvram[(a & mask) >> 12] = svga->monitor->mon_changeframecount;
        }
        written++;
    }
    spf->cap_frames++;
    if (!(spf->cap_frames & 63))
        spitfire_log(2, "Spitfire: field %u, %d lines of %d bytes at %06x pitch %d (96h %02x 97h %02x)\n",
                     spf->cap_frames, written, width, base, pitch, spf->mm[0x96], spf->mm[0x97]);
}

void
spitfire_video_init(spitfire_t *spf)
{
    void     *bus  = i2c_gpio_get_bus(spf->i2c);
    const int plan = device_get_config_int("tv_plan");
    const int p    = (plan > 0) ? (plan - 1) : TV_PLAN_PAL_BG;
    const int pal  = (p != TV_PLAN_NTSC_AIR) && (p != TV_PLAN_NTSC_CABLE);

    spf->vin = vinput_init_port(pal);
    spf->tv  = tv_module_init((spf->chip == SPITFIRE_64317) ? "Oak Warp 5" : "Real Vision RV111", spf->vin, p,
                              device_get_config_string("tv_channels"), device_get_config_int("tv_audio_out"));
    /* TVTUNER2.DLL addresses the tuner by its type: FI1236 C6h, FI1216 C4h,
       TSBH C2h */
    if (pal)
        tv_module_add_tuner(spf->tv, bus, 0x62,
                            (spf->chip == SPITFIRE_64317) ? TUNER_PHILIPS_FI1216MK2 : TUNER_PHILIPS_FI1216);
    else
        tv_module_add_tuner(spf->tv, bus, 0x63, TUNER_PHILIPS_FI1236);
    spf->decoder = saa711x_init(bus, (spf->chip == SPITFIRE_64317) ? SAA711X_7111 : SAA711X_7110A);
    saa711x_set_source(spf->decoder, spf->vin);
    spf->tda8425 = tda8425_init(bus);

    timer_add(&spf->cap_timer, spitfire_cap_timer, spf, 0);
    timer_on_auto(&spf->cap_timer, vinput_field_period(spf->vin));
}

void
spitfire_video_close(spitfire_t *spf)
{
    timer_disable(&spf->cap_timer);
    if (spf->tv)
        tv_module_close(spf->tv);
    if (spf->vin) {
        vinput_set_source(spf->vin, NULL);
        vinput_close(spf->vin);
    }
    saa711x_close(spf->decoder);
    if (spf->tda8425)
        tda8425_close(spf->tda8425);
}
