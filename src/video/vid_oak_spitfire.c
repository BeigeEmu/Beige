/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Oak Technology Spitfire family: the OTI-64111 (Real Vision RV111
 *          TV board) and the OTI-64317 Warp 5.
 *
 *          The register model is the OTI-64107/64105 Preliminary
 *          Specification (September 1994, Info\Specs\Video\Oak): the 3DE/3DF
 *          extended registers, the PCI configuration space, the memory-mapped
 *          hardware window/cursor (80h-A3h) and the XGA-like co-processor
 *          (10h-7Fh). What the 64111 changed is not documented anywhere on
 *          disk; it was recovered from the 64111 BIOS (Oak 111.18, 1996-08-31)
 *          and Oak's Win 3.1 drivers (OAKVGA.DRV 2.403, OAKCAP.DRV):
 *          - an extended I/O block (PCI BAR 2, 256 bytes) whose E4h/E5h pair
 *            indexes the integrated clock synthesizers and RAMDAC set-up;
 *          - the clock words: 14.31818 MHz * (N + 8) / (M + 2) / 2^P with N =
 *            the low byte, M = bits 13:8, P = bits 15:14 (they give the BIOS's
 *            25.175 and 28.322 MHz from its table exactly).
 *          See Reports\Oak RV111 and Warp 5 2026-12-08.md.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/pci.h>
#include <beige/i2c.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>
#include "vid_oak_spitfire.h"

#define BIOS_RV111_PATH  "roms/video/oti/Real Vision RV111 (OTI64111) 111.18.bin"
#define BIOS_64111_PATH  "roms/video/oti/Oak OTI-64111 Spitfire 1996-11-05.vbi"
#define BIOS_WARP5_PATH  "roms/video/oti/Oak Warp 5 (OTI64317) 1997-11-24.bin"

static int spf_do_log = -1;

int
spitfire_log_level(void)
{
    if (spf_do_log < 0) {
        const char *e = getenv("BEIGE_SPITFIRE_LOG");
        spf_do_log    = e ? atoi(e) : 0;
    }
    return spf_do_log;
}

void
spitfire_set_log_level(int lvl)
{
    spf_do_log = lvl;
}

void
spitfire_log(int lvl, const char *fmt, ...)
{
    va_list ap;

    if (spitfire_log_level() < lvl)
        return;
    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
}

static video_timings_t timing_spitfire = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 20 };

static void    spitfire_update_mappings(spitfire_t *spf);
static void    spitfire_update_mem(spitfire_t *spf);
static void    spitfire_core_out(spitfire_t *spf, uint16_t addr, uint8_t val);

void
spitfire_mark(spitfire_t *spf, uint32_t a, int len)
{
    svga_t *svga = &spf->svga;

    if (!spf->core) {
        svga->changedvram[(a & svga->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
        return;
    }
    /* The core keeps 1 KB of memory and up together. */
    for (int i = 0; i < len; i += 256)
        vgacore_mark(svga, (a + i) & svga->vram_mask);
    if (len > 1)
        vgacore_mark(svga, (a + len - 1) & svga->vram_mask);
}

/* ---- Clocks -------------------------------------------------------------- */

static double
spitfire_clock_word(uint16_t w)
{
    int n = w & 0xff;
    int m = (w >> 8) & 0x3f;
    int p = (w >> 14) & 3;

    return 14318180.0 * (double) (n + 8) / (double) (m + 2) / (double) (1 << p);
}

static double
spitfire_vclk(spitfire_t *spf)
{
    int sel = (spf->svga.miscout >> 2) & 3;
    int idx = (sel == 0) ? 8 : ((sel == 1) ? 0x0a : 0x0c);

    /* 0: the BIOS leaves the two VGA clocks at what the chip starts with. */
    uint16_t w = spf->xio[idx] | (spf->xio[idx + 1] << 8);
    double   f = spitfire_clock_word(w);
    if (!w || (f < 5000000.0) || (f > 250000000.0))
        f = (sel == 1) ? 28322000.0 : 25175000.0;
    return f;
}

/* ---- Rendering ----------------------------------------------------------- */

/* What 21h bits 0 and 1 divide the horizontal counters' clock by. */
static int
spitfire_mul(const spitfire_t *spf)
{
    return (spf->regs[0x21] & 0x02) ? 3 : ((spf->regs[0x21] & 0x01) ? 2 : 1);
}

/* Bits a pixel, 0 in the VGA modes: the Pixel Interface register (38h) bits 3:0, the 64107
   book's table. 2 is the 8-bit pixel bus: 8 bpp, or 16 and 24 bpp with the clock doubled or
   tripled (21h bits 0/1); the Warp 5's BIOS sets 42h for 1280x1024x256, so bits 6:5 do not
   tell. 4 is 8 bpp on the 16-bit bus, 5 16 bpp, 8 32 bpp, 3, 7 and 9 24 bpp. 6 is 32 bpp in
   the book, but the Warp 5's BIOS uses it for its 15 and 16 bpp modes (640 pixels on lines
   of 1280 bytes): the palette chip's pixel format (XR30 bits 7:4) tells. */
static int
spitfire_bpp(const spitfire_t *spf)
{
    if (!(spf->regs[0x21] & 0x04) || !(spf->svga.gdcreg[6] & 1))
        return 0;
    switch (spf->regs[0x38] & 0x0f) {
        case 0:
            return 0;
        case 2:
            return (spitfire_mul(spf) == 1) ? 8 : ((spitfire_mul(spf) == 2) ? spf->hicolor : 24);
        case 5:
            return spf->hicolor;
        case 6:
            return (((spf->xio[0x30] >> 4) == 1) || ((spf->xio[0x30] >> 4) == 2)) ? spf->hicolor : 32;
        case 3:
        case 7:
        case 9:
            return 24;
        case 8:
            return 32;
        default:
            return 8;
    }
}

static void
spitfire_recalctimings(svga_t *svga)
{
    spitfire_t *spf = (spitfire_t *) svga->priv;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / spitfire_vclk(spf);

    if (spf->regs[0x30] & 0x01)
        svga->vtotal += 0x400;
    if (spf->regs[0x30] & 0x02)
        svga->vblankstart += 0x400;
    if (spf->regs[0x30] & 0x04)
        svga->vsyncstart += 0x400;
    if (spf->regs[0x30] & 0x08)
        svga->rowoffset |= 0x100;
    svga->interlace = !!(spf->regs[0x30] & 0x80);

    svga->memaddr_latch |= (spf->regs[0x31] & 0x7f) << 16;

    svga->fb_only = !!(spf->regs[0x21] & 0x04);

    if (!spitfire_bpp(spf))
        return;

    /* Packed pixel: the offset and the display start count 8 bytes (quad
       words). OAKDD32's Flip programs CR0C/0D and ER31h with the surface
       offset >> 3, the same value it gives the video windows' start. */
    svga->rowoffset <<= 1;
    svga->memaddr_latch <<= 1;

    svga->bpp = spitfire_bpp(spf);
    switch (svga->bpp) {
        case 15:
            svga->render = svga_render_15bpp_highres;
            break;
        case 16:
            svga->render = svga_render_16bpp_highres;
            break;
        case 24:
            svga->render = svga_render_24bpp_highres;
            break;
        case 32:
            svga->render = svga_render_32bpp_highres;
            break;
        default:
            svga->render = svga_render_8bpp_highres;
            break;
    }

    if (svga->seqregs[1] & 0x08) {
        svga->hdisp >>= 1;
        svga->dots_per_clock >>= 1;
    }

    spitfire_log(2, "Spitfire: mode %dx%d %d bpp, ER21 %02x ER38 %02x XR30 %02x rowoff %d htotal %d SR1 %02x ER06 %02x ER30 %02x\n",
                 svga->hdisp, svga->dispend, svga->bpp, spf->regs[0x21], spf->regs[0x38], spf->xio[0x30], svga->rowoffset,
                 svga->htotal, svga->seqregs[1], spf->regs[0x06], spf->regs[0x30]);
}

/* ---- Extended registers (3DE/3DF) ---------------------------------------- */

static void spitfire_core_set_banks(spitfire_t *spf);

static void
spitfire_update_banks(spitfire_t *spf)
{
    svga_t *svga = &spf->svga;

    if (spf->regs[0x21] & 0x04) {
        svga->read_bank  = (spf->regs[0x23] & 0x7f) << 16;
        svga->write_bank = (spf->regs[0x24] & 0x7f) << 16;
    } else {
        /* VGA modes: the segment counts 64K of CPU address, which is 256K of the
           planes (the BIOS's memory sizing relies on it). */
        svga->read_bank  = (spf->regs[0x23] & 0x7f) << 16;
        svga->write_bank = (spf->regs[0x24] & 0x7f) << 16;
    }
    if (svga->vgacore)
        spitfire_core_set_banks(spf);
}

/* 64317 ER17h bit 0 (flip latch) goes off when the display start changes */
static void
spitfire_start_written(spitfire_t *spf)
{
    if (spf->chip == SPITFIRE_64317) {
        spf->regs[0x17] &= ~0x01;
        spitfire_3d_flip_asked(spf);
    }
}

static void
spitfire_ext_write(spitfire_t *spf, uint8_t idx, uint8_t val)
{
    svga_t *svga = &spf->svga;
    uint8_t old  = spf->regs[idx];

    spitfire_log(3, "Spitfire: ER%02x <- %02x\n", idx, val);

    switch (idx) {
        case 0x00: /* backward compatible ID / version: read only */
        case 0x01:
        case 0x07: /* hardware configuration 1-3: strapped */
        case 0x08:
        case 0x09:
        case 0x0d: /* DIP switches */
            return;
        case 0x02: /* status: the BIOS writes the memory size */
            spf->regs[idx] = val;
            break;
        case 0x0a: /* 64111 video interrupt status: bits 3, 4 and 6 cleared by writing 0 */
            spf->regs[idx] = (val & ~0x58) | (old & val & 0x58);
            spitfire_update_irq(spf);
            return;
        case 0x0b: /* 64111 video interrupt enables: bit 5 (bit 1 in one mode) */
            spf->regs[idx] = val;
            spitfire_update_irq(spf);
            return;
        case 0x0c: /* I2C */
            spf->regs[idx] = val & 0x0f;
            i2c_gpio_set(spf->i2c, val & 1, (val >> 1) & 1);
            return;
        case 0x04: /* bit 5: the 64317's 3D interrupts */
            spf->regs[idx] = val;
            spitfire_update_irq(spf);
            return;
        case 0x13: /* 64317: bit 5 low resets the 3D engine */
            spf->regs[idx] = val;
            if (!(val & 0x20))
                spitfire_3d_reset(spf);
            return;
        case 0x11: /* compatible segment: images of 23/24 bits 3:0 */
            spf->regs[0x11] = val;
            spf->regs[0x23] = (spf->regs[0x23] & 0x70) | (val & 0x0f);
            spf->regs[0x24] = (spf->regs[0x24] & 0x70) | (val >> 4);
            spitfire_update_banks(spf);
            return;
        case 0x23:
        case 0x24:
            spf->regs[idx]  = val & 0x7f;
            spf->regs[0x11] = (spf->regs[0x23] & 0x0f) | ((spf->regs[0x24] & 0x0f) << 4);
            spitfire_update_banks(spf);
            return;
        case 0x25:
            spf->regs[0x23] = spf->regs[0x24] = spf->regs[0x25] = val & 0x7f;
            spf->regs[0x11] = (val & 0x0f) | ((val & 0x0f) << 4);
            spitfire_update_banks(spf);
            return;
        case 0x14:
        case 0x15:
            spf->regs[idx] = val;
            spitfire_update_mappings(spf);
            return;
        case 0x21:
            spf->regs[idx] = val;
            spitfire_update_banks(spf);
            svga_recalctimings(svga);
            return;
        case 0x06:
        case 0x30:
        case 0x31: /* 31h: display start bits 22:16 */
            if (idx == 0x31)
                spitfire_start_written(spf);
        case 0x33:
        case 0x38:
            spf->regs[idx] = val;
            if (old != val)
                svga_recalctimings(svga);
            return;
        case 0x39: /* the border's second and third byte */
        case 0x3a:
            spf->regs[idx] = val;
            if (spf->core && (old != val))
                svga_recalctimings(svga);
            return;
        default:
            spf->regs[idx] = val;
            break;
    }
}

static uint8_t
spitfire_ext_read(spitfire_t *spf, uint8_t idx)
{
    uint8_t ret = spf->regs[idx];

    switch (idx) {
        case 0x0c:
            ret = (spf->regs[0x0c] & 0x0f) | (i2c_gpio_get_scl(spf->i2c) ? 0x10 : 0) |
                  (i2c_gpio_get_sda(spf->i2c) ? 0x20 : 0);
            break;
        case 0x25:
            ret = spf->regs[0x24];
            break;
        case 0x17:
            /* 64317: bit 1 the vertical retrace. OAKDD32.DLL's retrace wait for
               chips above 112h polls it once 3DEh reads back its index 17h
               (the 64111 has its scan line word at MM FEh instead). */
            if (spf->chip == SPITFIRE_64317) {
                ret = (ret & ~0x02) | ((spf->core ? vgacore_vretrace(&spf->svga) : (spf->svga.cgastat & 0x08)) ? 0x02 : 0);
                /* bit 0: the display start address latched (set at the
                   vertical retrace, cleared by writing the start address:
                   spitfire_start_written()). OAKDD32's flip status for chips
                   above 112h waits for it after a flip (DDERR_WASSTILLDRAWING
                   until then). Taken as cleared by reading at first, the bit
                   never reached the driver in DxDiag's full-screen test:
                   something else reads ER17h meanwhile. */
            }
            break;
        default:
            break;
    }
    spitfire_log(4, "Spitfire: ER%02x -> %02x\n", idx, ret);
    return ret;
}

static void
spitfire_out(uint16_t addr, uint8_t val, void *priv)
{
    spitfire_t *spf  = (spitfire_t *) priv;
    svga_t     *svga = &spf->svga;
    uint8_t     old;

    if (spf->core) {
        spitfire_core_out(spf, addr, val);
        return;
    }
    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && (addr != 0x3de) && (addr != 0x3df) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3de:
            spf->ext_idx = val;
            return;
        case 0x3df:
            spitfire_ext_write(spf, spf->ext_idx, val);
            return;
        case 0x3c2:
            svga_out(addr, val, svga);
            svga_recalctimings(svga);
            return;
        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                return;
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d))
                spitfire_start_written(spf);
            if (old != val) {
                if ((svga->crtcreg < 0x0e) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d)) {
                        /* the start address takes ER31h's bits and, packed,
                           8-byte units: spitfire_recalctimings() */
                        svga->fullchange = 3;
                        svga_recalctimings(svga);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            return;
        default:
            break;
    }
    svga_out(addr, val, svga);
}

static uint8_t
spitfire_in(uint16_t addr, void *priv)
{
    spitfire_t *spf  = (spitfire_t *) priv;
    svga_t     *svga = &spf->svga;

    if (spf->core && (addr != 0x3de) && (addr != 0x3df))
        return vgacore_in(addr, svga);
    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && (addr != 0x3de) && (addr != 0x3df) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3de:
            return spf->ext_idx;
        case 0x3df:
            return spitfire_ext_read(spf, spf->ext_idx);
        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                return 0xff;
            return svga->crtc[svga->crtcreg];
        default:
            break;
    }
    return svga_in(addr, svga);
}

/* ---- Extended I/O block (PCI BAR 2) -------------------------------------- */

static void spitfire_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t spitfire_in(uint16_t addr, void *priv);

/* The 64317 (Warp 5) also decodes the VGA registers 3C0h-3DFh at extended I/O
   40h-5Fh: Oak's GM6431 driver (OAKVGA.DRV 1998) reaches the sequencer at
   44h, the CRTC at 54h and 3DE/3DF at 5Eh/5Fh there, and finds the chip by
   writing 55h/AAh to 5Fh index F0h. */
#define SPITFIRE_XIO_VGA(spf, off) (((spf)->chip == SPITFIRE_64317) && ((off) >= 0x40) && ((off) < 0x60))

static void
spitfire_xio_write(uint16_t addr, uint8_t val, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;
    uint8_t     off = addr & 0xff;

    if (SPITFIRE_XIO_VGA(spf, off)) {
        spitfire_out(0x3c0 + (off - 0x40), val, spf);
        return;
    }
    switch (off) {
        case 0xe4:
            spf->xio_idx = val;
            break;
        case 0x90:
            /* I2C: bit 0 SCL, bit 1 SDA (OAKI2C.DLL's lines on chips whose 3DF
               index 0 reads 6 and index 1 bits 7:4 read 0) */
            spf->xio_raw[off] = val;
            i2c_gpio_set(spf->i2c, val & 1, (val >> 1) & 1);
            break;
        case 0xe5:
            spitfire_log(3, "Spitfire: XR%02x <- %02x\n", spf->xio_idx, val);
            spf->xio[spf->xio_idx] = val;
            if ((spf->xio_idx >= 0x08) && (spf->xio_idx <= 0x0d))
                svga_recalctimings(&spf->svga);
            if (spf->xio_idx == 0x30) {
                /* the built-in DAC's pixel format, as Oak's Windows driver sets
                   it: 00h palette, 11h 5:5:5, 22h 5:6:5, 33h 8:8:8 (24 and 32 bpp); with a
                   video window on at 8 bpp it writes 03h, so the high digit is
                   taken as the graphics' format */
                spf->hicolor = ((val >> 4) == 1) ? 15 : 16;
                svga_recalctimings(&spf->svga);
            }
            spitfire_xr_write(spf, spf->xio_idx, val);
            break;
        case 0xa0:
            spitfire_log(3, "Spitfire: XIO a0 <- %02x\n", val);
            spitfire_video_xio_a0_write(spf, val);
            break;
        /* Indexed 16-bit registers, as OAKCAP.DRV reaches them: write index
           CAh/CBh then data C8h/C9h; read index CEh/CFh then data CCh/CDh. */
        case 0xca:
            spf->vx_widx = (spf->vx_widx & 0xff00) | val;
            break;
        case 0xcb:
            spf->vx_widx = (spf->vx_widx & 0x00ff) | (val << 8);
            break;
        case 0xce:
            spf->vx_ridx = (spf->vx_ridx & 0xff00) | val;
            break;
        case 0xcf:
            spf->vx_ridx = (spf->vx_ridx & 0x00ff) | (val << 8);
            break;
        case 0xc8:
            spf->xio_raw[off] = val;
            break;
        case 0xc9:
            spitfire_vx_write(spf, spf->vx_widx, spf->xio_raw[0xc8] | (val << 8));
            break;
        default:
            spitfire_log(1, "Spitfire: XIO %02x <- %02x\n", off, val);
            spf->xio_raw[off] = val;
            break;
    }
}

static uint8_t
spitfire_xio_read(uint16_t addr, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;
    uint8_t     off = addr & 0xff;
    uint8_t     ret;

    if (SPITFIRE_XIO_VGA(spf, off))
        return spitfire_in(0x3c0 + (off - 0x40), spf);
    switch (off) {
        case 0xe4:
            ret = spf->xio_idx;
            break;
        case 0xe5:
            ret = spitfire_xr_read(spf, spf->xio_idx);
            break;
        case 0x90:
            ret = (spf->xio_raw[0x90] & 0xfc) | (i2c_gpio_get_scl(spf->i2c) ? 1 : 0) |
                  (i2c_gpio_get_sda(spf->i2c) ? 2 : 0);
            break;
        case 0xa0:
            ret = spf->xio_raw[0xa0];
            break;
        case 0xca:
        case 0xcb:
            ret = spf->vx_widx >> ((off & 1) * 8);
            break;
        case 0xce:
        case 0xcf:
            ret = spf->vx_ridx >> ((off & 1) * 8);
            break;
        case 0xcc:
        case 0xcd:
            ret = spitfire_vx_read(spf, spf->vx_ridx) >> ((off & 1) * 8);
            break;
        default:
            ret = spf->xio_raw[off];
            spitfire_log(1, "Spitfire: XIO %02x -> %02x\n", off, ret);
            break;
    }
    return ret;
}

/* ---- Memory-mapped registers (PCI BAR 0) ---------------------------------- */

/* The 64111's BAR 0 is 256 bytes. The 64317's is taken as 4 KB: Oak's GM6431
   OAKDD32.DLL writes the video windows' YV12 chroma addresses at 1B8h/1C8h
   and its 3D engine's registers from 100h up. 100h-1FFh is a store. */
static uint8_t
spitfire_mmio_readb(uint32_t addr, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    addr &= (spf->chip == SPITFIRE_64317) ? 0x1fff : 0xff;
    if (addr >= 0x1000)
        return spitfire_3d_read(spf, addr & 0xfff) >> ((addr & 3) * 8);
    if (addr >= 0x200)
        return 0xff;
    if (addr >= 0x100) {
        spitfire_log(4, "Spitfire: MM%03x -> %02x\n", addr, spf->mm_hi[addr & 0xff]);
        return spf->mm_hi[addr & 0xff];
    }
    return spitfire_mm_read(spf, addr);
}

static uint16_t
spitfire_mmio_readw(uint32_t addr, void *priv)
{
    return spitfire_mmio_readb(addr, priv) | (spitfire_mmio_readb(addr + 1, priv) << 8);
}

static uint32_t
spitfire_mmio_readl(uint32_t addr, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    if ((spf->chip == SPITFIRE_64317) && ((addr & 0x1003) == 0x1000))
        return spitfire_3d_read(spf, addr & 0xfff);
    return spitfire_mmio_readw(addr, priv) | (spitfire_mmio_readw(addr + 2, priv) << 16);
}

static void
spitfire_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    addr &= (spf->chip == SPITFIRE_64317) ? 0x1fff : 0xff;
    if (addr >= 0x1000) {
        spitfire_3d_write(spf, addr & 0xfff, (uint32_t) val << ((addr & 3) * 8), 0xffu << ((addr & 3) * 8));
        return;
    }
    if (addr >= 0x200)
        return;
    if (addr >= 0x100) {
        spitfire_log(3, "Spitfire: MM%03x <- %02x\n", addr, val);
        spf->mm_hi[addr & 0xff] = val;
        return;
    }
    spitfire_mm_write(spf, addr, val);
}

static void
spitfire_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    if ((spf->chip == SPITFIRE_64317) && ((addr & 0x1001) == 0x1000)) {
        spitfire_3d_write(spf, addr & 0xfff, (uint32_t) val << ((addr & 2) * 8), 0xffffu << ((addr & 2) * 8));
        return;
    }
    spitfire_mmio_writeb(addr, val & 0xff, priv);
    spitfire_mmio_writeb(addr + 1, val >> 8, priv);
}

static void
spitfire_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    if ((spf->chip == SPITFIRE_64317) && ((addr & 0x1003) == 0x1000)) {
        spitfire_3d_write(spf, addr & 0xfff, val, 0xffffffff);
        return;
    }
    spitfire_mmio_writew(addr, val & 0xffff, priv);
    spitfire_mmio_writew(addr + 2, val >> 16, priv);
}

/* ---- The VGA core --------------------------------------------------------- */

/* On the VGA core (vid_vga_core.c): the frame buffer aperture. */
static void
spitfire_lin_writeb(uint32_t addr, uint8_t val, void *priv)
{
    svga_t     *svga = (svga_t *) priv;
    spitfire_t *spf  = (spitfire_t *) svga->priv;

    if ((spf->regs[0x22] & 0x02) && (spf->chip == SPITFIRE_64317)) {
        spitfire_cop_host_write(spf, val, 1);
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_b;
    addr &= svga->decode_mask;
    if (addr < svga->vram_max)
        vgacore_write_at(svga, addr, val);
}

static void
spitfire_lin_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_t     *svga = (svga_t *) priv;
    spitfire_t *spf  = (spitfire_t *) svga->priv;

    if ((spf->regs[0x22] & 0x02) && (spf->chip == SPITFIRE_64317)) {
        spitfire_cop_host_write(spf, val, 2);
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_w;
    addr &= svga->decode_mask;
    if (addr < svga->vram_max)
        vgacore_writew_at(svga, addr, val);
}

static void
spitfire_lin_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_t     *svga = (svga_t *) priv;
    spitfire_t *spf  = (spitfire_t *) svga->priv;

    if ((spf->regs[0x22] & 0x02) && (spf->chip == SPITFIRE_64317)) {
        spitfire_cop_host_write(spf, val, 4);
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_l;
    addr &= svga->decode_mask;
    if (addr < svga->vram_max)
        vgacore_writel_at(svga, addr, val);
}

static uint8_t
spitfire_lin_readb(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_b;
    addr &= svga->decode_mask;
    return (addr < svga->vram_max) ? vgacore_read_at(svga, addr) : 0xff;
}

static uint16_t
spitfire_lin_readw(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_w;
    addr &= svga->decode_mask;
    return (addr < svga->vram_max) ? (vgacore_read_at(svga, addr) | (vgacore_read_at(svga, addr + 1) << 8)) : 0xffff;
}

static uint32_t
spitfire_lin_readl(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_l;
    addr &= svga->decode_mask;
    return (addr < svga->vram_max) ? vgacore_readl_at(svga, addr) : 0xffffffff;
}

/* The dots' clock. The CRTC's characters are eight pixels of any size, and last the
   table's HCLK: CCLK (8 VCLKs, or 4 with 21h bit 4) times that divider. */
static double
spitfire_core_clock(svga_t *svga, UNUSED(int sel))
{
    const spitfire_t *spf = (spitfire_t *) svga->priv;
    const double      hz  = spitfire_vclk((spitfire_t *) spf);

    if (!spitfire_bpp(spf))
        return hz;
    /* Mode 4, two 8-bit pixels a clock on the 16-bit bus, runs on half the pixel clock. The
       64111's generator gives the pixel clock: its BIOS writes 110 MHz for 1280x1024 there too. */
    if ((spf->regs[0x38] & 0x0f) == 0x04)
        return hz * 4.0 / (double) (((spf->regs[0x21] & 0x10) ? 4 : 8) * spitfire_mul(spf));
    return hz * 8.0 / (double) (((spf->regs[0x21] & 0x10) ? 4 : 8) * spitfire_mul(spf));
}

static void
spitfire_core_timing(svga_t *svga)
{
    spitfire_t    *spf  = (spitfire_t *) svga->priv;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    const uint8_t *er   = spf->regs;
    const int      bpp  = spitfire_bpp(spf);
    const int      vmul = (svga->crtc[0x17] & 0x04) ? 2 : 1;

    spitfire_core_set_banks(spf);
    if (er[0x30] & 0x01)
        c->vtotal += 0x400 * vmul;
    if (er[0x30] & 0x02) /* (the display's end has no bit 10) */
        c->vblank_start += 0x400 * vmul;
    if (er[0x30] & 0x04)
        c->vsync_start += 0x400 * vmul;
    c->ext.row_hi   = (er[0x30] & 0x08) << 5;
    c->ext.ilace    = !!(er[0x30] & 0x80);
    c->ext.start_hi = (uint32_t) (er[0x31] & 0x7f) << 16;
    if (er[0x33] & 0x01)
        c->ext.ma_mask = 0xffff; /* round in the first 256 KB */
    c->ext.chain4 = !!(er[0x21] & 0x04);
    if (er[0x21] & 0x04)
        c->flags |= VGACORE_PACKED_C4;
    else
        c->flags &= ~VGACORE_PACKED_C4;

    svga->bpp = bpp ? bpp : 8;
    if (bpp) {
        /* The offset and the start count quad words; the data goes to the DAC past the
           palette and the panning. */
        c->dots            = 8;
        c->ext.start_shift = 1;
        c->ext.row_mul     = 4;
        c->ext.pan_off     = 1;
        c->ext.pix8        = 3;
        c->ext.hicolor     = (bpp > 8) ? bpp : 0;
        c->ext.border_hi = 0x10000 | er[0x39] | ((uint32_t) er[0x3a] << 8);
    }

    spitfire_log(2, "Spitfire: %d chars, %d lines, %d bpp, ER21 %02x ER22 %02x ER38 %02x XR30 %02x CR13 %02x CR14 %02x CR17 %02x "
                    "htotal %d vtotal %d SR1 %02x ER06 %02x ER30 %02x ER33 %02x clock %.3f MHz\n",
                 c->hdispend, c->vdispend, bpp, er[0x21], er[0x22], er[0x38], spf->xio[0x30], svga->crtc[0x13], svga->crtc[0x14],
                 svga->crtc[0x17], c->htotal, c->vtotal, svga->seqregs[1], er[0x06], er[0x30], er[0x33], c->dot_clock / 1000000.0);
}

/* The video windows and the cursor, over the line the core drew. */
static int
spitfire_core_pointer(svga_t *svga, int line, int draw)
{
    spitfire_t     *spf = (spitfire_t *) svga->priv;
    vgacore_t      *c   = (vgacore_t *) svga->vgacore;
    const int       dpc = c->dots * c->dot_div;
    int             n;
    int             w;
    int             keyed = 0;
    int             cur;
    int             win;
    uint32_t       *cell;
    uint32_t       *p;
    const uint16_t *idx = NULL;
    uint32_t        buf[VGACORE_LINE_MAX];
    uint16_t        ibuf[VGACORE_LINE_MAX];

    if (!draw && (spf->cur_frame != c->frame)) {
        spf->cur_frame       = c->frame;
        svga->hwcursor_latch = svga->hwcursor;
    }
    cur = spitfire_cursor_on(spf, line);
    win = spitfire_windows_on(spf, line, &keyed);
    if (!draw) {
        c->keep_idx = keyed && (svga->bpp == 8);
        return cur || win;
    }

    /* The dots a pixel takes. */
    n = (!c->ext.pix8 && (svga->attrregs[0x10] & 0x40)) ? 2 : 1;
    n *= c->dot_div;
    w    = (c->hdispend * dpc) / n;
    cell = vgacore_char_cell(svga, 0);
    if ((n == 1) && cell && (vgacore_char_cell(svga, c->hdispend - 1) == (cell + (c->hdispend - 1) * dpc))) {
        p = cell;
        if (c->keep_idx)
            idx = &c->line_idx[cell - c->line_buf];
    } else {
        for (int i = 0; i < w; i++) {
            cell    = vgacore_char_cell(svga, (i * n) / dpc);
            buf[i]  = cell ? cell[(i * n) % dpc] : 0;
            ibuf[i] = cell ? c->line_idx[(cell - c->line_buf) + (i * n) % dpc] : VGACORE_IDX_BLACK;
        }
        p = buf;
        if (c->keep_idx)
            idx = ibuf;
    }
    if (win)
        spitfire_windows_line(spf, line, p, idx, w);
    if (cur)
        spitfire_cursor_line(spf, line, p, w);
    if (p == buf) {
        for (int d = 0; d < (w * n); d++) {
            cell = vgacore_char_cell(svga, d / dpc);
            if (cell)
                cell[d % dpc] = buf[d / n];
        }
    }
    return 1;
}

static void
spitfire_core_out(spitfire_t *spf, uint16_t addr, uint8_t val)
{
    svga_t       *svga = &spf->svga;
    const uint8_t gr6  = svga->gdcreg[6];

    switch (addr) {
        case 0x3de:
            spf->ext_idx = val;
            return;
        case 0x3df:
            vgacore_catch_up(svga);
            spitfire_ext_write(spf, spf->ext_idx, val);
            return;
        case 0x3b4:
        case 0x3d4:
            val &= 0x3f;
            break;
        case 0x3b5:
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                return;
            if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d))
                spitfire_start_written(spf);
            break;
        default:
            break;
    }
    vgacore_out(addr, val, svga);
    if (gr6 != svga->gdcreg[6]) {
        spitfire_update_mem(spf);
        svga_recalctimings(svga); /* text or graphics */
    } else if ((addr == 0x3c5) && (svga->seqaddr == 4))
        spitfire_core_set_banks(spf);
}

/* The banks (23h reads, 24h writes). Past the fitted memory there is nothing, not the memory
   again: Oak's Windows 9x drivers size it through here, and take 8 MB for what wraps. */
static uint32_t
spitfire_core_bank(svga_t *svga, uint32_t a, int write)
{
    const uint32_t bank = write ? svga->write_bank : svga->read_bank;
    const int      c4   = (svga->seqregs[4] & 0x08) || ((spitfire_t *) svga->priv)->regs[0x21] & 0x04;
    const uint32_t at   = ((a + bank) << (c4 ? 0 : 2)) & svga->decode_mask;

    return (at < svga->vram_max) ? bank : 0x80000000u;
}

/* The core adds the banks itself (faster) while nothing in the window can be past the memory. */
static void
spitfire_core_set_banks(spitfire_t *spf)
{
    svga_t        *svga = &spf->svga;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    const uint32_t bank = (svga->read_bank > svga->write_bank) ? svga->read_bank : svga->write_bank;
    const int      c4   = (svga->seqregs[4] & 0x08) || (spf->regs[0x21] & 0x04);
    const uint32_t end  = (bank + ((svga->gdcreg[6] & 0x0c) ? 0x10000 : 0x20000)) << (c4 ? 0 : 2);
    const int      over = end > svga->vram_max;

    if (over != (c->cpu_bank != NULL)) {
        c->cpu_bank = over ? spitfire_core_bank : NULL;
        vgacore_path_changed(svga);
    }
}

static void
spitfire_core_init(spitfire_t *spf)
{
    svga_t    *svga = &spf->svga;
    vgacore_t *c;

    vgacore_init(svga, VGACORE_NO_IRQ);
    c              = (vgacore_t *) svga->vgacore;
    c->clock_hz    = spitfire_core_clock;
    c->timing_hook = spitfire_core_timing;
    c->pointer     = spitfire_core_pointer;
    c->cpu_bank    = spitfire_core_bank;
    c->card        = spf;
    svga_recalctimings(svga);
    spitfire_core_set_banks(spf);
}

/* ---- PCI ------------------------------------------------------------------ */

static void
spitfire_update_mappings(spitfire_t *spf)
{
    io_removehandler(0x03b0, 0x000c, spitfire_in, NULL, NULL, spitfire_out, NULL, NULL, spf);
    io_removehandler(0x03c0, 0x0020, spitfire_in, NULL, NULL, spitfire_out, NULL, NULL, spf);
    if (spf->xio_base)
        io_removehandler(spf->xio_base, 0x100, spitfire_xio_read, NULL, NULL, spitfire_xio_write, NULL, NULL, spf);

    if (spf->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO) {
        io_sethandler(0x03b0, 0x000c, spitfire_in, NULL, NULL, spitfire_out, NULL, NULL, spf); /* the monochrome addresses */
        /* 3DEh/3DFh, the extended registers, are in this range: registered a second time, a
           write there ran twice, and one to ER14 (which comes back here) freed the node that
           outw() was about to go on to: rare crashes */
        io_sethandler(0x03c0, 0x0020, spitfire_in, NULL, NULL, spitfire_out, NULL, NULL, spf);
        spf->xio_base = (spf->pci_regs[0x19] << 8) | (spf->pci_regs[0x1a] << 16);
        if (spf->xio_base && (spf->xio_base < 0x10000))
            io_sethandler(spf->xio_base, 0x100, spitfire_xio_read, NULL, NULL, spitfire_xio_write, NULL, NULL, spf);
        else
            spf->xio_base = 0;
    } else
        spf->xio_base = 0;

    spitfire_update_mem(spf);
}

static void
spitfire_update_mem(spitfire_t *spf)
{
    svga_t  *svga = &spf->svga;
    uint32_t base;

    mem_mapping_disable(&svga->mapping);
    mem_mapping_disable(&spf->linear_mapping);
    mem_mapping_disable(&spf->mmio_mapping);

    if (!(spf->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return;

    switch (svga->gdcreg[6] & 0x0c) {
        case 0x0:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
            svga->banked_mask = 0xffff;
            break;
        case 0x4:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
            svga->banked_mask = 0xffff;
            break;
        case 0x8:
            mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
        default:
            mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
    }

    base = (spf->pci_regs[0x17] << 24) | ((spf->pci_regs[0x16] & 0x80) << 16);
    if (base && (spf->regs[0x15] & 0x40))
        mem_mapping_set_addr(&spf->linear_mapping, base, 0x800000);

    base = (spf->pci_regs[0x13] << 24) | (spf->pci_regs[0x12] << 16) |
           ((spf->pci_regs[0x11] & ((spf->chip == SPITFIRE_64317) ? 0xe0 : 0xff)) << 8);
    if (base && (spf->regs[0x15] & 0x80))
        mem_mapping_set_addr(&spf->mmio_mapping, base, (spf->chip == SPITFIRE_64317) ? 0x2000 : 0x100);
}

static uint8_t
spitfire_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const spitfire_t *spf = (spitfire_t *) priv;
    uint8_t           ret = 0xff;

    if (func)
        return 0xff;

    switch (addr) {
        case 0x00:
            ret = 0x4e;
            break;
        case 0x01:
            ret = 0x10;
            break;
        case 0x02:
            ret = spf->device_id & 0xff;
            break;
        case 0x03:
            ret = spf->device_id >> 8;
            break;
        case 0x04:
            ret = spf->pci_regs[0x04] & 0xa7;
            break;
        case 0x05:
            ret = spf->pci_regs[0x05] & 0x02;
            break;
        case 0x06:
            ret = 0x80;
            break;
        case 0x07:
            ret = 0x02; /* medium DEVSEL */
            break;
        case 0x08:
            ret = spf->revision;
            break;
        case 0x09:
        case 0x0a:
            ret = 0x00;
            break;
        case 0x0b:
            ret = 0x03;
            break;
        case 0x10: /* BAR 0: memory-mapped registers, 256 bytes (64317: 8 KB, the 3D engine in the upper half) */
            ret = 0x00;
            break;
        case 0x11:
            ret = spf->pci_regs[0x11] & ((spf->chip == SPITFIRE_64317) ? 0xe0 : 0xff);
            break;
        case 0x12:
        case 0x13:
            ret = spf->pci_regs[addr];
            break;
        case 0x14: /* BAR 1: frame buffer, 8 MB */
        case 0x15:
            ret = 0x00;
            break;
        case 0x16:
            ret = spf->pci_regs[0x16] & 0x80;
            break;
        case 0x17:
            ret = spf->pci_regs[0x17];
            break;
        case 0x18: /* BAR 2: extended I/O, 256 bytes */
            ret = 0x01;
            break;
        case 0x19:
        case 0x1a:
        case 0x1b:
            ret = spf->pci_regs[addr];
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            ret = spf->pci_regs[addr];
            break;
        case 0x30:
            ret = spf->pci_regs[0x30] & 0x01;
            break;
        case 0x31: /* 32K: address bits 15 and up */
            ret = spf->pci_regs[0x31] & 0x80;
            break;
        case 0x32:
        case 0x33:
            ret = spf->pci_regs[addr];
            break;
        case 0x3c:
            ret = spf->pci_regs[0x3c];
            break;
        case 0x3d:
            ret = PCI_INTA;
            break;
        case 0x3e:
            ret = 0xff;
            break;
        case 0x3f:
            ret = 0x01;
            break;
        default:
            ret = 0x00;
            break;
    }
    return ret;
}

static void
spitfire_update_rom(spitfire_t *spf)
{
    if ((spf->pci_regs[0x30] & 0x01) && (spf->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        const uint32_t a = (spf->pci_regs[0x33] << 24) | (spf->pci_regs[0x32] << 16) | ((spf->pci_regs[0x31] & 0x80) << 8);
        mem_mapping_set_addr(&spf->bios_rom.mapping, a, 0x8000);
    } else
        mem_mapping_disable(&spf->bios_rom.mapping);
}

static void
spitfire_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    if (func)
        return;

    switch (addr) {
        case 0x04:
            spf->pci_regs[0x04] = val & 0xa7;
            spitfire_update_mappings(spf);
            spitfire_update_rom(spf);
            break;
        case 0x05:
            spf->pci_regs[0x05] = val & 0x02;
            break;
        case 0x07:
            spf->pci_regs[0x07] &= ~(val & 0x38);
            break;
        case 0x11:
        case 0x12:
        case 0x13:
        case 0x16:
        case 0x17:
        case 0x19:
        case 0x1a:
        case 0x1b:
            spf->pci_regs[addr] = val;
            spitfire_update_mappings(spf);
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            spf->pci_regs[addr] = (addr == 0x30) ? (val & 0x01) : val;
            spitfire_update_rom(spf);
            break;
        case 0x3c:
            spf->pci_regs[0x3c] = val;
            break;
        default:
            break;
    }
}

/* INTA is the OR of the co-processor's (MM 11h bit 4 with bit 0), the video port's
   on extended I/O A0h, the 64111's video interrupt on ER0Ah/0Bh and the 64317's
   3D engine (ER04h bit 5 lets it through). */
void
spitfire_update_irq(spitfire_t *spf)
{
    const int cop = (spf->mm[0x11] & 0x11) == 0x11;
    const int xio = (spf->xio_raw[0xa0] & 0x20) && (spf->xio_raw[0xa0] & 0x18);
    const int er  = (spf->chip == SPITFIRE_64111) && (spf->regs[0x0a] & 0x58) && (spf->regs[0x0b] & 0x22);

    if (cop || xio || er || spitfire_3d_irq(spf))
        pci_set_irq(spf->slot, PCI_INTA, &spf->irq_state);
    else
        pci_clear_irq(spf->slot, PCI_INTA, &spf->irq_state);
}

/* ---- Device ---------------------------------------------------------------- */

static void
spitfire_vblank_start(svga_t *svga)
{
    spitfire_t *spf = (spitfire_t *) svga->priv;

    spitfire_video_vblank(spf);
}

static void *
spitfire_init(const device_t *info)
{
    spitfire_t *spf = calloc(1, sizeof(spitfire_t));
    const char *fn;

    spf->chip       = info->local;
    spf->device_id  = (spf->chip == SPITFIRE_64317) ? 0x0317 : 0x0111;
    spf->revision   = 0x00;
    spf->vram_size  = device_get_config_int("memory") << 20;
    spf->hicolor    = 16;

    if (spf->chip == SPITFIRE_64317)
        fn = BIOS_WARP5_PATH;
    else if (device_get_config_int("bios") == 1)
        fn = BIOS_64111_PATH;
    else
        fn = BIOS_RV111_PATH;
    rom_init(&spf->bios_rom, fn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&spf->bios_rom.mapping);

    video_inform_card(&spf->svga.timing, &timing_spitfire, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    svga_init(info, &spf->svga, spf, spf->vram_size, spitfire_recalctimings, spitfire_in, spitfire_out,
              spitfire_hwcursor_draw, spitfire_overlay_draw);
    spf->core = !vgacore_legacy_forced();
    if (spf->core) {
        spf->svga.vsync_callback = spitfire_vblank_start; /* the core latches the start address there */
        spitfire_core_init(spf);
    } else
        spf->svga.vblank_start = spitfire_vblank_start;
    spf->svga.decode_mask   = 0x7fffff;
    spf->svga.packed_chain4 = 1;

    if (spf->core)
        mem_mapping_add(&spf->linear_mapping, 0, 0, spitfire_lin_readb, spitfire_lin_readw, spitfire_lin_readl,
                        spitfire_lin_writeb, spitfire_lin_writew, spitfire_lin_writel, NULL, MEM_MAPPING_EXTERNAL,
                        &spf->svga);
    else
        mem_mapping_add(&spf->linear_mapping, 0, 0, svga_readb_linear, svga_readw_linear, svga_readl_linear,
                        svga_writeb_linear, svga_writew_linear, svga_writel_linear, NULL, MEM_MAPPING_EXTERNAL,
                        &spf->svga);
    mem_mapping_add(&spf->mmio_mapping, 0, 0, spitfire_mmio_readb, spitfire_mmio_readw, spitfire_mmio_readl,
                    spitfire_mmio_writeb, spitfire_mmio_writew, spitfire_mmio_writel, NULL, MEM_MAPPING_EXTERNAL,
                    spf);
    mem_mapping_disable(&spf->linear_mapping);
    mem_mapping_disable(&spf->mmio_mapping);
    mem_mapping_disable(&spf->svga.mapping);

    /* Straps. 07h: PCI bus (bits 4:2 = 100b), 256Kx16 DRAM, an 8-bit ROM. 08h: ROM
       decode on, 32K, a 33 MHz bus. */
    /* 3DF index 0 reads 6 and index 1 bits 7:4 0 on the 64111: the BIOS and
       OAKI2C.DLL tell it from the older Spitfires so (the I2C lines then sit at
       extended I/O 90h). */
    /* 3DF index 0: 6 the 64111, 9 the 64217, 0Ah the 64217's successor, 0Bh
       the 64317. Index 1 bits 7:4 are the revision: Oak's driver has Direct3D
       only from revision 1 on. Which one the boards had is not known. */
    spf->regs[0x00] = (spf->chip == SPITFIRE_64317) ? 0x0b : 0x06;
    spf->regs[0x01] = (spf->chip == SPITFIRE_64317) ? 0x10 : 0x00;
    spf->regs[0x02] = 0x0a;
    spf->regs[0x07] = 0x30;
    spf->regs[0x08] = 0x84;
    spf->regs[0x09] = 0x00;
    /* The board straps, which Oak's software reads as a board ID (OAKDET16.DLL):
       TVAPP1 looks for a tuner only with bit 1 clear and wants bit 3 or 4 set.
       The RV111's own value is not known. */
    spf->regs[0x0d] = 0xfd;
    spf->regs[0x10] = 0xf5;
    spf->regs[0x15] = 0x40;
    spf->regs[0x19] = 0x01;
    spf->regs[0x20] = 0x81;
    spf->regs[0x26] = 0x01;
    spf->regs[0x27] = 0x10;
    spf->regs[0x28] = 0x03;
    spf->regs[0x29] = 0x04;

    spf->pci_regs[0x04] = 0x00;
    spf->pci_regs[0x33] = 0x00;

    spf->i2c = i2c_gpio_init("i2c_spitfire");

    spitfire_cop_init(spf);
    spitfire_video_init(spf);
    if (spf->chip == SPITFIRE_64317)
        spitfire_3d_init(spf);

    pci_add_card(PCI_ADD_NORMAL, spitfire_pci_read, spitfire_pci_write, spf, &spf->slot);

    return spf;
}

static void
spitfire_close(void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    spitfire_video_close(spf);
    spitfire_3d_close(spf);
    vgacore_close(&spf->svga);
    svga_close(&spf->svga);
    i2c_gpio_close(spf->i2c);
    free(spf);
}

static void
spitfire_speed_changed(void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    svga_recalctimings(&spf->svga);
}

static void
spitfire_force_redraw(void *priv)
{
    spitfire_t *spf = (spitfire_t *) priv;

    spf->svga.fullchange = spf->svga.monitor->mon_changeframecount;
    vgacore_invalidate(&spf->svga);
}

static int
rv111_available(void)
{
    return rom_present(BIOS_RV111_PATH);
}

static int
warp5_available(void)
{
    return rom_present(BIOS_WARP5_PATH);
}

#define SPITFIRE_MEM_CONFIG(def)                                                     \
    {                                                                                \
        .name           = "memory",                                                  \
        .description    = "Memory size",                                             \
        .type           = CONFIG_SELECTION,                                          \
        .default_string = NULL,                                                      \
        .default_int    = (def),                                                     \
        .file_filter    = NULL,                                                      \
        .spinner        = { 0 },                                                     \
        .selection      = {                                                          \
            { .description = "1 MB", .value = 1 },                                   \
            { .description = "2 MB", .value = 2 },                                   \
            { .description = "4 MB", .value = 4 },                                   \
            { .description = ""                }                                     \
        },                                                                           \
        .bios           = { { 0 } }                                                  \
    }

static const device_config_t rv111_config[] = {
    // clang-format off
    SPITFIRE_MEM_CONFIG(2),
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Real Vision RV111 (111.18, 1996-08-31)", .value = 0 },
            { .description = "Oak OTI-64111 (1996-11-05)",             .value = 1 },
            { .description = ""                                                   }
        },
        .bios           = { { 0 } }
    },
    SPITFIRE_TV_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t warp5_config[] = {
    // clang-format off
    SPITFIRE_MEM_CONFIG(4),
    SPITFIRE_TV_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t oti64111_rv111_device = {
    .name          = "Real Vision RV111 (Oak OTI-64111 Spitfire, TV)",
    .internal_name = "oti64111_rv111",
    .flags         = DEVICE_PCI,
    .local         = SPITFIRE_64111,
    .init          = spitfire_init,
    .close         = spitfire_close,
    .reset         = NULL,
    .available     = rv111_available,
    .speed_changed = spitfire_speed_changed,
    .force_redraw  = spitfire_force_redraw,
    .config        = rv111_config
};

const device_t oti64317_warp5_device = {
    .name          = "Oak Warp 5 (OTI-64317, TV)",
    .internal_name = "oti64317_warp5",
    .flags         = DEVICE_PCI,
    .local         = SPITFIRE_64317,
    .init          = spitfire_init,
    .close         = spitfire_close,
    .reset         = NULL,
    .available     = warp5_available,
    .speed_changed = spitfire_speed_changed,
    .force_redraw  = spitfire_force_redraw,
    .config        = warp5_config
};
