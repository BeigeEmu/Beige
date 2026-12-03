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
#include <math.h>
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
#include <beige/agpgart.h>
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

/* Interrupt bits (IER/IIR/IMR/ISR; XFree86 3.3.6 i740_reg.h names them all:
   VMIINTB 2000h, GPIO4 1000h, flip 0800h, DVD port DMA 0400h, VBLANK 0200h,
   FIFO empty/DMA done 0100h, parser error 0080h, user defined 0040h,
   breakpoint 0020h, display horizontal count 0010h, VSYNC 0008h, capture
   horizontal count 0004h, capture VSYNC 0002h, 3D pipe flushed 0001h). */
#define I740_INT_FLIP      0x0800
#define I740_INT_VBLANK    0x0200
#define I740_INT_FIFO_EMPTY 0x0100
#define I740_INT_VSYNC     0x0008
#define I740_INT_3D_FLUSH  0x0001

/* The 3D engine's state (see the 3D section). */
typedef struct i740_3d_t {
    uint32_t state[128]; /* 2SSxVVVVh states below 80h */
    uint32_t tex[16];    /* 2080h: levels, format, sizes, level addresses */
    uint32_t dst_addr;   /* 2081h: the colour buffer */
    uint32_t dst_desc;
    uint32_t z_addr;     /* 2083h: the Z buffer */
    uint32_t z_pitch;    /* QWords */
    uint32_t fog_color;  /* 2084h */
    uint32_t ckey;
    uint16_t pal[256];   /* 4001xxxxh: the texture palette (RGB 565) */
    uint32_t tris;
} i740_3d_t;

typedef struct i740_t {
    svga_t svga;

    rom_t         bios_rom;
    mem_mapping_t lfb_mapping;
    mem_mapping_t mmio_mapping;
    mem_mapping_t mmio_win_mapping; /* XR0A bit 3: the registers at A0000h */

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
    uint32_t cr_start;  /* the CRTC's start address as last taken */
    uint32_t flip_addr; /* a flip queued by the parser (20820000h) */
    int      flip_pending;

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
    uint32_t *fifo[2];    /* the instruction being assembled */
    uint32_t  fifo_cap[2];
    uint32_t *bbuf[6];    /* an instruction read from a batch buffer, per depth */
    uint32_t  bcap[6];
    uint32_t  bst_addr[6]; /* the batch buffers being run */
    uint32_t  bst_end[6];
    int       bst_n;
    int       stall;       /* the parser waits for the queued flip */
    int       busy3d;      /* the 3D engine is still busy (timing) */
    double    busy_ns;     /* 3D work queued behind the running timer */
    uint64_t  busy_total;  /* ns of 3D work charged, for "dev" */
    pc_timer_t busy_timer;
    uint32_t  stalls;
    uint32_t  flip_waits;  /* VSYNCs a flip waited for the 3D engine */
    uint32_t  flips;
    uint64_t *q;           /* FIFO DWords queued behind it: FIFO << 32 | DWord */
    uint32_t  q_size;
    uint32_t  q_head;
    uint32_t  q_tail;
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

    i740_3d_t r3d;

    struct {
        int      video;
        int      x_start, x_end;
        int      y_top, y_bottom;
        int      src_width;
        uint32_t h_step, v_step;
        uint8_t  cur_buffer;
    } ovl;
} i740_t;

static i740_t *i740_active;
static void    i740_fifo_resume(i740_t *dev);

/* The parser stops for a queued flip or while the 3D engine is busy. */
static inline int
i740_stalled(const i740_t *dev)
{
    return dev->stall;
}
static void    i740_ovl_update(i740_t *dev);
static int     i740_trace;
static int     i740_unk_n;
/* The unidentified parser instructions: the last instructions before one
   and the next few after it, logged (the first 64). 80010000h heads the
   batch gfxdd32 (b00b6500) and Intel's Win2000 driver send to move the
   overlay window -- [80010000h] then 8000000xh stores of MR2A-31 through
   MMIO 3D0h -- so it is most likely a wait for vertical blank (inferred);
   80040000h is only in GFXVFW.VXD (capture). */
#define I740_HIST 16
static uint32_t i740_hist[I740_HIST][5];
static int      i740_hist_pos;
static int      i740_post_n;
static int      i740_unkp_n;
static int     i740_3dlog; /* 3D instructions still to log (debug_cmd "dev 3dlog n") */
static int     i740_texdump_n;           /* textures still to dump (debug_cmd "dev texdump n prefix") */
static char    i740_texdump_prefix[256];
static unsigned i740_texdump_tex;         /* only this level-0 address, if not 0 */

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

/* An event with no lasting status: IIR latches it, ISR shows it only while
   it is signalled (as VBLANK/VSYNC). */
static void
i740_irq_pulse(i740_t *dev, uint16_t bit)
{
    i740_irq_event(dev, bit);
    dev->isr &= ~bit;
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
       2); with XR0A bit 2 (packed, as the BIOS sizes the memory: XR0A = 05h,
       its marker at page DRB x 8 must land at DRB/2 MB to find a 2 or 4 MB
       card's wrap) in 64 KB units. */
    svga->read_bank = svga->write_bank = dev->xr[XR_PAGE] << ((dev->xr[XR_ADDR_MAPPING] & 0x04) ? 16 : 14);

    /* XR0A bit 3: the memory-mapped registers in the A0000h window, 64 KB
       of them, XR0E picking which (inferred: Intel's BIOSes set XR0A = 09h,
       XR0E = 0 and reach MMIO 3000h-304Ch at A000:3000h-304Ch -- the Leadtek
       one writes 301Ch and 304Ch so; the 69000 calls the bit reserved). */
    if (dev->mmio_win_mapping.base) {
        if (dev->xr[XR_ADDR_MAPPING] & 0x08)
            mem_mapping_enable(&dev->mmio_win_mapping);
        else
            mem_mapping_disable(&dev->mmio_win_mapping);
    }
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

    /* XRA2 is address bits 15:8 (as the 69000; XFree86 only sets 15:12, Intel's
       driver puts the cursor right after a 720x576x16 screen, at CA800h). */
    base = (dev->xr[XR_CURSOR_BASE_LO] << 8) | ((dev->xr[XR_CURSOR_BASE_HI] & 0x3f) << 16);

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
                dev->stall = 0;
                dev->busy3d  = 0;
                dev->busy_ns = 0.0;
                timer_disable(&dev->busy_timer);
                dev->bst_n = 0;
                dev->q_head = dev->q_tail = 0;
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
            if ((dev->mr_idx == 0x20) && !(val & 0x20))
                dev->ovl.cur_buffer = !!(val & 0x10);
            dev->mr[dev->mr_idx] = val;
            if ((dev->mr_idx >= 0x1e) && (dev->mr_idx <= 0x42))
                i740_ovl_update(dev);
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
        /* SR01 bit 3 (the VGA's half dot clock) doubles every pixel: the
           driver's 320x200/320x240 DirectDraw modes (CR01 = 27h, CR13 a
           320-pixel pitch); Moto Racer showed each line twice side by side
           without it. */
        const int lowres = !!(svga->seqregs[1] & 0x08);

        switch (dev->xr[XR_PIXPIPE_1] & 0x0f) {
            default:
            case 0x2:
                svga->bpp    = 8;
                svga->render = lowres ? svga_render_8bpp_lowres : svga_render_8bpp_highres;
                break;
            case 0x4:
                svga->bpp    = 15;
                svga->render = lowres ? svga_render_15bpp_lowres : svga_render_15bpp_highres;
                break;
            case 0x5:
                svga->bpp    = 16;
                svga->render = lowres ? svga_render_16bpp_lowres : svga_render_16bpp_highres;
                break;
            case 0x6:
                svga->bpp    = 24;
                svga->render = lowres ? svga_render_24bpp_lowres : svga_render_24bpp_highres;
                break;
            case 0x7:
                svga->bpp    = 32;
                svga->render = lowres ? svga_render_32bpp_lowres : svga_render_32bpp_highres;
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

/* The frame buffer shown from the next frame on. */
static void
i740_show(i740_t *dev, uint32_t s)
{
    svga_t *svga = &dev->svga;

    dev->start_act = s;
    /* Another buffer: every line again (the dirty-page tracking only
       follows writes to the buffer shown). */
    svga->fullchange = svga->monitor->mon_changeframecount;
    if (i740_gui(dev)) {
        svga->memaddr_latch = dev->start_act >> 2;
        svga->memaddr = svga->memaddr_backup = dev->start_act;
    }
}

/* At VSYNC: a flip the parser queued (20820000h), else the extended start
   address when the CRTC registers changed it (CR40 bit 7: load it); VBLANK.
   A queued flip keeps the flip bit set in the status (ISR, the status page)
   until it is shown: DirectDraw's GetFlipStatus waits on it. */
static void
i740_vsync(svga_t *svga)
{
    i740_t        *dev = (i740_t *) svga->priv;
    const uint32_t s   = i740_start_addr(svga);

    svga->crtc[0x40] &= ~0x80;
    if (dev->flip_pending && dev->busy3d) {
        /* The frame's 3D work is not finished yet (the timing model): the
           flip waits for a later VSYNC. */
        dev->flip_waits++;
    } else if (dev->flip_pending) {
        dev->flip_pending = 0;
        dev->flips++;
        dev->cr_start     = s;
        i740_show(dev, dev->flip_addr);
        if (!(dev->imr & I740_INT_FLIP))
            dev->iir |= I740_INT_FLIP;
        dev->isr &= ~I740_INT_FLIP;
        i740_hws_status(dev, I740_INT_FLIP);
        i740_update_irq(dev);
        if (dev->stall)
            i740_fifo_resume(dev);
    } else if (s != dev->cr_start) {
        dev->cr_start = s;
        if (s != dev->start_act) {
            i740_show(dev, s);
            if (i740_gui(dev))
                i740_irq_event(dev, I740_INT_FLIP);
        }
        dev->isr &= ~I740_INT_FLIP;
    }

    /* Double-buffered overlay playback switches buffers at VSYNC. */
    if (dev->mr[0x20] & 0x20) {
        if (dev->mr[0x20] & 0x08)
            dev->ovl.cur_buffer ^= 1;
        else if (dev->mr[0x20] & 0x04)
            dev->ovl.cur_buffer = !!(dev->mr[0x20] & 0x10);
        i740_ovl_update(dev);
    }

    i740_irq_event(dev, I740_INT_VBLANK);
    i740_irq_event(dev, I740_INT_VSYNC);
    dev->isr &= ~(I740_INT_VBLANK | I740_INT_VSYNC);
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

/* --------------------------------------------------------------- overlay */

/* The video overlay: the multimedia registers are the C&T HiQV ones (the
   69000's, vid_chips_69000.c, whose overlay this follows): MR1E/1F control
   and format (1F bit 3 RGB 555/565, else YUV 4:2:2 Y0 U Y1 V; bit 0 swaps
   U/V or picks 555, bit 1 signed chroma, bits 5/7 horizontal/vertical
   interpolation), MR20 the buffer (bit 4, at once without bit 5), MR22-24 /
   MR25-27 the two buffers' addresses, MR28 the pitch in QWords - 1, MR2A-31
   the window (left, right, top, bottom, from the end of blanking / sync as on
   the 69000), MR32/33 the zoom steps (1E bits 2/3), MR3C bit 0 on, bit 1 the
   colour key, MR3D-3F the key and MR40-42 its mask. Intel's driver (Media
   Player's MPEG through DirectShow) keys RGB 565 with 080008h, mask 070307h. */

static uint32_t
i740_ovl_ptr(const i740_t *dev)
{
    const uint8_t *mr = dev->mr;

    if (dev->ovl.cur_buffer)
        return mr[0x25] | (mr[0x26] << 8) | ((mr[0x27] & 0x7f) << 16);
    return mr[0x22] | (mr[0x23] << 8) | ((mr[0x24] & 0x7f) << 16);
}

static void
i740_ovl_update(i740_t *dev)
{
    svga_t        *svga     = &dev->svga;
    const uint8_t *mr       = dev->mr;
    int            x_left   = mr[0x2a] | ((mr[0x2b] & 7) << 8);
    int            x_right  = mr[0x2c] | ((mr[0x2d] & 7) << 8);
    int            y_top    = mr[0x2e] | ((mr[0x2f] & 7) << 8);
    int            y_bottom = mr[0x30] | ((mr[0x31] & 7) << 8);
    int            width_qw = (mr[0x20] & 0x40) ? mr[0x34] : mr[0x28];
    const int      vss      = svga->vsyncstart - 1;
    const int      vlen     = ((svga->crtc[0x11] & 0xf) - vss) & 0xf;
    const int      vse      = vss + (vlen ? vlen : 16);
    const int      skew_x   = (svga->htotal - svga->hblankstart - 1) * svga->char_width - 9;
    const int      skew_y   = svga->vtotal - vse - 2;

    x_left -= skew_x;
    x_right -= skew_x;
    y_top -= skew_y;
    y_bottom -= skew_y;

    dev->ovl.video    = (mr[0x3c] & 0x01) && (x_right >= x_left) && (y_bottom >= y_top) && (y_bottom >= 0);
    dev->ovl.h_step   = (mr[0x1e] & 0x04) ? (mr[0x32] & 0xfc) : 0x100;
    dev->ovl.v_step   = (mr[0x1e] & 0x08) ? (mr[0x33] & 0xfc) : 0x100;
    if (!dev->ovl.h_step)
        dev->ovl.h_step = 0x100;
    if (!dev->ovl.v_step)
        dev->ovl.v_step = 0x100;
    dev->ovl.x_start   = x_left;
    dev->ovl.x_end     = x_right;
    dev->ovl.y_top     = y_top;
    dev->ovl.y_bottom  = y_bottom;
    dev->ovl.src_width = ((width_qw + 1) << 3) / 2;

    svga->overlay.pitch = (mr[0x28] + 1) << 3;
    svga->overlay.addr  = i740_ovl_ptr(dev);
    svga->overlay.yoff  = 0;
    if (dev->ovl.video) {
        const int first = (y_top < 0) ? 0 : (y_top & ~1);

        svga->overlay.ena       = 1;
        svga->overlay.y         = first;
        svga->overlay.cur_ysize = y_bottom - first + 2;
    } else
        svga->overlay.ena = 0;
}

static inline int
i740_ovl_key(const i740_t *dev, uint32_t gfx_ma, int x)
{
    const svga_t  *svga = &dev->svga;
    const uint8_t *mr   = dev->mr;
    const uint8_t *vram = svga->vram;
    const uint32_t mask = svga->vram_display_mask;
    const uint32_t key  = (mr[0x3d] << 16) | (mr[0x3e] << 8) | mr[0x3f];
    const uint32_t kmsk = (mr[0x40] << 16) | (mr[0x41] << 8) | mr[0x42];
    uint32_t       val;
    uint32_t       pix;

    switch (svga->bpp) {
        case 15:
            gfx_ma += x << 1;
            pix = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8);
            val = ((pix & 0x7c00) << 9) | ((pix & 0x03e0) << 6) | ((pix & 0x001f) << 3);
            break;
        case 16:
            gfx_ma += x << 1;
            pix = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8);
            val = ((pix & 0xf800) << 8) | ((pix & 0x07e0) << 5) | ((pix & 0x001f) << 3);
            break;
        case 24:
            gfx_ma += x * 3;
            val = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8) | (vram[(gfx_ma + 2) & mask] << 16);
            break;
        case 32:
            gfx_ma += x << 2;
            val = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8) | (vram[(gfx_ma + 2) & mask] << 16);
            break;
        default:
            val = vram[(gfx_ma + x) & mask];
            break;
    }
    return !((val ^ key) & ~kmsk & 0xffffff);
}

static inline uint32_t
i740_ovl_yuv(int y, int u, int v)
{
    int r, g, b;

    y = 298 * (y - 16);
    r = (y + 409 * v + 128) >> 8;
    g = (y - 100 * u - 208 * v + 128) >> 8;
    b = (y + 516 * u + 128) >> 8;
    r = (r < 0) ? 0 : ((r > 255) ? 255 : r);
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    b = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    return (r << 16) | (g << 8) | b;
}

static inline uint32_t
i740_ovl_pixel(const i740_t *dev, uint32_t line, int sx)
{
    const svga_t  *svga = &dev->svga;
    const uint8_t *mr   = dev->mr;
    const uint8_t *vram = svga->vram;
    uint32_t       pa;
    int            y, u, v;

    if (sx >= dev->ovl.src_width)
        sx = dev->ovl.src_width - 1;
    pa = (mr[0x1e] & 0x01) ? (line - (sx << 1)) : (line + (sx << 1));
    if (mr[0x1f] & 0x08) {
        const uint16_t pix = vram[pa & svga->vram_mask] | (vram[(pa + 1) & svga->vram_mask] << 8);

        return (mr[0x1f] & 0x01) ? video_15to32[pix & 0x7fff] : video_16to32[pix];
    }
    y = vram[pa & svga->vram_mask];
    pa &= ~3;
    u = vram[(pa + 1) & svga->vram_mask];
    v = vram[(pa + 3) & svga->vram_mask];
    if (mr[0x1f] & 0x01) {
        const int t = u;

        u = v;
        v = t;
    }
    if (mr[0x1f] & 0x02) {
        u = (int8_t) u;
        v = (int8_t) v;
    } else {
        u -= 128;
        v -= 128;
    }
    return i740_ovl_yuv(y, u, v);
}

static inline uint32_t
i740_ovl_mix(uint32_t a, uint32_t b, uint32_t frac)
{
    const uint32_t rb = ((a & 0xff00ff) * (256 - frac) + (b & 0xff00ff) * frac) >> 8;
    const uint32_t g  = ((a & 0x00ff00) * (256 - frac) + (b & 0x00ff00) * frac) >> 8;

    return (rb & 0xff00ff) | (g & 0x00ff00);
}

static void
i740_ovl_draw(svga_t *svga, int displine)
{
    i740_t        *dev      = (i740_t *) svga->priv;
    const uint8_t *mr       = dev->mr;
    uint32_t      *p        = &svga->monitor->target_buffer->line[displine][svga->x_add];
    const uint32_t gfx_ma   = svga->memaddr_backup;
    const int      line     = svga->displine;
    int            x_start  = dev->ovl.x_start;
    int            x_end    = dev->ovl.x_end;
    const int      keyed    = mr[0x3c] & 0x02;
    const int      h_interp = mr[0x1f] & 0x20;
    const int      v_interp = mr[0x1f] & 0x80;
    const uint32_t pitch    = svga->overlay_latch.pitch;
    uint32_t       h_acc    = 0;
    uint32_t       v_pos, v_frac, src, next, c;

    if (!dev->ovl.video || (line < dev->ovl.y_top) || (line > dev->ovl.y_bottom))
        return;
    v_pos  = (line - dev->ovl.y_top) * dev->ovl.v_step;
    v_frac = v_pos & 0xff;
    if (mr[0x1e] & 0x02) {
        src  = svga->overlay_latch.addr - (v_pos >> 8) * pitch;
        next = src - pitch;
    } else {
        src  = svga->overlay_latch.addr + (v_pos >> 8) * pitch;
        next = src + pitch;
    }
    if (line == dev->ovl.y_bottom)
        next = src;
    if (x_start < 0) {
        h_acc   = -x_start * dev->ovl.h_step;
        x_start = 0;
    }
    if (x_end >= svga->hdisp)
        x_end = svga->hdisp - 1;
    for (int x = x_start; x <= x_end; x++, h_acc += dev->ovl.h_step) {
        const int sx = h_acc >> 8;

        if (keyed && !i740_ovl_key(dev, gfx_ma, x))
            continue;
        c = i740_ovl_pixel(dev, src, sx);
        if (h_interp && (h_acc & 0xff))
            c = i740_ovl_mix(c, i740_ovl_pixel(dev, src, sx + 1), h_acc & 0xff);
        if (v_interp) {
            uint32_t n = i740_ovl_pixel(dev, next, sx);

            if (h_interp && (h_acc & 0xff))
                n = i740_ovl_mix(n, i740_ovl_pixel(dev, next, sx + 1), h_acc & 0xff);
            c = i740_ovl_mix(c, n, (mr[0x1f] & 0x40) ? 0x80 : v_frac);
        }
        p[x] = c;
    }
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

/* ------------------------------------------------------------------ 3D */

/* The 3D engine, as gfxdd32.dll (Intel's Direct3D HAL, PV2.1) drives it --
   reverse engineered; no document describes the instructions:

   2SSxVVVVh   state SS: below 80h the value VVVV, mostly the D3DRENDERSTATE
               value as it is (03 Z enable, 04 bit 0 Z write, 05 alpha test,
               06 alpha blend, 07 fog, 08 specular, 0D texture on, 0E/0F the
               U/V address mode, 10/11 min/mag filter, 12 the map blend
               (D3DTBLEND_x - 1, COPY as DECAL), 13 LOD bias, 15/16 the source
               and destination blend, 17 cull, 18 Z function, 19 alpha
               reference (bits 7:3), 1A alpha function, 1B fill mode, 1C
               shading (0Fh Gouraud, 0 flat), 1D Z bias, 22-26 colour key);
               from 80h on the DWords that follow (VVVV + 1 of them):
               80 the texture: [levels] [format] [log2 height << 16 | log2
               width] (gfxdd32.dll b00cf9f8-cfa31: wHeight's log2 high,
               wWidth's low; the second stage had them swapped, unseen on
               square textures: 3DMark 99's 128x256 HUD digits came out
               garbled) [level addresses...]; 81 the colour buffer: [address]
               [bit 26, pitch / 8 in 25:17, height / 4 - 1 in 16:9, width / 4
               - 1 in 8:0]; 82 the flip; 83 the Z buffer: [address] [pitch /
               8]; 84 the fog colour.
   4BBBnnnnh   nnnn DWords into state block BBB from the index in the next
               DWord: block 0 the 32-row stipple pattern, block 1 the texture
               palette (256 RGB 565 entries).
   0000nnnnh   triangles: nnnn vertex DWords after the next DWord (the
               triangle count - 1); a vertex is D3DTLVERTEX's 8 DWords (x, y,
               z, 1/w, diffuse, specular -- its alpha the fog factor --, u, v).

   The texture format DWord: bits 25:23 (always 5), 18 RGB (else
   palettized, 17:16 the index size: 3 eight bits), RGB formats in 21:19 (0
   1555, 1 565, 2 4444, 3/4 YUV 4:2:2), bit 8 tiled. Textures live in AGP
   memory (the SDM: never in local memory), tiled by the driver (tilel2t.c):
   columns of 8 bytes by 32 rows, side by side along the level's width --
   found from 3DMark 99's status-screen font as the driver left it (see
   i740_3d_texaddr); each mip level has its own address. The colour buffer is RGB 565, the Z buffer 16 bits.
   Rasterisation: pixel centres at integer coordinates, the top-left rule,
   1/w-corrected texture coordinates, colours and Z linear in screen space. */

typedef struct i740_vtx_t {
    float x, y, z, w;
    float c[4]; /* B, G, R, A */
    float s[4]; /* specular B, G, R, fog */
    float u, v;
} i740_vtx_t;

static inline uint8_t
i740_3d_rb(i740_t *dev, uint32_t a)
{
    if (a < I740_LFB_SIZE)
        return dev->vram_base[a & (dev->vram_size - 1)];
    return mem_readb_phys(a);
}

static inline uint16_t
i740_3d_rw(i740_t *dev, uint32_t a)
{
    if (a < I740_LFB_SIZE)
        return *(uint16_t *) &dev->vram_base[a & (dev->vram_size - 2)];
    return mem_readw_phys(a);
}

/* YUV (BT.601, excess-128 chroma) to B, G, R. */
static inline void
i740_3d_yuv(int y, int u, int v, uint8_t *out)
{
    const int c = (y - 16) * 298;
    const int d = u - 128;
    const int e = v - 128;
    const int r = (c + 409 * e + 128) >> 8;
    const int g = (c - 100 * d - 208 * e + 128) >> 8;
    const int b = (c + 516 * d + 128) >> 8;

    out[0] = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    out[1] = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    out[2] = (r < 0) ? 0 : ((r > 255) ? 255 : r);
}

/* The byte address of byte xb of row y of a level: tiled (format bit 8) in
   columns of 8 bytes (a QWord) by 32 rows, side by side along the level's
   width, by bytes whatever the texel size. Found from 3DMark 99's 128x128
   4444 status-screen font as the driver left it in memory (the only layout
   of seven that gives clean glyphs); the second stage's 16-byte columns
   (the Y-major tiling of Intel's later chips) smeared every texture
   horizontally in 8-texel runs, unnoticed on photographic ones.
   I740_TILE_COL=16 brings the old layout back for comparison. */
static int i740_tile_col = 8;

static inline uint32_t
i740_3d_texaddr(const i740_t *dev, int lvl, uint32_t xb, int y, uint32_t pitch)
{
    const uint32_t a = dev->r3d.tex[3 + lvl];

    if (dev->r3d.tex[1] & 0x100) {
        if (i740_tile_col == 16)
            return a + (y >> 5) * pitch * 32 + (xb >> 4) * 512 + (y & 31) * 16 + (xb & 15);
        return a + (y >> 5) * pitch * 32 + (xb >> 3) * 256 + (y & 31) * 8 + (xb & 7);
    }
    return a + y * pitch + xb;
}

/* A texel as B, G, R, A (0-255); its raw value in *raw (for the colour key:
   the 16-bit texel, or a palettized texel's palette entry).

   The format DWord (gfxdd32.dll's texture creation, the routine at
   b00cf850): bit 18 RGB/YUV, else palettized with bits 17:16 the index size
   (0 one bit, 1 two, 2 four, 3 eight: the driver's palette of 2, 4, 16 or
   256 RGB 565 entries); RGB formats in 21:19: 0 1555 (also what the driver
   gives 555 textures), 1 565, 2 4444, 3 UYVY, 4 YUY2 (FOURCC surfaces);
   bits 25:23 a code 0-6 for 1-64 (log2) from the driver's context, always
   5 so far, meaning unknown; bit 8 tiled. The SDM's compressed AYUV
   0555/1544 formats are not made by this driver. Sub-byte indices: the
   first texel in the high bits, as in a DIB (inferred). */
static void
i740_3d_texel(i740_t *dev, int lvl, int x, int y, uint8_t *out, uint32_t *raw)
{
    const uint32_t fmt   = dev->r3d.tex[1];
    const int      rgb   = !!(fmt & 0x40000);
    const int      bits  = rgb ? 16 : (1 << ((fmt >> 16) & 3));
    const int      lw    = dev->r3d.tex[2] & 0xf;
    /* A level's rows are its own width apart (the driver packs the levels
       one after the other; bits 25:23 stay 5 whatever the size). */
    uint32_t       pitch = ((1u << ((lw > lvl) ? (lw - lvl) : 0)) * bits) >> 3;
    uint32_t       v;

    if (pitch < 8)
        pitch = 8;

    if (!rgb) {
        const uint32_t xbit = (uint32_t) x * bits;
        const uint8_t  b    = i740_3d_rb(dev, i740_3d_texaddr(dev, lvl, xbit >> 3, y, pitch));
        const int      idx  = (bits == 8) ? b : ((b >> (8 - bits - (xbit & 7))) & ((1 << bits) - 1));

        v      = dev->r3d.pal[idx];
        *raw   = v;
        out[0] = ((v & 0x1f) << 3) | ((v >> 2) & 7);
        out[1] = ((v >> 3) & 0xfc) | ((v >> 9) & 3);
        out[2] = ((v >> 8) & 0xf8) | (v >> 13);
        out[3] = 255;
        return;
    }
    switch ((fmt >> 19) & 7) {
        case 0: /* 1555 */
            v      = i740_3d_rw(dev, i740_3d_texaddr(dev, lvl, x * 2, y, pitch));
            out[0] = ((v & 0x1f) << 3) | ((v >> 2) & 7);
            out[1] = ((v >> 2) & 0xf8) | ((v >> 7) & 7);
            out[2] = ((v >> 7) & 0xf8) | ((v >> 12) & 7);
            out[3] = (v & 0x8000) ? 255 : 0;
            break;
        case 2: /* 4444 */
            v      = i740_3d_rw(dev, i740_3d_texaddr(dev, lvl, x * 2, y, pitch));
            out[0] = (v & 0x0f) * 17;
            out[1] = ((v >> 4) & 0x0f) * 17;
            out[2] = ((v >> 8) & 0x0f) * 17;
            out[3] = ((v >> 12) & 0x0f) * 17;
            break;
        case 3:   /* UYVY: U Y0 V Y1 */
        case 4: { /* YUY2: Y0 U Y1 V */
            const uint32_t xb = (uint32_t) (x & ~1) * 2;
            const uint16_t lo = i740_3d_rw(dev, i740_3d_texaddr(dev, lvl, xb, y, pitch));
            const uint16_t hi = i740_3d_rw(dev, i740_3d_texaddr(dev, lvl, xb + 2, y, pitch));
            const uint32_t m  = lo | ((uint32_t) hi << 16);
            int            yy, uu, vv;

            if (((fmt >> 19) & 7) == 3) {
                uu = m & 0xff;
                vv = (m >> 16) & 0xff;
                yy = (x & 1) ? (m >> 24) : ((m >> 8) & 0xff);
            } else {
                uu = (m >> 8) & 0xff;
                vv = m >> 24;
                yy = (x & 1) ? ((m >> 16) & 0xff) : (m & 0xff);
            }
            v = m;
            i740_3d_yuv(yy, uu, vv, out);
            out[3] = 255;
            break;
        }
        default: /* 565 */
            v      = i740_3d_rw(dev, i740_3d_texaddr(dev, lvl, x * 2, y, pitch));
            out[0] = ((v & 0x1f) << 3) | ((v >> 2) & 7);
            out[1] = ((v >> 3) & 0xfc) | ((v >> 9) & 3);
            out[2] = ((v >> 8) & 0xf8) | (v >> 13);
            out[3] = 255;
            break;
    }
    *raw = v;
}

static inline int
i740_3d_wrap(int c, int size, int mode)
{
    switch (mode) {
        case 2: /* mirror */
            c &= (size << 1) - 1;
            return (c >= size) ? ((size << 1) - 1 - c) : c;
        case 3: /* clamp */
        case 4:
            return (c < 0) ? 0 : ((c >= size) ? (size - 1) : c);
        default: /* wrap */
            return c & (size - 1);
    }
}

/* One level sampled at (u, v): point or bilinear. Returns 0 for a texel the
   colour key takes out (bilinear: all four). */
static int
i740_3d_sample_level(i740_t *dev, int lvl, float u, float v, int linear, uint8_t *out)
{
    const int lw = dev->r3d.tex[2] & 0xf;
    const int lh = (dev->r3d.tex[2] >> 16) & 0xf;
    const int w  = 1 << ((lw > lvl) ? (lw - lvl) : 0);
    const int h  = 1 << ((lh > lvl) ? (lh - lvl) : 0);
    const int mu = dev->r3d.state[0x0e] & 7;
    const int mv = dev->r3d.state[0x0f] & 7;
    const int ck = dev->r3d.state[0x22] != 0;
    uint32_t  raw;

    if (linear) {
        const float fu    = u * (float) w - 0.5f;
        const float fv    = v * (float) h - 0.5f;
        const int   x0    = (int) floorf(fu);
        const int   y0    = (int) floorf(fv);
        const int   ax    = (int) ((fu - (float) x0) * 256.0f);
        const int   ay    = (int) ((fv - (float) y0) * 256.0f);
        uint8_t     t[4][4];
        int         keyed = 0;

        for (int k = 0; k < 4; k++) {
            i740_3d_texel(dev, lvl, i740_3d_wrap(x0 + (k & 1), w, mu), i740_3d_wrap(y0 + (k >> 1), h, mv), t[k], &raw);
            if (ck && (raw == dev->r3d.ckey))
                keyed++;
        }
        if (keyed == 4)
            return 0;
        for (int c = 0; c < 4; c++) {
            const int top = t[0][c] * (256 - ax) + t[1][c] * ax;
            const int bot = t[2][c] * (256 - ax) + t[3][c] * ax;

            out[c] = (uint8_t) ((top * (256 - ay) + bot * ay) >> 16);
        }
        return 1;
    }
    i740_3d_texel(dev, lvl, i740_3d_wrap((int) floorf(u * (float) w), w, mu), i740_3d_wrap((int) floorf(v * (float) h), h, mv), out, &raw);
    return !(ck && (raw == dev->r3d.ckey));
}

/* Samples the texture at (u, v) (0-1 across it) with the level of detail
   lod (log2 of texels per pixel, from the pixel's own derivatives). The
   filters are the D3DFILTER values (states 10h min, 11h mag), as the SDM's
   2.2.5.5/2.2.5.6 describe them: magnification (lod <= 0) samples level 0,
   point or bilinear; minification with NEAREST/LINEAR level 0 too,
   MIPNEAREST/MIPLINEAR the nearest level (point/bilinear), LINEARMIPNEAREST
   and LINEARMIPLINEAR the two nearest levels blended (trilinear). Returns 0
   for a texel the colour key takes out. */
static int
i740_3d_sample(i740_t *dev, float u, float v, float lod, uint8_t *out)
{
    const int nlvl = dev->r3d.tex[0] ? (int) dev->r3d.tex[0] : 1;
    const int maxl = ((nlvl > 12) ? 12 : nlvl) - 1;
    int       filt;

    if (lod <= 0.0f) {
        filt = dev->r3d.state[0x11] & 0xff;
        return i740_3d_sample_level(dev, 0, u, v, (filt == 2) || (filt == 4) || (filt == 6), out);
    }
    filt = dev->r3d.state[0x10] & 0xff;
    switch (filt) {
        case 3: /* MIPNEAREST */
        case 4: /* MIPLINEAR */ {
            int lvl = (int) (lod + 0.5f);

            if (lvl > maxl)
                lvl = maxl;
            return i740_3d_sample_level(dev, lvl, u, v, filt == 4, out);
        }
        case 5: /* LINEARMIPNEAREST */
        case 6: /* LINEARMIPLINEAR */ {
            int       l0 = (int) lod;
            const int f  = (int) ((lod - (float) l0) * 256.0f);
            uint8_t   a[4], b[4];
            int       ka, kb;

            if (l0 >= maxl)
                return i740_3d_sample_level(dev, maxl, u, v, filt == 6, out);
            ka = i740_3d_sample_level(dev, l0, u, v, filt == 6, a);
            kb = i740_3d_sample_level(dev, l0 + 1, u, v, filt == 6, b);
            if (!ka && !kb)
                return 0;
            if (!ka)
                memcpy(a, b, 4);
            else if (!kb)
                memcpy(b, a, 4);
            for (int c = 0; c < 4; c++)
                out[c] = (uint8_t) ((a[c] * (256 - f) + b[c] * f) >> 8);
            return 1;
        }
        default: /* NEAREST, LINEAR: no mip map */
            return i740_3d_sample_level(dev, 0, u, v, filt == 2, out);
    }
}

static inline int
i740_3d_cmp(int func, uint32_t a, uint32_t b)
{
    switch (func) {
        case 1:
            return 0;
        case 2:
            return a < b;
        case 3:
            return a == b;
        case 4:
            return a <= b;
        case 5:
            return a > b;
        case 6:
            return a != b;
        case 7:
            return a >= b;
        default:
            return 1;
    }
}

/* A D3DBLEND factor for one channel (0-255 scale) of source s/sa and
   destination d (whose alpha is 255: the 565 colour buffer has none). */
static inline int
i740_3d_factor(int f, int s, int sa, int d)
{
    switch (f) {
        case 1:
            return 0;
        case 3:
            return s;
        case 4:
            return 255 - s;
        case 5:
        case 12:
            return sa;
        case 6:
        case 13:
            return 255 - sa;
        case 7:
            return 255;
        case 8:
            return 0;
        case 9:
            return d;
        case 10:
            return 255 - d;
        case 11:
            return (sa < 255) ? sa : 255;
        default:
            return 255;
    }
}

static void
i740_3d_vertex(const uint32_t *p, i740_vtx_t *v)
{
    float    f[8];
    uint32_t c = p[4];
    uint32_t s = p[5];

    memcpy(f, p, sizeof(f));
    v->x    = f[0];
    v->y    = f[1];
    v->z    = f[2];
    v->w    = f[3];
    v->u    = f[6];
    v->v    = f[7];
    v->c[0] = (float) (c & 0xff);
    v->c[1] = (float) ((c >> 8) & 0xff);
    v->c[2] = (float) ((c >> 16) & 0xff);
    v->c[3] = (float) (c >> 24);
    v->s[0] = (float) (s & 0xff);
    v->s[1] = (float) ((s >> 8) & 0xff);
    v->s[2] = (float) ((s >> 16) & 0xff);
    v->s[3] = (float) (s >> 24);
}

/* One triangle into the colour buffer. */
static uint32_t
i740_3d_tri(i740_t *dev, const i740_vtx_t *v0, const i740_vtx_t *v1, const i740_vtx_t *v2)
{
    i740_3d_t     *r     = &dev->r3d;
    const uint32_t desc  = r->dst_desc;
    const int      dpitch = ((desc >> 17) & 0x1ff) << 3;
    const int      cw    = ((desc & 0x1ff) + 1) << 2;
    const int      ch    = (((desc >> 9) & 0xff) + 1) << 2;
    const int      zpitch = r->z_pitch << 3;
    const int      zen   = (r->state[0x03] & 0xff) && zpitch;
    const int      zwr   = zen && (r->state[0x04] & 1);
    const int      zfunc = r->state[0x18] & 0xf;
    const int      tex   = (r->state[0x0d] & 1) && r->tex[3];
    const int      gour  = (r->state[0x1c] & 0xf) != 0;
    const int      blend = r->state[0x06] & 1;
    const int      atest = r->state[0x05] & 1;
    const int      afunc = r->state[0x1a] & 0xf;
    const int      aref  = r->state[0x19] & 0xff;
    const int      fog   = r->state[0x07] & 1;
    const int      spec  = r->state[0x08] & 1;
    const int      mblend = r->state[0x12] & 7;
    const int      sfac  = r->state[0x15] & 0xf;
    const int      dfac  = r->state[0x16] & 0xf;
    const int      cull  = r->state[0x17] & 3;
    const float    area  = (v1->x - v0->x) * (v2->y - v0->y) - (v2->x - v0->x) * (v1->y - v0->y);
    float          iarea;
    int            minx, maxx, miny, maxy;
    const int      tw    = 1 << (r->tex[2] & 0xf);
    const int      th    = 1 << ((r->tex[2] >> 16) & 0xf);

    if (area == 0.0f)
        return 0;
    /* D3DCULL_CW (2) drops clockwise triangles: in screen space, y down,
       those have a positive area here. */
    if (((cull == 2) && (area > 0.0f)) || ((cull == 3) && (area < 0.0f)))
        return 0;
    iarea = 1.0f / area;

    minx = (int) ceilf(fminf(v0->x, fminf(v1->x, v2->x)));
    maxx = (int) floorf(fmaxf(v0->x, fmaxf(v1->x, v2->x)));
    miny = (int) ceilf(fminf(v0->y, fminf(v1->y, v2->y)));
    maxy = (int) floorf(fmaxf(v0->y, fmaxf(v1->y, v2->y)));
    if (minx < 0)
        minx = 0;
    if (miny < 0)
        miny = 0;
    if (maxx >= cw)
        maxx = cw - 1;
    if (maxy >= ch)
        maxy = ch - 1;
    if ((minx > maxx) || (miny > maxy))
        return 0;

    /* Screen-space gradients of W (1/w), U*W and V*W in texels: the pixel's
       level of detail comes from them (see below). */
    const int   lodq   = tex;
    const float lod_bias = -(float) (int16_t) (r->state[0x13] & 0xffff) / 16.0f - 1.0f;
    const float ex1    = v1->x - v0->x, ey1 = v1->y - v0->y;
    const float ex2    = v2->x - v0->x, ey2 = v2->y - v0->y;
#define I740_DX(a0, a1, a2) ((((a1) - (a0)) * ey2 - ((a2) - (a0)) * ey1) * iarea)
#define I740_DY(a0, a1, a2) ((((a2) - (a0)) * ex1 - ((a1) - (a0)) * ex2) * iarea)
    const float dw_dx  = I740_DX(v0->w, v1->w, v2->w);
    const float dw_dy  = I740_DY(v0->w, v1->w, v2->w);
    const float duw_dx = I740_DX(v0->u * v0->w, v1->u * v1->w, v2->u * v2->w) * (float) tw;
    const float duw_dy = I740_DY(v0->u * v0->w, v1->u * v1->w, v2->u * v2->w) * (float) tw;
    const float dvw_dx = I740_DX(v0->v * v0->w, v1->v * v1->w, v2->v * v2->w) * (float) th;
    const float dvw_dy = I740_DY(v0->v * v0->w, v1->v * v1->w, v2->v * v2->w) * (float) th;
#undef I740_DX
#undef I740_DY
    uint32_t    npix   = 0;

    r->tris++;
    for (int y = miny; y <= maxy; y++) {
        const uint32_t row  = r->dst_addr + y * dpitch;
        const uint32_t zrow = r->z_addr + y * zpitch;
        int            any  = 0;

        for (int x = minx; x <= maxx; x++) {
            const float px = (float) x;
            const float py = (float) y;
            /* Barycentric weights from the edge functions; an edge's own
               pixels go to the triangle on its top or left. */
            float b0 = ((v1->x - px) * (v2->y - py) - (v2->x - px) * (v1->y - py)) * iarea;
            float b1 = ((v2->x - px) * (v0->y - py) - (v0->x - px) * (v2->y - py)) * iarea;
            float b2 = 1.0f - b0 - b1;
            uint8_t col[4];
            uint32_t a, d;
            float    zf;
            int      out[4];

            if ((b0 < 0.0f) || (b1 < 0.0f) || (b2 < 0.0f))
                continue;
            if ((b0 == 0.0f) || (b1 == 0.0f) || (b2 == 0.0f)) {
                /* On an edge: keep it only for top-left edges. */
                const i740_vtx_t *e0 = (b0 == 0.0f) ? v1 : ((b1 == 0.0f) ? v2 : v0);
                const i740_vtx_t *e1 = (b0 == 0.0f) ? v2 : ((b1 == 0.0f) ? v0 : v1);
                float             ex = e1->x - e0->x;
                float             ey = e1->y - e0->y;

                if (area < 0.0f) {
                    ex = -ex;
                    ey = -ey;
                }
                if (!((ey < 0.0f) || ((ey == 0.0f) && (ex > 0.0f))))
                    continue;
            }

            npix++;
            a = row + x * 2;
            zf = b0 * v0->z + b1 * v1->z + b2 * v2->z;
            if (zen) {
                uint32_t z  = (zf <= 0.0f) ? 0 : ((zf >= 1.0f) ? 0xffff : (uint32_t) (zf * 65535.0f));
                uint32_t za = zrow + x * 2;
                uint32_t zo = *(uint16_t *) &dev->vram_base[za & (dev->vram_size - 2)];

                if (!i740_3d_cmp(zfunc, z, zo))
                    continue;
                if (zwr) {
                    *(uint16_t *) &dev->vram_base[za & (dev->vram_size - 2)] = z;
                    any                                                      = 1;
                }
            }

            /* The vertex colour. */
            if (gour) {
                for (int c = 0; c < 4; c++)
                    out[c] = (int) (b0 * v0->c[c] + b1 * v1->c[c] + b2 * v2->c[c]);
            } else {
                for (int c = 0; c < 4; c++)
                    out[c] = (int) v0->c[c];
            }

            if (tex) {
                const float w  = b0 * v0->w + b1 * v1->w + b2 * v2->w;
                const float iw = (w != 0.0f) ? (1.0f / w) : 0.0f;
                const float u  = (b0 * v0->u * v0->w + b1 * v1->u * v1->w + b2 * v2->u * v2->w) * iw;
                const float vv = (b0 * v0->v * v0->w + b1 * v1->v * v1->w + b2 * v2->v * v2->w) * iw;
                float       lod = 0.0f;

                if (lodq) {
                    /* The level of detail from this pixel's derivatives of
                       the perspective-correct texel coordinates (U = UW / W:
                       dU/dx = (dUW/dx - U dW/dx) / W), the larger of the
                       two screen axes' footprints. */
                    const float tu   = u * (float) tw;
                    const float tv   = vv * (float) th;
                    const float dudx = (duw_dx - tu * dw_dx) * iw;
                    const float dvdx = (dvw_dx - tv * dw_dx) * iw;
                    const float dudy = (duw_dy - tu * dw_dy) * iw;
                    const float dvdy = (dvw_dy - tv * dw_dy) * iw;
                    const float rx   = dudx * dudx + dvdx * dvdx;
                    const float ry   = dudy * dudy + dvdy * dvdy;
                    const float rho2 = (rx > ry) ? rx : ry;

                    lod = (rho2 > 0.0f) ? (0.5f * log2f(rho2)) : -1.0f;
                    /* State 13h, the LOD bias: gfxdd32 (b00bca8c) sends
                       trunc((-1 - D3D bias) x 16) clamped to -64..63, so the
                       D3D bias is -v/16 - 1 (FFF0h, the default, is 0). */
                    lod += lod_bias;
                }
                if (!i740_3d_sample(dev, u, vv, lod, col))
                    continue;
                switch (mblend) {
                    case 0: /* decal */
                    case 4:
                        for (int c = 0; c < 3; c++)
                            out[c] = col[c];
                        if (mblend == 0)
                            out[3] = col[3];
                        break;
                    case 2: /* decal alpha */
                        for (int c = 0; c < 3; c++)
                            out[c] = (col[c] * col[3] + out[c] * (255 - col[3])) / 255;
                        break;
                    case 3: /* modulate alpha */
                        for (int c = 0; c < 4; c++)
                            out[c] = (col[c] * out[c]) / 255;
                        break;
                    default: /* modulate (1, 5) */
                        for (int c = 0; c < 3; c++)
                            out[c] = (col[c] * out[c]) / 255;
                        if ((mblend == 1) && (r->tex[1] & 0x40000) && (((r->tex[1] >> 19) & 7) != 1))
                            out[3] = col[3];
                        break;
                }
            }

            if (spec) {
                for (int c = 0; c < 3; c++) {
                    out[c] += (int) (b0 * v0->s[c] + b1 * v1->s[c] + b2 * v2->s[c]);
                    if (out[c] > 255)
                        out[c] = 255;
                }
            }
            if (fog) {
                const int f = (int) (b0 * v0->s[3] + b1 * v1->s[3] + b2 * v2->s[3]);

                for (int c = 0; c < 3; c++)
                    out[c] = (out[c] * f + ((r->fog_color >> (c * 8)) & 0xff) * (255 - f)) / 255;
            }

            if (atest && !i740_3d_cmp(afunc, out[3] & 0xf8, aref & 0xf8))
                continue;

            d = *(uint16_t *) &dev->vram_base[a & (dev->vram_size - 2)];
            if (blend) {
                const int db = ((d & 0x1f) << 3) | ((d >> 2) & 7);
                const int dg = ((d >> 3) & 0xfc) | ((d >> 9) & 3);
                const int dr = ((d >> 8) & 0xf8) | (d >> 13);
                const int dc[3] = { db, dg, dr };
                int       sf = sfac;
                int       df = dfac;

                if (sf == 12) { /* both source alpha */
                    df = 6;
                } else if (sf == 13) {
                    sf = 6;
                    df = 5;
                }
                for (int c = 0; c < 3; c++) {
                    const int v = (out[c] * i740_3d_factor(sf, out[c], out[3], dc[c]) + dc[c] * i740_3d_factor(df, out[c], out[3], dc[c])) / 255;

                    out[c] = (v > 255) ? 255 : v;
                }
            }
            for (int c = 0; c < 3; c++)
                out[c] = (out[c] < 0) ? 0 : ((out[c] > 255) ? 255 : out[c]);
            *(uint16_t *) &dev->vram_base[a & (dev->vram_size - 2)] = ((out[2] & 0xf8) << 8) | ((out[1] & 0xfc) << 3) | (out[0] >> 3);
            any = 1;
        }
        if (any) {
            dev->svga.changedvram[((row + minx * 2) & (dev->vram_size - 1)) >> 12] = dev->svga.monitor->mon_changeframecount;
            dev->svga.changedvram[((row + maxx * 2) & (dev->vram_size - 1)) >> 12] = dev->svga.monitor->mon_changeframecount;
        }
    }
    return npix;
}

/* 3D timing, from the rates Intel measured (SDM 290617-001, 4.1.3, Table
   4-1, 640x480x16, 100 MHz SDRAM): 675k triangles/s when set-up limited and
   fill rates of 65.7 Mpixels/s Gouraud only, 59.1M with Z and a bilinear
   mip-mapped texture, 54.2M with fog and 53.8M with 20% blending; 482k
   triangles/s of 105 pixels with Z and textures. A triangle costs
   max(1480 ns, 290 ns + pixels x the pixel time), which gives both the
   set-up limit and the 105-pixel rate (290 + 105 x 16.9 = 2065 ns, 484k/s).
   The pixel time (fitted to the table, an inference): 15.2 ns, + 1.7 with
   Z or a texture, + 1.6 each for fog, blending and specular.
   The engine is busy for that long after the work arrives (a timer runs it
   out); a flip (state 82h) is shown only at the first VSYNC after the
   engine has finished the frame, so a scene's fill and set-up time bound
   the frame rate as on the chip. Pixels appear at once.
   On by default (I740_3D_TIMING=0 turns it off). It used to hang 3DMark 99
   at Game 2: deferred flips let gfxdd32 chain more of its 128 KB command
   buffers per submission than the parser's six-deep batch stack held, the
   rest were dropped and never freed, and the driver spun at b00d0baf with
   its pool of 32 taken. A batch ending in a batch start now chains. */
#define I740_3D_SETUP_NS 1480.0
#define I740_3D_TRI_NS   290.0

static int i740_3d_timing = 1; /* I740_3D_TIMING=0 turns the model off */

static void
i740_busy_timer(void *priv)
{
    i740_t *dev = (i740_t *) priv;

    if (dev->busy_ns > 0.0) {
        /* Work that came while the timer ran. */
        timer_on_auto(&dev->busy_timer, dev->busy_ns / 1000.0);
        dev->busy_ns = 0.0;
        return;
    }
    dev->busy3d = 0;
    /* The 3D pipeline has drained (inferred: the event's name only). */
    i740_irq_pulse(dev, I740_INT_3D_FLUSH);
}

static void
i740_3d_charge(i740_t *dev, double ns)
{
    dev->busy_total += (uint64_t) ns;
    if (!i740_3d_timing)
        return;
    if (dev->busy3d)
        dev->busy_ns += ns;
    else {
        dev->busy3d  = 1;
        dev->busy_ns = 0.0;
        timer_on_auto(&dev->busy_timer, ns / 1000.0);
    }
}

static void
i740_3d_tris(i740_t *dev, const uint32_t *c, int n)
{
    const i740_3d_t *r    = &dev->r3d;
    const int        ntri = (int) (c[1] & 0xffff) + 1;
    const int        dws  = n - 2;
    double           pixns = 15.2;
    double           ns   = 0.0;
    int              vsz;

    if ((dws <= 0) || (dws % (ntri * 3)))
        return;
    vsz = dws / (ntri * 3);
    if (vsz < 8)
        return;
    if (!(dev->r3d.dst_desc & 0x04000000))
        return;
    if ((r->state[0x03] & 0xff) || ((r->state[0x0d] & 1) && r->tex[3]))
        pixns += 1.7;
    if (r->state[0x07] & 1)
        pixns += 1.6;
    if (r->state[0x06] & 1)
        pixns += 1.6;
    if (r->state[0x08] & 1)
        pixns += 1.6;
    for (int t = 0; t < ntri; t++) {
        i740_vtx_t v[3];
        double     tns;

        for (int k = 0; k < 3; k++)
            i740_3d_vertex(&c[2 + (t * 3 + k) * vsz], &v[k]);
        tns = I740_3D_TRI_NS + (double) i740_3d_tri(dev, &v[0], &v[1], &v[2]) * pixns;
        ns += (tns > I740_3D_SETUP_NS) ? tns : I740_3D_SETUP_NS;
    }
    i740_3d_charge(dev, ns);
}

/* debug_cmd "dev texdump": the bound texture's level 0 as a PPM (alpha
   ignored), and where the AGP aperture sends its first page. */
static void
i740_texdump(i740_t *dev)
{
    static int     seq;
    const int      lw = dev->r3d.tex[2] & 0xf;
    const int      lh = (dev->r3d.tex[2] >> 16) & 0xf;
    const int      w  = 1 << lw;
    const int      h  = 1 << lh;
    char           fn[300];
    FILE          *f;
    uint32_t       ram = 0;
    const uint32_t a  = dev->r3d.tex[3];

    if (i740_texdump_tex && (a != i740_texdump_tex))
        return;
    i740_texdump_n--;
    if (!agpgart_resolve(a, &ram))
        ram = 0xffffffff;
    snprintf(fn, sizeof(fn), "%s_%03d_%dx%d_%08X_%08X.ppm", i740_texdump_prefix, seq++, w, h, dev->r3d.tex[1], a);
    pclog("i740: texdump %s (aperture page -> %08X)\n", fn, ram);
    for (uint32_t o = 0; o < (uint32_t) (w * h * 2); o += 4096) {
        uint32_t r = 0;

        if (!agpgart_resolve(a + o, &r))
            r = 0xffffffff;
        pclog("i740:   page %08X -> %08X: %08X %08X\n", a + o, r, mem_readl_phys(a + o), mem_readl_phys(a + o + 4));
    }
    f = fopen(fn, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t  t[4];
            uint32_t raw;

            i740_3d_texel(dev, 0, x, y, t, &raw);
            fputc(t[2], f);
            fputc(t[1], f);
            fputc(t[0], f);
        }
    }
    fclose(f);
    /* And the raw bytes behind it, as laid out in memory. */
    snprintf(fn, sizeof(fn), "%s_%03d_raw.bin", i740_texdump_prefix, seq - 1);
    f = fopen(fn, "wb");
    if (f) {
        for (uint32_t o = 0; o < (uint32_t) (w * h * 2); o++)
            fputc(i740_3d_rb(dev, a + o), f);
        fclose(f);
    }
}

static void
i740_3d_cmd(i740_t *dev, const uint32_t *c, int n)
{
    i740_3d_t     *r = &dev->r3d;
    const uint32_t h = c[0];

    if (i740_3dlog > 0) {
        char buf[256];
        int  k = snprintf(buf, sizeof(buf), "i740: 3D %08X", h);

        for (int i = 1; (i < n) && (i < 12) && (k < (int) sizeof(buf) - 10); i++)
            k += snprintf(buf + k, sizeof(buf) - k, " %08X", c[i]);
        pclog("%s%s\n", buf, (n > 12) ? " ..." : "");
        i740_3dlog--;
    }

    switch (h >> 29) {
        case 0:
            i740_3d_tris(dev, c, n);
            break;
        case 1: {
            const int st = (h >> 16) & 0xff;

            if (st < 0x80) {
                r->state[st] = h & 0xffff;
                if ((st == 0x22) || (st == 0x23) || (st == 0x24) || (st == 0x26))
                    r->ckey = (r->state[0x22] == 2) ? r->state[0x26] : r->state[0x24];
                break;
            }
            switch (st) {
                case 0x80: /* texture */
                    memset(r->tex, 0, sizeof(r->tex));
                    for (int i = 1; (i < n) && (i <= 16); i++)
                        r->tex[i - 1] = c[i];
                    if (i740_texdump_n > 0)
                        i740_texdump(dev);
                    break;
                case 0x81: /* colour buffer */
                    if (n >= 3) {
                        r->dst_addr = c[1] & (I740_LFB_SIZE - 1);
                        r->dst_desc = c[2];
                    }
                    break;
                case 0x82: /* flip */
                    if (n >= 2) {
                        /* The parser waits for the flip (shown at the next
                           VSYNC) before going on: the driver's flip batch
                           stores its flip counter right after it, and
                           DirectDraw draws into the old front buffer once
                           the status page has that counter. */
                        dev->flip_addr    = c[1] & (I740_LFB_SIZE - 1);
                        dev->flip_pending = 1;
                        dev->stall        = 1;
                        dev->isr |= I740_INT_FLIP;
                        i740_hws_status(dev, I740_INT_FLIP);
                        if (i740_trace)
                            pclog("i740: flip to %06X\n", dev->flip_addr);
                    }
                    break;
                case 0x83: /* Z buffer */
                    if (n >= 3) {
                        r->z_addr  = c[1] & (I740_LFB_SIZE - 1);
                        r->z_pitch = c[2] & 0x3ff;
                    }
                    break;
                case 0x84: /* fog colour */
                    if (n >= 2)
                        r->fog_color = c[1];
                    break;
                default:
                    break;
            }
            break;
        }
        case 2: {
            const int blk = (h >> 16) & 0x1fff;

            if ((blk == 1) && (n >= 2)) {
                for (int i = 2; i < n; i++) {
                    const uint32_t idx = c[1] + i - 2;

                    if (idx < 256)
                        r->pal[idx] = c[i] & 0xffff;
                }
            }
            break;
        }
        default:
            break;
    }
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
        case 0:
            /* 3D triangles: bits 15:0 the vertex DWords that follow the
               count DWord (gfxdd32.dll: triangles x 24 for its 8-DWord
               vertices); 0 is a no-op. */
            return h ? ((h & 0xffff) + 2) : 1;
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


/* Batch buffers (8002xxxxh: xxxx + 1 QWords of instructions at a system or
   local address, nested) run from a stack, so the parser can stop in one --
   at 80080000h while a flip is queued -- and go on from there at VSYNC. */
static void
i740_batch_push(i740_t *dev, uint32_t addr, uint32_t qwords)
{
    if (i740_trace)
        pclog("i740: batch %08X, %u QWords\n", addr, qwords);
    if (dev->bst_n >= 6) {
        pclog("i740: batch %08X dropped: batch buffers nested six deep\n", addr);
        return;
    }
    dev->bst_addr[dev->bst_n] = addr;
    dev->bst_end[dev->bst_n]  = addr + (qwords << 3);
    dev->bst_n++;
}

static void
i740_run(i740_t *dev)
{
    while (dev->bst_n && !i740_stalled(dev)) {
        const int top  = dev->bst_n - 1;
        uint32_t  addr = dev->bst_addr[top];
        uint32_t  h;
        uint32_t *c;
        int       len;

        if (addr >= dev->bst_end[top]) {
            dev->bst_n--;
            continue;
        }
        h   = i740_dma_readl(dev, addr);
        len = i740_cmd_len(h);
        dev->bst_addr[top] = addr + (len << 2);
        if (((h >> 29) == 3) && (((h >> 16) & 0xff) == 0x05)) {
            /* Host data for the BLT waiting for it, streamed. */
            for (int i = 1; i < len; i++)
                i740_blt_host_write(dev, i740_dma_readl(dev, addr + (i << 2)), 4);
            continue;
        }
        if ((uint32_t) len > dev->bcap[top]) {
            dev->bcap[top] = len + 256;
            dev->bbuf[top] = (uint32_t *) realloc(dev->bbuf[top], dev->bcap[top] * sizeof(uint32_t));
        }
        c    = dev->bbuf[top];
        c[0] = h;
        for (int i = 1; i < len; i++)
            c[i] = i740_dma_readl(dev, addr + (i << 2));
        i740_cmd_exec(dev, c, len, top + 1);
    }
}

static void
i740_cmd_exec(i740_t *dev, const uint32_t *c, int n, int depth)
{
    const uint32_t h = c[0];

    if ((h >> 29) != 5) {
        uint32_t *e = i740_hist[i740_hist_pos++ & (I740_HIST - 1)];

        e[0] = h;
        e[1] = (n > 1) ? c[1] : 0;
        e[2] = (n > 2) ? c[2] : 0;
        e[3] = (n > 3) ? c[3] : 0;
        e[4] = ((uint32_t) depth << 16) | (n & 0xffff);
        if (i740_post_n > 0) {
            i740_post_n--;
            pclog("i740:   after: %08X n%d depth %d %08X %08X %08X\n", h, n, depth, e[1], e[2], e[3]);
        }
    }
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
                    /* A batch buffer that ends with a batch start goes on
                       into the next one rather than returning to it:
                       gfxdd32 links a submission's 128 KB command buffers
                       that way (08d0: an 8002xxxxh at the end of each), and
                       with eight or more of them chained the old nesting
                       stack (six deep) dropped the rest -- their head store
                       DWords never ran, the buffers were never freed, and
                       the driver spun at b00d0baf once all 32 were taken
                       (3DMark 99's Game 2 with the 3D timing on). */
                    if ((depth > 0) && (dev->bst_n == depth) && ((dev->bst_addr[depth - 1] + 4) >= dev->bst_end[depth - 1]))
                        dev->bst_n--; /* at most an A0000000h pad left */
                    if (n >= 2)
                        i740_batch_push(dev, c[1], (h & 0xffff) + 1);
                    return;
                case 0x0009:
                    /* 80090000h: wait for the queued flip -- DirectDraw puts
                       it before clearing or drawing into the buffer last
                       shown (a flip batch is: 80080000h, 20820000h flip, the
                       flip counter; the next clear: 80090000h, the BLT). */
                    if (dev->flip_pending) {
                        dev->stall = 1;
                        dev->stalls++;
                    }
                    return;
                case 0x0007:
                case 0x0008:
                    /* 80070000h/80080000h: flush markers (the 2D driver's,
                       and before a flip or 3D state). With the 3D engine
                       idle the flush is done at once (3D pipe flushed: the
                       event's name, inferred); while it is busy the
                       parser is already stopped behind its work and the
                       busy timer signals it. */
                    if (!dev->busy3d)
                        i740_irq_pulse(dev, I740_INT_3D_FLUSH);
                    return;
                default:
                    if (i740_trace || (i740_unkp_n < 64)) {
                        i740_unkp_n++;
                        pclog("i740: parser instruction %08X (n%d, depth %d, next at %08X), after:\n", h, n, depth,
                              depth ? dev->bst_addr[depth - 1] : 0);
                        for (int i = I740_HIST - 1; i >= 1; i--) {
                            const uint32_t *e = i740_hist[(i740_hist_pos - 1 - i) & (I740_HIST - 1)];
                            if (e[0])
                                pclog("i740:   before -%d: %08X n%d depth %d %08X %08X %08X\n", i, e[0], e[4] & 0xffff, e[4] >> 16,
                                      e[1], e[2], e[3]);
                        }
                        i740_post_n = 8;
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
        case 0:
            if (!h)
                return;
            /* fall through */
        case 1:
        case 2:
            dev->cmd3d_count++;
            i740_3d_cmd(dev, c, n);
            return;
        default:
            I740_LOG_UNK("i740: instruction %08X (%d DWords) not handled\n", h, n);
            return;
    }
}

/* The instruction FIFOs and batch buffers have run dry: FIFO empty / DMA
   done (the event's name; when exactly the chip raises it is inferred). */
static void
i740_check_empty(i740_t *dev)
{
    if (!i740_stalled(dev) && !dev->bst_n && (dev->q_head == dev->q_tail) && !dev->fifo_n[0] && !dev->fifo_n[1])
        i740_irq_pulse(dev, I740_INT_FIFO_EMPTY);
}

static void
i740_fifo_process(i740_t *dev, int f, uint32_t val)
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
    if ((uint32_t) dev->fifo_len[f] > dev->fifo_cap[f]) {
        dev->fifo_cap[f] = dev->fifo_len[f] + 256;
        dev->fifo[f]     = (uint32_t *) realloc(dev->fifo[f], dev->fifo_cap[f] * sizeof(uint32_t));
    }
    dev->fifo[f][dev->fifo_n[f]++] = val;
    if (dev->fifo_n[f] >= dev->fifo_len[f]) {
        const int n = dev->fifo_n[f];

        dev->fifo_n[f] = 0;
        i740_cmd_exec(dev, dev->fifo[f], n, 0);
        i740_run(dev);
        i740_check_empty(dev);
    }
}

/* A DWord written to a FIFO: run at once, or queued behind a stalled parser
   (the driver sees the FIFOs drained either way). */
static void
i740_fifo_write(i740_t *dev, int f, uint32_t val)
{
    if (i740_stalled(dev) || dev->bst_n || (dev->q_head != dev->q_tail)) {
        if (((dev->q_tail + 1) & (dev->q_size - 1)) == dev->q_head) {
            /* Full: grow the ring. */
            const uint32_t n = dev->q_size << 1;
            uint64_t      *q = (uint64_t *) malloc(n * sizeof(uint64_t));
            uint32_t       k = 0;

            for (uint32_t i = dev->q_head; i != dev->q_tail; i = (i + 1) & (dev->q_size - 1))
                q[k++] = dev->q[i];
            free(dev->q);
            dev->q      = q;
            dev->q_size = n;
            dev->q_head = 0;
            dev->q_tail = k;
        }
        dev->q[dev->q_tail] = ((uint64_t) f << 32) | val;
        dev->q_tail         = (dev->q_tail + 1) & (dev->q_size - 1);
        return;
    }
    i740_fifo_process(dev, f, val);
}

/* The parser going on after a stall: the batch buffer it was in, then the
   FIFO DWords queued meanwhile. */
static void
i740_fifo_resume(i740_t *dev)
{
    dev->stall = 0;
    i740_run(dev);
    while (!i740_stalled(dev) && !dev->bst_n && (dev->q_head != dev->q_tail)) {
        const uint64_t e = dev->q[dev->q_head];

        dev->q_head = (dev->q_head + 1) & (dev->q_size - 1);
        i740_fifo_process(dev, (int) (e >> 32), (uint32_t) e);
    }
    i740_check_empty(dev);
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

/* The A0000h register window (XR0A bit 3). */
static inline uint32_t
i740_win_addr(const i740_t *dev, uint32_t addr)
{
    return ((addr - 0xa0000) & 0xffff) | ((dev->xr[XR_PAGE] & 0x07) << 16);
}

static uint8_t
i740_win_readb(uint32_t addr, void *priv)
{
    return i740_mmio_readb(i740_win_addr((i740_t *) priv, addr), priv);
}

static uint16_t
i740_win_readw(uint32_t addr, void *priv)
{
    return i740_mmio_readw(i740_win_addr((i740_t *) priv, addr), priv);
}

static uint32_t
i740_win_readl(uint32_t addr, void *priv)
{
    return i740_mmio_readl(i740_win_addr((i740_t *) priv, addr), priv);
}

static void
i740_win_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i740_mmio_writeb(i740_win_addr((i740_t *) priv, addr), val, priv);
}

static void
i740_win_writew(uint32_t addr, uint16_t val, void *priv)
{
    i740_mmio_writew(i740_win_addr((i740_t *) priv, addr), val, priv);
}

static void
i740_win_writel(uint32_t addr, uint32_t val, void *priv)
{
    i740_mmio_writel(i740_win_addr((i740_t *) priv, addr), val, priv);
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
    memset(&dev->r3d, 0, sizeof(dev->r3d));
    dev->r3d.state[0x13] = 0xfff0; /* LOD bias 0 until the driver sets one */
    memset(&dev->ovl, 0, sizeof(dev->ovl));
    dev->svga.overlay.ena = 0;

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
    dev->cr_start  = 0;
    dev->flip_pending = 0;
    dev->stall        = 0;
    dev->busy3d       = 0;
    dev->busy_ns      = 0.0;
    timer_disable(&dev->busy_timer);
    dev->bst_n        = 0;
    dev->q_head = dev->q_tail = 0;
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
    if (!strncmp(arg, "3dlog", 5)) {
        i740_3dlog = atoi(arg + 5);
        pclog("i740: logging the next %d 3D instructions\n", i740_3dlog);
        return;
    }
    if (!strncmp(arg, "texdump", 7)) {
        /* "texdump <n> <prefix>": the next n textures bound, level 0 as
           the 3D engine reads it, written as <prefix>_NNN_WxH_FFFFFFFF.ppm. */
        char p[256] = "";

        i740_texdump_n   = 0;
        i740_texdump_tex = 0;
        if ((sscanf(arg + 7, "%d %255s %x", &i740_texdump_n, p, &i740_texdump_tex) >= 2) && p[0])
            snprintf(i740_texdump_prefix, sizeof(i740_texdump_prefix), "%s", p);
        else
            i740_texdump_n = 0;
        pclog("i740: dumping the next %d textures to %s\n", i740_texdump_n, i740_texdump_prefix);
        return;
    }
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
    pclog("i740: BR00-0A %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X busy %d host %u/%u BLTs %u 3D %u tris %u\n",
          dev->br[0], dev->br[1], dev->br[2], dev->br[3], dev->br[4], dev->br[5], dev->br[6], dev->br[7], dev->br[8],
          dev->br[9], dev->br[10], dev->blt_busy, dev->host_n, dev->host_need, dev->blt_count, dev->cmd3d_count, dev->r3d.tris);
    pclog("i740: parser stall %d busy3d %d (%.0f ns pending, %llu ms of 3D work, flip waits %u) batches %d queued %u flip %d to %06X shown %06X stalls %u flips %u\n",
          dev->stall, dev->busy3d, dev->busy_ns, (unsigned long long) (dev->busy_total / 1000000), dev->flip_waits, dev->bst_n,
          (dev->q_tail - dev->q_head) & (dev->q_size - 1), dev->flip_pending, dev->flip_addr, dev->start_act, dev->stalls,
          dev->flips);
    pclog("i740: 3D dst %06X %08X z %06X %03X tex %08X %08X %08X %08X fog %08X tris %u\n", dev->r3d.dst_addr,
          dev->r3d.dst_desc, dev->r3d.z_addr, dev->r3d.z_pitch, dev->r3d.tex[0], dev->r3d.tex[1], dev->r3d.tex[2],
          dev->r3d.tex[3], dev->r3d.fog_color, dev->r3d.tris);
    for (int i = 0; i < 0x28; i += 8)
        pclog("i740: 3D state %02X: %04X %04X %04X %04X %04X %04X %04X %04X\n", i, dev->r3d.state[i], dev->r3d.state[i + 1],
              dev->r3d.state[i + 2], dev->r3d.state[i + 3], dev->r3d.state[i + 4], dev->r3d.state[i + 5], dev->r3d.state[i + 6],
              dev->r3d.state[i + 7]);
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
    /* 32 KB (Intel's), 40 KB (Leadtek's) or 64 KB (ZIDA's) images. */
    dev->rom_size = 0x8000;
    while (dev->rom_size < device_get_bios_file_size(info, device_get_config_bios("bios")))
        dev->rom_size <<= 1;
    rom_init(&dev->bios_rom, bios, 0xc0000, dev->rom_size, dev->rom_size - 1, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);

    video_inform_monitor(VIDEO_FLAG_TYPE_SPECIAL, &timing_i740_agp, video_monitor_pending);

    svga_init(info, &dev->svga, dev, dev->vram_size, i740_recalctimings, i740_in, i740_out, i740_hwcursor_draw, i740_ovl_draw);
    dev->svga.bpp            = 8;
    dev->svga.miscout        = 1;
    dev->svga.getclock       = i740_getclock;
    dev->svga.vsync_callback = i740_vsync;
    dev->svga.packed_chain4  = 1;
    dev->vram_base           = dev->svga.vram;
    dev->svga.decode_mask    = dev->vram_size - 1;

    i740_trace = getenv("I740_TRACE") ? atoi(getenv("I740_TRACE")) : 0;
    i740_3d_timing = getenv("I740_3D_TIMING") ? atoi(getenv("I740_3D_TIMING")) : 1;
    i740_tile_col  = (getenv("I740_TILE_COL") && (atoi(getenv("I740_TILE_COL")) == 16)) ? 16 : 8;

    dev->q_size = 4096;
    dev->q      = (uint64_t *) malloc(dev->q_size * sizeof(uint64_t));
    timer_add(&dev->busy_timer, i740_busy_timer, dev, 0);

    mem_mapping_add(&dev->lfb_mapping, 0, 0, i740_lfb_readb, i740_lfb_readw, i740_lfb_readl, i740_lfb_writeb,
                    i740_lfb_writew, i740_lfb_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio_mapping, 0, 0, i740_mmio_readb, i740_mmio_readw, i740_mmio_readl, i740_mmio_writeb,
                    i740_mmio_writew, i740_mmio_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->lfb_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_add(&dev->mmio_win_mapping, 0xa0000, 0x10000, i740_win_readb, i740_win_readw, i740_win_readl,
                    i740_win_writeb, i740_win_writew, i740_win_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->mmio_win_mapping);
    mem_mapping_disable(&dev->svga.mapping);

    dev->i2c = i2c_gpio_init("ddc_i740");
    dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));

    /* The Intel reference board's subsystem IDs (Intel's INF: SUBSYS_01008086). */
    dev->subsys_vendor = 0x8086;
    dev->subsys_id     = 0x0100;
    /* Leadtek's BIOS runs only on its own boards: its init (offset 7EB6h)
       reads the subsystem vendor (PCI BIOS B109h, register 2Ch) and, unless
       it is Leadtek's 107Dh, returns to a garbage address (it went on into
       its own strings, faulting in the system BIOS). The subsystem ID is
       not checked; 2900h, the model in its sign-on, is an inference. */
    if (!strcmp(device_get_config_bios("bios"), "leadtek_s900")) {
        dev->subsys_vendor = 0x107d;
        dev->subsys_id     = 0x2900;
    }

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
    timer_disable(&dev->busy_timer);
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    dev->svga.vram = dev->vram_base;
    svga_close(&dev->svga);
    free(dev->host);
    for (int i = 0; i < 2; i++)
        free(dev->fifo[i]);
    for (int i = 0; i < 6; i++)
        free(dev->bbuf[i]);
    free(dev->q);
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
