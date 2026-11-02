/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          3dfx Voodoo Rush (SST-96) 3D core.
 *
 *          The SST-96 is an SST-1 (FBIjr and one TREX) without a PCI
 *          interface or display of its own: it sits on the 2D chip's frame
 *          buffer pins (PUMA), renders into the 2D chip's memory, and the
 *          2D chip shows its buffers through video tiles that step on the
 *          3D chip's SWAP signal at vertical sync. The 2D chip passes its
 *          aperture's 4-8 MB on to it: the 3D registers (writes decode the
 *          register in address bits 9:2, reads in bits 19:12) and texture
 *          memory (write only). Commands also come through a CMDFIFO in
 *          frame buffer memory: host writes into its pages count quadwords,
 *          the 3D chip reads them back as packets (one register, or a base,
 *          a mask and up to 32 registers).
 *
 *          From 3dfx's open Glide 2 source
 *          (sst1/init/init96: init96.c, initat3d.c). The renderer is the
 *          Voodoo Graphics one (vid_voodoo*.c) with voodoo->rush set: the
 *          register numbers are mapped onto the SST-1's (the triangle
 *          parameters are its alternate map), the buffers come from
 *          colBufferSetup/auxBufferSetup.
 *
 *          Not emulated: the 8-bit colour buffer mode (colBufferSetup bit
 *          31; Glide never sets it), exclusive clip rectangles, the chroma
 *          range test, stereo swapping (fbijrInit0 bit 4) and the 4 MB PUMA
 *          map (a hardware strap; Glide only knows the 8 MB one).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/plat.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_voodoo_common.h>
#include <beige/vid_voodoo_fifo.h>
#include <beige/vid_voodoo_regs.h>
#include <beige/vid_voodoo_rush.h>

/* SST-96 register numbers. */
#define R_STATUS         0x00
#define R_TRIANGLECMD    0x20
#define R_FTRIANGLECMD   0x40
#define R_NOPCMD         0x42
#define R_FASTFILLCMD    0x44
#define R_SWAPBUFFERCMD  0x46
#define R_SWAPPENDCMD    0x48
#define R_FBZCOLORPATH   0x50
#define R_FOGMODE        0x51
#define R_ALPHAMODE      0x52
#define R_FBZMODE        0x54
#define R_STIPPLE        0x55
#define R_COLOR0         0x56
#define R_COLOR1         0x57
#define R_FOGCOLOR       0x58
#define R_ZACOLOR        0x59
#define R_CHROMAKEY      0x5a
#define R_CHROMARANGE    0x5b
#define R_COLBUFFERSETUP 0x60
#define R_AUXBUFFERSETUP 0x61
#define R_CLIPLR0        0x62
#define R_CLIPTB0        0x63
#define R_CLIPLR1        0x64
#define R_CLIPTB1        0x65
#define R_FOGTABLE       0x70
#define R_FBIJRINIT0     0x90
#define R_FBIJRINIT5     0x95
#define R_FBIJRVERSION   0xa0
#define R_FBIPIXELSIN    0xa1
#define R_FBIPIXELSOUT   0xa5
#define R_TEXCHIPSEL     0xbf
#define R_TEXTUREMODE    0xc0
#define R_NCCTABLE1_LAST 0xe0

/* The pseudo registers queued for the FIFO thread (VOODOO_RUSH_REG). */
#define Q_COLBUFFERSETUP 0x3f0
#define Q_AUXBUFFERSETUP 0x3f4

/* fbijrInit0 */
#define INIT0_RESET  (1 << 0)
#define INIT0_TRIPLE (1 << 2)
/* fbijrInit1 */
#define INIT1_TEX_6MB (1 << 23)
#define INIT1_TEX_2MB (1 << 24)
/* fbijrInit3 */
#define INIT3_CMDFIFO_ENABLE (1 << 0)

/* FBIjr version 1, device 2, 3dfx's vendor ID; board version 0. */
#define FBIJR_VERSION 0x121a0210

enum {
    PK_HEADER = 0, /* the low dword of a packet: an address */
    PK_DATA,       /* a non-grouped write's data */
    PK_MASK,       /* a grouped write's mask */
    PK_GROUP,      /* a grouped write's data */
    PK_PAD         /* the filler dword that evens out a grouped write */
};

struct voodoo_rush_t {
    voodoo_t *voodoo;
    uint8_t  *vram;
    uint8_t  *changedvram;
    uint32_t  vram_mask;

    uint32_t regs[0x100]; /* the last values written, for the readable ones */
    uint32_t init[6];     /* fbijrInit0-5 */
    uint32_t errors;      /* the status register's sticky overflow bits */

    /* The CMDFIFO packet being read. */
    int      pk_state;
    int      pk_phase; /* dwords read since the packet began, mod 2 */
    uint32_t pk_addr;
    uint32_t pk_mask;

    int warned;
};

static int voodoo_rush_do_log = 0;

static void
voodoo_rush_log(const char *fmt, ...)
{
    va_list ap;

    if (voodoo_rush_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static void
rush_warn(voodoo_rush_t *rush, int bit, const char *what)
{
    if (!(rush->warned & bit)) {
        rush->warned |= bit;
        pclog("Voodoo Rush: %s is not emulated\n", what);
    }
}

/* ------------------------------------------------------------------------- */
/* Queued register writes                                                    */
/* ------------------------------------------------------------------------- */

static void
rush_queue(voodoo_rush_t *rush, uint32_t addr, uint32_t val)
{
    voodoo_queue_command(rush->voodoo, addr | FIFO_WRITEL_REG, val);
}

/* A command: counted as written (the status register's busy bits wait for
   it), and the FIFO thread woken as for a Voodoo Graphics. */
static void
rush_queue_cmd(voodoo_rush_t *rush, uint32_t addr, uint32_t val)
{
    voodoo_t *voodoo = rush->voodoo;

    voodoo->cmd_written++;
    rush_queue(rush, addr, val);
    if (!voodoo->voodoo_busy)
        voodoo_wake_fifo_thread(voodoo);
}

/* The renderer has one clip rectangle and fbzMode bit 0: give it the
   intersection of the enabled inclusive SST-96 rectangles. */
static void
rush_queue_clip(voodoo_rush_t *rush)
{
    int left  = 0;
    int right = 0xfff;
    int low   = 0;
    int high  = 0xfff;

    for (int i = 0; i < 2; i++) {
        const uint32_t lr = rush->regs[R_CLIPLR0 + i * 2];
        const uint32_t tb = rush->regs[R_CLIPTB0 + i * 2];

        if (!(lr & 0x80000000))
            continue;
        if (tb & 0x80000000) {
            rush_warn(rush, 1, "an exclusive clip rectangle");
            continue;
        }
        left  = MAX(left, (int) ((lr >> 16) & 0x7ff));
        right = MIN(right, (int) (lr & 0x7ff));
        low   = MAX(low, (int) ((tb >> 16) & 0x7ff));
        high  = MIN(high, (int) (tb & 0x7ff));
    }
    if (right < left)
        right = left;
    if (high < low)
        high = low;
    rush_queue(rush, SST_clipLeftRight, (left << 16) | right);
    rush_queue(rush, SST_clipLowYHighY, (low << 16) | high);
}

/* The SST-96 registers below 40h are the SST-1's alternate map; the rest
   move. Returns the SST-1 offset, 0 for none. */
static uint32_t
rush_sst1_reg(int reg)
{
    if (reg < 0x40)
        return (1 << 21) | (reg << 2);
    if ((reg >= R_FOGTABLE) && (reg < R_FOGTABLE + 0x20))
        return SST_fogTable00 + ((reg - R_FOGTABLE) << 2);
    if ((reg >= R_TEXTUREMODE) && (reg <= R_NCCTABLE1_LAST))
        return SST_textureMode + ((reg - R_TEXTUREMODE) << 2);
    switch (reg) {
        case R_FTRIANGLECMD:
            return SST_ftriangleCMD;
        case R_NOPCMD:
            return SST_nopCMD;
        case R_FBZCOLORPATH:
            return SST_fbzColorPath;
        case R_FOGMODE:
            return SST_fogMode;
        case R_ALPHAMODE:
            return SST_alphaMode;
        case R_FBZMODE:
            return SST_fbzMode;
        case R_STIPPLE:
            return SST_stipple;
        case R_COLOR0:
            return SST_color0;
        case R_COLOR1:
            return SST_color1;
        case R_FOGCOLOR:
            return SST_fogColor;
        case R_ZACOLOR:
            return SST_zaColor;
        case R_CHROMAKEY:
            return SST_chromaKey;
        default:
            return 0;
    }
}

static void rush_soft_reset(voodoo_rush_t *rush);
static void rush_cmdfifo_run(voodoo_rush_t *rush);

/* A register write, direct or from the CMDFIFO (which cannot reach the
   fbijrInit and swappendCMD registers). chip: address bits 19:16, the
   chips written (0 = all). */
static void
rush_reg_write(voodoo_rush_t *rush, int reg, int chip, uint32_t val, int fifo)
{
    voodoo_t      *voodoo = rush->voodoo;
    const uint32_t chips  = chip << 10;
    uint32_t       sst;

    voodoo_rush_log("Voodoo Rush: %s %02X = %08X (chip %X)\n", fifo ? "FIFO" : "W", reg, val, chip);

    switch (reg) {
        case R_STATUS:
        case 0x01:
        case 0x21:
            /* Read only or reserved (the CMDFIFO's padding writes 0 here). */
            return;

        case R_TRIANGLECMD:
        case R_FTRIANGLECMD:
        case R_NOPCMD:
            rush_queue_cmd(rush, chips | rush_sst1_reg(reg), val);
            return;

        case R_FASTFILLCMD:
            /* The fill rectangle is clip 0, enabled and inclusive whatever
               its bits say. */
            rush_queue(rush, SST_clipLeftRight, rush->regs[R_CLIPLR0] & 0x07ff07ff);
            rush_queue(rush, SST_clipLowYHighY, rush->regs[R_CLIPTB0] & 0x07ff07ff);
            rush_queue_cmd(rush, SST_fastfillCMD, val);
            rush_queue_clip(rush);
            return;

        case R_SWAPBUFFERCMD:
            /* Always at vertical sync (bit 0 is reserved). */
            rush_queue_cmd(rush, SST_swapbufferCMD, val | 1);
            return;

        case R_SWAPPENDCMD:
            if (!fifo) {
                thread_wait_mutex(voodoo->swap_mutex);
                if (voodoo->swap_count < 7)
                    voodoo->swap_count++;
                thread_release_mutex(voodoo->swap_mutex);
            }
            return;

        case R_FBZMODE:
            /* Bits 15:14 chose the SST-1's draw buffer; reserved here. */
            rush->regs[reg] = val;
            rush_queue(rush, chips | SST_fbzMode, val & ~0xc000);
            return;

        case R_CHROMARANGE:
            rush->regs[reg] = val;
            if (val & 0x10000000)
                rush_warn(rush, 2, "the chroma range test");
            return;

        case R_COLBUFFERSETUP:
            rush->regs[reg] = val;
            rush_queue(rush, VOODOO_RUSH_REG | Q_COLBUFFERSETUP, val);
            return;
        case R_AUXBUFFERSETUP:
            rush->regs[reg] = val;
            rush_queue(rush, VOODOO_RUSH_REG | Q_AUXBUFFERSETUP, val);
            return;

        case R_CLIPLR0:
        case R_CLIPTB0:
        case R_CLIPLR1:
        case R_CLIPTB1:
            rush->regs[reg] = val;
            rush_queue_clip(rush);
            return;

        case R_FBIJRINIT0 ... R_FBIJRINIT5:
            if (fifo)
                return;
            rush->init[reg - R_FBIJRINIT0] = val;
            switch (reg) {
                case R_FBIJRINIT0:
                    if (val & INIT0_RESET)
                        rush_soft_reset(rush);
                    /* The FIFO thread's swap logic reads triple buffering
                       from fbiInit2 bit 4. */
                    voodoo->fbiInit2 = (voodoo->fbiInit2 & ~0x10) | ((val & INIT0_TRIPLE) ? 0x10 : 0);
                    if (val & 0x10)
                        rush_warn(rush, 4, "stereo swapping");
                    break;
                case R_FBIJRINIT0 + 4:
                    rush->init[4] &= 0x7ffff;
                    break;
                case R_FBIJRINIT5:
                    rush->init[5] &= 0x7ffff;
                    rush->pk_state = PK_HEADER;
                    rush->pk_phase = 0;
                    break;
                default:
                    break;
            }
            rush_cmdfifo_run(rush);
            return;

        case R_TEXCHIPSEL:
            /* One TREX: texture writes always reach it. */
            rush->regs[reg] = val;
            return;

        default:
            sst = rush_sst1_reg(reg);
            if (reg < 0x80)
                rush->regs[reg] = val;
            if (sst)
                rush_queue(rush, chips | sst, val);
            else
                voodoo_rush_log("Voodoo Rush: write to unknown register %02X = %08X\n", reg, val);
            return;
    }
}

/* The FIFO thread's half of colBufferSetup/auxBufferSetup: base address
   21:0, stride 30:22 in quad pixels (section 8.31). */
void
voodoo_rush_fifo_reg_writel(voodoo_t *voodoo, uint32_t reg, uint32_t val)
{
    const int stride = ((val >> 22) & 0x1ff) * 4;

    switch (reg) {
        case Q_COLBUFFERSETUP:
            voodoo->params.draw_offset = val & 0x3ffffe;
            voodoo->fb_write_offset    = voodoo->params.draw_offset;
            voodoo->col_tiled          = 0;
            voodoo->params.col_tiled   = 0;
            /* Bit 31, 8-bit colour index buffers, is not emulated: the
               renderer writes 16-bit pixels. */
            voodoo->row_width        = stride * ((val & 0x80000000) ? 1 : 2);
            voodoo->params.row_width = voodoo->row_width;
            break;
        case Q_AUXBUFFERSETUP:
            voodoo->params.aux_offset    = val & 0x3ffffe;
            voodoo->aux_tiled            = 0;
            voodoo->params.aux_tiled     = 0;
            voodoo->aux_row_width        = stride * 2;
            voodoo->params.aux_row_width = voodoo->aux_row_width;
            break;
        default:
            break;
    }
}

/* fbijrInit0 bit 0: everything but the PUMA paths, the serial status and
   the init registers. */
static void
rush_soft_reset(voodoo_rush_t *rush)
{
    voodoo_t *voodoo = rush->voodoo;

    rush->pk_state = PK_HEADER;
    rush->pk_phase = 0;
    rush->errors   = 0;

    thread_wait_mutex(voodoo->swap_mutex);
    voodoo->swap_count = 0;
    if (voodoo->swap_pending) {
        voodoo->swap_pending = 0;
        voodoo->rush_swaps++;
    }
    thread_release_mutex(voodoo->swap_mutex);
}

/* ------------------------------------------------------------------------- */
/* PUMA address space                                                        */
/* ------------------------------------------------------------------------- */

static void
rush_puma_write(voodoo_rush_t *rush, uint32_t addr, uint32_t val, int fifo)
{
    voodoo_t      *voodoo   = rush->voodoo;
    const uint32_t tex_base = (rush->init[1] & INIT1_TEX_6MB) ? 0x600000 : 0x200000;
    const uint32_t tex_size = (rush->init[1] & INIT1_TEX_2MB) ? 0x200000 : 0x100000;

    addr &= (VOODOO_RUSH_PUMA_SIZE - 1) & ~3;
    if ((addr >= tex_base) && (addr < tex_base + tex_size)) {
        /* LOD 20:17, T 16:9, S 8:2 (section 5), as an SST-1's TREX 0 takes
           them; the 1 MB space has no LOD bit 3. */
        voodoo->tex_count++;
        voodoo_queue_command(voodoo, ((addr - tex_base) & (tex_size - 1)) | FIFO_WRITEL_TEX, val);
        return;
    }
    if (addr >= VOODOO_RUSH_REGS_BASE) {
        if (addr < 0x600000)
            rush_reg_write(rush, (addr >> 2) & 0xff, (addr >> 16) & 0xf, val, fifo);
        return;
    }
    /* The frame buffer (a CMDFIFO packet can write it too). */
    if (addr <= rush->vram_mask) {
        *(uint32_t *) &rush->vram[addr] = val;
        rush->changedvram[addr >> 12]   = 1;
    }
}

uint32_t
voodoo_rush_readl(voodoo_rush_t *rush, uint32_t addr, int vsync)
{
    voodoo_t *voodoo = rush->voodoo;
    int       reg;
    uint32_t  ret;

    addr &= VOODOO_RUSH_PUMA_SIZE - 1;
    if (addr >= 0x600000)
        return 0xffffffff; /* texture memory: write only */

    /* Reads spread the registers over pages: the register is in 19:12. */
    reg = (addr >> 12) & 0xff;
    if (!voodoo->voodoo_busy && !FIFO_EMPTY)
        voodoo_wake_fifo_thread(voodoo);
    switch (reg) {
        case R_STATUS:
            ret = voodoo_rush_status(rush, vsync);
            break;
        case R_FBIJRINIT0 ... R_FBIJRINIT5:
            ret = rush->init[reg - R_FBIJRINIT0];
            break;
        case R_FBIJRVERSION:
            ret = FBIJR_VERSION;
            break;
        case R_FBIPIXELSIN:
            ret = voodoo->fbiPixelsIn & 0xffffff;
            break;
        case R_FBIPIXELSIN + 1:
            ret = voodoo->fbiChromaFail & 0xffffff;
            break;
        case R_FBIPIXELSIN + 2:
            ret = voodoo->fbiZFuncFail & 0xffffff;
            break;
        case R_FBIPIXELSIN + 3:
            ret = voodoo->fbiAFuncFail & 0xffffff;
            break;
        case R_FBIPIXELSOUT:
            ret = voodoo->fbiPixelsOut & 0xffffff;
            break;
        default:
            ret = rush->regs[reg];
            break;
    }
    voodoo_rush_log("Voodoo Rush: R %02X = %08X\n", reg, ret);
    return ret;
}

void
voodoo_rush_writel(voodoo_rush_t *rush, uint32_t addr, uint32_t val)
{
    rush_puma_write(rush, addr, val, 0);
}

/* ------------------------------------------------------------------------- */
/* CMDFIFO                                                                   */
/* ------------------------------------------------------------------------- */

static int
rush_cmdfifo_bottom(voodoo_rush_t *rush)
{
    return (rush->init[3] >> 1) & 0x3ff;
}

static int
rush_cmdfifo_top(voodoo_rush_t *rush)
{
    return (rush->init[3] >> 11) & 0x3ff;
}

static void
rush_cmdfifo_dword(voodoo_rush_t *rush, uint32_t val)
{
    rush->pk_phase ^= 1;
    switch (rush->pk_state) {
        case PK_HEADER:
            /* Address 20:0 is the PUMA address's bits 22:2; bit 31 says a
               grouped write. */
            rush->pk_addr  = (val & 0x1fffff) << 2;
            rush->pk_state = (val & 0x80000000) ? PK_MASK : PK_DATA;
            break;

        case PK_DATA:
            rush_puma_write(rush, rush->pk_addr, val, 1);
            rush->pk_state = PK_HEADER;
            break;

        case PK_MASK:
            rush->pk_mask  = val;
            rush->pk_state = val ? PK_GROUP : PK_HEADER;
            break;

        case PK_GROUP: {
            /* Mask bit N writes base + N, from bit 0 up. */
            int n = 0;

            while (!(rush->pk_mask & (1u << n)))
                n++;
            rush->pk_mask &= ~(1u << n);
            rush_puma_write(rush, rush->pk_addr + (n << 2), val, 1);
            if (!rush->pk_mask)
                rush->pk_state = rush->pk_phase ? PK_PAD : PK_HEADER;
            break;
        }

        case PK_PAD:
        default:
            rush->pk_state = PK_HEADER;
            break;
    }
}

/* The 3D chip reads whatever the entry count says is there, from the read
   pointer on, wrapping from the top page's end to the bottom page. Done at
   once, on the CPU's write: the queue behind it is the renderer's. */
static void
rush_cmdfifo_run(voodoo_rush_t *rush)
{
    while ((rush->init[3] & INIT3_CMDFIFO_ENABLE) && !(rush->init[0] & INIT0_RESET) && (rush->init[4] & 0x7ffff)) {
        const uint32_t addr = (rush->init[5] << 3) & rush->vram_mask;

        rush_cmdfifo_dword(rush, *(uint32_t *) &rush->vram[addr]);
        rush_cmdfifo_dword(rush, *(uint32_t *) &rush->vram[addr + 4]);

        rush->init[5] = (rush->init[5] + 1) & 0x7ffff;
        if ((int) (rush->init[5] >> 9) > rush_cmdfifo_top(rush))
            rush->init[5] = rush_cmdfifo_bottom(rush) << 9;
        rush->init[4]--;
    }
}

void
voodoo_rush_fb_written(voodoo_rush_t *rush, uint32_t addr, int len)
{
    uint32_t page;
    uint32_t space;

    if (!(rush->init[3] & INIT3_CMDFIFO_ENABLE))
        return;
    page = (addr >> 12) & 0x3ff;
    if ((page < (uint32_t) rush_cmdfifo_bottom(rush)) || (page > (uint32_t) rush_cmdfifo_top(rush)))
        return;
    /* A quadword counts once its last byte is written (software fills them
       with consecutive dwords). */
    if (((addr + len - 1) & 7) != 7)
        return;

    space = (rush_cmdfifo_top(rush) - rush_cmdfifo_bottom(rush) + 1) << 9;
    if ((rush->init[4] & 0x7ffff) >= space)
        rush->errors |= 0x4000; /* CMDFIFO overflow, sticky */
    else
        rush->init[4]++;
    rush_cmdfifo_run(rush);
}

/* ------------------------------------------------------------------------- */
/* Status and swaps                                                          */
/* ------------------------------------------------------------------------- */

int
voodoo_rush_busy(voodoo_rush_t *rush)
{
    voodoo_t *voodoo  = rush->voodoo;
    const int written = voodoo->cmd_written + voodoo->cmd_written_fifo + voodoo->cmd_written_fifo_2;

    /* Whoever polls the 3D chip, through PUMA or the 2D chip's status
       registers, keeps its FIFO thread going: queued writes need not end
       with a command, and the thread may have gone to sleep just as the
       last of them came in. */
    if (!voodoo->voodoo_busy && !FIFO_EMPTY)
        voodoo_wake_fifo_thread(voodoo);

    return (written - voodoo->cmd_read) || !FIFO_EMPTY || voodoo->voodoo_busy || RENDER_VOODOO_BUSY(voodoo, 0) ||
           ((voodoo->render_threads >= 2) && RENDER_VOODOO_BUSY(voodoo, 1)) ||
           ((voodoo->render_threads == 4) && (RENDER_VOODOO_BUSY(voodoo, 2) || RENDER_VOODOO_BUSY(voodoo, 3))) ||
           ((rush->init[3] & INIT3_CMDFIFO_ENABLE) && (rush->init[4] & 0x7ffff));
}

int
voodoo_rush_swap_pending(voodoo_rush_t *rush)
{
    return rush->voodoo->swap_pending;
}

/* Section 8.1. */
uint32_t
voodoo_rush_status(voodoo_rush_t *rush, int vsync)
{
    voodoo_t      *voodoo  = rush->voodoo;
    const uint32_t entries = FIFO_ENTRIES;
    uint32_t       ret     = rush->errors;
    int            swaps   = voodoo->swap_count;

    if (voodoo_rush_busy(rush))
        ret |= 0x03; /* FBIjr and TREX busy */
    if (voodoo->swap_pending)
        ret |= 0x04;
    if (vsync)
        ret |= 0x08;
    ret |= MIN(swaps, 7) << 4;
    if ((rush->init[3] & INIT3_CMDFIFO_ENABLE) &&
        ((rush->init[4] & 0x7ffff) >= (((rush->init[3] >> 21) & 0x3ff) << 9)) && (rush->init[4] & 0x7ffff))
        ret |= 0x80; /* CMDFIFO at its threshold */
    ret |= ((entries >= 0x3f) ? 0 : (0x3f - entries)) << 8; /* MEMFIFO free space */

    if (!voodoo->voodoo_busy)
        voodoo_wake_fifo_thread(voodoo);
    return ret;
}

/* As the Banshee's vsync callback: a pending swap past its interval is
   done. */
uint32_t
voodoo_rush_vsync(voodoo_rush_t *rush)
{
    voodoo_t *voodoo = rush->voodoo;
    uint32_t  swaps;

    voodoo->retrace_count++;
    thread_wait_mutex(voodoo->swap_mutex);
    if (voodoo->swap_pending && (voodoo->retrace_count > voodoo->swap_interval)) {
        if (voodoo->swap_count > 0)
            voodoo->swap_count--;
        voodoo->swap_pending = 0;
        voodoo->rush_swaps++;
        voodoo->retrace_count = 0;
        voodoo->frame_count++;
        thread_release_mutex(voodoo->swap_mutex);
        thread_set_event(voodoo->wake_fifo_thread);
    } else
        thread_release_mutex(voodoo->swap_mutex);

    thread_wait_mutex(voodoo->swap_mutex);
    swaps = voodoo->rush_swaps;
    thread_release_mutex(voodoo->swap_mutex);
    return swaps;
}

/* ------------------------------------------------------------------------- */
/* Device                                                                    */
/* ------------------------------------------------------------------------- */

void
voodoo_rush_reset(voodoo_rush_t *rush)
{
    memset(rush->regs, 0, sizeof(rush->regs));
    /* The InitState values of section 8.34; fbijrInit0 starts in reset. */
    rush->init[0] = 0x0000f201;
    rush->init[1] = 0x01800000;
    rush->init[2] = 0x00070d2d;
    rush->init[3] = 0x00180600;
    rush->init[4] = 0;
    rush->init[5] = 0x00180600 & 0x7ffff;
    rush_soft_reset(rush);
    rush->voodoo->fbiInit2 &= ~0x10;
}

voodoo_rush_t *
voodoo_rush_init(uint8_t *vram, uint32_t vram_mask, uint8_t *changedvram, int texture_mb)
{
    voodoo_rush_t *rush = calloc(1, sizeof(voodoo_rush_t));

    rush->vram              = vram;
    rush->vram_mask         = vram_mask;
    rush->changedvram       = changedvram;
    rush->voodoo            = voodoo_rush_core_init(vram, vram_mask, texture_mb);
    rush->voodoo->rush_priv = rush;
    voodoo_rush_reset(rush);

    return rush;
}

void
voodoo_rush_close(voodoo_rush_t *rush)
{
    voodoo_card_close(rush->voodoo);
    free(rush);
}

/* "dev pm rush" in the debug command file. */
void
voodoo_rush_debug(voodoo_rush_t *rush, const char *args)
{
    voodoo_t *voodoo = rush->voodoo;

    if (!strncmp(args, "log ", 4)) {
        voodoo_rush_do_log = atoi(args + 4);
        pclog("Voodoo Rush: log %i\n", voodoo_rush_do_log);
        return;
    }
    pclog("Voodoo Rush: status %08X init %08X %08X %08X %08X %08X %08X\n", voodoo_rush_status(rush, 0),
          rush->init[0], rush->init[1], rush->init[2], rush->init[3], rush->init[4], rush->init[5]);
    pclog("Voodoo Rush: colBuffer %08X auxBuffer %08X clip %08X %08X / %08X %08X fbzMode %08X\n",
          rush->regs[R_COLBUFFERSETUP], rush->regs[R_AUXBUFFERSETUP], rush->regs[R_CLIPLR0], rush->regs[R_CLIPTB0],
          rush->regs[R_CLIPLR1], rush->regs[R_CLIPTB1], rush->regs[R_FBZMODE]);
    pclog("Voodoo Rush: swaps %u pending %i count %i fifo %i packet %i pixels in %u out %u\n", voodoo->rush_swaps,
          voodoo->swap_pending, voodoo->swap_count, (int) FIFO_ENTRIES, rush->pk_state, voodoo->fbiPixelsIn,
          voodoo->fbiPixelsOut);
    pclog("Voodoo Rush: busy %i render %i %i written %i read %i, next entry %08X %08X\n", voodoo->voodoo_busy,
          RENDER_VOODOO_BUSY(voodoo, 0), (voodoo->render_threads >= 2) ? RENDER_VOODOO_BUSY(voodoo, 1) : 0,
          (int) (voodoo->cmd_written + voodoo->cmd_written_fifo + voodoo->cmd_written_fifo_2), (int) voodoo->cmd_read,
          voodoo->fifo[voodoo->fifo_read_idx & FIFO_MASK].addr_type, voodoo->fifo[voodoo->fifo_read_idx & FIFO_MASK].val);
}
