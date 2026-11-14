/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Intel 810/815 chipset family's internal graphics controller
 *          (the GMCH's device 2: 82810 7121h, 82810-DC100 7123h, 82810E
 *          7125h, 82815 1132h).
 *
 *          From the Intel 815 Chipset Graphics Controller Programmer's
 *          Reference Manual (July 2000, "PRM") and the 82815 GMCH datasheet
 *          (June 2000). The graphics core of the 810 family is the same; the
 *          815 adds AGP (which the GMCH decides) and nothing the core sees.
 *
 *          Memory: VGA modes use the "stolen" block below TSEG that the
 *          GMCH's GMS bits (device 0, 70h) reserve, 512 KB or 1 MB. It is
 *          kept as svga's own video memory: every view of those pages (the
 *          A0000h window, a GTT entry pointing into them, the display) goes
 *          there, so all of them stay coherent. Everything else lives in a
 *          64 MB graphics address space mapped page by page through the GTT
 *          (PRM 3.4.1, 4): the aperture (GMADR), the hi-res display and the
 *          engines read and write system memory through it. The 4 MB display
 *          cache (the DC100's and the 815's local memory) is not emulated:
 *          its detection (PRM 2.3.1.3) fails, as on a board without one.
 *
 *          Hi-res (PIXCONF GUI mode) display: each scan line is gathered
 *          through the GTT into a shadow of the graphics address space and
 *          drawn by svga's renderers from there.
 *
 * Authors: Beige contributors.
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
#include "cpu.h"
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/plat.h>
#include <beige/plat_unused.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_i81x.h>

#define I81X_GA_SIZE    0x04000000 /* the graphics address space: 64 MB */
#define I81X_GTT_N      (I81X_GA_SIZE >> 12)
#define I81X_MMIO_SIZE  0x00080000

enum {
    I81X_810 = 0,
    I81X_810DC,
    I81X_810E,
    I81X_815
};

typedef struct i81x_t {
    svga_t svga;

    int      chip;
    uint16_t device_id;
    uint8_t  rev;
    uint8_t  pci_slot;
    uint8_t  irq_state;
    uint8_t  pci_regs[256];

    /* From the GMCH. */
    int      gmch_enabled;
    uint32_t stolen_base;
    uint32_t stolen_size;
    int      aperture_32m;

    mem_mapping_t aperture_mapping;
    mem_mapping_t mmio_mapping;

    uint32_t gtt[I81X_GTT_N];
    uint32_t pgtbl_ctl;
    uint32_t pgtbl_er;
    uint32_t fence[8];

    /* Instruction, memory and interrupt control (01000h-02FFFh), stored. */
    uint32_t ring[2][4];
    uint32_t hws_pga;
    uint32_t ipeir;
    uint32_t ipehr;
    uint32_t nopid;
    uint16_t hwstam;
    uint16_t ier;
    uint16_t iir;
    uint16_t imr;
    uint16_t eir;
    uint16_t emr;
    uint16_t esr;
    uint8_t  instpm;
    uint32_t fw_blc;
    uint32_t mem_mode;
    uint8_t  drt;
    uint8_t  dramcl;
    uint8_t  dramch;

    uint32_t hvsync;
    uint32_t gpioa;
    uint32_t gpiob;

    uint32_t dclk[4]; /* DCLK_0D, _1D, _2D, LCD_CLKD */
    uint32_t dclk_ds;
    uint32_t pwr_clkc;

    uint32_t lcdtv[16];

    uint32_t disp_slc;
    uint32_t pixconf;
    uint32_t bltcntl;
    uint32_t swf[3];
    uint32_t dplybase;
    uint32_t dplybase_act;
    uint32_t dplystas;
    uint32_t curcntr;
    uint32_t curbase;
    uint32_t curpos;
    uint32_t curcntr_act;
    uint32_t curbase_act;
    uint32_t curpos_act;

    uint32_t ovl[0x60]; /* 30000h-3017Fh, stored */

    uint32_t start_act; /* the extended start address, latched at VSYNC */

    /* The 8 extended palette locations (PIXCONF bit 8): 4-7 the cursor's. */
    uint8_t  ext_pal[8][3];
    int      ext_pal_idx;

    uint8_t *shadow;     /* the hi-res display's view of the graphics space */
    uint8_t *shadow_chg; /* its changedvram */
    void   (*render_hi)(svga_t *svga);
    int      gui;

    void *i2c;
    void *ddc;
} i81x_t;

static i81x_t *i81x_active;

static video_timings_t timing_i81x = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 6, .read_w = 6, .read_l = 4 };

#ifdef ENABLE_I81X_LOG
int i81x_do_log = ENABLE_I81X_LOG;

static void
i81x_log(const char *fmt, ...)
{
    va_list ap;

    if (i81x_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i81x_log(fmt, ...)
#endif

/* ------------------------------------------------------------------ memory */

/* A physical page as the graphics controller reaches it: the stolen block is
   svga's video memory, the rest system RAM; NULL past the top of memory. */
static uint8_t *
i81x_phys_ptr(i81x_t *dev, uint32_t phys)
{
    if (dev->stolen_size && (phys >= dev->stolen_base) && (phys < (dev->stolen_base + dev->stolen_size)))
        return dev->svga.vram + (phys - dev->stolen_base);
    if (phys < (mem_size << 10))
        return ram + phys;
    return NULL;
}

/* A graphics address through the GTT; NULL for an invalid entry (T1T0 00 or
   V clear: the real chip raises a page table error) or local memory (01). */
static uint8_t *
i81x_ga_ptr(i81x_t *dev, uint32_t ga)
{
    const uint32_t pte = dev->gtt[(ga >> 12) & (I81X_GTT_N - 1)];
    uint8_t       *p;

    if (!(pte & 1) || (((pte >> 1) & 3) == 1) || (((pte >> 1) & 3) == 2))
        return NULL;
    p = i81x_phys_ptr(dev, pte & 0x3ffff000);
    return p ? (p + (ga & 0xfff)) : NULL;
}

static uint32_t
i81x_gtt_phys_read(i81x_t *dev, uint32_t addr)
{
    const uint8_t *p = i81x_phys_ptr(dev, addr);

    return p ? *(const uint32_t *) p : 0;
}

/* PGTBL_CTL: bit 0 enable, 31:12 the GTT's physical base. */
static void
i81x_gtt_reload(i81x_t *dev)
{
    const uint32_t base = dev->pgtbl_ctl & 0xfffff000;

    for (int i = 0; i < I81X_GTT_N; i++)
        dev->gtt[i] = (dev->pgtbl_ctl & 1) ? i81x_gtt_phys_read(dev, base + (i << 2)) : 0;
}

uint8_t
i81x_ga_readb(void *priv, uint32_t ga)
{
    const uint8_t *p = i81x_ga_ptr((i81x_t *) priv, ga);

    return p ? *p : 0xff;
}

void
i81x_ga_writeb(void *priv, uint32_t ga, uint8_t val)
{
    uint8_t *p = i81x_ga_ptr((i81x_t *) priv, ga);

    if (p)
        *p = val;
}

uint32_t
i81x_ga_readl(void *priv, uint32_t ga)
{
    if ((ga & 0xfff) <= 0xffc) {
        const uint8_t *p = i81x_ga_ptr((i81x_t *) priv, ga);

        return p ? *(const uint32_t *) p : 0xffffffff;
    }
    return i81x_ga_readb(priv, ga) | (i81x_ga_readb(priv, ga + 1) << 8) | (i81x_ga_readb(priv, ga + 2) << 16) |
           ((uint32_t) i81x_ga_readb(priv, ga + 3) << 24);
}

void
i81x_ga_writel(void *priv, uint32_t ga, uint32_t val)
{
    if ((ga & 0xfff) <= 0xffc) {
        uint8_t *p = i81x_ga_ptr((i81x_t *) priv, ga);

        if (p)
            *(uint32_t *) p = val;
        return;
    }
    for (int i = 0; i < 4; i++)
        i81x_ga_writeb(priv, ga + i, val >> (i << 3));
}

/* The aperture (GMADR): the CPU's window on the graphics space, 32 or 64 MB. */
static uint32_t
i81x_ap_addr(i81x_t *dev, uint32_t addr)
{
    return (addr - dev->aperture_mapping.base) & (I81X_GA_SIZE - 1);
}

static uint8_t
i81x_ap_readb(uint32_t addr, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    return i81x_ga_readb(dev, i81x_ap_addr(dev, addr));
}

static uint16_t
i81x_ap_readw(uint32_t addr, void *priv)
{
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    return i81x_ga_readb(dev, ga) | (i81x_ga_readb(dev, ga + 1) << 8);
}

static uint32_t
i81x_ap_readl(uint32_t addr, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    return i81x_ga_readl(dev, i81x_ap_addr(dev, addr));
}

static void
i81x_ap_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    i81x_ga_writeb(dev, i81x_ap_addr(dev, addr), val);
}

static void
i81x_ap_writew(uint32_t addr, uint16_t val, void *priv)
{
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    i81x_ga_writeb(dev, ga, val & 0xff);
    i81x_ga_writeb(dev, ga + 1, val >> 8);
}

static void
i81x_ap_writel(uint32_t addr, uint32_t val, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    i81x_ga_writel(dev, i81x_ap_addr(dev, addr), val);
}

/* ------------------------------------------------------------------- VGA */

static void
i81x_recalc_banking(i81x_t *dev)
{
    svga_t       *svga = &dev->svga;
    const uint8_t gr10 = svga->gdcreg[0x10];

    svga->chain2_write = !(svga->seqregs[0x4] & 4);
    svga->chain4       = (svga->seqregs[0x4] & 8) || (gr10 & 0x04);
    svga->fast         = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                 ((svga->chain4 && svga->packed_chain4) || svga->fb_only) && !(svga->adv_flags & FLAG_ADDR_BY8);

    /* GR10 bit 0 pages the A0000h window by GR11 (64 KB pages) through the
       VGA buffer; GR10 = 01h alone is not supported by the chip. */
    if (gr10 & 0x01)
        svga->read_bank = svga->write_bank = (svga->gdcreg[0x11] << 16) & svga->vram_mask;
    else
        svga->read_bank = svga->write_bank = 0;
}

static void
i81x_out(uint16_t addr, uint8_t val, void *priv)
{
    i81x_t  *dev  = (i81x_t *) priv;
    svga_t  *svga = &dev->svga;
    uint8_t  old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c1:
            /* CR80 bit 1: the attribute controller's data at 3C1h. */
            if (svga->crtc[0x80] & 0x02) {
                svga_out(0x3c0, val, svga);
                return;
            }
            break;
        case 0x3c2:
            svga_out(addr, val, svga);
            svga_recalctimings(svga);
            return;
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            /* PIXCONF bit 8: the 8 extended palette locations through the DAC
               ports (the cursor's colours). */
            if (dev->pixconf & 0x100) {
                if (addr == 0x3c8) {
                    dev->ext_pal_idx = (val & 7) * 3;
                    return;
                }
                if (addr == 0x3c9) {
                    dev->ext_pal[(dev->ext_pal_idx / 3) & 7][dev->ext_pal_idx % 3] = val;
                    dev->ext_pal_idx = (dev->ext_pal_idx + 1) % 24;
                    return;
                }
            }
            break;
        case 0x3cf:
            if (svga->gdcaddr >= 0x10) {
                switch (svga->gdcaddr) {
                    case 0x10:
                        svga->gdcreg[0x10] = val & 0x1f;
                        i81x_recalc_banking(dev);
                        return;
                    case 0x11:
                        svga->gdcreg[0x11] = val;
                        i81x_recalc_banking(dev);
                        return;
                    case 0x14 ... 0x1f:
                        svga->gdcreg[svga->gdcaddr] = val;
                        return;
                    default:
                        return;
                }
            }
            svga_out(addr, val, svga);
            i81x_recalc_banking(dev);
            return;
        case 0x3c5:
            svga_out(addr, val, svga);
            if (svga->seqaddr == 0x04)
                i81x_recalc_banking(dev);
            return;
        case 0x3d4:
            svga->crtcreg = val;
            return;
        case 0x3d5:
            if (svga->crtcreg <= 0x18 || svga->crtcreg == 0x22 || svga->crtcreg == 0x24) {
                if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                    return;
                if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                    val = (svga->crtc[7] & ~0x10) | (val & 0x10);
                old                       = svga->crtc[svga->crtcreg];
                svga->crtc[svga->crtcreg] = val;
                if (old != val) {
                    if ((svga->crtcreg < 0xe) || (svga->crtcreg > 0x10)) {
                        if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                            svga->fullchange = 3;
                            svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                        } else {
                            svga->fullchange = svga->monitor->mon_changeframecount;
                            svga_recalctimings(svga);
                        }
                    }
                }
                return;
            }
            switch (svga->crtcreg) {
                case 0x30:
                case 0x31:
                case 0x32:
                case 0x33:
                case 0x41:
                    svga->crtc[svga->crtcreg] = val & 0x0f;
                    break;
                case 0x35:
                case 0x39:
                    svga->crtc[svga->crtcreg] = val & 0x01;
                    break;
                case 0x40:
                    svga->crtc[0x40] = val & 0xbf;
                    break;
                case 0x42:
                case 0x70:
                case 0x82:
                    svga->crtc[svga->crtcreg] = val;
                    break;
                case 0x80:
                    svga->crtc[0x80] = val & 0x03;
                    break;
                default:
                    return;
            }
            svga->fullchange = svga->monitor->mon_changeframecount;
            svga_recalctimings(svga);
            return;
        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
i81x_in(uint16_t addr, void *priv)
{
    i81x_t *dev  = (i81x_t *) priv;
    svga_t *svga = &dev->svga;
    uint8_t ret;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c1:
            ret = svga_in(addr, svga);
            break;
        case 0x3c9:
            if (dev->pixconf & 0x100) {
                ret = dev->ext_pal[(dev->ext_pal_idx / 3) & 7][dev->ext_pal_idx % 3];
                dev->ext_pal_idx = (dev->ext_pal_idx + 1) % 24;
                break;
            }
            ret = svga_in(addr, svga);
            break;
        case 0x3cf:
            if (svga->gdcaddr >= 0x10) {
                if ((svga->gdcaddr == 0x10) || (svga->gdcaddr == 0x11) || (svga->gdcaddr >= 0x14))
                    ret = svga->gdcreg[svga->gdcaddr];
                else
                    ret = 0x00;
                break;
            }
            ret = svga_in(addr, svga);
            break;
        case 0x3d4:
            ret = svga->crtcreg;
            break;
        case 0x3d5:
            if (svga->crtcreg <= 0x18 || svga->crtcreg == 0x22 || svga->crtcreg == 0x24) {
                ret = svga_in(addr, svga);
                break;
            }
            switch (svga->crtcreg) {
                case 0x30:
                case 0x31:
                case 0x32:
                case 0x33:
                case 0x35:
                case 0x39:
                case 0x40:
                case 0x41:
                case 0x42:
                case 0x70:
                case 0x80:
                case 0x82:
                    ret = svga->crtc[svga->crtcreg];
                    break;
                default:
                    ret = 0x00;
                    break;
            }
            break;
        default:
            ret = svga_in(addr, svga);
            break;
    }

    return ret;
}

/* The display PLL (PRM 14): 24 MHz (the 48 MHz DCLKREF halved) x the VCO
   loop divide (4 or 16) x (M + 2) / (N + 2) / P; the reset values give the
   VGA clocks, 25.2 and 28.3 MHz. MSR bits 3:2 pick DCLK0, 1 or 2. */
static float
i81x_getclock(int clock, void *priv)
{
    const i81x_t  *dev = (i81x_t *) priv;
    const int      i   = (clock > 2) ? 2 : clock;
    const uint32_t d   = dev->dclk[i];
    const uint8_t  sel = dev->dclk_ds >> (i << 3);
    const float    m   = (float) ((d & 0x3ff) + 2);
    const float    n   = (float) (((d >> 16) & 0x3ff) + 2);
    const float    loop = (sel & 0x04) ? 16.0f : 4.0f;
    const float    p    = (float) (1 << ((sel >> 4) & 7));

    return 24000000.0f * loop * m / n / p;
}

static void
i81x_render_gui(svga_t *svga)
{
    i81x_t        *dev   = (i81x_t *) svga->priv;
    uint8_t       *vram  = svga->vram;
    uint8_t       *chg   = svga->changedvram;
    const uint32_t bytes = (svga->hdisp + svga->scrollcache + 16) * ((svga->bpp + 7) >> 3) + 64;
    uint32_t       ga    = svga->memaddr & (I81X_GA_SIZE - 1);
    uint32_t       left  = bytes;

    while (left) {
        const uint32_t n = MIN(left, 0x1000 - (ga & 0xfff));
        const uint8_t *p = i81x_ga_ptr(dev, ga);

        if (p)
            memcpy(dev->shadow + ga, p, n);
        else
            memset(dev->shadow + ga, 0, n);
        ga = (ga + n) & (I81X_GA_SIZE - 1);
        left -= n;
    }

    svga->vram        = dev->shadow;
    svga->changedvram = dev->shadow_chg;
    svga->fullchange  = 2;
    dev->render_hi(svga);
    svga->vram        = vram;
    svga->changedvram = chg;
}

static void
i81x_recalctimings(svga_t *svga)
{
    i81x_t *dev = (i81x_t *) svga->priv;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock((svga->miscout >> 2) & 3, svga->priv);

    /* CR41: the pitch's high bits, whatever CR80 says (PRM 9.6.36). */
    svga->rowoffset |= (svga->crtc[0x41] & 0x0f) << 8;

    if (svga->crtc[0x80] & 0x01) {
        svga->vtotal      = svga->crtc[0x06] | ((svga->crtc[0x30] & 0x0f) << 8);
        svga->vtotal += 2;
        svga->dispend     = (svga->crtc[0x12] | ((svga->crtc[0x31] & 0x0f) << 8)) + 1;
        svga->vsyncstart  = (svga->crtc[0x10] | ((svga->crtc[0x32] & 0x0f) << 8)) + 1;
        svga->vblankstart = (svga->crtc[0x15] | ((svga->crtc[0x33] & 0x0f) << 8)) + 1;
        svga->htotal |= (svga->crtc[0x35] & 0x01) << 8;
        svga->hblank_end_val  = (svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00) | ((svga->crtc[0x39] & 0x01) << 6);
        svga->hblank_end_mask = 0x7f;
        svga->interlace = !!(svga->crtc[0x70] & 0x80);
    }

    dev->gui = !!(dev->pixconf & 0x01);
    if (dev->gui) {
        svga->memaddr_latch = dev->start_act >> 2;
        svga->vram_display_mask = I81X_GA_SIZE - 1;
        switch ((dev->pixconf >> 16) & 0x0f) {
            default:
            case 0x2:
                svga->bpp      = 8;
                dev->render_hi = svga_render_8bpp_highres;
                break;
            case 0x4:
                svga->bpp      = 15;
                dev->render_hi = svga_render_15bpp_highres;
                break;
            case 0x5:
                svga->bpp      = 16;
                dev->render_hi = svga_render_16bpp_highres;
                break;
            case 0x6:
                svga->bpp      = 24;
                dev->render_hi = svga_render_24bpp_highres;
                break;
            case 0x7:
                svga->bpp      = 32;
                dev->render_hi = svga_render_32bpp_highres;
                break;
        }
        svga->render = i81x_render_gui;
        if (svga->interlace) {
            svga->dispend >>= 1;
            svga->vtotal >>= 1;
            svga->vsyncstart >>= 1;
            svga->vblankstart >>= 1;
        }
    } else
        svga->vram_display_mask = svga->vram_mask;

    /* PIXCONF bit 15: the 8-bit DAC. */
    svga_set_ramdac_type(svga, (dev->pixconf & 0x8000) ? RAMDAC_8BIT : RAMDAC_6BIT);
}

/* At VSYNC: the double-buffered start address (CR40 bit 7), DPLYBASE and
   the cursor registers take their staged values. */
static void
i81x_vsync(svga_t *svga)
{
    i81x_t *dev = (i81x_t *) svga->priv;

    if (svga->crtc[0x40] & 0x80) {
        dev->start_act = ((svga->crtc[0x42] << 24) | ((svga->crtc[0x40] & 0x3f) << 18) | (svga->crtc[0x0c] << 10) |
                          (svga->crtc[0x0d] << 2));
        svga->crtc[0x40] &= ~0x80;
        if (dev->gui)
            svga->memaddr_latch = dev->start_act >> 2;
    }
    dev->dplybase_act = dev->dplybase;
    dev->curcntr_act  = dev->curcntr;
    dev->curbase_act  = dev->curbase;
    dev->curpos_act   = dev->curpos;

    svga->hwcursor.ena = !!(dev->curcntr_act & 0x07) && (dev->pixconf & 0x1000);
    {
        int x = dev->curpos_act & 0x7ff;
        int y = (dev->curpos_act >> 16) & 0x7ff;

        if (dev->curpos_act & 0x8000)
            x = -x;
        if (dev->curpos_act & 0x80000000)
            y = -y;
        svga->hwcursor.x         = x;
        svga->hwcursor.y         = y;
        svga->hwcursor.cur_xsize = svga->hwcursor.cur_ysize = ((dev->curcntr_act & 7) == 1) ? 32 : 64;
        svga->hwcursor.addr      = dev->curbase_act & 0x1fffff00;
    }

    /* DPLYSTAS bit 9: VSYNC status, if enabled (bit 25). */
    if (dev->dplystas & (1 << 25))
        dev->dplystas |= (1 << 9);
}

static void
i81x_hwcursor_draw(svga_t *svga, int displine)
{
    i81x_t        *dev  = (i81x_t *) svga->priv;
    const int      size = svga->hwcursor_latch.cur_xsize;
    const int      mode = dev->curcntr_act & 7;
    const int      row  = displine - svga->hwcursor_latch.y;
    const uint32_t line = (size == 32) ? 8 : 16; /* bytes a row: two planes */
    const uint8_t *src;
    uint32_t      *p;
    uint32_t       col[4];
    int            x;

    if ((row < 0) || (row >= size))
        return;
    src = i81x_phys_ptr(dev, svga->hwcursor_latch.addr + row * line);
    if (src == NULL)
        return;

    for (int i = 0; i < 4; i++)
        col[i] = (dev->ext_pal[4 + i][0] << 16) | (dev->ext_pal[4 + i][1] << 8) | dev->ext_pal[4 + i][2];
    if (!(dev->pixconf & 0x8000)) {
        for (int i = 0; i < 4; i++)
            col[i] = ((col[i] & 0x3f3f3f) << 2) | ((col[i] >> 4) & 0x030303);
    }

    p = &svga->monitor->target_buffer->line[displine + svga->y_add][svga->x_add];
    for (x = 0; x < size; x++) {
        const int byte = x >> 3;
        const int bit  = 7 - (x & 7);
        const int a    = (src[byte] >> bit) & 1;               /* plane 0 */
        const int b    = (src[byte + (line >> 1)] >> bit) & 1; /* plane 1 */
        const int px   = svga->hwcursor_latch.x + x;

        if ((px < 0) || (px >= (svga->hdisp + svga->scrollcache)))
            continue;
        switch (mode) {
            case 1:
            case 5: /* AND/XOR */
                if (!a)
                    p[px] = b ? col[1] : col[0];
                else if (b)
                    p[px] ^= 0xffffff;
                break;
            case 4: /* 3 colours and transparency */
                if (a || b)
                    p[px] = col[(a << 1) | b];
                break;
            case 6: /* 4 colours */
                p[px] = col[(a << 1) | b];
                break;
            default:
                break;
        }
    }
}

/* ------------------------------------------------------------------- MMIO */

static void
i81x_update_irq(i81x_t *dev)
{
    if (dev->iir & dev->ier & ~dev->imr)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static uint32_t
i81x_mmio_readl_int(i81x_t *dev, uint32_t addr)
{
    svga_t  *svga = &dev->svga;
    uint32_t ret  = 0x00000000;

    addr &= I81X_MMIO_SIZE - 1;

    switch (addr) {
        case 0x02000 ... 0x0201f:
            ret = dev->fence[(addr >> 2) & 7];
            break;
        case 0x02020:
            ret = dev->pgtbl_ctl;
            break;
        case 0x02024:
            ret = dev->pgtbl_er;
            break;
        case 0x02030 ... 0x0204f:
            ret = dev->ring[(addr >> 4) & 1][(addr >> 2) & 3];
            break;
        case 0x02080:
            ret = dev->hws_pga;
            break;
        case 0x02088:
            ret = dev->ipeir;
            break;
        case 0x0208c:
            ret = dev->ipehr;
            break;
        case 0x02090:
            /* INSTDONE: every unit idle. */
            ret = 0x0000ffff;
            break;
        case 0x02094:
            ret = dev->nopid;
            break;
        case 0x02098:
            ret = dev->hwstam;
            break;
        case 0x020a0:
            ret = dev->ier;
            break;
        case 0x020a4:
            ret = dev->iir;
            break;
        case 0x020a8:
            ret = dev->imr;
            break;
        case 0x020ac:
            ret = dev->iir; /* ISR */
            break;
        case 0x020b0:
            ret = dev->eir;
            break;
        case 0x020b4:
            ret = dev->emr;
            break;
        case 0x020b8:
            ret = dev->esr;
            break;
        case 0x020c0:
            ret = dev->instpm;
            break;
        case 0x020d8:
            ret = dev->fw_blc;
            break;
        case 0x020dc:
            ret = dev->mem_mode;
            break;
        case 0x03000:
            ret = dev->drt | (dev->dramcl << 8) | (dev->dramch << 16);
            break;
        case 0x05000:
            ret = dev->hvsync;
            break;
        case 0x05010:
            ret = dev->gpioa;
            break;
        case 0x05014:
            ret = dev->gpiob;
            break;
        case 0x06000:
        case 0x06004:
        case 0x06008:
        case 0x0600c:
            ret = dev->dclk[(addr >> 2) & 3];
            break;
        case 0x06010:
            ret = dev->dclk_ds;
            break;
        case 0x06014:
            ret = dev->pwr_clkc;
            break;
        case 0x10000 ... 0x1ffff:
            ret = dev->gtt[(addr - 0x10000) >> 2];
            break;
        case 0x30000 ... 0x3017f:
            ret = dev->ovl[(addr - 0x30000) >> 2];
            break;
        case 0x60000 ... 0x6003f:
            ret = dev->lcdtv[(addr >> 2) & 15];
            break;
        case 0x70000:
            ret = svga->displine & 0xfff;
            break;
        case 0x70004:
            ret = dev->disp_slc;
            break;
        case 0x70008:
            ret = dev->pixconf;
            break;
        case 0x7000c:
            ret = dev->bltcntl;
            break;
        case 0x70014:
        case 0x70018:
        case 0x7001c:
            ret = dev->swf[((addr - 0x70014) >> 2)];
            break;
        case 0x70020:
            ret = dev->dplybase_act;
            break;
        case 0x70024:
            ret = dev->dplystas;
            break;
        case 0x70080:
            ret = dev->curcntr;
            break;
        case 0x70084:
            ret = dev->curbase;
            break;
        case 0x70088:
            ret = dev->curpos;
            break;
        default:
            break;
    }

    return ret;
}

static void
i81x_mmio_writel_int(i81x_t *dev, uint32_t addr, uint32_t val, uint32_t mask)
{
    svga_t  *svga = &dev->svga;
    uint32_t *r   = NULL;

    addr &= I81X_MMIO_SIZE - 1;

#define I81X_SET(reg) (reg) = ((reg) & ~mask) | (val & mask)
    switch (addr) {
        case 0x02000 ... 0x0201f:
            I81X_SET(dev->fence[(addr >> 2) & 7]);
            break;
        case 0x02020:
            I81X_SET(dev->pgtbl_ctl);
            i81x_gtt_reload(dev);
            break;
        case 0x02030 ... 0x0204f:
            r = &dev->ring[(addr >> 4) & 1][(addr >> 2) & 3];
            I81X_SET(*r);
            break;
        case 0x02080:
            I81X_SET(dev->hws_pga);
            break;
        case 0x02088:
            dev->ipeir &= ~(val & mask);
            break;
        case 0x02094:
            I81X_SET(dev->nopid);
            break;
        case 0x02098:
            dev->hwstam = (dev->hwstam & ~mask) | (val & mask);
            break;
        case 0x020a0:
            dev->ier = (dev->ier & ~mask) | (val & mask);
            i81x_update_irq(dev);
            break;
        case 0x020a4:
            dev->iir &= ~(val & mask);
            i81x_update_irq(dev);
            break;
        case 0x020a8:
            dev->imr = (dev->imr & ~mask) | (val & mask);
            i81x_update_irq(dev);
            break;
        case 0x020b0:
            dev->eir &= ~(val & mask);
            break;
        case 0x020b4:
            dev->emr = (dev->emr & ~mask) | (val & mask);
            break;
        case 0x020c0:
            dev->instpm = (dev->instpm & ~mask) | (val & mask);
            break;
        case 0x020d8:
            I81X_SET(dev->fw_blc);
            break;
        case 0x020dc:
            I81X_SET(dev->mem_mode);
            break;
        case 0x03000:
            /* Local memory (the display cache) control: stored; no display
               cache is fitted, so the BIOS's write-and-read test fails. */
            if (mask & 0x000000ff)
                dev->drt = val;
            if (mask & 0x0000ff00)
                dev->dramcl = val >> 8;
            if (mask & 0x00ff0000)
                dev->dramch = val >> 16;
            break;
        case 0x05000:
            I81X_SET(dev->hvsync);
            break;
        case 0x05010:
            /* GPIOA: DDCK (bits 4:0) and DDDA (12:8), each a data-in, value,
               value mask, direction, direction mask (PRM 19.2.1). */
            {
                uint32_t g = dev->gpioa;

                if (mask & 0x0000ff00) {
                    if (val & 0x0100)
                        g = (g & ~0x0200) | (val & 0x0200);
                    if (val & 0x0400)
                        g = (g & ~0x0800) | (val & 0x0800);
                }
                if (mask & 0x000000ff) {
                    if (val & 0x0001)
                        g = (g & ~0x0002) | (val & 0x0002);
                    if (val & 0x0004)
                        g = (g & ~0x0008) | (val & 0x0008);
                }
                dev->gpioa = g & 0x0a0a;
                i2c_gpio_set(dev->i2c, !(g & 0x0002) || (g & 0x0008), !(g & 0x0200) || (g & 0x0800));
                dev->gpioa |= (i2c_gpio_get_scl(dev->i2c) ? 0x0010 : 0) | (i2c_gpio_get_sda(dev->i2c) ? 0x1000 : 0);
            }
            break;
        case 0x05014:
            /* GPIOB: the TV/flat panel encoder's I2C; nothing on it, the pins
               read high. */
            dev->gpiob = (val & 0x0a0a) | 0x1010;
            break;
        case 0x06000:
        case 0x06004:
        case 0x06008:
        case 0x0600c:
            I81X_SET(dev->dclk[(addr >> 2) & 3]);
            break;
        case 0x06010:
            I81X_SET(dev->dclk_ds);
            svga_recalctimings(svga);
            break;
        case 0x06014:
            I81X_SET(dev->pwr_clkc);
            break;
        case 0x10000 ... 0x1ffff:
            /* The GTT alias (PRM 4): the entry and the table in memory. */
            {
                const uint32_t i = (addr - 0x10000) >> 2;
                uint8_t       *p = i81x_phys_ptr(dev, (dev->pgtbl_ctl & 0xfffff000) + (i << 2));

                I81X_SET(dev->gtt[i]);
                if (p)
                    *(uint32_t *) p = dev->gtt[i];
            }
            break;
        case 0x30000 ... 0x3017f:
            I81X_SET(dev->ovl[(addr - 0x30000) >> 2]);
            break;
        case 0x60000 ... 0x6003f:
            I81X_SET(dev->lcdtv[(addr >> 2) & 15]);
            break;
        case 0x70004:
            I81X_SET(dev->disp_slc);
            break;
        case 0x70008:
            I81X_SET(dev->pixconf);
            svga->fullchange = svga->monitor->mon_changeframecount;
            svga_recalctimings(svga);
            break;
        case 0x70014:
        case 0x70018:
        case 0x7001c:
            I81X_SET(dev->swf[((addr - 0x70014) >> 2)]);
            break;
        case 0x70020:
            I81X_SET(dev->dplybase);
            break;
        case 0x70024:
            /* Status bits 15:0 write 1 to clear, enables 31:16. */
            dev->dplystas = (dev->dplystas & ~(mask & 0xffff0000)) | (val & mask & 0xffff0000);
            dev->dplystas &= ~(val & mask & 0x0000ffff);
            break;
        case 0x70080:
            I81X_SET(dev->curcntr);
            break;
        case 0x70084:
            I81X_SET(dev->curbase);
            break;
        case 0x70088:
            I81X_SET(dev->curpos);
            break;
        default:
            break;
    }
#undef I81X_SET
}

static uint8_t
i81x_mmio_readb(uint32_t addr, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    addr &= I81X_MMIO_SIZE - 1;
    /* VGA and extended VGA registers at their I/O addresses (PRM 3.1). */
    if (addr < 0x1000) {
        if ((addr >= 0x3b0) && (addr < 0x3e0))
            return i81x_in(addr, dev);
        return 0xff;
    }
    return i81x_mmio_readl_int(dev, addr & ~3) >> ((addr & 3) << 3);
}

static uint16_t
i81x_mmio_readw(uint32_t addr, void *priv)
{
    return i81x_mmio_readb(addr, priv) | (i81x_mmio_readb(addr + 1, priv) << 8);
}

static uint32_t
i81x_mmio_readl(uint32_t addr, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    addr &= I81X_MMIO_SIZE - 1;
    if (addr < 0x1000)
        return i81x_mmio_readw(addr, priv) | (i81x_mmio_readw(addr + 2, priv) << 16);
    return i81x_mmio_readl_int(dev, addr & ~3);
}

static void
i81x_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    addr &= I81X_MMIO_SIZE - 1;
    if (addr < 0x1000) {
        if ((addr >= 0x3b0) && (addr < 0x3e0))
            i81x_out(addr, val, dev);
        return;
    }
    i81x_mmio_writel_int(dev, addr & ~3, (uint32_t) val << ((addr & 3) << 3), 0xffu << ((addr & 3) << 3));
}

static void
i81x_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    addr &= I81X_MMIO_SIZE - 1;
    if ((addr < 0x1000) || (addr & 1)) {
        i81x_mmio_writeb(addr, val & 0xff, priv);
        i81x_mmio_writeb(addr + 1, val >> 8, priv);
        return;
    }
    i81x_mmio_writel_int(dev, addr & ~3, (uint32_t) val << ((addr & 2) << 3), 0xffffu << ((addr & 2) << 3));
}

static void
i81x_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    addr &= I81X_MMIO_SIZE - 1;
    if (addr < 0x1000) {
        i81x_mmio_writew(addr, val & 0xffff, priv);
        i81x_mmio_writew(addr + 2, val >> 16, priv);
        return;
    }
    i81x_mmio_writel_int(dev, addr & ~3, val, 0xffffffff);
}

/* -------------------------------------------------------------------- PCI */

static int
i81x_visible(const i81x_t *dev)
{
    return dev->gmch_enabled;
}

static void
i81x_update_mappings(i81x_t *dev)
{
    svga_t        *svga  = &dev->svga;
    const int      on    = i81x_visible(dev);
    const uint8_t  cmd   = dev->pci_regs[0x04];
    const uint32_t gmadr = (dev->pci_regs[0x13] << 24) & (dev->aperture_32m ? 0xfe000000 : 0xfc000000);
    const uint32_t mmadr = (dev->pci_regs[0x17] << 24) | ((dev->pci_regs[0x16] & 0xf8) << 16);

    io_removehandler(0x03c0, 0x0020, i81x_in, NULL, NULL, i81x_out, NULL, NULL, dev);
    io_removehandler(0x03b0, 0x000c, i81x_in, NULL, NULL, i81x_out, NULL, NULL, dev);
    if (on && (cmd & PCI_COMMAND_IO)) {
        io_sethandler(0x03c0, 0x0020, i81x_in, NULL, NULL, i81x_out, NULL, NULL, dev);
        io_sethandler(0x03b0, 0x000c, i81x_in, NULL, NULL, i81x_out, NULL, NULL, dev);
    }

    if (on && (cmd & PCI_COMMAND_MEM)) {
        mem_mapping_enable(&svga->mapping);
        if (gmadr)
            mem_mapping_set_addr(&dev->aperture_mapping, gmadr, dev->aperture_32m ? 0x02000000 : 0x04000000);
        else
            mem_mapping_disable(&dev->aperture_mapping);
        if (mmadr)
            mem_mapping_set_addr(&dev->mmio_mapping, mmadr, I81X_MMIO_SIZE);
        else
            mem_mapping_disable(&dev->mmio_mapping);
    } else {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&dev->aperture_mapping);
        mem_mapping_disable(&dev->mmio_mapping);
    }
}

static uint8_t
i81x_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const i81x_t *dev = (i81x_t *) priv;

    if (func || !i81x_visible(dev))
        return 0xff;

    switch (addr) {
        case 0x10:
            return dev->aperture_32m ? 0x08 : 0x08;
        case 0x12:
            return dev->pci_regs[0x12] & (dev->aperture_32m ? 0x00 : 0x00);
        case 0x13:
            return dev->pci_regs[0x13] & (dev->aperture_32m ? 0xfe : 0xfc);
        default:
            return dev->pci_regs[addr];
    }
}

static void
i81x_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    if (func || !i81x_visible(dev))
        return;

    switch (addr) {
        case 0x04:
            /* I/O, memory and bus master enables. */
            dev->pci_regs[0x04] = (val & 0x07);
            i81x_update_mappings(dev);
            break;
        case 0x13:
            dev->pci_regs[0x13] = val;
            i81x_update_mappings(dev);
            break;
        case 0x16:
            dev->pci_regs[0x16] = val & 0xf8;
            i81x_update_mappings(dev);
            break;
        case 0x17:
            dev->pci_regs[0x17] = val;
            i81x_update_mappings(dev);
            break;
        case 0x2c ... 0x2f:
            /* Subsystem IDs: write once. */
            if (!(dev->pci_regs[0x40] & 0x01))
                dev->pci_regs[addr] = val;
            if (addr == 0x2f)
                dev->pci_regs[0x40] |= 0x01;
            break;
        case 0x3c:
            dev->pci_regs[0x3c] = val;
            break;
        case 0xe0:
            /* PM_CS: the power state (D0 or D3). */
            dev->pci_regs[0xe0] = val & 0x03;
            break;
        default:
            break;
    }
}

/* The GMCH: device 2 is there in GFX mode with GMS not 00 (datasheet 3.4.15,
   3.4.21); the stolen block's place and size, the aperture's size (MISCC
   bit 0). */
void
i81x_gmch_update(int enabled, uint32_t stolen_base, uint32_t stolen_size, int aperture_32m)
{
    i81x_t *dev = i81x_active;

    if (dev == NULL)
        return;

    dev->gmch_enabled = enabled;
    dev->stolen_base  = stolen_base;
    dev->stolen_size  = stolen_size;
    dev->aperture_32m = aperture_32m;
    i81x_log("i81x: GMCH %s, stolen %08X+%X, aperture %i MB\n", enabled ? "on" : "off", stolen_base, stolen_size,
             aperture_32m ? 32 : 64);
    i81x_update_mappings(dev);
}

/* ---------------------------------------------------------------- device */

static void
i81x_reset(void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    memset(dev->gtt, 0, sizeof(dev->gtt));
    dev->pgtbl_ctl = 0;
    dev->dclk[0]   = dev->dclk[2] = dev->dclk[3] = 0x00030013;
    dev->dclk[1]   = 0x00100053;
    dev->dclk_ds   = 0x40404040;
    dev->pixconf   = 0;
    dev->ier = dev->imr = dev->iir = 0;
    dev->curcntr = dev->curcntr_act = 0;
    dev->gpioa   = 0x1010;
    dev->gpiob   = 0x1010;

    dev->pci_regs[0x04] = 0x04;
    dev->pci_regs[0x13] = 0x00;
    dev->pci_regs[0x16] = dev->pci_regs[0x17] = 0x00;
    dev->pci_regs[0x40] = 0x00;
    dev->pci_regs[0xe0] = 0x00;
    i81x_update_mappings(dev);
}

static void *
i81x_init(const device_t *info)
{
    i81x_t *dev = (i81x_t *) calloc(1, sizeof(i81x_t));

    dev->chip = info->local;
    switch (dev->chip) {
        case I81X_810:
            dev->device_id = 0x7121;
            dev->rev       = 0x03;
            break;
        case I81X_810DC:
            dev->device_id = 0x7123;
            dev->rev       = 0x03;
            break;
        case I81X_810E:
            dev->device_id = 0x7125;
            dev->rev       = 0x03;
            break;
        default:
            dev->device_id = 0x1132;
            dev->rev       = 0x02;
            break;
    }

    video_inform(VIDEO_FLAG_TYPE_SPECIAL, &timing_i81x);

    /* The VGA buffer: the stolen block, 1 MB at most. */
    svga_init(info, &dev->svga, dev, 1 << 20,
              i81x_recalctimings, i81x_in, i81x_out,
              i81x_hwcursor_draw, NULL);
    dev->svga.bpp            = 8;
    dev->svga.miscout        = 1;
    dev->svga.getclock       = i81x_getclock;
    dev->svga.vsync_callback = i81x_vsync;
    dev->svga.packed_chain4  = 1;

    dev->shadow     = (uint8_t *) calloc(1, I81X_GA_SIZE + 0x1000);
    dev->shadow_chg = (uint8_t *) calloc(1, (I81X_GA_SIZE >> 12) + 2);

    mem_mapping_add(&dev->aperture_mapping, 0, 0, i81x_ap_readb, i81x_ap_readw, i81x_ap_readl,
                    i81x_ap_writeb, i81x_ap_writew, i81x_ap_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio_mapping, 0, 0, i81x_mmio_readb, i81x_mmio_readw, i81x_mmio_readl,
                    i81x_mmio_writeb, i81x_mmio_writew, i81x_mmio_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->aperture_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->svga.mapping);

    dev->i2c = i2c_gpio_init("ddc_i81x");
    dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));

    dev->pci_regs[0x00] = 0x86;
    dev->pci_regs[0x01] = 0x80;
    dev->pci_regs[0x02] = dev->device_id & 0xff;
    dev->pci_regs[0x03] = dev->device_id >> 8;
    dev->pci_regs[0x06] = 0xb0;
    dev->pci_regs[0x07] = 0x02;
    dev->pci_regs[0x08] = dev->rev;
    dev->pci_regs[0x0b] = 0x03; /* VGA */
    dev->pci_regs[0x10] = 0x08; /* GMADR: prefetchable */
    dev->pci_regs[0x34] = 0xdc;
    dev->pci_regs[0x3d] = 0x01; /* INTA# */
    dev->pci_regs[0xdc] = 0x01; /* PM capability, the last */
    dev->pci_regs[0xde] = 0x22;

    pci_add_card(PCI_ADD_VIDEO, i81x_pci_read, i81x_pci_write, dev, &dev->pci_slot);

    i81x_active = dev;
    i81x_reset(dev);

    return dev;
}

static void
i81x_close(void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    if (i81x_active == dev)
        i81x_active = NULL;
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    svga_close(&dev->svga);
    free(dev->shadow);
    free(dev->shadow_chg);
    free(dev);
}

static void
i81x_speed_changed(void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    svga_recalctimings(&dev->svga);
}

static void
i81x_force_redraw(void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

const device_t i815_gfx_device = {
    .name          = "Intel 82815 Graphics (Onboard)",
    .internal_name = "i815_gfx",
    .flags         = DEVICE_PCI,
    .local         = I81X_815,
    .init          = i81x_init,
    .close         = i81x_close,
    .reset         = i81x_reset,
    .available     = NULL,
    .speed_changed = i81x_speed_changed,
    .force_redraw  = i81x_force_redraw,
    .config        = NULL
};

const device_t i810_gfx_device = {
    .name          = "Intel 82810 Graphics (Onboard)",
    .internal_name = "i810_gfx",
    .flags         = DEVICE_PCI,
    .local         = I81X_810,
    .init          = i81x_init,
    .close         = i81x_close,
    .reset         = i81x_reset,
    .available     = NULL,
    .speed_changed = i81x_speed_changed,
    .force_redraw  = i81x_force_redraw,
    .config        = NULL
};

const device_t i810e_gfx_device = {
    .name          = "Intel 82810E Graphics (Onboard)",
    .internal_name = "i810e_gfx",
    .flags         = DEVICE_PCI,
    .local         = I81X_810E,
    .init          = i81x_init,
    .close         = i81x_close,
    .reset         = i81x_reset,
    .available     = NULL,
    .speed_changed = i81x_speed_changed,
    .force_redraw  = i81x_force_redraw,
    .config        = NULL
};
