/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Intel740 graphics accelerator (8086:7800), the AGP card the
 *          810/815 integrated graphics descend from.
 *
 *          From the Intel740 Graphics Accelerator Datasheet (290618-001:
 *          PCI configuration, the DRAM XRs), its specification updates
 *          (revision 21h, the A2 stepping), the Software Developer's Manual
 *          (290617-001) and XFree86 3.3.6's i740 driver (Precision Insight:
 *          the XR/CR extensions, the clocks, the cursor, the BLT registers
 *          and the 2D instruction). The VGA extensions are HiQV-style XRs
 *          at 3D6h/3D7h and MRs at 3D2h/3D3h; the display, cursor and
 *          clock registers are those of the C&T HiQV chips.
 *
 *          The card: 2, 4 or 8 MB of local SDRAM behind a 16 MB prefetchable
 *          window (LMADR), 512 KB of registers and instruction ports (MMADR):
 *          the VGA and extended registers at their I/O addresses, the low and
 *          high priority instruction FIFOs at 1000h/2000h, the interrupt and
 *          parser registers at 3000h, the BLT registers at 40000h and the BLT
 *          host data port at 50000h-5FFFFh. A 32 KB BIOS behind a 256 KB ROM
 *          BAR. 2D only for now: 3D instructions are decoded for their length
 *          and dropped.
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
#include <beige/debug_cmd.h>

#define I740_ROM_DIR "roms/video/intel/"

#define BIOS_I740_VB195_PATH   I740_ROM_DIR "Intel i740 reference VB195.dat"
#define BIOS_I740_VB212_PATH   I740_ROM_DIR "Intel i740 reference VB212.dat"
#define BIOS_I740_VB220_PATH   I740_ROM_DIR "Intel i740 reference VB220.dat"
#define BIOS_I740_VB230_PATH   I740_ROM_DIR "Intel i740 reference VB230.dat"
#define BIOS_I740_VB231_PATH   I740_ROM_DIR "Intel i740 reference VB231.dat"
#define BIOS_I740_VB233_PATH   I740_ROM_DIR "Intel i740 reference VB233.dat"
#define BIOS_I740_VB239_PATH   I740_ROM_DIR "Intel i740 reference VB239.dat"
#define BIOS_I740_LEADTEK_PATH I740_ROM_DIR "Leadtek WinFast S900 (i740) 29000906.dat"
#define BIOS_I740_STB_PATH     I740_ROM_DIR "STB LightSpeed 740 (i740) STBLS740.bin"
#define BIOS_I740_ZIDA_PATH    I740_ROM_DIR "ZIDA ZL-V3I1 (i740).bin"

#define I740_LFB_SIZE  0x01000000 /* LMADR: 16 MB */
#define I740_MMIO_SIZE 0x00080000 /* MMADR: 512 KB */
#define I740_ROM_SIZE  0x00040000 /* ROMADR: 256 KB */

/* XR indexes (XFree86's i740_reg.h). */
#define XR_IO_CTNL        0x09
#define XR_ADDR_MAPPING   0x0a
#define XR_PAGE           0x0e
#define XR_BITBLT_CNTL    0x20
#define XR_DISPLAY_CNTL   0x40
#define XR_DRAM_ROW_TYPE  0x50
#define XR_DRAM_CNTL_LO   0x51
#define XR_DRAM_CNTL_HI   0x52
#define XR_DRAM_EXT_CNTL  0x53
#define XR_DRAM_TIMING    0x54
#define XR_DRAM_BNDRY_0   0x55
#define XR_DRAM_BNDRY_1   0x56
#define XR_DPMS           0x61
#define XR_GPIO_DIR       0x62 /* GPIO pin direction: 1 drives the pin */
#define XR_GPIO_DATA      0x63 /* GPIO data: written, the level driven; read, the pins */
#define XR_PIXPIPE_0      0x80
#define XR_PIXPIPE_1      0x81
#define XR_PIXPIPE_2      0x82
#define XR_CURSOR_CNTL    0xa0
#define XR_CURSOR_BASE_LO 0xa2
#define XR_CURSOR_BASE_HI 0xa3
#define XR_CURSOR_X_LO    0xa4
#define XR_CURSOR_X_HI    0xa5
#define XR_CURSOR_Y_LO    0xa6
#define XR_CURSOR_Y_HI    0xa7
#define XR_PLL_CNTL       0xce

/* The BLT registers (MMIO 40000h + 4 x n). */
enum {
    BR00 = 0, /* source and destination pitch */
    BR01,     /* colour expansion background / solid colour / transparency key */
    BR02,     /* colour expansion foreground */
    BR03,     /* mono source control */
    BR04,     /* BLT control */
    BR05,     /* pattern address */
    BR06,     /* source address */
    BR07,     /* destination address */
    BR08,     /* destination height and width (bytes): starts the BLT */
    BR09,     /* source expansion background */
    BR0A,     /* source expansion foreground */
    BR_N
};

/* BR04 bits. */
#define BLT_STATUS         0x80000000
#define BLT_DYN_DEPTH      0x03000000
#define BLT_DYN_DEPTH_EN   0x00800000
#define BLT_PAT_VALIGN     0x00700000
#define BLT_SOLID_PAT      0x00080000
#define BLT_PAT_MONO       0x00040000
#define BLT_PAT_TRANSP     0x00020000
#define BLT_TRANSP_NOT_EQ  0x00010000
#define BLT_TRANSP_DST     0x00008000
#define BLT_TRANSP_EN      0x00004000
#define BLT_SRC_TRANSP     0x00002000
#define BLT_SRC_MONO       0x00001000
#define BLT_SRC_HOST       0x00000400
#define BLT_BOT_TO_TOP     0x00000200
#define BLT_RIGHT_TO_LEFT  0x00000100

/* Interrupt bits (IER/IIR/IMR/ISR). */
#define I740_INT_FLIP      0x0800
#define I740_INT_VBLANK    0x0200
#define I740_INT_VSYNC     0x0008

typedef struct i740_t {
    svga_t svga;

    rom_t         bios_rom;
    mem_mapping_t lfb_mapping;
    mem_mapping_t mmio_mapping;

    uint8_t  pci_regs[256];
    uint8_t  pci_slot;
    uint8_t  irq_state;
    uint16_t subsys_vendor;
    uint16_t subsys_id;

    uint32_t vram_size;
    uint32_t rom_size;
    uint8_t *vram_base; /* svga.vram as allocated (the DRAM view moves svga.vram) */

    uint8_t xr_idx;
    uint8_t xr[256];
    uint8_t mr_idx;
    uint8_t mr[256];

    /* The 8 extended palette locations (XR80 bit 0): 4-7 the cursor's. */
    uint8_t ext_pal[8][3];
    int     ext_pal_idx;
    int     ext_pal_ridx;

    uint32_t start_act; /* the start address in bytes, as latched */

    /* Interrupts (MMIO 3030h-3037h). */
    uint16_t ier;
    uint16_t iir;
    uint16_t imr;
    uint16_t isr;
    uint32_t hws_addr; /* 3028h: the status page (physical) */
    uint16_t hwstam;   /* 302Ch: status bits kept off the page */

    uint32_t fwater_blc;
    uint8_t  compars;

    /* Registers with no behaviour yet, kept for read-back: MMIO 0-FFFFh. */
    uint32_t regs[0x4000];

    /* The instruction FIFOs (low and high priority): the instruction being
       assembled. */
    uint32_t fifo[2][64];
    int      fifo_n[2];
    int      fifo_len[2];
    uint32_t fifo_stream[2]; /* host data DWords still to come */

    /* The BLT engine. */
    uint32_t br[BR_N];
    int      blt_busy; /* waiting for host data */
    uint8_t *host;
    uint32_t host_n;
    uint32_t host_need;
    uint32_t host_cap;
    uint32_t host_skip; /* bytes still to drop after a completed host BLT */
    uint32_t blt_count;
    uint32_t cmd3d_count;

    void *i2c;
    void *ddc;
} i740_t;

static i740_t *i740_active;
static int     i740_trace;
static int     i740_unk_n;

static video_timings_t timing_i740_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 10, .read_w = 10, .read_l = 10 };

static void i740_blt_start(i740_t *dev);

#define I740_LOG_UNK(...)                         \
    do {                                          \
        if (i740_trace || (i740_unk_n < 200)) {   \
            i740_unk_n++;                         \
            pclog(__VA_ARGS__);                   \
        }                                         \
    } while (0)

/* ------------------------------------------------------------------ IRQs */

static void
i740_update_irq(i740_t *dev)
{
    if (dev->iir & dev->ier & ~dev->imr)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

/* The status page (3028h, a physical page; GFXDRV.DRV puts it in system
   memory and unmasks the flip bit in 302Ch, as the 810's HWS_PGA/HWSTAM):
   DWord 0 the interrupt status, as on the 810. */
static void
i740_hws_status(i740_t *dev, uint16_t bit)
{
    if (dev->hws_addr && (~dev->hwstam & bit))
        mem_writel_phys(dev->hws_addr & ~0xfffu, dev->isr);
}

static void
i740_irq_event(i740_t *dev, uint16_t bit)
{
    dev->isr |= bit;
    if (!(dev->imr & bit))
        dev->iir |= bit;
    i740_hws_status(dev, bit);
    i740_update_irq(dev);
}

/* ------------------------------------------------------------------- VGA */

static void
i740_recalc_banking(i740_t *dev)
{
    svga_t *svga = &dev->svga;

    svga->chain2_write = !(svga->seqregs[0x4] & 4);
    svga->chain4       = (svga->seqregs[0x4] & 8) || (dev->xr[XR_ADDR_MAPPING] & 0x04);
    svga->fast         = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                 ((svga->chain4 && svga->packed_chain4) || svga->fb_only) && !(svga->adv_flags & FLAG_ADDR_BY8);

    /* XR0E pages the A0000h window in 16 KB units of the window's address
       (the BIOS's bank switch writes the address's bits 23:16 shifted left
       2; its memory sizing, in planar mode, steps 64 KB of memory a page). */
    svga->read_bank = svga->write_bank = dev->xr[XR_PAGE] << 14;
}

/* The local memory as the DRAM registers configure it (XR50: each row's
   type, 7 empty; XR55/XR56: the rows' boundaries in MB). The card's memory
   is one row (row 0; a 64-bit row of four x16 SDRAMs: 16 Mbit parts make
   the 8 MB card). The BIOS sizes each row alone (the other set empty), then
   both: the window sees only the rows enabled, each wrapping at its real
   size, and nothing for a row the card lacks. (With 8 MB as two rows of
   4 MB the BIOS found 8 MB in row 0, and only 4 MB answered.) */
static void
i740_dram_update(i740_t *dev)
{
    svga_t        *svga = &dev->svga;
    const uint32_t r0   = dev->vram_size;
    const uint32_t r1   = 0;
    const int      on0  = (dev->xr[XR_DRAM_ROW_TYPE] & 0x07) != 0x07;
    const int      on1  = (dev->xr[XR_DRAM_ROW_TYPE] & 0x38) != 0x38;

    if (on0 && !on1) {
        svga->vram     = dev->vram_base;
        svga->vram_max = r0;
    } else if (!on0 && on1) {
        svga->vram     = dev->vram_base + r0;
        svga->vram_max = r1;
    } else {
        svga->vram     = dev->vram_base;
        svga->vram_max = dev->vram_size;
    }
    if (svga->vram_max) {
        svga->vram_mask   = svga->vram_max - 1;
        svga->decode_mask = svga->vram_max - 1;
    } else {
        svga->vram_mask   = 0;
        svga->decode_mask = 0xffffffff;
    }
    svga->vram_display_mask = svga->vram_mask;
    i740_recalc_banking(dev);
}

static int
i740_gui(const i740_t *dev)
{
    return !!(dev->xr[XR_DISPLAY_CNTL] & 0x01);
}

static void
i740_update_cursor(i740_t *dev)
{
    svga_t   *svga = &dev->svga;
    const int mode = dev->xr[XR_CURSOR_CNTL] & 7;
    int       x    = dev->xr[XR_CURSOR_X_LO] | ((dev->xr[XR_CURSOR_X_HI] & 0x07) << 8);
    int       y    = dev->xr[XR_CURSOR_Y_LO] | ((dev->xr[XR_CURSOR_Y_HI] & 0x07) << 8);
    const int size = (mode == 1) ? 32 : ((mode == 2) || (mode == 3)) ? 128 : 64;
    const int pitch = (size == 128) ? 32 : 16;
    uint32_t  base;

    if (dev->xr[XR_CURSOR_X_HI] & 0x80)
        x = -x;
    if (dev->xr[XR_CURSOR_Y_HI] & 0x80)
        y = -y;

    base = ((dev->xr[XR_CURSOR_BASE_LO] & 0xf0) << 8) | (dev->xr[XR_CURSOR_BASE_HI] << 16);

    svga->hwcursor.ena       = mode && (dev->xr[XR_PIXPIPE_0] & 0x10);
    svga->hwcursor.cur_xsize = size;
    svga->hwcursor.cur_ysize = size;
    svga->hwcursor.xoff      = (x < 0) ? -x : 0;
    svga->hwcursor.yoff      = (y < 0) ? -y : 0;
    svga->hwcursor.x         = (x < 0) ? 0 : x;
    svga->hwcursor.y         = (y < 0) ? 0 : y;
    if (mode == 1)
        svga->hwcursor.addr = base + ((svga->hwcursor.yoff >> 1) << 4) + ((svga->hwcursor.yoff & 1) << 2);
    else
        svga->hwcursor.addr = base + svga->hwcursor.yoff * pitch;
}

/* DDC (the BIOS's VBE 4F15h, VB239 C000:2A8D): GPIO2 is DDCDATA, GPIO3
   DDCCLK. XR62 bit n drives pin n (with XR63 bit n, which the BIOS leaves
   0: the open-drain low), clear lets it float high; XR63 reads the pins.
   GPIO0/1 (Intel's I2C bus for a TV encoder or video decoder; XR1C bits 3/6
   drive them with XR63 bits 0/1) have nothing on them here. */
static void
i740_ddc_update(i740_t *dev)
{
    const uint8_t dir  = dev->xr[XR_GPIO_DIR];
    const uint8_t data = dev->xr[XR_GPIO_DATA];
    const int     sda  = !((dir & 0x04) && !(data & 0x04));
    const int     scl  = !((dir & 0x08) && !(data & 0x08));

    i2c_gpio_set(dev->i2c, scl, sda);
}

static uint8_t
i740_gpio_read(i740_t *dev)
{
    uint8_t ret = dev->xr[XR_GPIO_DATA] & ~0x0f;

    if (!(dev->xr[0x1c] & 0x08) || (dev->xr[XR_GPIO_DATA] & 0x01))
        ret |= 0x01;
    if (!(dev->xr[0x1c] & 0x40) || (dev->xr[XR_GPIO_DATA] & 0x02))
        ret |= 0x02;
    if (i2c_gpio_get_sda(dev->i2c))
        ret |= 0x04;
    if (i2c_gpio_get_scl(dev->i2c))
        ret |= 0x08;
    return ret;
}

static void
i740_xr_write(i740_t *dev, uint8_t idx, uint8_t val)
{
    svga_t       *svga = &dev->svga;
    const uint8_t old  = dev->xr[idx];

    if (i740_trace)
        pclog("i740: XR%02X = %02X at %04X:%08X\n", idx, val, CS, cpu_state.pc);

    switch (idx) {
        case 0x00 ... 0x08:
        case 0x0c:
        case 0x0d:
            /* Read only (identification, the BARs' mirrors). */
            return;
        case XR_BITBLT_CNTL:
            /* Bit 1 resets the BLT engine; bit 0 is the busy status. */
            if (val & 0x02) {
                dev->blt_busy  = 0;
                dev->host_n    = 0;
                dev->host_need = 0;
                dev->host_skip = 0;
                dev->fifo_n[0] = dev->fifo_n[1] = 0;
            }
            dev->xr[idx] = val & 0x32;
            return;
        default:
            break;
    }

    dev->xr[idx] = val;

    switch (idx) {
        case XR_DRAM_ROW_TYPE:
        case XR_DRAM_BNDRY_0:
        case XR_DRAM_BNDRY_1:
            i740_dram_update(dev);
            break;
        case XR_ADDR_MAPPING:
        case XR_PAGE:
            i740_recalc_banking(dev);
            break;
        case XR_IO_CTNL:
        case XR_DISPLAY_CNTL:
        case XR_PIXPIPE_1:
        case XR_DPMS:
        case 0xc0 ... 0xcf:
            if (old != val) {
                svga->fullchange = svga->monitor->mon_changeframecount;
                svga_recalctimings(svga);
            }
            break;
        case XR_GPIO_DIR:
        case XR_GPIO_DATA:
            i740_ddc_update(dev);
            break;
        case XR_PIXPIPE_0:
            svga_set_ramdac_type(svga, (val & 0x80) ? RAMDAC_8BIT : RAMDAC_6BIT);
            i740_update_cursor(dev);
            break;
        case XR_CURSOR_CNTL ... XR_CURSOR_Y_HI:
            i740_update_cursor(dev);
            break;
        default:
            break;
    }
}

static uint8_t
i740_xr_read(i740_t *dev, uint8_t idx)
{
    switch (idx) {
        case 0x00:
            return 0x86; /* vendor and device: Intel 7800h */
        case 0x01:
            return 0x80;
        case 0x02:
            return 0x00;
        case 0x03:
            return 0x78;
        case 0x04:
            return dev->pci_regs[0x08]; /* revision */
        /* The BARs as the BIOS and drivers read them back (its INT 10h
           5F10h returns XR06:XR05 as the frame buffer's address, 5F11h
           XR0D:XR0C as the registers'; Intel's display driver and GFX.VXD
           map them from there): XR05/XR06 LMADR bits 23:16/31:24, XR0C/XR0D
           MMADR bits 23:16/31:24. */
        case 0x05:
            return dev->pci_regs[0x12];
        case 0x06:
            return dev->pci_regs[0x13];
        case 0x0c:
            return dev->pci_regs[0x16];
        case 0x0d:
            return dev->pci_regs[0x17];
        case XR_BITBLT_CNTL:
            return (dev->xr[idx] & ~0x01) | (dev->blt_busy ? 0x01 : 0x00);
        case XR_GPIO_DATA:
            return i740_gpio_read(dev);
        default:
            return dev->xr[idx];
    }
}

/* MISC bit 0 clear moves the CRTC and status ports to 3Bxh; the MR (3D2h/
   3D3h) and XR (3D6h/3D7h) ports stay where they are (the BIOS sizes the
   memory, XR50-56, with MISC = 02h: those writes were lost, XRE0 kept its
   1 MB default and the driver refused 1024x768 at 16 bpp). */
static int
i740_mono_swap(const svga_t *svga, uint16_t addr)
{
    const int reg = addr & 0x0f;

    if ((svga->miscout & 1) || (((addr & 0xfff0) != 0x3b0) && ((addr & 0xfff0) != 0x3d0)))
        return 0;
    return (reg != 0x02) && (reg != 0x03) && (reg != 0x06) && (reg != 0x07);
}

static void
i740_out(uint16_t addr, uint8_t val, void *priv)
{
    i740_t *dev  = (i740_t *) priv;
    svga_t *svga = &dev->svga;
    uint8_t old;

    if (i740_mono_swap(svga, addr))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            svga_out(addr, val, svga);
            svga_recalctimings(svga);
            return;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            /* XR80 bit 0: the 8 extended palette locations through the DAC
               ports (the cursor's colours at 4-7). */
            if (dev->xr[XR_PIXPIPE_0] & 0x01) {
                if (addr == 0x3c8) {
                    dev->ext_pal_idx = (val & 7) * 3;
                    return;
                }
                if (addr == 0x3c7) {
                    dev->ext_pal_ridx = (val & 7) * 3;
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
                svga->gdcreg[svga->gdcaddr & 0xff] = val;
                return;
            }
            svga_out(addr, val, svga);
            i740_recalc_banking(dev);
            return;

        case 0x3c5:
            svga_out(addr, val, svga);
            if (svga->seqaddr == 0x04)
                i740_recalc_banking(dev);
            return;

        case 0x3d2:
            dev->mr_idx = val;
            return;
        case 0x3d3:
            if (i740_trace)
                pclog("i740: MR%02X = %02X\n", dev->mr_idx, val);
            dev->mr[dev->mr_idx] = val;
            return;

        case 0x3d6:
            dev->xr_idx = val;
            return;
        case 0x3d7:
            i740_xr_write(dev, dev->xr_idx, val);
            return;

        case 0x3d4:
            svga->crtcreg = val;
            return;
        case 0x3d5:
            if (svga->crtcreg <= 0x18) {
                if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                    return;
                if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                    val = (svga->crtc[7] & ~0x10) | (val & 0x10);
                old                       = svga->crtc[svga->crtcreg];
                svga->crtc[svga->crtcreg] = val;
                if (old != val) {
                    if ((svga->crtcreg < 0xe) || (svga->crtcreg > 0x10)) {
                        if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                            svga->fullchange    = 3;
                            svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                            if (i740_gui(dev))
                                svga_recalctimings(svga);
                        } else {
                            svga->fullchange = svga->monitor->mon_changeframecount;
                            svga_recalctimings(svga);
                        }
                    }
                }
                return;
            }
            if (i740_trace)
                pclog("i740: CR%02X = %02X\n", svga->crtcreg, val);
            switch (svga->crtcreg) {
                case 0x30:
                case 0x31:
                case 0x32:
                case 0x33:
                case 0x41:
                    svga->crtc[svga->crtcreg] = val & 0x0f;
                    break;
                case 0x35:
                case 0x38:
                case 0x39:
                    svga->crtc[svga->crtcreg] = val & 0x01;
                    break;
                case 0x3c:
                    svga->crtc[0x3c] = val & 0xc0;
                    break;
                case 0x40:
                    svga->crtc[0x40] = val & 0xbf;
                    break;
                case 0x42:
                case 0x70:
                case 0x71:
                    svga->crtc[svga->crtcreg] = val;
                    break;
                default:
                    if (svga->crtcreg < 0x80)
                        svga->crtc[svga->crtcreg] = val;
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
i740_in(uint16_t addr, void *priv)
{
    i740_t *dev  = (i740_t *) priv;
    svga_t *svga = &dev->svga;
    uint8_t ret;

    if (i740_mono_swap(svga, addr))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c9:
            if (dev->xr[XR_PIXPIPE_0] & 0x01) {
                ret = dev->ext_pal[(dev->ext_pal_ridx / 3) & 7][dev->ext_pal_ridx % 3];
                dev->ext_pal_ridx = (dev->ext_pal_ridx + 1) % 24;
                break;
            }
            ret = svga_in(addr, svga);
            break;
        case 0x3cf:
            if (svga->gdcaddr >= 0x10) {
                ret = svga->gdcreg[svga->gdcaddr & 0xff];
                break;
            }
            ret = svga_in(addr, svga);
            break;
        case 0x3d2:
            ret = dev->mr_idx;
            break;
        case 0x3d3:
            /* MR1C/MR1D: the scan line and vertical blank, as gfxdd32.dll's
               GetScanLine (B00B2870h) and GetVerticalBlankStatus read them:
               MR1C bit 0 in vertical blank, bits 7:1 the line's bits 6:0,
               MR1D bits 2:0 its bits 9:7. */
            if ((dev->mr_idx == 0x1c) || (dev->mr_idx == 0x1d)) {
                const int line = svga->vc & 0x3ff;
                const int vbl  = (svga->vc >= svga->dispend);

                if (dev->mr_idx == 0x1c)
                    ret = ((line & 0x7f) << 1) | (vbl ? 1 : 0);
                else
                    ret = (dev->mr[0x1d] & ~0x07) | ((line >> 7) & 0x07);
                break;
            }
            ret = dev->mr[dev->mr_idx];
            break;
        case 0x3d6:
            ret = dev->xr_idx;
            break;
        case 0x3d7:
            ret = i740_xr_read(dev, dev->xr_idx);
            if (i740_trace > 1)
                pclog("i740: XR%02X read %02X at %04X:%08X%c", dev->xr_idx, ret, CS, cpu_state.pc, 10);
            break;
        case 0x3d4:
            ret = svga->crtcreg;
            break;
        case 0x3d5:
            if (svga->crtcreg == 0x22)
                ret = svga->latch.b[svga->gdcreg[4] & 3];
            else if (svga->crtcreg == 0x24)
                ret = svga->attrff << 7;
            else if (svga->crtcreg < 0x80)
                ret = svga->crtc[svga->crtcreg];
            else
                ret = 0x00;
            break;
        default:
            ret = svga_in(addr, svga);
            break;
    }

    return ret;
}

/* The video clocks (XRC0-C3, C4-C7, C8-CB: M, N, their high bits, the
   divisor select), the reference the 66.67 MHz AGP clock (XFree86):
   f = ref x (4 << 2d) x (M + 2) / (N + 2) / 2^P, ref / 4 unless bit 0 of the
   divisor select. VCLK0/1 not programmed are the VGA's 25.175/28.322 MHz. */
static float
i740_getclock(int clock, void *priv)
{
    const i740_t  *dev = (i740_t *) priv;
    const int      i   = (clock > 2) ? 2 : clock;
    const uint8_t *r   = &dev->xr[0xc0 + (i << 2)];
    const int      m   = r[0] | ((r[2] & 0x03) << 8);
    const int      n   = r[1] | ((r[2] & 0x30) << 4);
    const int      p   = (r[3] >> 4) & 7;
    double         ref = 66666666.667;

    if ((i < 2) && !r[0] && !r[1] && !r[3])
        return i ? 28322000.0f : 25175000.0f;
    if (!(r[3] & 0x01))
        ref /= 4.0;
    return (float) (ref * (double) (4 << ((r[3] & 0x04) ? 2 : 0)) * (double) (m + 2) / (double) (n + 2) / (double) (1 << p));
}

static void
i740_recalctimings(svga_t *svga)
{
    i740_t *dev = (i740_t *) svga->priv;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock((svga->miscout >> 2) & 3, svga->priv);

    /* XR61: DPMS, the syncs turned off. */
    svga->dpms = !!(dev->xr[XR_DPMS] & 0x0a);

    /* XR09 bit 0: the extended CRTC registers take effect. */
    if (dev->xr[XR_IO_CTNL] & 0x01) {
        svga->vtotal      = (svga->crtc[0x06] | ((svga->crtc[0x30] & 0x0f) << 8)) + 2;
        svga->dispend     = (svga->crtc[0x12] | ((svga->crtc[0x31] & 0x0f) << 8)) + 1;
        svga->vsyncstart  = (svga->crtc[0x10] | ((svga->crtc[0x32] & 0x0f) << 8)) + 1;
        svga->vblankstart = (svga->crtc[0x15] | ((svga->crtc[0x33] & 0x0f) << 8)) + 1;
        svga->htotal |= (svga->crtc[0x35] & 0x01) << 8;
        svga->hblank_end_val  = (svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00) | ((svga->crtc[0x39] & 0x01) << 6);
        svga->hblank_end_mask = 0x7f;
        svga->rowoffset |= (svga->crtc[0x41] & 0x0f) << 8;
        svga->interlace = !!(svga->crtc[0x70] & 0x80);
    }

    if (i740_gui(dev)) {
        /* The GUI (hi-res) mode: the frame buffer read linearly from the
           extended start address, CR13/CR41 the pitch in QWords. */
        svga->memaddr_latch     = dev->start_act >> 2;
        svga->vram_display_mask = svga->vram_mask;
        svga->force_old_addr    = 1;
        switch (dev->xr[XR_PIXPIPE_1] & 0x0f) {
            default:
            case 0x2:
                svga->bpp    = 8;
                svga->render = svga_render_8bpp_highres;
                break;
            case 0x4:
                svga->bpp    = 15;
                svga->render = svga_render_15bpp_highres;
                break;
            case 0x5:
                svga->bpp    = 16;
                svga->render = svga_render_16bpp_highres;
                break;
            case 0x6:
                svga->bpp    = 24;
                svga->render = svga_render_24bpp_highres;
                break;
            case 0x7:
                svga->bpp    = 32;
                svga->render = svga_render_32bpp_highres;
                break;
        }
        if (svga->interlace) {
            svga->dispend >>= 1;
            svga->vtotal >>= 1;
            svga->vsyncstart >>= 1;
            svga->vblankstart >>= 1;
        }
    } else {
        svga->vram_display_mask = svga->vram_mask;
        svga->force_old_addr    = 0;
        if (dev->xr[XR_IO_CTNL] & 0x01)
            svga->memaddr_latch |= (svga->crtc[0x40] & 0x3f) << 16;
    }

    svga_set_ramdac_type(svga, (dev->xr[XR_PIXPIPE_0] & 0x80) ? RAMDAC_8BIT : RAMDAC_6BIT);
}

/* The start address in bytes: CR0C/CR0D, CR40 bits 5:0 and CR42 (DWords). */
static uint32_t
i740_start_addr(const svga_t *svga)
{
    return ((svga->crtc[0x42] << 24) | ((svga->crtc[0x40] & 0x3f) << 18) | (svga->crtc[0x0c] << 10) | (svga->crtc[0x0d] << 2));
}

/* At VSYNC: the extended start address (CR40 bit 7: load it), VBLANK. */
static void
i740_vsync(svga_t *svga)
{
    i740_t *dev = (i740_t *) svga->priv;

    {
        const uint32_t s = i740_start_addr(svga);

        svga->crtc[0x40] &= ~0x80;
        if (s != dev->start_act) {
            dev->start_act = s;
            if (i740_gui(dev)) {
                svga->memaddr_latch = dev->start_act >> 2;
                svga->memaddr = svga->memaddr_backup = dev->start_act;
                i740_irq_event(dev, I740_INT_FLIP);
            }
        }
    }

    i740_irq_event(dev, I740_INT_VBLANK);
    i740_irq_event(dev, I740_INT_VSYNC);
    dev->isr &= ~(I740_INT_VBLANK | I740_INT_VSYNC | I740_INT_FLIP);
    i740_hws_status(dev, I740_INT_VBLANK | I740_INT_VSYNC | I740_INT_FLIP);
}

/* The hardware cursor (XRA0 bits 2:0): 32x32 two-colour AND/XOR (1), 64x64
   three colours and transparency (4), AND/XOR (5) or four colours (6); a 64
   wide row is 16 bytes, its two planes 8 bytes each; a 32x32 cursor keeps two
   rows in 16 bytes. Colours from the extended palette's 4-7. */
static void
i740_hwcursor_draw(svga_t *svga, int displine)
{
    i740_t        *dev  = (i740_t *) svga->priv;
    const int      size = svga->hwcursor_latch.cur_xsize;
    const int      mode = dev->xr[XR_CURSOR_CNTL] & 7;
    const uint32_t addr = svga->hwcursor_latch.addr;
    const int      plane1 = (size == 32) ? 8 : ((size == 128) ? 16 : 8);
    uint32_t      *p;
    uint32_t       col[4];
    int            x;

    for (int i = 0; i < 4; i++)
        col[i] = (dev->ext_pal[4 + i][0] << 16) | (dev->ext_pal[4 + i][1] << 8) | dev->ext_pal[4 + i][2];
    if (!(dev->xr[XR_PIXPIPE_0] & 0x80)) {
        for (int i = 0; i < 4; i++)
            col[i] = ((col[i] & 0x3f3f3f) << 2) | ((col[i] >> 4) & 0x030303);
    }

    p = &svga->monitor->target_buffer->line[displine & 2047][svga->x_add];
    for (x = svga->hwcursor_latch.xoff; x < size; x++) {
        const uint32_t byte = addr + (x >> 3);
        const int      bit  = 7 - (x & 7);
        const int      a    = (svga->vram[byte & svga->vram_mask] >> bit) & 1;
        const int      b    = (size == 128) ? 0 : ((svga->vram[(byte + plane1) & svga->vram_mask] >> bit) & 1);
        const int      px   = svga->hwcursor_latch.x + x - svga->hwcursor_latch.xoff;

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
            case 2: /* 128x128, two colours */
                p[px] = a ? col[1] : col[0];
                break;
            case 3: /* 128x128, one colour and transparency */
                if (a)
                    p[px] = col[1];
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

    if (size == 32)
        svga->hwcursor_latch.addr += (svga->hwcursor_latch.addr & 4) ? 12 : 4;
    else
        svga->hwcursor_latch.addr += (size == 128) ? 32 : 16;
}

/* --------------------------------------------------------------- the LFB */

static uint8_t
i740_lfb_readb(uint32_t addr, void *priv)
{
    const i740_t *dev = (i740_t *) priv;

    addr &= I740_LFB_SIZE - 1;
    if (addr >= dev->vram_size)
        return 0xff;
    return dev->vram_base[addr];
}

static uint16_t
i740_lfb_readw(uint32_t addr, void *priv)
{
    const i740_t *dev = (i740_t *) priv;

    addr &= I740_LFB_SIZE - 1;
    if ((addr + 1) >= dev->vram_size)
        return i740_lfb_readb(addr, priv) | (i740_lfb_readb(addr + 1, priv) << 8);
    return *(uint16_t *) &dev->vram_base[addr];
}

static uint32_t
i740_lfb_readl(uint32_t addr, void *priv)
{
    const i740_t *dev = (i740_t *) priv;

    addr &= I740_LFB_SIZE - 1;
    if ((addr + 3) >= dev->vram_size)
        return i740_lfb_readw(addr, priv) | (i740_lfb_readw(addr + 2, priv) << 16);
    return *(uint32_t *) &dev->vram_base[addr];
}

static void
i740_lfb_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_LFB_SIZE - 1;
    if (addr >= dev->vram_size) {
        if (i740_trace || (i740_unk_n < 200)) {
            i740_unk_n++;
            pclog("i740: LFB write past the memory %06X at %04X:%08X\n", addr, CS, cpu_state.pc);
        }
        return;
    }
    dev->svga.changedvram[addr >> 12] = dev->svga.monitor->mon_changeframecount;
    dev->vram_base[addr]              = val;
}

static void
i740_lfb_writew(uint32_t addr, uint16_t val, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_LFB_SIZE - 1;
    if ((addr + 1) >= dev->vram_size) {
        i740_lfb_writeb(addr, val, priv);
        i740_lfb_writeb(addr + 1, val >> 8, priv);
        return;
    }
    dev->svga.changedvram[addr >> 12]       = dev->svga.monitor->mon_changeframecount;
    dev->svga.changedvram[(addr + 1) >> 12] = dev->svga.monitor->mon_changeframecount;
    *(uint16_t *) &dev->vram_base[addr]     = val;
}

static void
i740_lfb_writel(uint32_t addr, uint32_t val, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_LFB_SIZE - 1;
    if ((addr + 3) >= dev->vram_size) {
        i740_lfb_writew(addr, val, priv);
        i740_lfb_writew(addr + 2, val >> 16, priv);
        return;
    }
    dev->svga.changedvram[addr >> 12]       = dev->svga.monitor->mon_changeframecount;
    dev->svga.changedvram[(addr + 3) >> 12] = dev->svga.monitor->mon_changeframecount;
    *(uint32_t *) &dev->vram_base[addr]     = val;
}

/* --------------------------------------------------------------- BLT engine */

/* ROP3: the bit-wise function of pattern, source and destination its code
   names (as the 810's, vid_intel_i81x.c). */
static uint32_t
i740_rop3(uint8_t rop, uint32_t p, uint32_t s, uint32_t d)
{
    switch (rop) {
        case 0x00:
            return 0;
        case 0xcc:
            return s;
        case 0xf0:
            return p;
        case 0xaa:
            return d;
        case 0x55:
            return ~d;
        case 0x66:
            return s ^ d;
        case 0x88:
            return s & d;
        case 0xee:
            return s | d;
        case 0x33:
            return ~s;
        case 0x5a:
            return p ^ d;
        case 0xff:
            return 0xffffffff;
        default:
            break;
    }
    {
        uint32_t r = 0;

        for (int i = 0; i < 8; i++) {
            if (rop & (1 << i))
                r |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
        }
        return r;
    }
}

/* A BLT address: the local memory below 16 MB, anything above a system
   (AGP) address -- Intel's driver keeps the DIB engine's bitmaps in AGP
   memory and copies them with source addresses in the aperture. */
static inline uint8_t
i740_blt_readb(const i740_t *dev, uint32_t a)
{
    if (a < I740_LFB_SIZE)
        return dev->vram_base[a & (dev->vram_size - 1)];
    return mem_readb_phys(a);
}

static inline void
i740_blt_writeb(i740_t *dev, uint32_t a, uint8_t val)
{
    if (a < I740_LFB_SIZE) {
        a &= dev->vram_size - 1;
        dev->vram_base[a]              = val;
        dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount;
    } else
        mem_writeb_phys(a, val);
}

static inline uint32_t
i740_px_read(const i740_t *dev, uint32_t a, int bpp)
{
    uint32_t r = 0;

    for (int i = 0; i < bpp; i++)
        r |= i740_blt_readb(dev, a + i) << (i << 3);
    return r;
}

static inline void
i740_px_write(i740_t *dev, uint32_t a, int bpp, uint32_t val)
{
    for (int i = 0; i < bpp; i++)
        i740_blt_writeb(dev, a + i, val >> (i << 3));
}

/* The colour depth of a BLT in bytes: BR04's dynamic depth if enabled, else
   XR20 bits 5:4. */
static int
i740_blt_bpp(const i740_t *dev)
{
    const int d = (dev->br[BR04] & BLT_DYN_DEPTH_EN) ? ((dev->br[BR04] >> 24) & 3) : ((dev->xr[XR_BITBLT_CNTL] >> 4) & 3);

    return (d == 0) ? 1 : ((d == 1) ? 2 : 3);
}

/* Mono source line alignment (BR03 bits 26:24): bits a line's data takes
   rounded to, 1 for bit-packed. */
static int
i740_mono_align(uint32_t br03)
{
    switch ((br03 >> 24) & 7) {
        case 2:
            return 8;
        case 3:
            return 16;
        case 4:
            return 32;
        case 5:
            return 64;
        default:
            return 1;
    }
}

/* The bits of one row of a mono source: BR03's left and right clips are
   pixels of the data outside the destination (the driver clips a glyph by
   narrowing the BLT and sending the whole glyph: a 5-pixel 'v' cut at its
   third pixel is a 3-pixel BLT with left clip 2), so each row holds
   left clip + width + right clip bits, rounded to the alignment. */
static int
i740_mono_row_bits(int w, int lclip, int rclip, int malign)
{
    const int n = lclip + w + rclip;

    return (malign == 1) ? n : (((n + malign - 1) / malign) * malign);
}

/* Runs the BLT the registers describe; host data (if any) in dev->host. */
static void
i740_blt_run(i740_t *dev)
{
    const uint32_t ctl    = dev->br[BR04];
    const uint8_t  rop    = ctl & 0xff;
    const int      bpp    = i740_blt_bpp(dev);
    const uint32_t mask   = (bpp == 1) ? 0xff : ((bpp == 2) ? 0xffff : 0xffffff);
    const int      wbytes = dev->br[BR08] & 0x1fff;
    const int      h      = (dev->br[BR08] >> 16) & 0x1fff;
    const int      w      = wbytes / bpp;
    const int      xdir   = !!(ctl & BLT_RIGHT_TO_LEFT);
    const int      ydir   = !!(ctl & BLT_BOT_TO_TOP);
    const int32_t  dpitch = (dev->br[BR00] >> 16) & 0x1fff;
    const int32_t  spitch = dev->br[BR00] & 0x1fff;
    const int      src_mono = !!(ctl & BLT_SRC_MONO);
    const int      src_host = !!(ctl & BLT_SRC_HOST);
    const int      uses_src = ((rop >> 2) ^ rop) & 0x33;
    const int      uses_pat = ((rop >> 4) ^ rop) & 0x0f;
    const uint32_t br03   = dev->br[BR03];
    const int      lclip  = br03 & 0x3f;
    const int      rclip  = (br03 >> 8) & 0x3f;
    const int      discard = (br03 >> 16) & 0x3f;
    const int      malign = i740_mono_align(br03);
    const uint32_t mfg    = (br03 & 0x08000000) ? dev->br[BR0A] : dev->br[BR02];
    const uint32_t mbg    = (br03 & 0x08000000) ? dev->br[BR09] : dev->br[BR01];
    uint32_t       dst    = dev->br[BR07];
    uint32_t       src    = dev->br[BR06];
    uint8_t        mpat[8];
    uint32_t       cpat[8][8];
    int            px0;

    dev->blt_count++;
    if (i740_trace)
        pclog("i740: BLT #%u ctl %08X rop %02X bpp %d %dx%d dst %06X/%d src %06X/%d pat %06X br01 %08X br02 %08X br03 %08X br09 %08X br0a %08X host %u\n",
              dev->blt_count, ctl, rop, bpp, w, h, dev->br[BR07], dpitch, dev->br[BR06], spitch, dev->br[BR05], dev->br[BR01], dev->br[BR02], br03,
              dev->br[BR09], dev->br[BR0A], dev->host_n);

    if ((w <= 0) || (h <= 0))
        return;

    /* R-to-L addresses are those of the rightmost pixel's last byte. */
    if (xdir) {
        dst -= bpp - 1;
        if (!src_mono && !src_host)
            src -= bpp - 1;
    }

    /* The pattern: 8 mono bytes or 8x8 pixels at BR05. */
    if (uses_pat && !(ctl & BLT_SOLID_PAT)) {
        const uint32_t pa = dev->br[BR05];

        if (ctl & BLT_PAT_MONO) {
            for (int i = 0; i < 8; i++)
                mpat[i] = i740_blt_readb(dev, pa + i);
        } else {
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++)
                    cpat[y][x] = i740_px_read(dev, pa + (y * 8 + x) * bpp, bpp);
        }
    }

    /* The pattern's X phase: the destination's pixel within its line. */
    px0 = dpitch ? (int) ((dst % (uint32_t) dpitch) / bpp) : (int) (dst / bpp);

    for (int yy = 0; yy < h; yy++) {
        const uint32_t dline = ydir ? (dst - yy * dpitch) : (dst + yy * dpitch);
        const uint32_t sline = ydir ? (src - yy * spitch) : (src + yy * spitch);
        const int      prow  = (((ctl & BLT_PAT_VALIGN) >> 20) + (ydir ? -yy : yy)) & 7;

        for (int i = 0; i < w; i++) {
            const int      x  = xdir ? (w - 1 - i) : i;
            const uint32_t da = xdir ? (dline - i * bpp) : (dline + i * bpp);
            uint32_t       p  = dev->br[BR01];
            uint32_t       s  = 0;
            uint32_t       d;
            uint32_t       r;

            if (uses_pat && !(ctl & BLT_SOLID_PAT)) {
                const int pcol = (px0 + (xdir ? -i : i)) & 7;

                if (ctl & BLT_PAT_MONO) {
                    const int on = (mpat[prow] >> (7 - pcol)) & 1;

                    if (!on && (ctl & BLT_PAT_TRANSP))
                        continue;
                    p = on ? dev->br[BR02] : dev->br[BR01];
                } else
                    p = cpat[prow][pcol];
            }

            if (uses_src || src_mono || src_host) {
                if (src_mono) {
                    int on;

                    if (src_host || !spitch) {
                        const int      lbits = i740_mono_row_bits(w, lclip, rclip, malign);
                        const uint32_t bit   = discard + (uint32_t) yy * lbits + lclip + x;

                        if (src_host)
                            on = ((bit >> 3) < dev->host_n) ? ((dev->host[bit >> 3] >> (7 - (bit & 7))) & 1) : 0;
                        else
                            on = (i740_blt_readb(dev, src + (bit >> 3)) >> (7 - (bit & 7))) & 1;
                    } else {
                        /* A mono source in memory has its own pitch (BR00
                           bits 12:0, in bytes): the driver's disabled text
                           (DrawState's ROP B8h) is a 1 bpp DIB 8 bytes a row. */
                        const uint32_t bit = discard + lclip + x;

                        on = (i740_blt_readb(dev, sline + (bit >> 3)) >> (7 - (bit & 7))) & 1;
                    }
                    if (!on && (ctl & BLT_SRC_TRANSP))
                        continue;
                    s = on ? mfg : mbg;
                } else if (src_host) {
                    const int      la  = (malign <= 8) ? 1 : (malign >> 3);
                    const uint32_t lb  = (((uint32_t) wbytes + la - 1) / la) * la;
                    const uint32_t off = yy * lb + x * bpp;

                    s = 0;
                    for (int k = 0; k < bpp; k++)
                        s |= ((off + k) < dev->host_n ? dev->host[off + k] : 0) << (k << 3);
                } else {
                    const uint32_t sa = xdir ? (sline - i * bpp) : (sline + i * bpp);

                    s = i740_px_read(dev, sa, bpp);
                }
            }

            d = i740_px_read(dev, da, bpp);
            r = i740_rop3(rop, p, s, d) & mask;

            /* Colour transparency against BR01: the destination (bit 15) or
               the result, skipped when equal (or not equal, bit 16). */
            if (ctl & BLT_TRANSP_EN) {
                const uint32_t c  = (ctl & BLT_TRANSP_DST) ? (d & mask) : ((uses_src && !src_mono) ? (s & mask) : r);
                const int      eq = (c == (dev->br[BR01] & mask));

                if ((ctl & BLT_TRANSP_NOT_EQ) ? !eq : eq)
                    continue;
            }

            i740_px_write(dev, da, bpp, r);
        }
    }
}

/* The bytes of host data a BLT takes through BLTDATA, padded to a QWord. */
static uint32_t
i740_blt_host_bytes(const i740_t *dev)
{
    const uint32_t ctl    = dev->br[BR04];
    const int      bpp    = i740_blt_bpp(dev);
    const uint32_t wbytes = dev->br[BR08] & 0x1fff;
    const uint32_t h      = (dev->br[BR08] >> 16) & 0x1fff;
    const int      malign = i740_mono_align(dev->br[BR03]);
    uint64_t       bits;

    if (ctl & BLT_SRC_MONO) {
        const uint32_t w     = wbytes / bpp;
        const uint32_t lbits = i740_mono_row_bits(w, dev->br[BR03] & 0x3f, (dev->br[BR03] >> 8) & 0x3f, malign);

        bits = ((dev->br[BR03] >> 16) & 0x3f) + (uint64_t) lbits * h;
    } else {
        const uint32_t la = (malign <= 8) ? 1 : (malign >> 3);

        bits = (uint64_t) ((wbytes + la - 1) / la) * la * h * 8;
    }
    return (uint32_t) ((((bits + 63) >> 6) << 3));
}

static void
i740_blt_start(i740_t *dev)
{
    if (dev->br[BR04] & BLT_SRC_HOST) {
        dev->host_need = i740_blt_host_bytes(dev);
        dev->host_n    = 0;
        dev->host_skip = 0;
        if (dev->host_need > dev->host_cap) {
            dev->host_cap = dev->host_need + 4096;
            dev->host     = (uint8_t *) realloc(dev->host, dev->host_cap);
        }
        if (dev->host_need) {
            dev->blt_busy = 1;
            return;
        }
    }
    i740_blt_run(dev);
}

static void
i740_blt_host_write(i740_t *dev, uint32_t val, int bytes)
{
    for (int i = 0; i < bytes; i++) {
        if (!dev->blt_busy)
            return;
        dev->host[dev->host_n++] = val >> (i << 3);
        if (dev->host_n >= dev->host_need) {
            dev->blt_busy = 0;
            i740_blt_run(dev);
            dev->host_n = 0;
            return;
        }
    }
}

/* -------------------------------------------------------- instruction FIFO */

/* Memory as the instruction parser reaches it: the local memory through its
   window, anything else a system (AGP) address -- the chipset's aperture
   translates those. */
static uint32_t
i740_dma_readl(i740_t *dev, uint32_t addr)
{
    const uint32_t lmadr = dev->pci_regs[0x13] << 24;

    if (lmadr && (addr >= lmadr) && (addr < (lmadr + I740_LFB_SIZE)))
        return i740_lfb_readl(addr - lmadr, dev);
    return mem_readl_phys(addr);
}

static void
i740_dma_writel(i740_t *dev, uint32_t addr, uint32_t val)
{
    const uint32_t lmadr = dev->pci_regs[0x13] << 24;

    if (lmadr && (addr >= lmadr) && (addr < (lmadr + I740_LFB_SIZE)))
        i740_lfb_writel(addr - lmadr, val, dev);
    else
        mem_writel_phys(addr, val);
}

/* An instruction's length in DWords from its header. Bits 31:29 the client:
   3 the 2D engine (its DWord count - 2 in bits 7:0, as XFree86's full BLT
   load 6000000Ah has it); 4 the parser (Intel's driver: 8000000xh stores a
   DWord, 8002xxxxh starts a batch buffer, 8007/8008xxxxh one DWord); 5 a
   no-op (A0000000h pads the driver's buffers); 1 and 2 the 3D engine
   (Direct3D's 2xxxxxxxh states and 4xxxxxxxh packets in gfxdd32.dll). */
static int
i740_cmd_len(uint32_t h)
{
    switch (h >> 29) {
        case 3: /* 2D (6005xxxxh: host data, a 16-bit count) */
            if (((h >> 16) & 0xff) == 0x05)
                return (h & 0xffff) + 2;
            return (h & 0xff) + 2;
        case 4: /* parser */
            switch ((h >> 16) & 0x1fff) {
                case 0x0000: /* store DWord(s): address, data */
                    return (h & 0xff) + 2;
                case 0x0002: /* batch buffer: address */
                    return 2;
                default:
                    return 1;
            }
        case 2: /* 3D with data (the driver's 40000001h carries two DWords) */
            return (h & 0xffff) + 2;
        case 1:
            /* 3D state 2SSxVVVVh: states below 80h are one DWord (the value
               in bits 15:0); from 80h on (bit 23) the low bits are the count
               of DWords that follow less one (gfxdd32.dll: 20840000h fog
               colour + 1, 20810001h + 2, 2080xxxxh the texture map). */
            if (h & 0x00800000)
                return (h & 0xffff) + 2;
            return 1;
        default:
            return 1;
    }
}

static void i740_cmd_exec(i740_t *dev, const uint32_t *c, int n, int depth);

/* A batch buffer: QWords instructions at a system (or local) address. */
static void
i740_batch(i740_t *dev, uint32_t addr, uint32_t qwords, int depth)
{
    const uint32_t end = addr + (qwords << 3);
    uint32_t       c[64];

    if (i740_trace)
        pclog("i740: batch %08X, %u QWords\n", addr, qwords);
    if (depth > 4)
        return;
    while (addr < end) {
        int len;

        c[0] = i740_dma_readl(dev, addr);
        len  = i740_cmd_len(c[0]);
        if (((c[0] >> 29) == 3) && (((c[0] >> 16) & 0xff) == 0x05)) {
            /* Host data for the BLT waiting for it, streamed. */
            for (int i = 1; i < len; i++)
                i740_blt_host_write(dev, i740_dma_readl(dev, addr + (i << 2)), 4);
            addr += len << 2;
            continue;
        }
        {
            /* Longer instructions (a palette load: 258 DWords) keep their
               first 64 DWords; the parser moves on past all of them. */
            const int n = (len > 64) ? 64 : len;

            for (int i = 1; i < n; i++)
                c[i] = i740_dma_readl(dev, addr + (i << 2));
            addr += len << 2;
            i740_cmd_exec(dev, c, n, depth + 1);
        }
    }
}

static void
i740_cmd_exec(i740_t *dev, const uint32_t *c, int n, int depth)
{
    const uint32_t h = c[0];

    if (i740_trace && ((h >> 29) != 5))
        pclog("i740: cmd %08X n%d %08X %08X %08X %08X\n", h, n, (n > 1) ? c[1] : 0, (n > 2) ? c[2] : 0, (n > 3) ? c[3] : 0,
              (n > 4) ? c[4] : 0);

    switch (h >> 29) {
        case 5: /* no-op */
            return;
        case 4:
            switch ((h >> 16) & 0x1fff) {
                case 0x0000:
                    /* Store DWords at an address (the driver's progress
                       counters in its status page). */
                    for (int i = 2; i < n; i++)
                        i740_dma_writel(dev, c[1] + ((i - 2) << 2), c[i]);
                    return;
                case 0x0002:
                    if (n >= 2)
                        i740_batch(dev, c[1], (h & 0xffff) + 1, depth);
                    return;
                case 0x0007:
                case 0x0008:
                    /* 80070000h/80080000h: the driver's flush/wait markers;
                       nothing is ever pending here. */
                    return;
                default:
                    if (i740_trace || (i740_unk_n < 200)) {
                        i740_unk_n++;
                        pclog("i740: parser instruction %08X\n", h);
                    }
                    return;
            }
        case 3: {
            /* The 2D instructions: bits 23:16 say which BLT registers
               follow, in this order (Intel's display driver; the full load
               is XFree86's). A load ending with BR08 starts the BLT. */
            static const int full[11]   = { BR00, BR01, BR02, BR03, BR04, BR05, BR06, BR07, BR09, BR0A, BR08 };
            static const int src_dst[4] = { BR03, BR06, BR07, BR08 };     /* 6002xxxxh */
            static const int setup[5]   = { BR00, BR01, BR02, BR04, BR05 }; /* 6003xxxxh */
            static const int copy[3]    = { BR06, BR07, BR08 };             /* 6004xxxxh */
            const int        op         = (h >> 16) & 0xff;
            const int       *regs;
            int              nregs;

            switch (op) {
                case 0x00:
                    regs  = full;
                    nregs = 11;
                    break;
                case 0x02:
                    regs  = src_dst;
                    nregs = 4;
                    break;
                case 0x03:
                    regs  = setup;
                    nregs = 5;
                    break;
                case 0x04:
                    regs  = copy;
                    nregs = 3;
                    break;
                case 0x05:
                    for (int i = 1; i < n; i++)
                        i740_blt_host_write(dev, c[i], 4);
                    return;
                default:
                    I740_LOG_UNK("i740: 2D instruction %08X (op %02X, %d DWords) not handled\n", h, op, n);
                    return;
            }
            for (int i = 1; (i < n) && (i <= nregs); i++)
                dev->br[regs[i - 1]] = c[i];
            if ((regs[nregs - 1] == BR08) && (n > nregs))
                i740_blt_start(dev);
            return;
        }
        case 1:
        case 2:
            /* 3D: decoded for its length only (a later stage). */
            dev->cmd3d_count++;
            return;
        case 0:
            if (h)
                I740_LOG_UNK("i740: instruction %08X (%d DWords) not handled\n", h, n);
            return;
        default:
            I740_LOG_UNK("i740: instruction %08X (%d DWords) not handled\n", h, n);
            return;
    }
}

static void
i740_fifo_write(i740_t *dev, int f, uint32_t val)
{
    if (dev->fifo_stream[f]) {
        /* Host data DWords of a 6005xxxxh instruction. */
        dev->fifo_stream[f]--;
        i740_blt_host_write(dev, val, 4);
        return;
    }
    if (!dev->fifo_n[f]) {
        dev->fifo_len[f] = i740_cmd_len(val);
        if (((val >> 29) == 3) && (((val >> 16) & 0xff) == 0x05)) {
            dev->fifo_stream[f] = dev->fifo_len[f] - 1;
            return;
        }
    }
    /* Instructions longer than the buffer keep their first 64 DWords. */
    if (dev->fifo_n[f] < 64)
        dev->fifo[f][dev->fifo_n[f]] = val;
    dev->fifo_n[f]++;
    if (dev->fifo_n[f] >= dev->fifo_len[f]) {
        const int n = (dev->fifo_n[f] > 64) ? 64 : dev->fifo_n[f];

        dev->fifo_n[f] = 0;
        i740_cmd_exec(dev, dev->fifo[f], n, 0);
    }
}

/* ------------------------------------------------------------------- MMIO */

static uint32_t
i740_mmio_readl_int(i740_t *dev, uint32_t addr)
{
    uint32_t ret;

    if (i740_trace > 1)
        pclog("i740: MMIO rd %05X at %04X:%08X\n", addr, CS, cpu_state.pc);

    if ((addr >= 0x40000) && (addr < 0x40000 + (BR_N << 2))) {
        ret = dev->br[(addr - 0x40000) >> 2];
        if ((addr == 0x40010) && dev->blt_busy)
            ret |= BLT_STATUS;
        else if (addr == 0x40010)
            ret &= ~BLT_STATUS;
        return ret;
    }

    switch (addr) {
        case 0x3030:
            return dev->ier | (dev->iir << 16);
        case 0x3028:
            return dev->hws_addr;
        case 0x302c:
            return dev->hwstam | (dev->regs[0x302c >> 2] & 0xffff0000);
        case 0x3034:
            return dev->imr | (dev->isr << 16);
        case 0x3038:
            return dev->compars;
        case 0x3040:
            return 0; /* the FIFOs' counts: always drained */
        case 0x6000:
            return dev->fwater_blc;
        default:
            break;
    }

    if (addr < 0x10000) {
        if ((addr >= 0x3000) && (addr < 0x4000))
            I740_LOG_UNK("i740: MMIO read %05X at %04X:%08X\n", addr, CS, cpu_state.pc);
        return dev->regs[addr >> 2];
    }
    I740_LOG_UNK("i740: MMIO read %05X at %04X:%08X\n", addr, CS, cpu_state.pc);
    return 0;
}

static void
i740_mmio_writel_int(i740_t *dev, uint32_t addr, uint32_t val, uint32_t mask)
{
    if (i740_trace > 1)
        pclog("i740: MMIO wr %05X = %08X/%08X at %04X:%08X\n", addr, val, mask, CS, cpu_state.pc);
    if ((addr >= 0x1000) && (addr < 0x3000)) {
        if (mask == 0xffffffff)
            i740_fifo_write(dev, (addr >= 0x2000), val);
        else
            I740_LOG_UNK("i740: partial FIFO write %05X = %08X/%08X\n", addr, val, mask);
        return;
    }
    if ((addr >= 0x50000) && (addr < 0x60000)) {
        if (dev->blt_busy) {
            int bytes = 0;

            for (uint32_t m = mask; m; m >>= 8)
                bytes += (m & 0xff) ? 1 : 0;
            i740_blt_host_write(dev, val >> (__builtin_ctz(mask) & ~7), bytes);
        }
        return;
    }
    if ((addr >= 0x40000) && (addr < 0x40000 + (BR_N << 2))) {
        const int r = (addr - 0x40000) >> 2;

        dev->br[r] = (dev->br[r] & ~mask) | (val & mask);
        if (i740_trace)
            pclog("i740: BR%02X = %08X\n", r, dev->br[r]);
        if ((r == BR08) && (mask & 0xff000000))
            i740_blt_start(dev);
        return;
    }

    switch (addr) {
        case 0x3030:
            if (mask & 0x0000ffff)
                dev->ier = val & 0xffff;
            if (mask & 0xffff0000)
                dev->iir &= ~(val >> 16); /* write 1 to clear */
            i740_update_irq(dev);
            return;
        case 0x3034:
            if (mask & 0x0000ffff)
                dev->imr = val & 0xffff;
            i740_update_irq(dev);
            return;
        case 0x3038:
            if (mask & 0xff)
                dev->compars = val & 0xff;
            return;
        case 0x3028:
            dev->hws_addr = (dev->hws_addr & ~mask) | (val & mask);
            return;
        case 0x302c:
            if (mask & 0xffff)
                dev->hwstam = val & 0xffff;
            dev->regs[0x302c >> 2] = (dev->regs[0x302c >> 2] & ~(mask & 0xffff0000)) | (val & mask & 0xffff0000);
            return;
        case 0x6000:
            dev->fwater_blc = (dev->fwater_blc & ~mask) | (val & mask);
            return;
        default:
            break;
    }

    if (addr < 0x10000) {
        if ((addr >= 0x3000) && (addr < 0x4000))
            I740_LOG_UNK("i740: MMIO write %05X = %08X/%08X at %04X:%08X\n", addr, val, mask, CS, cpu_state.pc);
        dev->regs[addr >> 2] = (dev->regs[addr >> 2] & ~mask) | (val & mask);
        return;
    }
    I740_LOG_UNK("i740: MMIO write %05X = %08X/%08X at %04X:%08X\n", addr, val, mask, CS, cpu_state.pc);
}

static uint8_t
i740_mmio_readb(uint32_t addr, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_MMIO_SIZE - 1;
    if (addr < 0x1000) {
        if ((addr >= 0x3b0) && (addr < 0x3e0))
            return i740_in(addr, dev);
        return 0xff;
    }
    return i740_mmio_readl_int(dev, addr & ~3) >> ((addr & 3) << 3);
}

static uint16_t
i740_mmio_readw(uint32_t addr, void *priv)
{
    return i740_mmio_readb(addr, priv) | (i740_mmio_readb(addr + 1, priv) << 8);
}

static uint32_t
i740_mmio_readl(uint32_t addr, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_MMIO_SIZE - 1;
    if (addr < 0x1000)
        return i740_mmio_readw(addr, priv) | (i740_mmio_readw(addr + 2, priv) << 16);
    return i740_mmio_readl_int(dev, addr & ~3);
}

static void
i740_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_MMIO_SIZE - 1;
    if (addr < 0x1000) {
        if ((addr >= 0x3b0) && (addr < 0x3e0))
            i740_out(addr, val, dev);
        return;
    }
    i740_mmio_writel_int(dev, addr & ~3, (uint32_t) val << ((addr & 3) << 3), 0xffu << ((addr & 3) << 3));
}

static void
i740_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_MMIO_SIZE - 1;
    if ((addr < 0x1000) || (addr & 1)) {
        i740_mmio_writeb(addr, val & 0xff, priv);
        i740_mmio_writeb(addr + 1, val >> 8, priv);
        return;
    }
    i740_mmio_writel_int(dev, addr & ~3, (uint32_t) val << ((addr & 2) << 3), 0xffffu << ((addr & 2) << 3));
}

static void
i740_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    addr &= I740_MMIO_SIZE - 1;
    if (addr < 0x1000) {
        i740_mmio_writew(addr, val & 0xffff, priv);
        i740_mmio_writew(addr + 2, val >> 16, priv);
        return;
    }
    i740_mmio_writel_int(dev, addr & ~3, val, 0xffffffff);
}

/* -------------------------------------------------------------------- PCI */

static void
i740_update_mappings(i740_t *dev)
{
    svga_t        *svga  = &dev->svga;
    const uint8_t  cmd   = dev->pci_regs[0x04];
    const uint32_t lmadr = dev->pci_regs[0x13] << 24;
    const uint32_t mmadr = (dev->pci_regs[0x17] << 24) | ((dev->pci_regs[0x16] & 0xf8) << 16);

    io_removehandler(0x03c0, 0x0020, i740_in, NULL, NULL, i740_out, NULL, NULL, dev);
    io_removehandler(0x03b0, 0x000c, i740_in, NULL, NULL, i740_out, NULL, NULL, dev);
    if (cmd & PCI_COMMAND_IO) {
        io_sethandler(0x03c0, 0x0020, i740_in, NULL, NULL, i740_out, NULL, NULL, dev);
        io_sethandler(0x03b0, 0x000c, i740_in, NULL, NULL, i740_out, NULL, NULL, dev);
    }

    if (cmd & PCI_COMMAND_MEM) {
        mem_mapping_enable(&svga->mapping);
        if (lmadr)
            mem_mapping_set_addr(&dev->lfb_mapping, lmadr, I740_LFB_SIZE);
        else
            mem_mapping_disable(&dev->lfb_mapping);
        if (mmadr)
            mem_mapping_set_addr(&dev->mmio_mapping, mmadr, I740_MMIO_SIZE);
        else
            mem_mapping_disable(&dev->mmio_mapping);
    } else {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&dev->lfb_mapping);
        mem_mapping_disable(&dev->mmio_mapping);
    }

    if ((dev->pci_regs[0x30] & 0x01) && (cmd & PCI_COMMAND_MEM)) {
        const uint32_t rom = ((dev->pci_regs[0x32] & 0xfc) << 16) | (dev->pci_regs[0x33] << 24);

        if (rom)
            mem_mapping_set_addr(&dev->bios_rom.mapping, rom, I740_ROM_SIZE);
        else
            mem_mapping_disable(&dev->bios_rom.mapping);
    } else {
        /* No legacy C0000h decode of the ROM: the system BIOS reaches it
           through the BAR. The AX6BC's Award BIOS takes a ROM signature
           already at C0000h for an ISA VGA and then turns off every PCI/AGP
           display's decoding (6000:7092h). */
        mem_mapping_disable(&dev->bios_rom.mapping);
    }
}

static uint8_t
i740_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const i740_t *dev = (i740_t *) priv;

    if (func)
        return 0xff;

    switch (addr) {
        case 0x2c:
            return dev->subsys_vendor & 0xff;
        case 0x2d:
            return dev->subsys_vendor >> 8;
        case 0x2e:
            return dev->subsys_id & 0xff;
        case 0x2f:
            return dev->subsys_id >> 8;
        default:
            return dev->pci_regs[addr];
    }
}

static void
i740_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    i740_t *dev = (i740_t *) priv;

    if (func)
        return;

    if (i740_trace)
        pclog("i740: PCI %02X = %02X at %04X:%08X\n", addr, val, CS, cpu_state.pc);

    switch (addr) {
        case 0x04:
            /* Memory and I/O enables; bus master hard-wired on. */
            dev->pci_regs[0x04] = (val & 0x03) | 0x04;
            i740_update_mappings(dev);
            break;
        case 0x07:
            /* SSE, RMAS, RTAS: write 1 to clear. */
            dev->pci_regs[0x07] &= ~(val & 0x70);
            break;
        case 0x13:
            dev->pci_regs[0x13] = val;
            i740_update_mappings(dev);
            break;
        case 0x16:
            dev->pci_regs[0x16] = val & 0xf8;
            i740_update_mappings(dev);
            break;
        case 0x17:
            dev->pci_regs[0x17] = val;
            i740_update_mappings(dev);
            break;
        case 0x30:
            dev->pci_regs[0x30] = val & 0x01;
            i740_update_mappings(dev);
            break;
        case 0x32:
            dev->pci_regs[0x32] = val & 0xfc;
            i740_update_mappings(dev);
            break;
        case 0x33:
            dev->pci_regs[0x33] = val;
            i740_update_mappings(dev);
            break;
        case 0x3c:
            dev->pci_regs[0x3c] = val;
            break;
        case 0xd8:
            /* AGPCMD: the data rate (one bit). */
            dev->pci_regs[0xd8] = val & 0x03;
            break;
        case 0xd9:
            /* SBA enable (9), AGP enable (8). */
            dev->pci_regs[0xd9] = val & 0x03;
            break;
        case 0xdb:
            /* The request queue depth, 29:24. */
            dev->pci_regs[0xdb] = val & 0x3f;
            break;
        case 0xe0:
            /* PM_CS: the power state. */
            if ((val & 0x03) != 0x02)
                dev->pci_regs[0xe0] = val & 0x03;
            break;
        default:
            break;
    }
}

/* ---------------------------------------------------------------- device */

static void
i740_reset(void *priv)
{
    i740_t *dev = (i740_t *) priv;

    memset(dev->xr, 0, sizeof(dev->xr));
    memset(dev->mr, 0, sizeof(dev->mr));
    memset(dev->br, 0, sizeof(dev->br));
    memset(dev->regs, 0, sizeof(dev->regs));

    /* The DRAM registers' defaults (datasheet 3.2); the BIOS sizes the rows.
       A card's memory: row 0 up to 4 MB, row 1 the rest. */
    dev->xr[XR_DRAM_ROW_TYPE] = 0x00;
    dev->xr[XR_DRAM_CNTL_LO]  = 0x1c;
    dev->xr[XR_DRAM_CNTL_HI]  = 0x10;
    dev->xr[XR_DRAM_EXT_CNTL] = 0x01;
    dev->xr[XR_DRAM_TIMING]   = 0x78;
    dev->xr[XR_DRAM_BNDRY_0]  = 0x08;
    dev->xr[XR_DRAM_BNDRY_1]  = 0x08;

    dev->ier = dev->iir = dev->isr = 0;
    dev->imr = 0xffff;
    dev->hwstam    = 0xffff;
    dev->hws_addr  = 0;
    i740_ddc_update(dev);
    dev->blt_busy  = 0;
    dev->host_n    = dev->host_need = dev->host_skip = 0;
    dev->fifo_n[0] = dev->fifo_n[1] = 0;
    dev->start_act = 0;
    dev->compars   = 0;
    dev->fwater_blc = 0;

    /* PCICMD: decoding off until the BIOS turns it on (bus mastering is
       hard-wired on). */
    dev->pci_regs[0x04] = 0x04;
    dev->pci_regs[0x07] = 0x02;
    dev->pci_regs[0x13] = 0x00;
    dev->pci_regs[0x16] = dev->pci_regs[0x17] = 0x00;
    dev->pci_regs[0x30] = dev->pci_regs[0x32] = dev->pci_regs[0x33] = 0x00;
    dev->pci_regs[0xd8] = dev->pci_regs[0xd9] = dev->pci_regs[0xda] = dev->pci_regs[0xdb] = 0x00;
    dev->pci_regs[0xe0] = 0x00;
    i740_dram_update(dev);
    i740_update_cursor(dev);
    i740_update_mappings(dev);
}

/* debug_cmd "dev": the extended registers and the BLT state. */
static void
i740_debug_hook(const char *arg)
{
    i740_t *dev = i740_active;

    if (!dev)
        return;
    if (!strncmp(arg, "trace", 5)) {
        i740_trace = (strstr(arg, "on") != NULL);
        pclog("i740: trace %s\n", i740_trace ? "on" : "off");
        return;
    }
    for (int i = 0; i < 256; i += 16) {
        pclog("i740: XR%02X: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n", i,
              dev->xr[i], dev->xr[i + 1], dev->xr[i + 2], dev->xr[i + 3], dev->xr[i + 4], dev->xr[i + 5], dev->xr[i + 6],
              dev->xr[i + 7], dev->xr[i + 8], dev->xr[i + 9], dev->xr[i + 10], dev->xr[i + 11], dev->xr[i + 12],
              dev->xr[i + 13], dev->xr[i + 14], dev->xr[i + 15]);
    }
    pclog("i740: CR30-33 %02X %02X %02X %02X CR35 %02X CR39 %02X CR40 %02X CR41 %02X CR42 %02X CR70 %02X start %08X\n",
          dev->svga.crtc[0x30], dev->svga.crtc[0x31], dev->svga.crtc[0x32], dev->svga.crtc[0x33], dev->svga.crtc[0x35],
          dev->svga.crtc[0x39], dev->svga.crtc[0x40], dev->svga.crtc[0x41], dev->svga.crtc[0x42], dev->svga.crtc[0x70],
          dev->start_act);
    pclog("i740: BR00-0A %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X busy %d host %u/%u BLTs %u 3D %u\n",
          dev->br[0], dev->br[1], dev->br[2], dev->br[3], dev->br[4], dev->br[5], dev->br[6], dev->br[7], dev->br[8],
          dev->br[9], dev->br[10], dev->blt_busy, dev->host_n, dev->host_need, dev->blt_count, dev->cmd3d_count);
    pclog("i740: IER %04X IIR %04X IMR %04X ISR %04X HWS %08X HWSTAM %04X COMPARS %02X FWATER %08X\n", dev->ier, dev->iir,
          dev->imr, dev->isr, dev->hws_addr, dev->hwstam, dev->compars, dev->fwater_blc);
    pclog("i740: htotal %d hdisp %d vtotal %d dispend %d rowoffset %d bpp %d clock %f misc %02X SR01 %02X CR00-07 %02X %02X %02X %02X %02X %02X %02X %02X CR09 %02X CR13 %02X CR14 %02X CR17 %02X\n",
          dev->svga.htotal, dev->svga.hdisp, dev->svga.vtotal, dev->svga.dispend, dev->svga.rowoffset, dev->svga.bpp,
          dev->svga.getclock((dev->svga.miscout >> 2) & 3, dev), dev->svga.miscout, dev->svga.seqregs[1], dev->svga.crtc[0],
          dev->svga.crtc[1], dev->svga.crtc[2], dev->svga.crtc[3], dev->svga.crtc[4], dev->svga.crtc[5], dev->svga.crtc[6],
          dev->svga.crtc[7], dev->svga.crtc[9], dev->svga.crtc[0x13], dev->svga.crtc[0x14], dev->svga.crtc[0x17]);
}

static void *
i740_init(const device_t *info)
{
    i740_t     *dev = (i740_t *) calloc(1, sizeof(i740_t));
    const char *bios;

    dev->vram_size = device_get_config_int("memory") << 20;

    bios = device_get_bios_file(info, device_get_config_bios("bios"), 0);
    /* 32 KB (Intel's, STB's), 40 KB (Leadtek's) or 64 KB (ZIDA's) images. */
    dev->rom_size = 0x8000;
    while (dev->rom_size < device_get_bios_file_size(info, device_get_config_bios("bios")))
        dev->rom_size <<= 1;
    rom_init(&dev->bios_rom, bios, 0xc0000, dev->rom_size, dev->rom_size - 1, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);

    video_inform(VIDEO_FLAG_TYPE_SPECIAL, &timing_i740_agp);

    svga_init(info, &dev->svga, dev, dev->vram_size, i740_recalctimings, i740_in, i740_out, i740_hwcursor_draw, NULL);
    dev->svga.bpp            = 8;
    dev->svga.miscout        = 1;
    dev->svga.getclock       = i740_getclock;
    dev->svga.vsync_callback = i740_vsync;
    dev->svga.packed_chain4  = 1;
    dev->vram_base           = dev->svga.vram;
    dev->svga.decode_mask    = dev->vram_size - 1;

    i740_trace = getenv("I740_TRACE") ? atoi(getenv("I740_TRACE")) : 0;

    mem_mapping_add(&dev->lfb_mapping, 0, 0, i740_lfb_readb, i740_lfb_readw, i740_lfb_readl, i740_lfb_writeb,
                    i740_lfb_writew, i740_lfb_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio_mapping, 0, 0, i740_mmio_readb, i740_mmio_readw, i740_mmio_readl, i740_mmio_writeb,
                    i740_mmio_writew, i740_mmio_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->lfb_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->svga.mapping);

    dev->i2c = i2c_gpio_init("ddc_i740");
    dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));

    /* The Intel reference board's subsystem IDs (Intel's INF: SUBSYS_01008086). */
    dev->subsys_vendor = 0x8086;
    dev->subsys_id     = 0x0100;

    dev->pci_regs[0x00] = 0x86;
    dev->pci_regs[0x01] = 0x80;
    dev->pci_regs[0x02] = 0x00;
    dev->pci_regs[0x03] = 0x78;
    dev->pci_regs[0x06] = 0xb0; /* fast back-to-back, 66 MHz, capability list */
    dev->pci_regs[0x07] = 0x02; /* DEVSEL medium */
    dev->pci_regs[0x08] = 0x21; /* the A2 stepping */
    dev->pci_regs[0x0b] = 0x03; /* VGA */
    dev->pci_regs[0x10] = 0x08; /* LMADR: prefetchable, 16 MB */
    dev->pci_regs[0x34] = 0xd0;
    dev->pci_regs[0x3d] = 0x01; /* INTA# */
    /* AGP capability (D0h) -> power management (DCh). */
    dev->pci_regs[0xd0] = 0x02;
    dev->pci_regs[0xd1] = 0xdc;
    dev->pci_regs[0xd2] = 0x10;
    dev->pci_regs[0xd3] = 0x00;
    dev->pci_regs[0xd4] = 0x03; /* AGPSTS: 1x and 2x, SBA, RQ 1Fh */
    dev->pci_regs[0xd5] = 0x02;
    dev->pci_regs[0xd6] = 0x00;
    dev->pci_regs[0xd7] = 0x1f;
    dev->pci_regs[0xdc] = 0x01;
    dev->pci_regs[0xdd] = 0x00;
    dev->pci_regs[0xde] = 0x21; /* D1, DSI, version 1 */
    dev->pci_regs[0xdf] = 0x02;

    pci_add_card(PCI_ADD_AGP, i740_pci_read, i740_pci_write, dev, &dev->pci_slot);

    i740_active = dev;
    debug_cmd_set_device_hook(i740_debug_hook);
    i740_reset(dev);

    return dev;
}

static void
i740_close(void *priv)
{
    i740_t *dev = (i740_t *) priv;

    if (i740_active == dev) {
        i740_active = NULL;
        debug_cmd_set_device_hook(NULL);
    }
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    dev->svga.vram = dev->vram_base;
    svga_close(&dev->svga);
    free(dev->host);
    free(dev);
}

static void
i740_speed_changed(void *priv)
{
    i740_t *dev = (i740_t *) priv;

    svga_recalctimings(&dev->svga);
}

static void
i740_force_redraw(void *priv)
{
    i740_t *dev = (i740_t *) priv;

    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

#define I740_BIOS(n, in, f, sz)                                                                       \
    {                                                                                             \
        .name = n, .internal_name = in, .bios_type = BIOS_NORMAL, .files_no = 1, .local = 0,     \
        .size = sz, .files = { f, "" }                                                         \
    }

static const device_config_t i740_config[] = {
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "vb239",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            I740_BIOS("Intel reference VB239 (1999/06/14)", "vb239", BIOS_I740_VB239_PATH, 32768),
            I740_BIOS("Intel reference VB233 (1998/09/23)", "vb233", BIOS_I740_VB233_PATH, 32768),
            I740_BIOS("Intel reference VB231", "vb231", BIOS_I740_VB231_PATH, 32768),
            I740_BIOS("Intel reference VB230", "vb230", BIOS_I740_VB230_PATH, 32768),
            I740_BIOS("Intel reference VB220", "vb220", BIOS_I740_VB220_PATH, 32768),
            I740_BIOS("Intel reference VB212", "vb212", BIOS_I740_VB212_PATH, 32768),
            I740_BIOS("Intel reference VB195 (1997/08/21)", "vb195", BIOS_I740_VB195_PATH, 32768),
            I740_BIOS("Leadtek WinFast S900", "leadtek_s900", BIOS_I740_LEADTEK_PATH, 40960),
            I740_BIOS("STB LightSpeed 740", "stb_ls740", BIOS_I740_STB_PATH, 32768),
            I740_BIOS("ZIDA ZL-V3I1", "zida_zlv3i1", BIOS_I740_ZIDA_PATH, 65536),
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t intel_i740_agp_device = {
    .name          = "Intel 740",
    .internal_name = "intel_i740_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = i740_init,
    .close         = i740_close,
    .reset         = i740_reset,
    .available     = NULL,
    .speed_changed = i740_speed_changed,
    .force_redraw  = i740_force_redraw,
    .config        = i740_config
};
