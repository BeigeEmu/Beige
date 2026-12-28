/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          C&T 69000 emulation.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2023-2024 Cacodemon345
 */
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <time.h>
#include <stdatomic.h>
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/device.h>
#include "cpu.h"
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/pci.h>
#include <beige/thread.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/plat_unused.h>
#include <beige/bswap.h>
#include <assert.h>
#include <beige/debug_cmd.h>
#include <beige/vid_vga_core.h>

#pragma pack(push, 1)
typedef struct chips_69000_bitblt_t
{
    /* BR00 - Source and Destination Span Register. */
    uint16_t source_span;
    uint16_t destination_span;

    /* BR01 - Pattern/Source Expansion Background Color & Transparency Key Register. */
    uint32_t pattern_source_key_bg;

    /* BR02 - Pattern/Source Expansion Foreground Color Register. */
    uint32_t pattern_source_key_fg;

    /* BR03 - Monochrome Source Control Register. */
    uint8_t monochrome_source_left_clip;
    uint8_t monochrome_source_right_clip;
    uint8_t monochrome_source_initial_discard;
    uint8_t monochrome_source_alignment : 3;
    uint8_t monochrome_source_expansion_color_reg_select : 1;
    uint8_t dummy_8 : 4;

    /* BR04 - BitBLT Control Register. */
    uint32_t bitblt_control;

    /* BR05 - Pattern Address Register. */
    uint32_t pat_addr;

    /* BR06 - Source Address Register. */
    uint32_t source_addr;

    /* BR07 - Destination Address Register. */
    uint32_t destination_addr;

    /* BR08 - Destination Width & Height Register. */
    uint16_t destination_width;
    uint16_t destination_height;

    /* BR09 - Source Expansion Background Color & Transparency Key Register. */
    uint32_t source_key_bg;

    /* BR0A - Source Expansion Foreground Color Register. */
    uint32_t source_key_fg;
} chips_69000_bitblt_t;
#pragma pack(pop)

typedef struct chips_69000_t {
    svga_t        svga; /* first: the linear handlers take this struct as an svga_t */
    struct chips_69000_t *reset_state;
    uint8_t       pci_conf_status;
    uint8_t       slot, irq_state;
    uint8_t       pci_line_interrupt;
    uint8_t       pci_rom_enable;
    uint8_t       read_write_bank;
    bool          engine_active;
    bool          quit;
    thread_t     *accel_thread;
    event_t      *fifo_event, *fifo_data_event;
    pc_timer_t    decrement_timer;
    uint16_t      rom_addr;
    mem_mapping_t linear_mapping;
    uint8_t       on_board;

    rgb_t cursor_palette[8];
    uint32_t cursor_pallook[8];

    uint8_t mm_regs[256], mm_index;
    uint8_t flat_panel_regs[256], flat_panel_index;
    uint8_t ext_regs[256], ext_index;
    uint8_t pci_regs[256];

    union {
        uint32_t mem_regs[4];
        uint16_t mem_regs_w[4 * 2];
        uint8_t mem_regs_b[4 * 4];
    };
    union {
        uint32_t bitblt_regs[11];
        uint16_t bitblt_regs_w[11 * 2];
        uint8_t bitblt_regs_b[11 * 4];
        struct chips_69000_bitblt_t bitblt;
    };

    struct
    {
        struct chips_69000_bitblt_t bitblt;

        uint32_t actual_source_height;
        uint32_t actual_destination_height;

        uint32_t actual_destination_width;

        uint32_t count_x, count_y;
        int x, y;
        int x_dir, y_dir;

        uint8_t bytes_per_pixel;

        /* Byte counter for BitBLT port writes. */
        uint8_t bytes_written;
        uint8_t bytes_skip;
        uint8_t mono_bits_skip_left;
        int mono_discard; /* the first line's initial discard */
        uint32_t bytes_counter;
        uint32_t bytes_in_line_written;
        uint8_t bytes_port[256];
    } bitblt_running;

    union {
        uint16_t subsys_vid;
        uint8_t subsys_vid_b[2];
    };

    union {
        uint16_t subsys_pid;
        uint8_t subsys_pid_b[2];
    };

    rom_t bios_rom;

    void *i2c, *ddc;

    uint8_t st01;

    uint8_t  chip;      /* CHIPS_69000, CHIPS_65554, CHIPS_69030 or CHIPS_65550 */
    uint16_t device_id; /* PCI device ID: 00C0h (69000), 00E4h (65554), 0C30h (69030), 00E0h (65550) */
    uint8_t  vlb;       /* 65550 on the VL-Bus: no PCI, linear space at XR06/XR05 */
    uint8_t  rev;       /* XR04 */
    /* 69030: I/O and memory space shadowing (3CDh, 3CBh) and pipeline B's
       FR, MR, XR, GR and SR indices. */
    uint8_t  ioss, mss;
    uint8_t  b_index[5];
    /* Video playback (overlay) engine state, derived from the multimedia registers. */
    struct {
        int      video;
        int      x_start, x_end;
        int      y_top, y_bottom;
        int      src_width;
        uint32_t h_step, v_step;
        uint8_t  cur_buffer;
    } overlay;

    /* The new VGA core (vid_vga_core.c). */
    int      core;
    int      blt_slow;    /* tests: no short cuts in the BitBLT engine */
    uint32_t start_held;  /* CR40 bit 7: the start address shown until it is set */
    uint8_t  cur[2][8];   /* XRA0-XRA7 and XRA8-XRAF as the display has them this frame */
    uint8_t  cur_pos[2];  /* how far the four position registers are written, in order */
    uint8_t  cur_new[2];  /* ... and all were: taken at the next vertical sync */
    int      ov_frame;    /* the frame the overlay's address is latched for */
    uint32_t ov_addr;
    uint32_t ov_pitch;
    const uint16_t *ov_idx; /* ... the line's DAC indexes, for the colour key of a VGA mode */
} chips_69000_t;

/* device_t local: bit 0 = on-board, bits 15-8 = the chip. */
enum {
    CHIPS_69000 = 0,
    CHIPS_65554 = 1, /* 6555x HiQV: the 69000's core with external DRAM (1-4 MB) */
    CHIPS_69030 = 2, /* dual-pipeline 69000 with 4 MB embedded; only pipeline A is emulated */
    CHIPS_65550 = 3  /* the first HiQV: 32-bit external DRAM (1-2 MB), PCI or VL-Bus */
};

/* device_t local bit 1: the 65550's VL-Bus card. */
#define CHIPS_LOCAL_VLB 0x02

#define ROM_CHIPS_69000         "roms/video/chips/69000.ROM"
#define ROM_STB_MONOCLE_65554   "roms/video/chips/stb_monocle_65554_110.bin"
/* CHIPS 65550 PCI & VL Accelerated VGA BIOS 2.5.5, from the NEC Versa 6200's system BIOS. */
#define ROM_CHIPS_65550         "roms/video/chips/ct65550_nec_versa6200_v2.5.5.bin"

/* TODO: Probe timings on real hardware. */
static video_timings_t timing_chips = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 10, .read_w = 10, .read_l = 10 };
static video_timings_t timing_chips_vlb = { .type = VIDEO_BUS, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 10, .read_w = 10, .read_l = 10 };

uint8_t chips_69000_readb_linear(uint32_t addr, void *priv);
uint16_t chips_69000_readw_linear(uint32_t addr, void *priv);
uint32_t chips_69000_readl_linear(uint32_t addr, void *priv);
void chips_69000_writeb_linear(uint32_t addr, uint8_t val, void *priv);
void chips_69000_writew_linear(uint32_t addr, uint16_t val, void *priv);
void chips_69000_writel_linear(uint32_t addr, uint32_t val, void *priv);
void chips_69000_out(uint16_t addr, uint8_t val, void *priv);
uint8_t chips_69000_in(uint16_t addr, void *priv);

static void    chips_core_out(chips_69000_t *chips, uint16_t addr, uint8_t val);
static void    chips_core_set_banks(chips_69000_t *chips);
static void    chips_core_start(chips_69000_t *chips);
static void    chips_core_cursor_write(chips_69000_t *chips, uint8_t index);
static void    chips_core_border(chips_69000_t *chips);
static uint32_t chips_core_cursor_rgb(const chips_69000_t *chips, int i);
static void    chips_core_vsync(chips_69000_t *chips);
static void    chips_core_init(chips_69000_t *chips);
static uint8_t chips_vga_port_in(chips_69000_t *chips, uint16_t addr);

/* Playback memory pointer currently selected by MR20. */
static uint32_t
chips_69000_overlay_ptr(chips_69000_t* chips)
{
    const uint8_t *mr = chips->mm_regs;

    if (chips->overlay.cur_buffer)
        return mr[0x25] | (mr[0x26] << 8) | ((mr[0x27] & 0x3f) << 16);

    return mr[0x22] | (mr[0x23] << 8) | ((mr[0x24] & 0x3f) << 16);
}

/* Recalculate the video playback window from the multimedia registers. */
static void
chips_69000_update_overlay(chips_69000_t* chips)
{
    svga_t        *svga = &chips->svga;
    const uint8_t *mr   = chips->mm_regs;
    int            x_left   = mr[0x2a] | ((mr[0x2b] & 7) << 8);
    int            x_right  = mr[0x2c] | ((mr[0x2d] & 7) << 8);
    int            y_top    = mr[0x2e] | ((mr[0x2f] & 7) << 8);
    int            y_bottom = mr[0x30] | ((mr[0x31] & 7) << 8);
    int            width_qw = (mr[0x20] & 0x40) ? mr[0x34] : mr[0x28];
    int            skew_x;
    int            skew_y;
    int            first;
    int            hdisp     = svga->hdisp;
    int            dispend   = svga->dispend;
    int            vsyncstart = svga->vsyncstart - 1;
    int            vtotal    = svga->vtotal;
    int            hblank    = (svga->htotal - svga->hblankstart - 1) * svga->char_width;
    int            interlace = svga->interlace;

    if (chips->core) {
        const vgacore_t *c = (const vgacore_t *) svga->vgacore;

        if (c == NULL)
            return;
        hdisp      = c->hdispend * c->dots;
        dispend    = c->vdispend;
        vsyncstart = c->vsync_start;
        vtotal     = c->vtotal;
        hblank     = (c->htotal - c->hblank_start - 1) * c->dots;
        interlace  = c->ext.ilace;
    }

    if ((chips->ext_regs[0x09] & 0x01) && (chips->flat_panel_regs[0x01] & 0x02)) {
        /* In FP mode the window counts in the panel timings, from the end of the panel
           display width less the pipeline delay, and from the end of FP vertical sync. */
        const uint8_t *fr        = chips->flat_panel_regs;
        int            fp_hdisp  = (fr[0x20] | ((fr[0x25] & 0x0f) << 8)) + 1;
        int            fp_htotal = (fr[0x23] | ((fr[0x26] & 0x0f) << 8)) + 5;
        int            fp_vdisp  = (fr[0x30] | ((fr[0x35] & 0x0f) << 8)) + 1;
        int            fp_vss    = fr[0x31] | ((fr[0x35] & 0xf0) << 4);
        int            fp_vse    = (fp_vss & ~0xf) | (fr[0x32] & 0xf);
        int            fp_vtotal = fr[0x33] | ((fr[0x36] & 0x0f) << 8);

        if (fp_vse < fp_vss)
            fp_vse += 16;

        skew_x = ((fp_htotal - fp_hdisp) << 3) - 9;
        skew_y = fp_vtotal - fp_vse;

        /* The panel centres smaller modes, which are shown here as they are, so the
           centring border is taken off the window as well. */
        if (((fr[0x40] & 0x03) == 0x03) && ((fp_hdisp << 3) > hdisp))
            skew_x += ((fp_hdisp << 3) - hdisp) >> 1;
        if (((fr[0x48] & 0x03) == 0x03) && (fp_vdisp > dispend))
            skew_y += (fp_vdisp - dispend) >> 1;
    } else {
        /* On a CRT the window counts from the end of the blanking start character clock
           less the pipeline delay, and from the end of vertical sync, which is how the
           C&T Windows driver programs it. */
        int vsync_start = vsyncstart;
        int vsync_len   = ((svga->crtc[0x11] & 0xf) - vsync_start) & 0xf;
        int vsync_end   = vsync_start + (vsync_len ? vsync_len : 16);

        skew_x = hblank - 9;
        skew_y = vtotal - vsync_end - 2;
    }

    /* On an interlaced display the window counts frame lines, so the field lines from
       the end of vertical sync count twice. */
    if (interlace)
        skew_y <<= 1;

    x_left   -= skew_x;
    x_right  -= skew_x;
    y_top    -= skew_y;
    y_bottom -= skew_y;

    chips->overlay.video     = (mr[0x3c] & 0x01) && (x_right >= x_left) && (y_bottom >= y_top) && (y_bottom >= 0);
    chips->overlay.h_step    = (mr[0x1e] & 0x04) ? (mr[0x32] & 0xfc) : 0x100;
    chips->overlay.v_step    = (mr[0x1e] & 0x08) ? (mr[0x33] & 0xfc) : 0x100;
    if (!chips->overlay.h_step)
        chips->overlay.h_step = 0x100;
    if (!chips->overlay.v_step)
        chips->overlay.v_step = 0x100;
    chips->overlay.x_start   = x_left;
    chips->overlay.x_end     = x_right;
    chips->overlay.y_top     = y_top;
    chips->overlay.y_bottom  = y_bottom;
    chips->overlay.src_width = ((width_qw + 1) << 3) / 2;

    svga->overlay.pitch = (mr[0x28] + 1) << 3;
    svga->overlay.addr  = chips_69000_overlay_ptr(chips);
    svga->overlay.yoff  = 0;

    if (mr[0x3c] & 0x20) {
        /* The display is blanked, see chips_69000_recalctimings(). */
        svga->overlay.ena = 0;
    } else if (mr[0x3c] & 0x80) {
        /* The LSB disable acts on the whole display. */
        svga->overlay.ena       = 1;
        svga->overlay.y         = 0;
        svga->overlay.cur_ysize = 4096;
    } else if (chips->overlay.video) {
        /* Fields start on even and odd lines, so start the window on an even one. */
        first                   = (y_top < 0) ? 0 : (y_top & ~1);
        svga->overlay.ena       = 1;
        svga->overlay.y         = first;
        svga->overlay.cur_ysize = y_bottom - first + 2;
    } else
        svga->overlay.ena = 0;
}

/* Multimedia handling. */
uint8_t
chips_69000_read_multimedia(chips_69000_t* chips)
{
    switch (chips->mm_index) {
        case 0x00:
            /* Report playback capability only, there is no video capture port. */
            return 0x01;
        case 0x01:
            return 0x00;
        case 0x21:
            return chips->overlay.cur_buffer ? 0x02 : 0x00;
        case 0x43:
            return chips->svga.vc & 0xff;
        case 0x44:
            return (chips->svga.vc >> 8) & 0x0f;
        default:
            return chips->mm_regs[chips->mm_index];
    }
    return chips->mm_regs[chips->mm_index];
}

/* Multimedia (write) handling. */
void
chips_69000_write_multimedia(chips_69000_t* chips, uint8_t val)
{
    switch (chips->mm_index) {
        case 0x00:
        case 0x01:
        case 0x21:
        case 0x43:
        case 0x44:
            return;
        case 0x22:
        case 0x25:
            val &= 0xf8;
            break;
        case 0x24:
        case 0x27:
            val &= 0x3f;
            break;
        case 0x32:
        case 0x33:
            val &= 0xfc;
            break;
        case 0x20:
            /* Without a double buffer trigger the CPU flag selects the buffer right away. */
            if (!(val & 0x20))
                chips->overlay.cur_buffer = !!(val & 0x10);
            break;
        case 0x3c:
            /* Blanking the display picks the renderer. */
            if ((chips->mm_regs[0x3c] ^ val) & 0x20) {
                chips->mm_regs[0x3c] = val;
                svga_recalctimings(&chips->svga);
                return;
            }
            break;
        default:
            break;
    }
    chips->mm_regs[chips->mm_index] = val;

    if (chips->mm_index >= 0x1e && chips->mm_index <= 0x42)
        chips_69000_update_overlay(chips);
}

/* Flat panel handling. */
uint8_t
chips_69000_read_flat_panel(chips_69000_t* chips)
{
    switch (chips->flat_panel_index) {
        case 0:
            /* 69030 pipeline A: flat panel, CRT, cursor (B would read 13h). */
            return (chips->chip == CHIPS_69030) ? 0x31 : 0x01;
        default:
            return chips->flat_panel_regs[chips->flat_panel_index];
    }
    return chips->flat_panel_regs[chips->flat_panel_index];
}

/* Flat panel (write) handling. */
void
chips_69000_write_flat_panel(chips_69000_t* chips, uint8_t val)
{
    switch (chips->flat_panel_index) {
        case 0:
            return;
        case 1:
        case 0x20 ... 0x33:
        case 0x35:
        case 0x36:
            chips->flat_panel_regs[chips->flat_panel_index] = val;
            svga_recalctimings(&chips->svga);
            return;
        default:
            chips->flat_panel_regs[chips->flat_panel_index] = val;
            break;
    }
    chips->flat_panel_regs[chips->flat_panel_index] = val;
}

void
chips_69000_interrupt(chips_69000_t* chips)
{
    pci_irq(chips->slot, PCI_INTA, 0, !!(chips->mem_regs[0] & chips->mem_regs[1] & 0x80004040), &chips->irq_state);
}

void
chips_69000_bitblt_interrupt(chips_69000_t* chips)
{
    chips->engine_active = 0;
    chips->mem_regs[1] |= 1 << 31;

    chips_69000_interrupt(chips);
}

#define ROPMIX(R, D, P, S, out)                    \
    {                                              \
        switch (R) {                               \
            case 0x00:                             \
                out = 0;                           \
                break;                             \
            case 0x01:                             \
                out = ~(D | (P | S));              \
                break;                             \
            case 0x02:                             \
                out = D & ~(P | S);                \
                break;                             \
            case 0x03:                             \
                out = ~(P | S);                    \
                break;                             \
            case 0x04:                             \
                out = S & ~(D | P);                \
                break;                             \
            case 0x05:                             \
                out = ~(D | P);                    \
                break;                             \
            case 0x06:                             \
                out = ~(P | ~(D ^ S));             \
                break;                             \
            case 0x07:                             \
                out = ~(P | (D & S));              \
                break;                             \
            case 0x08:                             \
                out = S & (D & ~P);                \
                break;                             \
            case 0x09:                             \
                out = ~(P | (D ^ S));              \
                break;                             \
            case 0x0a:                             \
                out = D & ~P;                      \
                break;                             \
            case 0x0b:                             \
                out = ~(P | (S & ~D));             \
                break;                             \
            case 0x0c:                             \
                out = S & ~P;                      \
                break;                             \
            case 0x0d:                             \
                out = ~(P | (D & ~S));             \
                break;                             \
            case 0x0e:                             \
                out = ~(P | ~(D | S));             \
                break;                             \
            case 0x0f:                             \
                out = ~P;                          \
                break;                             \
            case 0x10:                             \
                out = P & ~(D | S);                \
                break;                             \
            case 0x11:                             \
                out = ~(D | S);                    \
                break;                             \
            case 0x12:                             \
                out = ~(S | ~(D ^ P));             \
                break;                             \
            case 0x13:                             \
                out = ~(S | (D & P));              \
                break;                             \
            case 0x14:                             \
                out = ~(D | ~(P ^ S));             \
                break;                             \
            case 0x15:                             \
                out = ~(D | (P & S));              \
                break;                             \
            case 0x16:                             \
                out = P ^ (S ^ (D & ~(P & S)));    \
                break;                             \
            case 0x17:                             \
                out = ~(S ^ ((S ^ P) & (D ^ S)));  \
                break;                             \
            case 0x18:                             \
                out = (S ^ P) & (P ^ D);           \
                break;                             \
            case 0x19:                             \
                out = ~(S ^ (D & ~(P & S)));       \
                break;                             \
            case 0x1a:                             \
                out = P ^ (D | (S & P));           \
                break;                             \
            case 0x1b:                             \
                out = ~(S ^ (D & (P ^ S)));        \
                break;                             \
            case 0x1c:                             \
                out = P ^ (S | (D & P));           \
                break;                             \
            case 0x1d:                             \
                out = ~(D ^ (S & (P ^ D)));        \
                break;                             \
            case 0x1e:                             \
                out = P ^ (D | S);                 \
                break;                             \
            case 0x1f:                             \
                out = ~(P & (D | S));              \
                break;                             \
            case 0x20:                             \
                out = D & (P & ~S);                \
                break;                             \
            case 0x21:                             \
                out = ~(S | (D ^ P));              \
                break;                             \
            case 0x22:                             \
                out = D & ~S;                      \
                break;                             \
            case 0x23:                             \
                out = ~(S | (P & ~D));             \
                break;                             \
            case 0x24:                             \
                out = (S ^ P) & (D ^ S);           \
                break;                             \
            case 0x25:                             \
                out = ~(P ^ (D & ~(S & P)));       \
                break;                             \
            case 0x26:                             \
                out = S ^ (D | (P & S));           \
                break;                             \
            case 0x27:                             \
                out = S ^ (D | ~(P ^ S));          \
                break;                             \
            case 0x28:                             \
                out = D & (P ^ S);                 \
                break;                             \
            case 0x29:                             \
                out = ~(P ^ (S ^ (D | (P & S))));  \
                break;                             \
            case 0x2a:                             \
                out = D & ~(P & S);                \
                break;                             \
            case 0x2b:                             \
                out = ~(S ^ ((S ^ P) & (P ^ D)));  \
                break;                             \
            case 0x2c:                             \
                out = S ^ (P & (D | S));           \
                break;                             \
            case 0x2d:                             \
                out = P ^ (S | ~D);                \
                break;                             \
            case 0x2e:                             \
                out = P ^ (S | (D ^ P));           \
                break;                             \
            case 0x2f:                             \
                out = ~(P & (S | ~D));             \
                break;                             \
            case 0x30:                             \
                out = P & ~S;                      \
                break;                             \
            case 0x31:                             \
                out = ~(S | (D & ~P));             \
                break;                             \
            case 0x32:                             \
                out = S ^ (D | (P | S));           \
                break;                             \
            case 0x33:                             \
                out = ~S;                          \
                break;                             \
            case 0x34:                             \
                out = S ^ (P | (D & S));           \
                break;                             \
            case 0x35:                             \
                out = S ^ (P | ~(D ^ S));          \
                break;                             \
            case 0x36:                             \
                out = S ^ (D | P);                 \
                break;                             \
            case 0x37:                             \
                out = ~(S & (D | P));              \
                break;                             \
            case 0x38:                             \
                out = P ^ (S & (D | P));           \
                break;                             \
            case 0x39:                             \
                out = S ^ (P | ~D);                \
                break;                             \
            case 0x3a:                             \
                out = S ^ (P | (D ^ S));           \
                break;                             \
            case 0x3b:                             \
                out = ~(S & (P | ~D));             \
                break;                             \
            case 0x3c:                             \
                out = P ^ S;                       \
                break;                             \
            case 0x3d:                             \
                out = S ^ (P | ~(D | S));          \
                break;                             \
            case 0x3e:                             \
                out = S ^ (P | (D & ~S));          \
                break;                             \
            case 0x3f:                             \
                out = ~(P & S);                    \
                break;                             \
            case 0x40:                             \
                out = P & (S & ~D);                \
                break;                             \
            case 0x41:                             \
                out = ~(D | (P ^ S));              \
                break;                             \
            case 0x42:                             \
                out = (S ^ D) & (P ^ D);           \
                break;                             \
            case 0x43:                             \
                out = ~(S ^ (P & ~(D & S)));       \
                break;                             \
            case 0x44:                             \
                out = S & ~D;                      \
                break;                             \
            case 0x45:                             \
                out = ~(D | (P & ~S));             \
                break;                             \
            case 0x46:                             \
                out = D ^ (S | (P & D));           \
                break;                             \
            case 0x47:                             \
                out = ~(P ^ (S & (D ^ P)));        \
                break;                             \
            case 0x48:                             \
                out = S & (D ^ P);                 \
                break;                             \
            case 0x49:                             \
                out = ~(P ^ (D ^ (S | (P & D))));  \
                break;                             \
            case 0x4a:                             \
                out = D ^ (P & (S | D));           \
                break;                             \
            case 0x4b:                             \
                out = P ^ (D | ~S);                \
                break;                             \
            case 0x4c:                             \
                out = S & ~(D & P);                \
                break;                             \
            case 0x4d:                             \
                out = ~(S ^ ((S ^ P) | (D ^ S)));  \
                break;                             \
            case 0x4e:                             \
                out = P ^ (D | (S ^ P));           \
                break;                             \
            case 0x4f:                             \
                out = ~(P & (D | ~S));             \
                break;                             \
            case 0x50:                             \
                out = P & ~D;                      \
                break;                             \
            case 0x51:                             \
                out = ~(D | (S & ~P));             \
                break;                             \
            case 0x52:                             \
                out = D ^ (P | (S & D));           \
                break;                             \
            case 0x53:                             \
                out = ~(S ^ (P & (D ^ S)));        \
                break;                             \
            case 0x54:                             \
                out = ~(D | ~(P | S));             \
                break;                             \
            case 0x55:                             \
                out = ~D;                          \
                break;                             \
            case 0x56:                             \
                out = D ^ (P | S);                 \
                break;                             \
            case 0x57:                             \
                out = ~(D & (P | S));              \
                break;                             \
            case 0x58:                             \
                out = P ^ (D & (S | P));           \
                break;                             \
            case 0x59:                             \
                out = D ^ (P | ~S);                \
                break;                             \
            case 0x5a:                             \
                out = D ^ P;                       \
                break;                             \
            case 0x5b:                             \
                out = D ^ (P | ~(S | D));          \
                break;                             \
            case 0x5c:                             \
                out = D ^ (P | (S ^ D));           \
                break;                             \
            case 0x5d:                             \
                out = ~(D & (P | ~S));             \
                break;                             \
            case 0x5e:                             \
                out = D ^ (P | (S & ~D));          \
                break;                             \
            case 0x5f:                             \
                out = ~(D & P);                    \
                break;                             \
            case 0x60:                             \
                out = P & (D ^ S);                 \
                break;                             \
            case 0x61:                             \
                out = ~(D ^ (S ^ (P | (D & S))));  \
                break;                             \
            case 0x62:                             \
                out = D ^ (S & (P | D));           \
                break;                             \
            case 0x63:                             \
                out = S ^ (D | ~P);                \
                break;                             \
            case 0x64:                             \
                out = S ^ (D & (P | S));           \
                break;                             \
            case 0x65:                             \
                out = D ^ (S | ~P);                \
                break;                             \
            case 0x66:                             \
                out = D ^ S;                       \
                break;                             \
            case 0x67:                             \
                out = S ^ (D | ~(P | S));          \
                break;                             \
            case 0x68:                             \
                out = ~(D ^ (S ^ (P | ~(D | S)))); \
                break;                             \
            case 0x69:                             \
                out = ~(P ^ (D ^ S));              \
                break;                             \
            case 0x6a:                             \
                out = D ^ (P & S);                 \
                break;                             \
            case 0x6b:                             \
                out = ~(P ^ (S ^ (D & (P | S))));  \
                break;                             \
            case 0x6c:                             \
                out = S ^ (D & P);                 \
                break;                             \
            case 0x6d:                             \
                out = ~(P ^ (D ^ (S & (P | D))));  \
                break;                             \
            case 0x6e:                             \
                out = S ^ (D & (P | ~S));          \
                break;                             \
            case 0x6f:                             \
                out = ~(P & ~(D ^ S));             \
                break;                             \
            case 0x70:                             \
                out = P & ~(D & S);                \
                break;                             \
            case 0x71:                             \
                out = ~(S ^ ((S ^ D) & (P ^ D)));  \
                break;                             \
            case 0x72:                             \
                out = S ^ (D | (P ^ S));           \
                break;                             \
            case 0x73:                             \
                out = ~(S & (D | ~P));             \
                break;                             \
            case 0x74:                             \
                out = D ^ (S | (P ^ D));           \
                break;                             \
            case 0x75:                             \
                out = ~(D & (S | ~P));             \
                break;                             \
            case 0x76:                             \
                out = S ^ (D | (P & ~S));          \
                break;                             \
            case 0x77:                             \
                out = ~(D & S);                    \
                break;                             \
            case 0x78:                             \
                out = P ^ (D & S);                 \
                break;                             \
            case 0x79:                             \
                out = ~(D ^ (S ^ (P & (D | S))));  \
                break;                             \
            case 0x7a:                             \
                out = D ^ (P & (S | ~D));          \
                break;                             \
            case 0x7b:                             \
                out = ~(S & ~(D ^ P));             \
                break;                             \
            case 0x7c:                             \
                out = S ^ (P & (D | ~S));          \
                break;                             \
            case 0x7d:                             \
                out = ~(D & ~(P ^ S));             \
                break;                             \
            case 0x7e:                             \
                out = (S ^ P) | (D ^ S);           \
                break;                             \
            case 0x7f:                             \
                out = ~(D & (P & S));              \
                break;                             \
            case 0x80:                             \
                out = D & (P & S);                 \
                break;                             \
            case 0x81:                             \
                out = ~((S ^ P) | (D ^ S));        \
                break;                             \
            case 0x82:                             \
                out = D & ~(P ^ S);                \
                break;                             \
            case 0x83:                             \
                out = ~(S ^ (P & (D | ~S)));       \
                break;                             \
            case 0x84:                             \
                out = S & ~(D ^ P);                \
                break;                             \
            case 0x85:                             \
                out = ~(P ^ (D & (S | ~P)));       \
                break;                             \
            case 0x86:                             \
                out = D ^ (S ^ (P & (D | S)));     \
                break;                             \
            case 0x87:                             \
                out = ~(P ^ (D & S));              \
                break;                             \
            case 0x88:                             \
                out = D & S;                       \
                break;                             \
            case 0x89:                             \
                out = ~(S ^ (D | (P & ~S)));       \
                break;                             \
            case 0x8a:                             \
                out = D & (S | ~P);                \
                break;                             \
            case 0x8b:                             \
                out = ~(D ^ (S | (P ^ D)));        \
                break;                             \
            case 0x8c:                             \
                out = S & (D | ~P);                \
                break;                             \
            case 0x8d:                             \
                out = ~(S ^ (D | (P ^ S)));        \
                break;                             \
            case 0x8e:                             \
                out = S ^ ((S ^ D) & (P ^ D));     \
                break;                             \
            case 0x8f:                             \
                out = ~(P & ~(D & S));             \
                break;                             \
            case 0x90:                             \
                out = P & ~(D ^ S);                \
                break;                             \
            case 0x91:                             \
                out = ~(S ^ (D & (P | ~S)));       \
                break;                             \
            case 0x92:                             \
                out = D ^ (P ^ (S & (D | P)));     \
                break;                             \
            case 0x93:                             \
                out = ~(S ^ (P & D));              \
                break;                             \
            case 0x94:                             \
                out = P ^ (S ^ (D & (P | S)));     \
                break;                             \
            case 0x95:                             \
                out = ~(D ^ (P & S));              \
                break;                             \
            case 0x96:                             \
                out = D ^ (P ^ S);                 \
                break;                             \
            case 0x97:                             \
                out = P ^ (S ^ (D | ~(P | S)));    \
                break;                             \
            case 0x98:                             \
                out = ~(S ^ (D | ~(P | S)));       \
                break;                             \
            case 0x99:                             \
                out = ~(D ^ S);                    \
                break;                             \
            case 0x9a:                             \
                out = D ^ (P & ~S);                \
                break;                             \
            case 0x9b:                             \
                out = ~(S ^ (D & (P | S)));        \
                break;                             \
            case 0x9c:                             \
                out = S ^ (P & ~D);                \
                break;                             \
            case 0x9d:                             \
                out = ~(D ^ (S & (P | D)));        \
                break;                             \
            case 0x9e:                             \
                out = D ^ (S ^ (P | (D & S)));     \
                break;                             \
            case 0x9f:                             \
                out = ~(P & (D ^ S));              \
                break;                             \
            case 0xa0:                             \
                out = D & P;                       \
                break;                             \
            case 0xa1:                             \
                out = ~(P ^ (D | (S & ~P)));       \
                break;                             \
            case 0xa2:                             \
                out = D & (P | ~S);                \
                break;                             \
            case 0xa3:                             \
                out = ~(D ^ (P | (S ^ D)));        \
                break;                             \
            case 0xa4:                             \
                out = ~(P ^ (D | ~(S | P)));       \
                break;                             \
            case 0xa5:                             \
                out = ~(P ^ D);                    \
                break;                             \
            case 0xa6:                             \
                out = D ^ (S & ~P);                \
                break;                             \
            case 0xa7:                             \
                out = ~(P ^ (D & (S | P)));        \
                break;                             \
            case 0xa8:                             \
                out = D & (P | S);                 \
                break;                             \
            case 0xa9:                             \
                out = ~(D ^ (P | S));              \
                break;                             \
            case 0xaa:                             \
                out = D;                           \
                break;                             \
            case 0xab:                             \
                out = D | ~(P | S);                \
                break;                             \
            case 0xac:                             \
                out = S ^ (P & (D ^ S));           \
                break;                             \
            case 0xad:                             \
                out = ~(D ^ (P | (S & D)));        \
                break;                             \
            case 0xae:                             \
                out = D | (S & ~P);                \
                break;                             \
            case 0xaf:                             \
                out = D | ~P;                      \
                break;                             \
            case 0xb0:                             \
                out = P & (D | ~S);                \
                break;                             \
            case 0xb1:                             \
                out = ~(P ^ (D | (S ^ P)));        \
                break;                             \
            case 0xb2:                             \
                out = S ^ ((S ^ P) | (D ^ S));     \
                break;                             \
            case 0xb3:                             \
                out = ~(S & ~(D & P));             \
                break;                             \
            case 0xb4:                             \
                out = P ^ (S & ~D);                \
                break;                             \
            case 0xb5:                             \
                out = ~(D ^ (P & (S | D)));        \
                break;                             \
            case 0xb6:                             \
                out = D ^ (P ^ (S | (D & P)));     \
                break;                             \
            case 0xb7:                             \
                out = ~(S & (D ^ P));              \
                break;                             \
            case 0xb8:                             \
                out = P ^ (S & (D ^ P));           \
                break;                             \
            case 0xb9:                             \
                out = ~(D ^ (S | (P & D)));        \
                break;                             \
            case 0xba:                             \
                out = D | (P & ~S);                \
                break;                             \
            case 0xbb:                             \
                out = D | ~S;                      \
                break;                             \
            case 0xbc:                             \
                out = S ^ (P & ~(D & S));          \
                break;                             \
            case 0xbd:                             \
                out = ~((S ^ D) & (P ^ D));        \
                break;                             \
            case 0xbe:                             \
                out = D | (P ^ S);                 \
                break;                             \
            case 0xbf:                             \
                out = D | ~(P & S);                \
                break;                             \
            case 0xc0:                             \
                out = P & S;                       \
                break;                             \
            case 0xc1:                             \
                out = ~(S ^ (P | (D & ~S)));       \
                break;                             \
            case 0xc2:                             \
                out = ~(S ^ (P | ~(D | S)));       \
                break;                             \
            case 0xc3:                             \
                out = ~(P ^ S);                    \
                break;                             \
            case 0xc4:                             \
                out = S & (P | ~D);                \
                break;                             \
            case 0xc5:                             \
                out = ~(S ^ (P | (D ^ S)));        \
                break;                             \
            case 0xc6:                             \
                out = S ^ (D & ~P);                \
                break;                             \
            case 0xc7:                             \
                out = ~(P ^ (S & (D | P)));        \
                break;                             \
            case 0xc8:                             \
                out = S & (D | P);                 \
                break;                             \
            case 0xc9:                             \
                out = ~(S ^ (P | D));              \
                break;                             \
            case 0xca:                             \
                out = D ^ (P & (S ^ D));           \
                break;                             \
            case 0xcb:                             \
                out = ~(S ^ (P | (D & S)));        \
                break;                             \
            case 0xcc:                             \
                out = S;                           \
                break;                             \
            case 0xcd:                             \
                out = S | ~(D | P);                \
                break;                             \
            case 0xce:                             \
                out = S | (D & ~P);                \
                break;                             \
            case 0xcf:                             \
                out = S | ~P;                      \
                break;                             \
            case 0xd0:                             \
                out = P & (S | ~D);                \
                break;                             \
            case 0xd1:                             \
                out = ~(P ^ (S | (D ^ P)));        \
                break;                             \
            case 0xd2:                             \
                out = P ^ (D & ~S);                \
                break;                             \
            case 0xd3:                             \
                out = ~(S ^ (P & (D | S)));        \
                break;                             \
            case 0xd4:                             \
                out = S ^ ((S ^ P) & (P ^ D));     \
                break;                             \
            case 0xd5:                             \
                out = ~(D & ~(P & S));             \
                break;                             \
            case 0xd6:                             \
                out = P ^ (S ^ (D | (P & S)));     \
                break;                             \
            case 0xd7:                             \
                out = ~(D & (P ^ S));              \
                break;                             \
            case 0xd8:                             \
                out = P ^ (D & (S ^ P));           \
                break;                             \
            case 0xd9:                             \
                out = ~(S ^ (D | (P & S)));        \
                break;                             \
            case 0xda:                             \
                out = D ^ (P & ~(S & D));          \
                break;                             \
            case 0xdb:                             \
                out = ~((S ^ P) & (D ^ S));        \
                break;                             \
            case 0xdc:                             \
                out = S | (P & ~D);                \
                break;                             \
            case 0xdd:                             \
                out = S | ~D;                      \
                break;                             \
            case 0xde:                             \
                out = S | (D ^ P);                 \
                break;                             \
            case 0xdf:                             \
                out = S | ~(D & P);                \
                break;                             \
            case 0xe0:                             \
                out = P & (D | S);                 \
                break;                             \
            case 0xe1:                             \
                out = ~(P ^ (D | S));              \
                break;                             \
            case 0xe2:                             \
                out = D ^ (S & (P ^ D));           \
                break;                             \
            case 0xe3:                             \
                out = ~(P ^ (S | (D & P)));        \
                break;                             \
            case 0xe4:                             \
                out = S ^ (D & (P ^ S));           \
                break;                             \
            case 0xe5:                             \
                out = ~(P ^ (D | (S & P)));        \
                break;                             \
            case 0xe6:                             \
                out = S ^ (D & ~(P & S));          \
                break;                             \
            case 0xe7:                             \
                out = ~((S ^ P) & (P ^ D));        \
                break;                             \
            case 0xe8:                             \
                out = S ^ ((S ^ P) & (D ^ S));     \
                break;                             \
            case 0xe9:                             \
                out = ~(D ^ (S ^ (P & ~(D & S)))); \
                break;                             \
            case 0xea:                             \
                out = D | (P & S);                 \
                break;                             \
            case 0xeb:                             \
                out = D | ~(P ^ S);                \
                break;                             \
            case 0xec:                             \
                out = S | (D & P);                 \
                break;                             \
            case 0xed:                             \
                out = S | ~(D ^ P);                \
                break;                             \
            case 0xee:                             \
                out = D | S;                       \
                break;                             \
            case 0xef:                             \
                out = S | (D | ~P);                \
                break;                             \
            case 0xf0:                             \
                out = P;                           \
                break;                             \
            case 0xf1:                             \
                out = P | ~(D | S);                \
                break;                             \
            case 0xf2:                             \
                out = P | (D & ~S);                \
                break;                             \
            case 0xf3:                             \
                out = P | ~S;                      \
                break;                             \
            case 0xf4:                             \
                out = P | (S & ~D);                \
                break;                             \
            case 0xf5:                             \
                out = P | ~D;                      \
                break;                             \
            case 0xf6:                             \
                out = P | (D ^ S);                 \
                break;                             \
            case 0xf7:                             \
                out = P | ~(D & S);                \
                break;                             \
            case 0xf8:                             \
                out = P | (D & S);                 \
                break;                             \
            case 0xf9:                             \
                out = P | ~(D ^ S);                \
                break;                             \
            case 0xfa:                             \
                out = D | P;                       \
                break;                             \
            case 0xfb:                             \
                out = D | (P | ~S);                \
                break;                             \
            case 0xfc:                             \
                out = P | S;                       \
                break;                             \
            case 0xfd:                             \
                out = P | (S | ~D);                \
                break;                             \
            case 0xfe:                             \
                out = D | (P | S);                 \
                break;                             \
            case 0xff:                             \
                out = ~0;                          \
                break;                             \
        }                                          \
    }

void
chips_69000_do_rop_8bpp_patterned(uint8_t *dst, uint8_t pattern, uint8_t src, uint8_t rop)
{
    ROPMIX(rop, *dst, pattern, src, *dst);
}

void
chips_69000_do_rop_16bpp_patterned(uint16_t *dst, uint16_t pattern, uint16_t src, uint8_t rop)
{
    ROPMIX(rop, *dst, pattern, src, *dst);
}

void
chips_69000_do_rop_24bpp_patterned(uint32_t *dst, uint32_t pattern, uint32_t src, uint8_t rop)
{
    uint32_t orig_dst = *dst & 0xFF000000;

    ROPMIX(rop, *dst, pattern, src, *dst);

    *dst &= 0xFFFFFF;
    *dst |= orig_dst;
}

static float chips_69000_getclock(int clock, void *priv);

/* The 65550's BIOS here is a notebook's: it runs the panel's display engine (FR01 bit 1), whose own totals and
   clock (FR23, FR33, FR03) every mode then has. The CRT's picture is shown; a frame of it lasts one of the panel's
   (1344x806 at 63 MHz, 58 Hz). Given the dots of the CRT's frame, their clock; 0 without the panel. */
static double
chips_65550_panel_clock(const chips_69000_t *chips, double dots)
{
    const uint8_t *fr = chips->flat_panel_regs;
    const int      h  = ((fr[0x23] | ((fr[0x26] & 0x0f) << 8)) + 5) << 3;
    const int      v  = (fr[0x33] | ((fr[0x36] & 0x0f) << 8)) + 2;

    if ((chips->chip != CHIPS_65550) || ((fr[0x01] & 0x03) != 0x02) || (h < 640) || (v < 200))
        return 0.0;
    return chips_69000_getclock((fr[0x03] >> 2) & 3, (void *) chips) * dots / ((double) h * (double) v);
}

void
chips_69000_recalctimings(svga_t *svga)
{
    chips_69000_t *chips = (chips_69000_t *) svga->priv;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock((svga->miscout >> 2) & 3, svga->priv);

    if (chips->ext_regs[0x81] & 0x10) {
        svga->htotal -= 5;
    }

    if (((chips->ext_regs[0x61] & 0x8) && !(chips->ext_regs[0x61] & 0x4))
        || ((chips->ext_regs[0x61] & 0x2) && !(chips->ext_regs[0x61] & 0x1))) {
        svga->dpms = 1;
    } else
        svga->dpms = 0;

    if (chips->ext_regs[0x09] & 0x1) {
        svga->vtotal -= 2;
        svga->vtotal &= 0xFF;
        svga->vtotal |= (svga->crtc[0x30] & 0xF) << 8;
        svga->vtotal += 2;

        svga->dispend--;
        svga->dispend &= 0xFF;
        svga->dispend |= (svga->crtc[0x31] & 0xF) << 8;
        svga->dispend++;

        svga->vsyncstart--;
        svga->vsyncstart &= 0xFF;
        svga->vsyncstart |= (svga->crtc[0x32] & 0xF) << 8;
        svga->vsyncstart++;

        svga->vblankstart--;
        svga->vblankstart &= 0xFF;
        svga->vblankstart |= (svga->crtc[0x33] & 0xF) << 8;
        svga->vblankstart++;

        if (!(chips->ext_regs[0x81] & 0x10))
            svga->htotal -= 5;

        svga->htotal |= (svga->crtc[0x38] & 0x1) << 8;

        if (!(chips->ext_regs[0x81] & 0x10))
            svga->htotal += 5;

        svga->hblank_end_val = ((svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00)) | (svga->crtc[0x3c] & 0b11000000);
        svga->hblank_end_mask = 0xff;

        svga->memaddr_latch |= (svga->crtc[0x40] & 0xF) << 16;
        svga->rowoffset |= (svga->crtc[0x41] & 0xF) << 8;

        svga->interlace = !!(svga->crtc[0x70] & 0x80);
        if (svga->interlace) {
            /* The vertical registers count frame lines; each field is half that. */
            svga->dispend >>= 1;
            svga->vtotal >>= 1;
            svga->vsyncstart >>= 1;
            svga->vblankstart >>= 1;
        }

        switch (chips->ext_regs[0x81] & 0xF) {
            default:
                svga->bpp = 8;
                break;
            case 0b0010:
                svga->bpp = 8;
                svga->render = svga_render_8bpp_highres;
                break;

            case 0b0100:
                svga->bpp = 15;
                svga->render = svga_render_15bpp_highres;
                break;
            case 0b0101:
                svga->bpp = 16;
                svga->render = svga_render_16bpp_highres;
                break;
            case 0b0110:
                svga->bpp = 24;
                svga->render = svga_render_24bpp_highres;
                break;
            case 0b0111:
                svga->bpp = 32;
                svga->render = svga_render_32bpp_highres;
                break;
        }
#if 1
        /* The Monocle's BIOS and Windows' 65554 driver run the flat panel path
           (FR01 = 2, with the DAC on: simultaneous display) although no panel is
           attached; what is emulated is its CRT connector, so it shows the CRTC
           timing rather than the picture cut to the panel size. The EM440's 69030
           BIOS does the same (FR01 = 0Ah, FR02 = 30h: an 800x600 panel and the CRT). */
        if ((chips->flat_panel_regs[0x01] & 0x2) && (chips->chip != CHIPS_65554) && (chips->chip != CHIPS_69030) &&
            (chips->chip != CHIPS_65550)) {
            /* TODO: Fix horizontal parameter calculations. */
            if (svga->hdisp > (((chips->flat_panel_regs[0x20] | ((chips->flat_panel_regs[0x25] & 0xF) << 8)) + 1) << 3)) {
                svga->hdisp = ((chips->flat_panel_regs[0x20] | ((chips->flat_panel_regs[0x25] & 0xF) << 8)) + 1) << 3;
                //svga->htotal = ((chips->flat_panel_regs[0x23] | ((chips->flat_panel_regs[0x26] & 0xF) << 8)) + 5) << 3;
                //svga->hblank_end_val = svga->htotal - 1;
                svga->hoverride = 1;
            } else
                svga->hoverride = 0;

            if (svga->dispend > (((chips->flat_panel_regs[0x30] | ((chips->flat_panel_regs[0x35] & 0xF) << 8)) + 1))) {
                svga->dispend = svga->vsyncstart = svga->vblankstart = ((chips->flat_panel_regs[0x30] | ((chips->flat_panel_regs[0x35] & 0xF) << 8)) + 1);
                if (svga->interlace)
                    svga->dispend >>= 1;
            }
            //svga->hdisp = ((chips->flat_panel_regs[0x20] | ((chips->flat_panel_regs[0x25] & 0xF) << 8)) + 1) << 3;
            //svga->htotal = ((chips->flat_panel_regs[0x23] | ((chips->flat_panel_regs[0x26] & 0xF) << 8)) + 5) << 3;
            //svga->hblank_end_val = svga->htotal - 1;
            //svga->dispend = svga->vsyncstart = svga->vblankstart = ((chips->flat_panel_regs[0x30] | ((chips->flat_panel_regs[0x35] & 0xF) << 8)) + 1);
            //svga->vsyncstart = ((chips->flat_panel_regs[0x31] | ((chips->flat_panel_regs[0x35] & 0xF0) << 4)) + 1);
            //svga->vtotal = ((chips->flat_panel_regs[0x33] | ((chips->flat_panel_regs[0x36] & 0xF) << 8)) + 2);
            svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock((chips->flat_panel_regs[0x03] >> 2) & 3, svga->priv);
        } else {
            svga->hoverride = 0;
        }
#endif
    } else {
        svga->bpp = 8;
        svga->hoverride = 0;
    }

    /* The 65554 BIOS's packed 16-colour modes (20h-2Ah): the 256-colour shifter
       (GR05 bit 6) without 8-bit attribute pixels (AR10 bit 6), so as on a VGA each
       nibble is a pixel through the attribute palette, not half of a 256-colour one. */
    if ((chips->chip == CHIPS_65554) && !(chips->ext_regs[0x81] & 0x0f) && (svga->gdcreg[6] & 1) &&
        (svga->gdcreg[5] & 0x40) && !(svga->attrregs[0x10] & 0x40) && (svga->render == svga_render_8bpp_highres))
        svga->render = svga_render_4bpp_highres;
    /* MR3C bit 5 blanks both graphics and video playback. */
    if (chips->mm_regs[0x3c] & 0x20)
        svga->render = svga_render_blank;

    chips_69000_update_overlay(chips);

    {
        const double dots = (double) (svga->htotal & 0x7fff) * svga->char_width * ((svga->seqregs[1] & 8) ? 2.0 : 1.0) * svga->vtotal;
        const double hz   = chips_65550_panel_clock(chips, dots);

        if (hz > 0.0)
            svga->clock = (cpuclock * (double) (1ULL << 32)) / hz;
    }
}

void
chips_69000_decrement_timer(void* p)
{
    chips_69000_t *chips = (chips_69000_t*)p;

    chips->ext_regs[0xD2]--;
    timer_on_auto(&chips->decrement_timer, 1000000. / 2000.);
}

void
chips_69000_recalc_banking(chips_69000_t *chips)
{
    svga_t* svga = &chips->svga;
    chips->svga.read_bank = chips->svga.write_bank = 0;

    if (chips->core) {
        chips_core_set_banks(chips);
        return;
    }

    svga->chain2_write = !(svga->seqregs[0x4] & 4);
    svga->chain4       = (svga->seqregs[0x4] & 8) || (chips->ext_regs[0xA] & 0x4);
    svga->fast         = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) && ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) && !(svga->adv_flags & FLAG_ADDR_BY8);

    if (chips->ext_regs[0xA] & 1) {
        chips->svga.read_bank = chips->svga.write_bank = 0x10000 * (chips->ext_regs[0xE] & 0x7f);
    }

    /*if (chips->ext_regs[0x40] & 2) {
        svga->decode_mask = (1 << 18) - 1;
    } else {
        svga->decode_mask = (1 << 21) - 1;
    }*/
}

/* The 65550 on the VL-Bus: an 8 MB space (frame buffer, BitBLT registers at 4 MB,
   the BitBLT data port at 4 MB + 64 KB; no big-endian half) whose A31-A23 are
   XR06[7:0], XR05[7], decoded while XR0A bit 1 enables linear mapping. */
static void
chips_65550_vlb_recalc_linear(chips_69000_t *chips)
{
    uint32_t base = (chips->ext_regs[0x06] << 24) | ((chips->ext_regs[0x05] & 0x80) << 16);

    if ((chips->ext_regs[0x0a] & 0x02) && (base != 0))
        mem_mapping_set_addr(&chips->linear_mapping, base, 0x800000);
    else
        mem_mapping_disable(&chips->linear_mapping);
}

/* On the VL-Bus nothing gates the 65550: its VGA ports, the VGA window and its
   40 KB BIOS at C0000h are decoded from reset, the linear space once XR0A says so. */
static void
chips_65550_vlb_enable(chips_69000_t *chips)
{
    io_sethandler(0x03a0, 0x0040, chips_69000_in, NULL, NULL, chips_69000_out, NULL, NULL, chips);
    mem_mapping_enable(&chips->svga.mapping);
    mem_mapping_set_addr(&chips->bios_rom.mapping, 0xc0000, 0xa000);
    chips_65550_vlb_recalc_linear(chips);
}

/* The BitBLT engine's memory: the bytes themselves on the new core, whatever the VGA's
   data path is set to; through that path on the old one, as it was. Addresses wrap at the
   memory's end: past 4 MB the linear space is the registers. */
static inline uint8_t
chips_blt_readb(uint32_t addr, chips_69000_t *chips)
{
    if (chips->core)
        return chips->svga.vram[addr & chips->svga.vram_mask];
    return chips_69000_readb_linear(addr & chips->svga.vram_mask, chips);
}

static inline uint16_t
chips_blt_readw(uint32_t addr, chips_69000_t *chips)
{
    if (chips->core)
        return chips_blt_readb(addr, chips) | (chips_blt_readb(addr + 1, chips) << 8);
    return chips_69000_readw_linear(addr & chips->svga.vram_mask, chips);
}

static inline uint32_t
chips_blt_readl(uint32_t addr, chips_69000_t *chips)
{
    if (chips->core)
        return chips_blt_readw(addr, chips) | ((uint32_t) chips_blt_readw(addr + 2, chips) << 16);
    return chips_69000_readl_linear(addr & chips->svga.vram_mask, chips);
}

static inline void
chips_blt_writeb(uint32_t addr, uint8_t val, chips_69000_t *chips)
{
    if (chips->core) {
        addr &= chips->svga.vram_mask;
        chips->svga.vram[addr] = val;
        vgacore_mark(&chips->svga, addr);
    } else
        chips_69000_writeb_linear(addr & chips->svga.vram_mask, val, chips);
}

void
chips_69000_process_pixel(chips_69000_t* chips, uint32_t pixel)
{
    uint32_t pattern_fg = chips->bitblt_running.bitblt.pattern_source_key_fg;
    uint32_t pattern_bg = chips->bitblt_running.bitblt.pattern_source_key_bg;
    uint8_t pattern_data = 0;
    uint32_t pattern_pixel = 0;
    uint32_t dest_pixel = 0;
    uint32_t dest_addr = chips->bitblt_running.bitblt.destination_addr + (chips->bitblt_running.y * chips->bitblt_running.bitblt.destination_span) + (chips->bitblt_running.x * chips->bitblt_running.bytes_per_pixel);
    uint8_t vert_pat_alignment = (chips->bitblt_running.bitblt.bitblt_control >> 20) & 7;
    uint8_t orig_dest_addr_bit = chips->bitblt_running.bitblt.destination_addr & 1;

    switch (chips->bitblt_running.bytes_per_pixel) {
        case 1: /* 8 bits-per-pixel. */
            {
                dest_pixel = chips_blt_readb(dest_addr, chips);
                break;
            }
        case 2: /* 16 bits-per-pixel. */
            {
                dest_pixel = chips_blt_readb(dest_addr, chips);
                dest_pixel |= chips_blt_readb(dest_addr + 1, chips) << 8;
                break;
            }
        case 3: /* 24 bits-per-pixel. */
            {
                dest_pixel = chips_blt_readb(dest_addr, chips);
                dest_pixel |= chips_blt_readb(dest_addr + 1, chips) << 8;
                dest_pixel |= chips_blt_readb(dest_addr + 2, chips) << 16;
                break;
            }
    }

    if (chips->bitblt_running.bytes_per_pixel == 2) {
        chips->bitblt_running.bitblt.destination_addr >>= 1;
    }
    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 18)) {
        uint8_t is_true = 0;
        if (chips->bitblt_running.bitblt.bitblt_control & (1 << 19))
            pattern_data = 0;
        else
            pattern_data = chips_blt_readb(chips->bitblt_running.bitblt.pat_addr + ((vert_pat_alignment + (chips->bitblt_running.y & 7)) & 7), chips);

        /* Beige: whole pixels at 24 bpp too, as the colour patterns count them. */
        is_true = !!(pattern_data & (1 << (7 - ((chips->bitblt_running.bitblt.destination_addr / ((chips->bitblt_running.bytes_per_pixel == 3) ? 3 : 1) + chips->bitblt_running.x) & 7))));

        if (!is_true && (chips->bitblt_running.bitblt.bitblt_control & (1 << 17))) {
            if (chips->bitblt_running.bytes_per_pixel == 2) {
                chips->bitblt_running.bitblt.destination_addr <<= 1;
                chips->bitblt_running.bitblt.destination_addr |= orig_dest_addr_bit;
            }
            return;
        }

        pattern_pixel = is_true ? pattern_fg : pattern_bg;

        pattern_pixel &= (1 << (8 * (chips->bitblt_running.bytes_per_pixel))) - 1;
    } else {
        if (chips->bitblt_running.bytes_per_pixel == 1) {
            pattern_pixel = chips_blt_readb(chips->bitblt_running.bitblt.pat_addr
                                                        + 8 * ((vert_pat_alignment + chips->bitblt_running.y) & 7)
                                                        + (((chips->bitblt_running.bitblt.destination_addr & 7) + chips->bitblt_running.x) & 7), chips);
        }
        if (chips->bitblt_running.bytes_per_pixel == 2) {
            pattern_pixel = chips_blt_readb(chips->bitblt_running.bitblt.pat_addr
                                                        + (2 * 8 * ((vert_pat_alignment + chips->bitblt_running.y) & 7))
                                                        + (2 * (((chips->bitblt_running.bitblt.destination_addr & 7) + chips->bitblt_running.x) & 7)), chips);

            pattern_pixel |= chips_blt_readb(chips->bitblt_running.bitblt.pat_addr
                                                        + (2 * 8 * ((vert_pat_alignment + chips->bitblt_running.y) & 7))
                                                        + (2 * (((chips->bitblt_running.bitblt.destination_addr & 7) + chips->bitblt_running.x) & 7)) + 1, chips) << 8;
        }
        if (chips->bitblt_running.bytes_per_pixel == 3) {
            pattern_pixel = chips_blt_readb(chips->bitblt_running.bitblt.pat_addr
                                                        + (4 * 8 * ((vert_pat_alignment + chips->bitblt_running.y) & 7))
                                                        + (3 * ((((chips->bitblt_running.bitblt.destination_addr / 3) & 7) + chips->bitblt_running.x) & 7)), chips);

            pattern_pixel |= chips_blt_readb(chips->bitblt_running.bitblt.pat_addr
                                                        + (4 * 8 * ((vert_pat_alignment + chips->bitblt_running.y) & 7))
                                                        + (3 * ((((chips->bitblt_running.bitblt.destination_addr / 3) & 7) + chips->bitblt_running.x) & 7)) + 1, chips) << 8;

            pattern_pixel |= chips_blt_readb(chips->bitblt_running.bitblt.pat_addr
                                                        + (4 * 8 * ((vert_pat_alignment + chips->bitblt_running.y) & 7))
                                                        + (3 * ((((chips->bitblt_running.bitblt.destination_addr / 3) & 7) + chips->bitblt_running.x) & 7)) + 2, chips) << 16;
        }
    }
    if (chips->bitblt_running.bytes_per_pixel == 2) {
        chips->bitblt_running.bitblt.destination_addr <<= 1;
        chips->bitblt_running.bitblt.destination_addr |= orig_dest_addr_bit;
    }

    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 14)) {
        switch ((chips->bitblt_running.bitblt.bitblt_control >> 15) & 3) {
            case 1:
            case 3:
            {
                uint32_t color_key = (chips->bitblt_running.bitblt.monochrome_source_expansion_color_reg_select)
                ? chips->bitblt_running.bitblt.source_key_bg
                : chips->bitblt_running.bitblt.pattern_source_key_bg;
                color_key &= (1 << (8 * (chips->bitblt_running.bytes_per_pixel))) - 1;

                if (!!(color_key == dest_pixel) == !(chips->bitblt_running.bitblt.bitblt_control & (1 << 16))) {
                    return;
                }

                break;
            }
        }
    }

    switch (chips->bitblt_running.bytes_per_pixel) {
        case 1: /* 8 bits-per-pixel. */
            {
                chips_69000_do_rop_8bpp_patterned((uint8_t*)&dest_pixel, pattern_pixel, pixel, chips->bitblt_running.bitblt.bitblt_control & 0xFF);
                break;
            }
        case 2: /* 16 bits-per-pixel. */
            {
                chips_69000_do_rop_16bpp_patterned((uint16_t*)&dest_pixel, pattern_pixel, pixel, chips->bitblt_running.bitblt.bitblt_control & 0xFF);
                break;
            }
        case 3: /* 24 bits-per-pixel. */
            {
                chips_69000_do_rop_24bpp_patterned((uint32_t*)&dest_pixel, pattern_pixel, pixel, chips->bitblt_running.bitblt.bitblt_control & 0xFF);
                break;
            }
    }

    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 14)) {
        switch ((chips->bitblt_running.bitblt.bitblt_control >> 15) & 3) {
            case 0:
            case 2:
            {
                uint32_t color_key = (chips->bitblt_running.bitblt.monochrome_source_expansion_color_reg_select)
                ? chips->bitblt_running.bitblt.source_key_bg
                : chips->bitblt_running.bitblt.pattern_source_key_bg;
                color_key &= (1 << (8 * (chips->bitblt_running.bytes_per_pixel))) - 1;
                dest_pixel &= (1 << (8 * (chips->bitblt_running.bytes_per_pixel))) - 1;

                if (!!(color_key == dest_pixel) == !(chips->bitblt_running.bitblt.bitblt_control & (1 << 16))) {
                    return;
                }

                break;
            }
        }
    }

    switch (chips->bitblt_running.bytes_per_pixel) {
        case 1: /* 8 bits-per-pixel. */
            {
                chips_blt_writeb(dest_addr, dest_pixel & 0xFF, chips);
                break;
            }
        case 2: /* 16 bits-per-pixel. */
            {
                chips_blt_writeb(dest_addr, dest_pixel & 0xFF, chips);
                chips_blt_writeb(dest_addr + 1, (dest_pixel >> 8) & 0xFF, chips);
                break;
            }
        case 3: /* 24 bits-per-pixel. */
            {
                chips_blt_writeb(dest_addr, dest_pixel & 0xFF, chips);
                chips_blt_writeb(dest_addr + 1, (dest_pixel >> 8) & 0xFF, chips);
                chips_blt_writeb(dest_addr + 2, (dest_pixel >> 16) & 0xFF, chips);
                break;
            }
    }
}

/* Beige: BR03 13-8, the bits to drop after a line's own. Bits left in the last byte (word,
   ...) of an aligned line are dropped anyway: only what reaches into further ones counts. */
static int
chips_blt_mono_tail(const chips_69000_t *chips)
{
    const int clip  = chips->bitblt_running.bitblt.monochrome_source_right_clip;
    const int align = chips->bitblt_running.bitblt.monochrome_source_alignment;
    int       used;
    int       unit;

    if (!clip || (align == 0))
        return 0; /* a line's start comes from the source span */
    if (align == 1)
        return clip;
    unit = 4 << (align - 1);
    used = chips->bitblt_running.actual_destination_width + chips->bitblt_running.bitblt.monochrome_source_left_clip + chips->bitblt_running.mono_discard;
    return ((used + clip + unit - 1) & ~(unit - 1)) - ((used + unit - 1) & ~(unit - 1));
}

void
chips_69000_process_mono_bit(chips_69000_t* chips, uint8_t val)
{
    uint32_t pixel = 0x0;
    uint8_t is_true = !!val;
    uint32_t source_fg = chips->bitblt_running.bitblt.pattern_source_key_fg;
    uint32_t source_bg = chips->bitblt_running.bitblt.pattern_source_key_bg;

    if (!chips->engine_active)
        return;

    if (chips->bitblt_running.bitblt.monochrome_source_expansion_color_reg_select) {
        source_fg = chips->bitblt_running.bitblt.source_key_fg;
        source_bg = chips->bitblt_running.bitblt.source_key_bg;
    }

    if (chips->bitblt_running.bitblt.monochrome_source_initial_discard) {
        chips->bitblt_running.bitblt.monochrome_source_initial_discard--;
        return;
    }

    if (chips->bitblt_running.mono_bits_skip_left) {
        chips->bitblt_running.mono_bits_skip_left--;
        return;
    }

    if (!is_true && (chips->bitblt_running.bitblt.bitblt_control & (1 << 13))) {
        goto advance;
    }
    pixel = is_true ? source_fg : source_bg;
    pixel &= (1 << (8 * (chips->bitblt_running.bytes_per_pixel))) - 1;

    chips_69000_process_pixel(chips, pixel);

advance:
    chips->bitblt_running.x += chips->bitblt_running.x_dir;
    chips->bitblt_running.count_x += 1;
    if (chips->bitblt_running.count_x >= chips->bitblt_running.actual_destination_width) {
        chips->bitblt_running.count_y += 1;
        chips->bitblt_running.y += chips->bitblt_running.y_dir * 1;
        chips->bitblt_running.count_x = 0;
        chips->bitblt_running.x = 0;
        chips->bitblt_running.mono_bits_skip_left = chips->bitblt_running.bitblt.monochrome_source_left_clip + chips_blt_mono_tail(chips);
        chips->bitblt_running.mono_discard = 0;
        if (chips->bitblt_running.count_y >= (chips->bitblt_running.actual_destination_height))
            chips_69000_bitblt_interrupt(chips);
    }
}

void chips_69000_bitblt_write(chips_69000_t* chips, uint8_t data);

/* Solid fills and plain copies, row by row: what process_pixel() makes of them pixel by
   pixel. Anything else, a row past the memory's end and a copy over itself in the wrong
   direction are left to it (0). */
static int
chips_blt_plain(chips_69000_t *chips)
{
    const struct chips_69000_bitblt_t *b     = &chips->bitblt_running.bitblt;
    svga_t                            *svga  = &chips->svga;
    const uint32_t                     ctl   = b->bitblt_control;
    const int                          bpp   = chips->bitblt_running.bytes_per_pixel;
    const int                          y_dir = chips->bitblt_running.y_dir;
    const uint32_t                     bytes = chips->bitblt_running.actual_destination_width * bpp;
    const int                          fill  = ((ctl & 0xff) == 0xf0) && ((ctl & (7 << 17)) == (6 << 17));
    const int                          copy  = ((ctl & 0xff) == 0xcc) && ((ctl & (3 << 17)) != (3 << 17));
    const uint32_t                     back  = (chips->bitblt_running.x_dir < 0) ? (bytes - bpp) : 0;

    if (chips->blt_slow || (!fill && !copy) || (ctl & (1 << 14)) || !bytes || !chips->bitblt_running.actual_destination_height || (bpp > 3))
        return 0;

    /* Check every row first: nothing is drawn twice. */
    for (uint32_t n = 0; n < chips->bitblt_running.actual_destination_height; n++) {
        const int      y = (int) n * y_dir;
        const uint32_t d = (b->destination_addr + (uint32_t) (y * b->destination_span) - back) & svga->vram_mask;
        const uint32_t s = (b->source_addr + (uint32_t) (y * chips->bitblt.source_span) - back) & svga->vram_mask;

        if ((d + bytes) > svga->vram_max)
            return 0;
        if (copy) {
            if ((s + bytes) > svga->vram_max)
                return 0;
            if ((s < (d + bytes)) && (d < (s + bytes)) && ((chips->bitblt_running.x_dir > 0) ? (d > s) : (d < s)))
                return 0;
        }
    }
    for (uint32_t n = 0; n < chips->bitblt_running.actual_destination_height; n++) {
        const int      y = (int) n * y_dir;
        const uint32_t d = (b->destination_addr + (uint32_t) (y * b->destination_span) - back) & svga->vram_mask;
        const uint32_t s = (b->source_addr + (uint32_t) (y * chips->bitblt.source_span) - back) & svga->vram_mask;
        uint8_t       *o = &svga->vram[d];

        if (copy)
            memmove(o, &svga->vram[s], bytes);
        else if (bpp == 1)
            memset(o, b->pattern_source_key_bg & 0xff, bytes);
        else {
            for (uint32_t i = 0; i < bytes; i += bpp) {
                o[i]     = b->pattern_source_key_bg & 0xff;
                o[i + 1] = (b->pattern_source_key_bg >> 8) & 0xff;
                if (bpp == 3)
                    o[i + 2] = (b->pattern_source_key_bg >> 16) & 0xff;
            }
        }
        for (uint32_t a = d & ~3u; a < (d + bytes); a += 4)
            vgacore_mark(svga, a);
    }
    return 1;
}

void
chips_69000_setup_bitblt(chips_69000_t* chips)
{
    chips->engine_active = 1;

    memset(&chips->bitblt_running, 0, sizeof(chips->bitblt_running));
    chips->bitblt_running.bitblt = chips->bitblt;
    chips->bitblt_running.actual_source_height = chips->bitblt.destination_height;
    chips->bitblt_running.actual_destination_height = chips->bitblt.destination_height;
    chips->bitblt_running.count_x = chips->bitblt_running.count_y = 0;
    chips->bitblt_running.bytes_written = 0;
    chips->bitblt_running.bytes_counter = 0;
    chips->bitblt_running.bytes_in_line_written = 0;
    chips->bitblt_running.bytes_skip = 0;
    chips->bitblt_running.mono_bits_skip_left = 0;
    int orig_cycles = cycles;

    /* BR04 bits 23-25 (a per-BitBLT colour depth) are the 69000's; on the 65550 they
       are reserved and XR20 alone sets the depth. */
    if ((chips->bitblt.bitblt_control & (1 << 23)) && (chips->chip != CHIPS_65550)) {
        chips->bitblt_running.bytes_per_pixel = 1 + ((chips->bitblt.bitblt_control >> 24) & 3);
    } else {
        chips->bitblt_running.bytes_per_pixel = 1 + ((chips->ext_regs[0x20] >> 4) & 3);
    }

    chips->bitblt_running.actual_destination_width = chips->bitblt_running.bitblt.destination_width / chips->bitblt_running.bytes_per_pixel;

    chips->bitblt_running.x = 0;
    chips->bitblt_running.y = 0;

    switch ((chips->bitblt_running.bitblt.bitblt_control >> 8) & 3) {
        case 0:
            chips->bitblt_running.x_dir = 1;
            chips->bitblt_running.y_dir = 1;
            break;
        case 1:
            chips->bitblt_running.x_dir = -1;
            chips->bitblt_running.y_dir = 1;
            if (!(chips->bitblt_running.bitblt.bitblt_control & (1 << 10)))
                chips->bitblt_running.bitblt.source_addr -= (chips->bitblt_running.bytes_per_pixel - 1);
            chips->bitblt_running.bitblt.destination_addr -= (chips->bitblt_running.bytes_per_pixel - 1);
            break;
        case 2:
            chips->bitblt_running.x_dir = 1;
            chips->bitblt_running.y_dir = -1;
            break;
        case 3:
            chips->bitblt_running.x_dir = -1;
            chips->bitblt_running.y_dir = -1;
            if (!(chips->bitblt_running.bitblt.bitblt_control & (1 << 10)))
                chips->bitblt_running.bitblt.source_addr -= (chips->bitblt_running.bytes_per_pixel - 1);
            chips->bitblt_running.bitblt.destination_addr -= (chips->bitblt_running.bytes_per_pixel - 1);
            break;
    }

    /* Drawing is pointless if monochrome pattern is enabled, monochrome write-masking is enabled and solid pattern is enabled. */
    if ((chips->bitblt_running.bitblt.bitblt_control & (1 << 17))
    && (chips->bitblt_running.bitblt.bitblt_control & (1 << 18))
    && (chips->bitblt_running.bitblt.bitblt_control & (1 << 19))) {
        chips_69000_bitblt_interrupt(chips);
        return;
    }

#if 0
    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 12)) {
        pclog("C&T: Monochrome blit (monochrome_source_alignment = %d, "
        "monochrome left clip = %d, "
        "monochrome right clip = %d, "
        "monochrome initial discard = %d, "
        "destination_width = %d, destination_height = %d)\n", chips->bitblt_running.bitblt.monochrome_source_alignment,
        chips->bitblt_running.bitblt.monochrome_source_left_clip,
        chips->bitblt_running.bitblt.monochrome_source_right_clip,
        chips->bitblt_running.bitblt.monochrome_source_initial_discard,
        chips->bitblt_running.bitblt.destination_width,
        chips->bitblt_running.bitblt.destination_height);
    }
#endif

    chips->bitblt_running.mono_discard = chips->bitblt_running.bitblt.monochrome_source_initial_discard;

    /* Beige: every line is clipped, the first one of a source in memory too. */
    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 12))
        chips->bitblt_running.mono_bits_skip_left = chips->bitblt_running.bitblt.monochrome_source_left_clip;

    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 10)) {
        chips->bitblt_running.bitblt.source_addr &= 7;
        if (!(chips->bitblt_running.bitblt.bitblt_control & (1 << 12))) {
            /* Yes, the NT 4.0 and Linux drivers will send this many amount of bytes to the video adapter on quadword-boundary-crossing image blits.
               This weird calculation is intended and deliberate.
            */
            if ((chips->bitblt_running.bitblt.source_addr + (chips->bitblt_running.bitblt.destination_width)) > ((chips->bitblt_running.bitblt.destination_width + 7) & ~7))
                chips->bitblt_running.bytes_skip = 8 + (((chips->bitblt_running.bitblt.destination_width + 7) & ~7) - chips->bitblt_running.bitblt.destination_width);
        } else {
            /* Quadwords for the port's reserved 0 too. */
            if (chips->bitblt_running.bitblt.monochrome_source_alignment == 0)
                chips->bitblt_running.bitblt.monochrome_source_alignment = 5;
        }

        return;
    }

    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 12)) {
        uint32_t source_addr = chips->bitblt_running.bitblt.source_addr;

        while (chips->engine_active) {
            switch (chips->bitblt_running.bitblt.monochrome_source_alignment) {
                case 0: /* Source-span aligned. */
                    {
                        /* Note: This value means quadword-alignment when BitBLT port is the source. */
                        /* TODO: This is handled purely on a best case basis. */
                        uint32_t orig_count_y = chips->bitblt_running.count_y;
                        uint32_t orig_source_addr = chips->bitblt_running.bitblt.source_addr;
                        while (orig_count_y == chips->bitblt_running.count_y) {
                            int i = 0;
                            uint8_t data = chips_blt_readb(orig_source_addr, chips);
                            orig_source_addr++;
                            for (i = 0; i < 8; i++) {
                                chips_69000_process_mono_bit(chips, !!(data & (1 << (7 - i))));
                                if (orig_count_y != chips->bitblt_running.count_y) {
                                    break;
                                }
                            }
                            if ((source_addr + chips->bitblt_running.bitblt.source_span) == orig_source_addr)
                                break;
                        }

                        source_addr = chips->bitblt_running.bitblt.source_addr + chips->bitblt_running.bitblt.source_span;
                        chips->bitblt_running.bitblt.source_addr = source_addr;
                        break;
                    }
                case 1: /* Bit-aligned */
                case 2: /* Byte-aligned */
                    {
                        uint32_t data = chips_blt_readb(source_addr, chips);
                        chips_69000_bitblt_write(chips, data & 0xFF);
                        source_addr += 1;
                        break;
                    }
                case 3: /* Word-aligned*/
                    {
                        uint32_t data = chips_blt_readw(source_addr, chips);
                        chips_69000_bitblt_write(chips, data & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 8) & 0xFF);
                        source_addr += 2;
                        break;
                    }
                case 4: /* Doubleword-aligned*/
                    {
                        uint32_t data = chips_blt_readl(source_addr, chips);
                        chips_69000_bitblt_write(chips, data & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 8) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 16) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 24) & 0xFF);
                        source_addr += 4;
                        break;
                    }
                case 5: /* Quadword-aligned*/
                    {
                        uint64_t data = (uint64_t)chips_blt_readl(source_addr, chips) | ((uint64_t)chips_blt_readl(source_addr + 4, chips) << 32ull);
                        chips_69000_bitblt_write(chips, data & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 8) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 16) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 24) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 32ull) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 40ull) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 48ull) & 0xFF);
                        chips_69000_bitblt_write(chips, (data >> 56ull) & 0xFF);
                        source_addr += 8;
                        break;
                    }
            }
        }
        return;
    }

    if (chips->core && chips_blt_plain(chips)) {
        chips_69000_bitblt_interrupt(chips);
        return;
    }

    do {
        do {
            uint32_t pixel = 0;
            uint32_t source_addr = chips->bitblt_running.bitblt.source_addr + (chips->bitblt_running.y * chips->bitblt.source_span) + (chips->bitblt_running.x * chips->bitblt_running.bytes_per_pixel);

            switch (chips->bitblt_running.bytes_per_pixel) {
                case 1: /* 8 bits-per-pixel. */
                    {
                        pixel = chips_blt_readb(source_addr, chips);
                        break;
                    }
                case 2: /* 16 bits-per-pixel. */
                    {
                        pixel = chips_blt_readb(source_addr, chips);
                        pixel |= chips_blt_readb(source_addr + 1, chips) << 8;
                        break;
                    }
                case 3: /* 24 bits-per-pixel. */
                    {
                        pixel = chips_blt_readb(source_addr, chips);
                        pixel |= chips_blt_readb(source_addr + 1, chips) << 8;
                        pixel |= chips_blt_readb(source_addr + 2, chips) << 16;
                        break;
                    }
            }

            chips_69000_process_pixel(chips, pixel);

            chips->bitblt_running.x += chips->bitblt_running.x_dir;
        } while ((++chips->bitblt_running.count_x) < chips->bitblt_running.actual_destination_width);

        chips->bitblt_running.y += chips->bitblt_running.y_dir;
        chips->bitblt_running.count_x = 0;
        chips->bitblt_running.x = 0;
    } while ((++chips->bitblt_running.count_y) < chips->bitblt_running.actual_destination_height);
    cycles = orig_cycles;
    chips_69000_bitblt_interrupt(chips);
}

void
chips_69000_bitblt_write(chips_69000_t* chips, uint8_t data) {

    if (!chips->engine_active) {
        return;
    }

    if (chips->bitblt_running.bitblt.bitblt_control & (1 << 12)) {
        int orig_cycles = cycles;
        chips->bitblt_running.bytes_port[chips->bitblt_running.bytes_written++] = data;
        if (chips->bitblt_running.bitblt.monochrome_source_alignment == 1) {
            uint8_t val = chips->bitblt_running.bytes_port[0];
            int i = 0;
            chips->bitblt_running.bytes_written = 0;
            for (i = 0; i < 8; i++) {
                chips_69000_process_mono_bit(chips, !!(val & (1 << (7 - i))));
            }
        } else if ((chips->bitblt_running.bitblt.monochrome_source_alignment == 0)
        || chips->bitblt_running.bitblt.monochrome_source_alignment == 2) {
            int orig_count_y = chips->bitblt_running.count_y;
            int i = 0;
            uint8_t val = chips->bitblt_running.bytes_port[0];
            chips->bitblt_running.bytes_written = 0;

            for (i = 0; i < 8; i++) {
                chips_69000_process_mono_bit(chips, !!(val & (1 << (7 - i))));
                if (orig_count_y != chips->bitblt_running.count_y && chips->bitblt_running.bitblt.monochrome_source_alignment != 1) {
                    cycles = orig_cycles;
                    return;
                }
            }
        } else if (chips->bitblt_running.bitblt.monochrome_source_alignment == 3
        && chips->bitblt_running.bytes_written == 2) {
            int orig_count_y = chips->bitblt_running.count_y;
            int i = 0;
            uint16_t val = (chips->bitblt_running.bytes_port[1]) | (chips->bitblt_running.bytes_port[0] << 8);
            chips->bitblt_running.bytes_written = 0;

            for (i = 0; i < 16; i++) {
                chips_69000_process_mono_bit(chips, !!(val & (1 << (15 - i))));
                if (orig_count_y != chips->bitblt_running.count_y) {
                    cycles = orig_cycles;
                    return;
                }
            }
        } else if (chips->bitblt_running.bitblt.monochrome_source_alignment == 4
        && chips->bitblt_running.bytes_written == 4) {
            int orig_count_y = chips->bitblt_running.count_y;
            int i = 0;
            uint32_t val = chips->bitblt_running.bytes_port[3] | (chips->bitblt_running.bytes_port[2] << 8) | (chips->bitblt_running.bytes_port[1] << 16) | (chips->bitblt_running.bytes_port[0] << 24);
            chips->bitblt_running.bytes_written = 0;

            for (i = 0; i < 32; i++) {
                chips_69000_process_mono_bit(chips, !!(val & (1 << (31 - i))));
                if (orig_count_y != chips->bitblt_running.count_y) {
                    cycles = orig_cycles;
                    return;
                }
            }
        } else if (chips->bitblt_running.bitblt.monochrome_source_alignment == 5 && chips->bitblt_running.bytes_written == 8) {
            int orig_count_y = chips->bitblt_running.count_y;
            int i = 0;
            uint64_t val = 0;

            val |= (uint64_t)chips->bitblt_running.bytes_port[7];
            val |= (uint64_t)chips->bitblt_running.bytes_port[6] << 8ULL;
            val |= (uint64_t)chips->bitblt_running.bytes_port[5] << 16ULL;
            val |= (uint64_t)chips->bitblt_running.bytes_port[4] << 24ULL;
            val |= (uint64_t)chips->bitblt_running.bytes_port[3] << 32ULL;
            val |= (uint64_t)chips->bitblt_running.bytes_port[2] << 40ULL;
            val |= (uint64_t)chips->bitblt_running.bytes_port[1] << 48ULL;
            val |= (uint64_t)chips->bitblt_running.bytes_port[0] << 56ULL;

            chips->bitblt_running.bytes_written = 0;

            for (i = 0; i < 64; i++) {
                chips_69000_process_mono_bit(chips, !!(val & (1ULL << (63 - i))));
                if (orig_count_y != chips->bitblt_running.count_y) {
                    cycles = orig_cycles;
                    return;
                }
            }
        }
        cycles = orig_cycles;
        return;
    }

    chips->bitblt_running.bytes_counter++;
    if (chips->bitblt_running.bytes_counter <= (chips->bitblt_running.bitblt.source_addr)) {
        return;
    }
    chips->bitblt_running.bytes_port[chips->bitblt_running.bytes_written++] = data;
    if (chips->bitblt_running.bytes_written == chips->bitblt_running.bytes_per_pixel) {
        int orig_cycles = cycles;
        uint32_t source_pixel = chips->bitblt_running.bytes_port[0];
        chips->bitblt_running.bytes_written = 0;
        if (chips->bitblt_running.bytes_per_pixel >= 2)
            source_pixel |= (chips->bitblt_running.bytes_port[1] << 8);
        if (chips->bitblt_running.bytes_per_pixel >= 3)
            source_pixel |= (chips->bitblt_running.bytes_port[2] << 16);

        chips->bitblt_running.bytes_in_line_written += chips->bitblt_running.bytes_per_pixel;

        chips_69000_process_pixel(chips, source_pixel);
        cycles = orig_cycles;
        chips->bitblt_running.x += chips->bitblt_running.x_dir;

        if (chips->bitblt_running.bytes_in_line_written >= chips->bitblt_running.bitblt.destination_width) {
            if (chips->bitblt_running.bytes_skip) {
                chips->bitblt_running.bitblt.source_addr = chips->bitblt_running.bytes_skip;
            }
            else if (chips->bitblt_running.bitblt.destination_width & 7)
                chips->bitblt_running.bitblt.source_addr = 8 - ((chips->bitblt_running.bitblt.destination_width) & 7);
            else
                chips->bitblt_running.bitblt.source_addr = 0;

            chips->bitblt_running.y += chips->bitblt_running.y_dir;
            chips->bitblt_running.count_y++;
            chips->bitblt_running.bytes_counter = 0;
            chips->bitblt_running.bytes_in_line_written = 0;

            chips->bitblt_running.count_x = 0;
            chips->bitblt_running.x = 0;

            if (chips->bitblt_running.count_y >= chips->bitblt_running.actual_destination_height) {
                chips_69000_bitblt_interrupt(chips);
                return;
            }
        }
    }
}

uint8_t
chips_69000_read_ext_reg(chips_69000_t* chips)
{
    uint8_t index = chips->ext_index;
    uint8_t val = chips->ext_regs[index];
    switch (index) {
        case 0x00:
            val = 0x2C;
            break;
        case 0x01:
            val = 0x10;
            break;
        case 0x02:
            val = chips->device_id & 0xff;
            break;
        case 0x03:
            val = chips->device_id >> 8;
            break;
        case 0x04:
            val = chips->rev;
            break;
        case 0x05:
            /* 65550 on VL: XR06[7:0] and XR05[7] are A31-A23 of the linear space. */
            val = chips->vlb ? (chips->ext_regs[index] & 0x80) : 0x00;
            break;
        case 0x06:
            val = chips->vlb ? chips->ext_regs[index] : (chips->linear_mapping.base >> 24);
            break;
        case 0x08:
            /* 65550: bit 1 PCI VGA decode (the AA1 strap), bit 0 the bus (1 = PCI). */
            if (chips->chip == CHIPS_65550)
                val = chips->vlb ? 0x02 : 0x03;
            else
                val = 0x02;
            break;
        case 0x0A:
            val = chips->ext_regs[index] & 0x37;
            break;
        case 0x20:
            val &= ~1;
            val |= !!chips->engine_active;
            /* TODO: Handle BitBLT reset, if required. */
            break;
        case 0x63:
            {
                val = chips->ext_regs[index];
                if (!(chips->ext_regs[0x62] & 0x8))
                    val = (val & ~8) | (i2c_gpio_get_scl(chips->i2c) << 3);

                if (!(chips->ext_regs[0x62] & 0x4))
                    val = (val & ~4) | (i2c_gpio_get_sda(chips->i2c) << 2);

                break;
            }
        case 0x70:
            /* 65550 straps AA7-AA0, pulled high but AA0 on PCI (0 = PCI, 1 = VL). */
            if (chips->chip == CHIPS_65550)
                val = chips->vlb ? 0xff : 0xfe;
            else
                val = 0x3;
            break;
        case 0x71:
            val = 0b01101000;
            break;
        case 0xD0:
            val |= 1;
            break;
    }
    return val;
}

void
chips_69000_write_ext_reg(chips_69000_t* chips, uint8_t val)
{
    switch (chips->ext_index) {
        case 0xA:
            chips->ext_regs[chips->ext_index] = val & 0x37;
            chips_69000_recalc_banking(chips);
            if (chips->core)
                svga_recalctimings(&chips->svga);
            if (chips->vlb)
                chips_65550_vlb_recalc_linear(chips);
            break;
        case 0x5:
        case 0x6:
            chips->ext_regs[chips->ext_index] = (chips->ext_index == 0x5) ? (val & 0x80) : val;
            if (chips->vlb)
                chips_65550_vlb_recalc_linear(chips);
            break;
        case 0xB:
            chips->ext_regs[chips->ext_index] = val & 0xD;
            break;
        case 0xE:
            chips->ext_regs[chips->ext_index] = val & 0x7f;
            chips_69000_recalc_banking(chips);
            break;
        case 0x9:
            chips->ext_regs[chips->ext_index] = val & 0x3;
            svga_recalctimings(&chips->svga);
            break;
        case 0x40:
            chips->ext_regs[chips->ext_index] = val & 0x3;
            chips_69000_recalc_banking(chips);
            svga_recalctimings(&chips->svga);
            break;
        case 0x60:
            chips->ext_regs[chips->ext_index] = val & 0x43;
            break;
        case 0x20:
            chips->ext_regs[chips->ext_index] = val & 0x3f;
            break;
        case 0x61:
            chips->ext_regs[chips->ext_index] = val & 0x7f;
            svga_recalctimings(&chips->svga);
            break;
        case 0x62:
            chips->ext_regs[chips->ext_index] = val & 0x9C;
            break;
        case 0x63:
            {
                uint8_t scl = 0, sda = 0;
                if (chips->ext_regs[0x62] & 0x8)
                    scl = !!(val & 8);
                else
                    scl = i2c_gpio_get_scl(chips->i2c);

                if (chips->ext_regs[0x62] & 0x4)
                    sda = !!(val & 4);
                else
                    scl = i2c_gpio_get_sda(chips->i2c);

                i2c_gpio_set(chips->i2c, scl, sda);

                chips->ext_regs[chips->ext_index] = val & 0x9F;
                break;
            }
        case 0x67:
            chips->ext_regs[chips->ext_index] = val & 0x2;
            break;
        case 0x80:
            chips->ext_regs[chips->ext_index] = val & 0xBF;
            if (chips->core) {
                chips_core_border(chips);
                vgacore_set_ramdac_type(&chips->svga, (val & 0x80) ? RAMDAC_8BIT : RAMDAC_6BIT);
                vgacore_invalidate(&chips->svga);
            } else
                svga_set_ramdac_type(&chips->svga, (val & 0x80) ? RAMDAC_8BIT : RAMDAC_6BIT);
            break;
        case 0x81:
            chips->ext_regs[chips->ext_index] = val & 0x1f;
            svga_recalctimings(&chips->svga);
            break;
        case 0x82:
            chips->ext_regs[chips->ext_index] = val & 0xf;
            chips->svga.lut_map = !!(val & 0x8);
            if (chips->core)
                svga_recalctimings(&chips->svga);
            break;
        case 0xA0:
            chips->ext_regs[chips->ext_index] = val;
            chips->svga.hwcursor.ena = ((val & 7) == 0b101) || ((val & 7) == 0b1);
            chips->svga.hwcursor.cur_xsize = chips->svga.hwcursor.cur_ysize = ((val & 7) == 0b1) ? 32 : 64;
            break;
        case 0xA2:
            chips->ext_regs[chips->ext_index] = val;
            chips->svga.hwcursor.addr = (val << 8) | ((chips->ext_regs[0xA3] & 0x3F) << 16);
            break;
        case 0xA3:
            chips->ext_regs[chips->ext_index] = val;
            chips->svga.hwcursor.addr = ((chips->ext_regs[0xA2]) << 8) | ((val & 0x3F) << 16);
            break;
        case 0xA4:
            chips->ext_regs[chips->ext_index] = val;
            chips->svga.hwcursor.x = val | (chips->ext_regs[0xA5] & 7) << 8;
            if (chips->ext_regs[0xA5] & 0x80)
                chips->svga.hwcursor.x = -chips->svga.hwcursor.x;
            break;
        case 0xA5:
            chips->ext_regs[chips->ext_index] = val;
            chips->svga.hwcursor.x = chips->ext_regs[0xA4] | (val & 7) << 8;
            if (chips->ext_regs[0xA5] & 0x80)
                chips->svga.hwcursor.x = -chips->svga.hwcursor.x;
            break;
        case 0xA6:
            chips->ext_regs[chips->ext_index] = val;
            chips->svga.hwcursor.y = val | (chips->ext_regs[0xA7] & 7) << 8;
            if (chips->ext_regs[0xA7] & 0x80) {
                chips->svga.hwcursor.y = -chips->svga.hwcursor.y;
            }
            break;
        case 0xA7:
            chips->ext_regs[chips->ext_index] = val;
            chips->svga.hwcursor.y = chips->ext_regs[0xA6] | (val & 7) << 8;
            if (chips->ext_regs[0xA7] & 0x80) {
                chips->svga.hwcursor.y = -chips->svga.hwcursor.y;
            }
            break;
        case 0xC8:
        case 0xC9:
        case 0xCB:
            chips->ext_regs[chips->ext_index] = val;
            svga_recalctimings(&chips->svga);
            break;
        case 0xD2:
            break;
        default:
            chips->ext_regs[chips->ext_index] = val;
            break;
    }

    if (chips->core && ((chips->ext_index & 0xf0) == 0xa0))
        chips_core_cursor_write(chips, chips->ext_index);
}

/* The ports that move between 3Bxh and 3Dxh with Misc Output bit 0. The chip's own registers at 3D0h-3D3h (flat panel and
   multimedia) stay there: the BIOSes blank the screen through 3D2h/3D3h while they set a mode, monochrome ones too. */
static __inline int
chips_69000_mono_port(uint16_t addr)
{
    return (((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && (addr & 0x0c);
}

static void
chips_69000_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    chips_69000_t  *chips  = (chips_69000_t *) priv;
    svga_t *svga = &chips->svga;
    uint8_t old, index;

    if (chips_69000_mono_port(addr) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c0:
            if (chips->core || !(chips->ext_regs[0x09] & 0x02))
                break;
            svga->attraddr = val & 31;
            if ((val & 0x20) != svga->attr_palette_enable) {
                svga->fullchange          = 3;
                svga->attr_palette_enable = val & 0x20;
                svga_recalctimings(svga);
            }
            return;
        case 0x3c1:
            if (!chips->core && (chips->ext_regs[0x09] & 0x02))
            {
                svga->attrff = 1;
                svga_out(addr, val, svga);
                svga->attrff = 0;
                return;
            }
            break;
        case 0x3c9:
            if (!(chips->ext_regs[0x80] & 0x01))
                break;
            if (svga->adv_flags & FLAG_RAMDAC_SHIFT)
                val <<= 2;
            svga->fullchange = svga->monitor->mon_changeframecount;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_r = val;
                    svga->dac_pos++;
                    break;
                case 1:
                    svga->dac_g = val;
                    svga->dac_pos++;
                    break;
                case 2:
                    index                 = svga->dac_addr & 7;
                    chips->cursor_palette[index].r = svga->dac_r;
                    chips->cursor_palette[index].g = svga->dac_g;
                    chips->cursor_palette[index].b = val;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        chips->cursor_pallook[index] = makecol32(chips->cursor_palette[index].r, chips->cursor_palette[index].g, chips->cursor_palette[index].b);
                    else
                        chips->cursor_pallook[index] = makecol32(video_6to8[chips->cursor_palette[index].r & 0x3f], video_6to8[chips->cursor_palette[index].g & 0x3f], video_6to8[chips->cursor_palette[index].b & 0x3f]);
                    if (chips->core && (index == 6))
                        chips_core_border(chips);
                    svga->dac_pos  = 0;
                    svga->dac_addr = (svga->dac_addr + 1) & 255;
                    break;
            }
            return;
        case 0x3c5:
            if (chips->core)
                break;
            svga_out(addr, val, svga);
            chips_69000_recalc_banking(chips);
            return;
        case 0x3D0:
            chips->flat_panel_index = val;
            return;
        case 0x3D1:
            return chips_69000_write_flat_panel(chips, val);
        case 0x3D2:
            chips->mm_index = val;
            return;
        case 0x3D3:
            return chips_69000_write_multimedia(chips, val);
        case 0x3D4:
            svga->crtcreg = val & 0xff;
            return;
        case 0x3D5:
            if (chips->core)
                break;
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (old != val) {
                if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;
        case 0x3B6:
        case 0x3D6:
            chips->ext_index = val;
            return;
        case 0x3B7:
        case 0x3D7:
            return chips_69000_write_ext_reg(chips, val);

    }
    if (chips->core)
        chips_core_out(chips, addr, val);
    else
        svga_out(addr, val, svga);
}

static uint8_t
chips_69000_vga_in(uint16_t addr, void *priv)
{
    chips_69000_t  *chips  = (chips_69000_t *) priv;
    svga_t *svga = &chips->svga;
    uint8_t temp = 0, index;

    if (chips_69000_mono_port(addr) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3C5:
            return svga->seqregs[svga->seqaddr & 0x0f];
        case 0x3c9:
            if (!(chips->ext_regs[0x80] & 0x01)) {
                temp = chips_vga_port_in(chips, addr);
                break;
            }
            /* The VGA core keeps the entry itself; the old code is one ahead of it when reading. */
            index = (svga->dac_addr - (chips->core ? 0 : 1)) & 7;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_pos++;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        temp = chips->cursor_palette[index].r;
                    else
                        temp = chips->cursor_palette[index].r & 0x3f;
                    break;
                case 1:
                    svga->dac_pos++;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        temp = chips->cursor_palette[index].g;
                    else
                        temp = chips->cursor_palette[index].g & 0x3f;
                    break;
                case 2:
                    svga->dac_pos  = 0;
                    svga->dac_addr = (svga->dac_addr + 1) & 255;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        temp = chips->cursor_palette[index].b;
                    else
                        temp = chips->cursor_palette[index].b & 0x3f;
                    break;
            }
            if (svga->adv_flags & FLAG_RAMDAC_SHIFT)
                temp >>= 2;
            break;
        case 0x3D0:
            return chips->flat_panel_index;
        case 0x3D1:
            return chips_69000_read_flat_panel(chips);
        case 0x3D2:
            return chips->mm_index;
        case 0x3D3:
            return chips_69000_read_multimedia(chips);
        case 0x3D4:
            temp = svga->crtcreg;
            break;
        case 0x3D5:
            switch (svga->crtcreg) {
                case 0x00 ... 0x18:
                case 0x30 ... 0x33:
                case 0x38:
                case 0x3c:
                case 0x40:
                case 0x41:
                case 0x70 ... 0x79:
                    temp = svga->crtc[svga->crtcreg];
                    break;
                case 0x22:
                    temp = chips_vga_port_in(chips, addr);
                    break;
                default:
                    temp = 0xff;
                    break;
            }
            break;
        case 0x3B6:
        case 0x3D6:
            temp = chips->ext_index;
            break;
        case 0x3B7:
        case 0x3D7:
            temp = chips_69000_read_ext_reg(chips);
            break;
        default:
            temp = chips_vga_port_in(chips, addr);
            break;
    }
    return temp;
}

/* The 69030's two display pipelines share the VGA ports, as IOSS (3CDh) says:
   bits 1-0 enable writes to pipeline A's and/or B's registers, bit 2 reads B's,
   bit 3 picks B's indices for the FR, MR, XR, GR and SR groups and bit 4 lets those
   indices be written. Only pipeline A (the CRT) is emulated: a write meant only for
   B's own registers is dropped, B's registers read as A's, and B's indices are kept
   apart. The memory-mapped registers at 400000h are always pipeline A's. */
static int
chips_69030_pipe_reg(chips_69000_t *chips, uint16_t addr)
{
    uint8_t idx;

    switch (addr) {
        case 0x3c0 ... 0x3c2: /* AR, MSR */
        case 0x3c6 ... 0x3c9: /* DAC */
        case 0x3d4 ... 0x3d5: /* CR */
        case 0x3da:           /* FCR */
            return 1;
        case 0x3c5:
            return chips->svga.seqaddr == 0x01;
        case 0x3d1:
            return (chips->flat_panel_index < 0x02) || (chips->flat_panel_index >= 0x07);
        case 0x3d3:
            idx = chips->mm_index;
            return ((idx >= 0x1e) && (idx <= 0x44)) || ((idx >= 0x9e) && (idx <= 0xc2));
        case 0x3d7:
            idx = chips->ext_index;
            return (idx == 0x09) || (idx == 0x40) || ((idx >= 0x80) && (idx <= 0x82)) ||
                   ((idx >= 0xa0) && (idx <= 0xa7)) || ((idx >= 0xc8) && (idx <= 0xcb)) ||
                   ((idx >= 0xe0) && (idx <= 0xe3));
        default:
            return 0;
    }
}

static void
chips_69030_swap_index(chips_69000_t *chips)
{
    uint8_t *a[5] = { &chips->flat_panel_index, &chips->mm_index, &chips->ext_index,
                      &chips->svga.gdcaddr, &chips->svga.seqaddr };

    for (int i = 0; i < 5; i++) {
        uint8_t t          = *a[i];
        *a[i]              = chips->b_index[i];
        chips->b_index[i]  = t;
    }
}

static uint16_t
chips_69030_port(chips_69000_t *chips, uint16_t addr)
{
    if (chips_69000_mono_port(addr) && !(chips->svga.miscout & 1))
        addr ^= 0x60;
    if ((addr == 0x3b6) || (addr == 0x3b7))
        addr += 0x20;

    return addr;
}

void
chips_69000_out(uint16_t addr, uint8_t val, void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;
    uint16_t       port;
    int            write;

    if (chips->chip != CHIPS_69030) {
        chips_69000_vga_out(addr, val, priv);
        return;
    }

    if (addr == 0x3cd) {
        chips->ioss = val & 0x1f;
        return;
    }
    if (addr == 0x3cb) {
        chips->mss = val & 0x0f;
        return;
    }

    if (chips->ioss & 0x08)
        chips_69030_swap_index(chips);
    port = chips_69030_port(chips, addr);
    switch (port) {
        case 0x3c4:
        case 0x3ce:
        case 0x3d0:
        case 0x3d2:
        case 0x3d6:
            write = !!(chips->ioss & 0x10);
            break;
        default:
            write = chips_69030_pipe_reg(chips, port) ? (chips->ioss & 0x01) : (chips->ioss & 0x03);
            break;
    }
    if (write)
        chips_69000_vga_out(addr, val, priv);
    if (chips->ioss & 0x08)
        chips_69030_swap_index(chips);
}

uint8_t
chips_69000_in(uint16_t addr, void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;
    uint8_t        ret;

    if (chips->chip != CHIPS_69030)
        return chips_69000_vga_in(addr, priv);

    if (addr == 0x3cd)
        return chips->ioss;
    if (addr == 0x3cb)
        return chips->mss;

    if (chips->ioss & 0x08)
        chips_69030_swap_index(chips);
    ret = chips_69000_vga_in(addr, priv);
    if (chips->ioss & 0x08)
        chips_69030_swap_index(chips);

    return ret;
}

static uint8_t
chips_69000_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;
    uint8_t        ret   = 0x00;

    switch (addr) {
        case 0x00:
            ret = 0x2c;
            break;
        case 0x01:
            ret = 0x10;
            break;
        case 0x02:
            ret = chips->device_id & 0xff;
            break;
        case 0x03:
            ret = chips->device_id >> 8;
            break;

        case 0x04:
            ret = (chips->pci_conf_status & 0x73) | 0x80;
            break;
        case 0x05:
            ret = chips->pci_regs[addr] & 0x01;
            break;
        case 0x06:
            ret = 0x80;
            break;
        case 0x07:
            ret = chips->pci_regs[addr] | 0x02;
            break;

        case 0x08:
            if ((chips->chip == CHIPS_69030) || (chips->chip == CHIPS_65550))
                ret = chips->rev;
            break;
        case 0x0b:
            ret = 0x03;
            break;

        case 0x13:
            ret = chips->linear_mapping.base >> 24;
            break;

        case 0x2c ... 0x2d:
        case 0x6c ... 0x6d:
            ret = chips->subsys_vid_b[addr & 1];
            break;
        case 0x2e ... 0x2f:
        case 0x6e ... 0x6f:
            ret = chips->subsys_pid_b[addr & 1];
            break;

        case 0x30:
            ret = chips->pci_rom_enable & 0x1;
            break;
        case 0x32:
            ret = chips->rom_addr & 0xff;
            break;
        case 0x33:
            ret = (chips->rom_addr & 0xff00) >> 8;
            break;

        case 0x3c:
            ret = chips->pci_line_interrupt;
            break;
        case 0x3d:
            ret = 0x01;
            break;

        default:
            break;
    }

    return ret;
}

static void
chips_69000_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;

    switch (addr) {
        case 0x04:
            chips->pci_conf_status = val;
            io_removehandler(0x03a0, 0x0040, chips_69000_in, NULL, NULL, chips_69000_out, NULL, NULL, chips);
            mem_mapping_disable(&chips->linear_mapping);
            mem_mapping_disable(&chips->svga.mapping);
            if (!chips->on_board)
                mem_mapping_disable(&chips->bios_rom.mapping);
            if (val & PCI_COMMAND_IO) {
                if (chips->core || !(chips->svga.miscout & 0x01)) /* the core decodes 3Bxh itself */
                    io_sethandler(0x03a0, 0x0020, chips_69000_in, NULL, NULL, chips_69000_out, NULL, NULL, chips);
                io_sethandler(0x03c0, 0x0020, chips_69000_in, NULL, NULL, chips_69000_out, NULL, NULL, chips);
            }
            if (val & PCI_COMMAND_MEM) {
                if (!chips->on_board && (chips->pci_rom_enable & 1))
                    mem_mapping_set_addr(&chips->bios_rom.mapping, chips->rom_addr << 16, 0x10000);
                mem_mapping_enable(&chips->svga.mapping);
                if (chips->linear_mapping.base > 0x00000000)
                    mem_mapping_set_addr(&chips->linear_mapping, chips->linear_mapping.base, (1 << 24));
            }
            break;
        case 0x05:
            chips->pci_regs[addr] = val & 0x01;
            break;
        case 0x07:
            chips->pci_regs[addr] &= ~(val & 0xc8);
            break;

        case 0x13:
            mem_mapping_disable(&chips->linear_mapping);
            chips->linear_mapping.base = val << 24;
            if ((chips->pci_conf_status & PCI_COMMAND_MEM) &&
                (chips->linear_mapping.base > 0x00000000))
                mem_mapping_set_addr(&chips->linear_mapping, chips->linear_mapping.base, (1 << 24));
            break;

        case 0x30:
            if (!chips->on_board) {
                chips->pci_rom_enable = val & 0x1;
                mem_mapping_disable(&chips->bios_rom.mapping);
                if ((chips->pci_conf_status & PCI_COMMAND_MEM) &&
                    (chips->pci_rom_enable & 1))
                    mem_mapping_set_addr(&chips->bios_rom.mapping, chips->rom_addr << 16, 0x10000);
            }
            break;
        case 0x32:
            if (!chips->on_board) {
                chips->rom_addr &= ~0xff;
                chips->rom_addr |= val & 0xfc;
                if ((chips->pci_conf_status & PCI_COMMAND_MEM) &&
                    (chips->pci_rom_enable & 1))
                    mem_mapping_set_addr(&chips->bios_rom.mapping, chips->rom_addr << 16, 0x10000);
            }
            break;
        case 0x33:
            if (!chips->on_board) {
                chips->rom_addr &= ~0xff00;
                chips->rom_addr |= (val << 8);
                if ((chips->pci_conf_status & PCI_COMMAND_MEM) &&
                    (chips->pci_rom_enable & 1))
                    mem_mapping_set_addr(&chips->bios_rom.mapping, chips->rom_addr << 16, 0x10000);
            }
            break;

        case 0x3c:
            chips->pci_line_interrupt = val;
            break;

        case 0x6c ... 0x6d:
            chips->subsys_vid_b[addr & 1] = val;
            break;
        case 0x6e ... 0x6f:
            chips->subsys_pid_b[addr & 1] = val;
            break;
    }
}

uint8_t
chips_69000_readb_mmio(uint32_t addr, chips_69000_t* chips)
{
    addr &= 0xFFF;
    switch (addr & 0xFFF) {
        case 0x00 ... 0x2B:
            if (addr == 0x13) {
                return (chips->bitblt_regs_b[addr & 0xFF] & 0x7F) | (chips->engine_active ? 0x80 : 0x00);
            }
            return chips->bitblt_regs_b[addr & 0xFF];
        case 0x3b:
            return (chips->engine_active ? 0x80 : 0x00);
        case 0x38:
            return 0x7F;
        case 0x600 ... 0x60F:
            return chips->mem_regs_b[addr & 0xF];
        case 0x768:
            return chips_69000_vga_in(0x3b4, chips);
        case 0x769:
            return chips_69000_vga_in(0x3b5, chips);
        case 0x774:
            return chips_69000_vga_in(0x3ba, chips);
        case 0x780:
            return chips_69000_vga_in(0x3c0, chips);
        case 0x781:
            return chips_69000_vga_in(0x3c1, chips);
        case 0x784:
            return chips_69000_vga_in(0x3c2, chips);
        case 0x788:
            return chips_69000_vga_in(0x3c4, chips);
        case 0x789:
            return chips_69000_vga_in(0x3c5, chips);
        case 0x78C:
            return chips_69000_vga_in(0x3c6, chips);
        case 0x78D:
            return chips_69000_vga_in(0x3c7, chips);
        case 0x790:
            return chips_69000_vga_in(0x3c8, chips);
        case 0x791:
            return chips_69000_vga_in(0x3c9, chips);
        case 0x794:
            return chips_69000_vga_in(0x3ca, chips);
        case 0x798:
            return chips_69000_vga_in(0x3cc, chips);
        case 0x79C:
            return chips_69000_vga_in(0x3ce, chips);
        case 0x79D:
            return chips_69000_vga_in(0x3cf, chips);
        case 0x7A0:
            return chips_69000_vga_in(0x3d0, chips);
        case 0x7A1:
            return chips_69000_vga_in(0x3d1, chips);
        case 0x7A4:
            return chips_69000_vga_in(0x3d2, chips);
        case 0x7A5:
            return chips_69000_vga_in(0x3d3, chips);
        case 0x7A8:
            return chips_69000_vga_in(0x3d4, chips);
        case 0x7A9:
            return chips_69000_vga_in(0x3d5, chips);
        case 0x7AC:
            return chips_69000_vga_in(0x3d6, chips);
        case 0x7AD:
            return chips_69000_vga_in(0x3d7, chips);
        case 0x7B4:
            return chips_69000_vga_in(0x3da, chips);
    }
    return 0x00;
}

uint16_t
chips_69000_readw_mmio(uint32_t addr, chips_69000_t* chips)
{
    addr &= 0xFFF;
    switch (addr & 0xFFF) {
        default:
            return chips_69000_readb_mmio(addr, chips) | (chips_69000_readb_mmio(addr + 1, chips) << 8);
    }
    return 0xFFFF;
}

uint32_t
chips_69000_readl_mmio(uint32_t addr, chips_69000_t* chips)
{
    addr &= 0xFFF;
    switch (addr & 0xFFF) {
        default:
            return chips_69000_readw_mmio(addr, chips) | (chips_69000_readw_mmio(addr + 2, chips) << 16);
    }
    return 0xFFFFFFFF;
}

void
chips_69000_writeb_mmio(uint32_t addr, uint8_t val, chips_69000_t* chips)
{
    //pclog("C&T Write 0x%X, val = 0x%02X\n", addr, val);
    if (addr & 0x10000) {
        chips_69000_bitblt_write(chips, val);
        return;
    }
    addr &= 0xFFF;
    switch (addr & 0xFFF) {
        case 0x00 ... 0x2B:
            if (addr <= 0x3) {
                //pclog("[%04X:%08X] C&T Write span 0x%X, val = 0x%02X\n", CS, cpu_state.pc, addr, val);
            }
            chips->bitblt_regs_b[addr & 0xFF] = val;
            if ((addr & 0xFFF) == 0x023 && chips->bitblt_regs[0x8] != 0) {
                chips_69000_setup_bitblt(chips);
            }
            break;
        default:
            pclog("C&T Write (unknown) 0x%X, val = 0x%02X\n", addr, val);
            break;
        case 0x600 ... 0x60F:
            switch (addr & 0xFFF)
            {
                case 0x600 ... 0x603:
                {
                    chips->mem_regs_b[addr & 0xF] = val;
                    chips->mem_regs[(addr >> 2) & 0x3] &= 0x80004040;
                    if (addr == 0x601 || addr == 0x603)
                        chips_69000_interrupt(chips);
                    break;
                }

                case 0x604 ... 0x607:
                {
                    chips->mem_regs_b[addr & 0xF] &= ~val;
                    chips->mem_regs[(addr >> 2) & 0x3] &= 0x80004040;
                    if (addr == 0x605 || addr == 0x607)
                        chips_69000_interrupt(chips);
                    break;
                }

                case 0x60c ... 0x60f:
                {
                    chips->mem_regs_b[addr & 0xF] = val;
                    break;
                }

            }
            chips->mem_regs_b[addr & 0xF] = val;
            break;
        case 0x768:
            chips_69000_vga_out(0x3b4, val, chips); break;
        case 0x769:
            chips_69000_vga_out(0x3b5, val, chips); break;
        case 0x774:
            chips_69000_vga_out(0x3ba, val, chips); break;
        case 0x780:
            chips_69000_vga_out(0x3c0, val, chips); break;
        case 0x781:
            chips_69000_vga_out(0x3c1, val, chips); break;
        case 0x784:
            chips_69000_vga_out(0x3c2, val, chips); break;
        case 0x788:
            chips_69000_vga_out(0x3c4, val, chips); break;
        case 0x789:
            chips_69000_vga_out(0x3c5, val, chips); break;
        case 0x78C:
            chips_69000_vga_out(0x3c6, val, chips); break;
        case 0x78D:
            chips_69000_vga_out(0x3c7, val, chips); break;
        case 0x790:
            chips_69000_vga_out(0x3c8, val, chips); break;
        case 0x791:
            chips_69000_vga_out(0x3c9, val, chips); break;
        case 0x794:
            chips_69000_vga_out(0x3ca, val, chips); break;
        case 0x798:
            chips_69000_vga_out(0x3cc, val, chips); break;
        case 0x79C:
            chips_69000_vga_out(0x3ce, val, chips); break;
        case 0x79D:
            chips_69000_vga_out(0x3cf, val, chips); break;
        case 0x7A0:
            chips_69000_vga_out(0x3d0, val, chips); break;
        case 0x7A1:
            chips_69000_vga_out(0x3d1, val, chips); break;
        case 0x7A4:
            chips_69000_vga_out(0x3d2, val, chips); break;
        case 0x7A5:
            chips_69000_vga_out(0x3d3, val, chips); break;
        case 0x7A8:
            chips_69000_vga_out(0x3d4, val, chips); break;
        case 0x7A9:
            chips_69000_vga_out(0x3d5, val, chips); break;
        case 0x7AC:
            chips_69000_vga_out(0x3d6, val, chips); break;
        case 0x7AD:
            chips_69000_vga_out(0x3d7, val, chips); break;
        case 0x7B4:
            chips_69000_vga_out(0x3da, val, chips); break;
    }
}

void
chips_69000_writew_mmio(uint32_t addr, uint16_t val, chips_69000_t* chips)
{
    if (addr & 0x10000) {
        if ((chips->bitblt_running.bitblt.bitblt_control & (1 << 12))) {
            //pclog("BitBLT mono 0x%04X\n", val);
        }
        chips_69000_bitblt_write(chips, val & 0xFF);
        chips_69000_bitblt_write(chips, (val >> 8) & 0xFF);
        return;
    }
    addr &= 0xFFF;
    switch (addr & 0xFFF) {
        default:
            chips_69000_writeb_mmio(addr, val, chips);
            chips_69000_writeb_mmio(addr + 1, val >> 8, chips);
            break;
    }
}

void
chips_69000_writel_mmio(uint32_t addr, uint32_t val, chips_69000_t* chips)
{
    if (addr & 0x10000) {
        if ((chips->bitblt_running.bitblt.bitblt_control & (1 << 12))) {
            //pclog("BitBLT mono 0x%08X\n", val);
        }
        chips_69000_bitblt_write(chips, val & 0xFF);
        chips_69000_bitblt_write(chips, (val >> 8) & 0xFF);
        chips_69000_bitblt_write(chips, (val >> 16) & 0xFF);
        chips_69000_bitblt_write(chips, (val >> 24) & 0xFF);
        return;
    }
    addr &= 0xFFF;
    switch (addr & 0xFFF) {
        default:
            chips_69000_writew_mmio(addr, val, chips);
            chips_69000_writew_mmio(addr + 2, val >> 16, chips);
            break;
    }
}

/* The linear frame buffer. XR40 bit 1 clear: addresses wrap at 256 KB (new core). */
static inline uint32_t
chips_lin_addr(const chips_69000_t *chips, uint32_t addr)
{
    return addr & ((chips->core && !(chips->ext_regs[0x40] & 0x02)) ? (chips->svga.vram_mask & 0x3ffff) : chips->svga.vram_mask);
}

static uint8_t
chips_lin_readb(chips_69000_t *chips, uint32_t addr)
{
    addr = chips_lin_addr(chips, addr);
    if (!chips->core)
        return svga_readb_linear(addr, &chips->svga);
    cycles -= video_timing_get(&chips->svga.timing)->read_b;
    return vgacore_read_at(&chips->svga, addr);
}

static uint16_t
chips_lin_readw(chips_69000_t *chips, uint32_t addr)
{
    addr = chips_lin_addr(chips, addr);
    if (!chips->core)
        return svga_readw_linear(addr, &chips->svga);
    cycles -= video_timing_get(&chips->svga.timing)->read_w;
    return vgacore_read_at(&chips->svga, addr) | (vgacore_read_at(&chips->svga, addr + 1) << 8);
}

static uint32_t
chips_lin_readl(chips_69000_t *chips, uint32_t addr)
{
    addr = chips_lin_addr(chips, addr);
    if (!chips->core)
        return svga_readl_linear(addr, &chips->svga);
    cycles -= video_timing_get(&chips->svga.timing)->read_l;
    return vgacore_readl_at(&chips->svga, addr);
}

static void
chips_lin_writeb(chips_69000_t *chips, uint32_t addr, uint8_t val)
{
    addr = chips_lin_addr(chips, addr);
    if (chips->core) {
        cycles -= video_timing_get(&chips->svga.timing)->write_b;
        vgacore_write_at(&chips->svga, addr, val);
    } else
        svga_writeb_linear(addr, val, &chips->svga);
}

static void
chips_lin_writew(chips_69000_t *chips, uint32_t addr, uint16_t val)
{
    addr = chips_lin_addr(chips, addr);
    if (chips->core) {
        cycles -= video_timing_get(&chips->svga.timing)->write_w;
        vgacore_writew_at(&chips->svga, addr, val);
    } else
        svga_writew_linear(addr, val, &chips->svga);
}

static void
chips_lin_writel(chips_69000_t *chips, uint32_t addr, uint32_t val)
{
    addr = chips_lin_addr(chips, addr);
    if (chips->core) {
        cycles -= video_timing_get(&chips->svga.timing)->write_l;
        vgacore_writel_at(&chips->svga, addr, val);
    } else
        svga_writel_linear(addr, val, &chips->svga);
}

uint8_t
chips_69000_readb_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    chips_69000_t  *chips  = (chips_69000_t *) svga->priv;

    addr -= chips->linear_mapping.base; /* the VL-Bus 65550's space may start at 8 MB */

    if (addr & 0x400000)
        return chips_69000_readb_mmio(addr, chips);

    return chips_lin_readb(chips, addr);
}

uint16_t
chips_69000_readw_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    chips_69000_t  *chips  = (chips_69000_t *) svga->priv;

    addr -= chips->linear_mapping.base; /* the VL-Bus 65550's space may start at 8 MB */

    if (addr & 0x800000) {
        if (addr & 0x400000)
            return bswap16(chips_69000_readw_mmio(addr, chips));

        return bswap16(chips_lin_readw(chips, addr));
    }

    if (addr & 0x400000)
        return chips_69000_readw_mmio(addr, chips);

    return chips_lin_readw(chips, addr);
}

uint32_t
chips_69000_readl_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    chips_69000_t  *chips  = (chips_69000_t *) svga->priv;

    addr -= chips->linear_mapping.base; /* the VL-Bus 65550's space may start at 8 MB */

    if (addr & 0x800000) {
        if (addr & 0x400000)
            return bswap32(chips_69000_readl_mmio(addr, chips));

        return bswap32(chips_lin_readl(chips, addr));
    }

    if (addr & 0x400000)
        return chips_69000_readl_mmio(addr, chips);

    return chips_lin_readl(chips, addr);
}

void
chips_69000_writeb_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    chips_69000_t  *chips  = (chips_69000_t *) svga->priv;

    addr -= chips->linear_mapping.base; /* the VL-Bus 65550's space may start at 8 MB */

    if (addr & 0x400000)
        return chips_69000_writeb_mmio(addr, val, chips);

    chips_lin_writeb(chips, addr, val);
}

void
chips_69000_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    chips_69000_t  *chips  = (chips_69000_t *) svga->priv;

    addr -= chips->linear_mapping.base; /* the VL-Bus 65550's space may start at 8 MB */

    if (addr & 0x800000)
        val = bswap16(val);

    if (addr & 0x400000)
        return chips_69000_writew_mmio(addr, val, chips);

    chips_lin_writew(chips, addr, val);
}

void
chips_69000_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    chips_69000_t  *chips  = (chips_69000_t *) svga->priv;

    addr -= chips->linear_mapping.base; /* the VL-Bus 65550's space may start at 8 MB */

    if (addr & 0x800000)
        val = bswap32(val);

    if (addr & 0x400000)
        return chips_69000_writel_mmio(addr, val, chips);

    chips_lin_writel(chips, addr, val);
}

void
chips_69000_vblank_start(svga_t *svga)
{
    chips_69000_t  *chips  = (chips_69000_t *) svga->priv;
    uint8_t        mr20   = chips->mm_regs[0x20];

    chips->mem_regs[1] |= 1 << 14;
    if (chips->core)
        chips_core_vsync(chips);
    chips->svga.crtc[0x40] &= ~0x80;

    /* Double buffered playback switches buffers on VSYNC. */
    if (mr20 & 0x20) {
        if (mr20 & 0x08)
            chips->overlay.cur_buffer ^= 1;
        else if (mr20 & 0x04)
            chips->overlay.cur_buffer = !!(mr20 & 0x10);
        chips_69000_update_overlay(chips);
    }

    chips_69000_interrupt(chips);
}

static inline uint32_t
chips_69000_yuv_to_rgb(int y, int u, int v)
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

/* Does the graphics pixel at this position match the overlay colour key? */
static inline int
chips_69000_overlay_key_match(chips_69000_t* chips, uint32_t gfx_ma, int x)
{
    const svga_t  *svga = &chips->svga;
    const uint8_t *mr   = chips->mm_regs;
    const uint8_t *vram = svga->vram;
    uint32_t       mask = svga->vram_display_mask;
    uint32_t       key  = (mr[0x3d] << 16) | (mr[0x3e] << 8) | mr[0x3f];
    uint32_t       kmsk = (mr[0x40] << 16) | (mr[0x41] << 8) | mr[0x42];
    uint32_t       val;
    uint32_t       pix;

    switch (svga->bpp) {
        case 15:
            gfx_ma += x << 1;
            pix = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8);
            val = ((pix & 0x7c00) << 9) | ((pix & 0x03e0) << 6) | ((pix & 0x001f) << 3);
            /* The 16-bit overlay key is the otherwise unused top bit of the pixel. */
            if (mr[0x3c] & 0x40)
                val |= pix >> 15;
            break;
        case 16:
            gfx_ma += x << 1;
            pix = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8);
            val = ((pix & 0xf800) << 8) | ((pix & 0x07e0) << 5) | ((pix & 0x001f) << 3);
            if (mr[0x3c] & 0x40)
                val = (val & ~1) | ((val >> 15) & 1);
            break;
        case 24:
            gfx_ma += x * 3;
            val = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8) | (vram[(gfx_ma + 2) & mask] << 16);
            if (mr[0x3c] & 0x40)
                val = (val & ~1) | ((val >> 15) & 1);
            break;
        case 32:
            gfx_ma += x << 2;
            val = vram[gfx_ma & mask] | (vram[(gfx_ma + 1) & mask] << 8) | (vram[(gfx_ma + 2) & mask] << 16);
            if (mr[0x3c] & 0x40)
                val = (val & ~1) | ((val >> 15) & 1);
            break;
        default:
            /* Indexed modes carry the colour index on the blue channel. */
            if (chips->ov_idx != NULL)
                val = chips->ov_idx[x] & 0xff;
            else
                val = vram[(gfx_ma + x) & mask];
            break;
    }

    return !((val ^ key) & ~kmsk & 0xffffff);
}

/* Fetch one playback pixel as RGB. */
static inline uint32_t
chips_69000_overlay_pixel(chips_69000_t* chips, uint32_t line, int sx)
{
    const svga_t  *svga = &chips->svga;
    const uint8_t *mr   = chips->mm_regs;
    const uint8_t *vram = svga->vram;
    uint32_t       pa;
    int            y, u, v;

    if (sx >= chips->overlay.src_width)
        sx = chips->overlay.src_width - 1;
    pa = (mr[0x1e] & 0x01) ? (line - (sx << 1)) : (line + (sx << 1));

    if (mr[0x1f] & 0x08) {
        uint16_t pix = vram[pa & svga->vram_mask] | (vram[(pa + 1) & svga->vram_mask] << 8);

        if (mr[0x1f] & 0x01)
            return video_15to32[pix & 0x7fff];

        return video_16to32[pix];
    }

    /* YUV 4:2:2, stored as Y0 U Y1 V. */
    y = vram[pa & svga->vram_mask];
    pa &= ~3;
    u = vram[(pa + 1) & svga->vram_mask];
    v = vram[(pa + 3) & svga->vram_mask];
    if (mr[0x1f] & 0x01) {
        int t = u;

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

    return chips_69000_yuv_to_rgb(y, u, v);
}

/* Mix two RGB pixels, frac of 256 towards the second. */
static inline uint32_t
chips_69000_overlay_mix(uint32_t a, uint32_t b, uint32_t frac)
{
    uint32_t rb = ((a & 0xff00ff) * (256 - frac) + (b & 0xff00ff) * frac) >> 8;
    uint32_t g  = ((a & 0x00ff00) * (256 - frac) + (b & 0x00ff00) * frac) >> 8;

    return (rb & 0xff00ff) | (g & 0x00ff00);
}

/* The overlay on one line of hdisp pixels at p; gfx_ma is where its graphics start, for the
   colour key, and addr and pitch the playback memory's as latched for the frame. */
static void
chips_69000_overlay_line(chips_69000_t *chips, uint32_t *p, uint32_t gfx_ma, int line, int hdisp, int interlace,
                         uint32_t addr, uint32_t pitch)
{
    const uint8_t *mr       = chips->mm_regs;
    int            x_start  = chips->overlay.x_start;
    int            x_end    = chips->overlay.x_end;
    int            keyed    = mr[0x3c] & 0x02;
    int            h_interp = mr[0x1f] & 0x20;
    int            v_interp = mr[0x1f] & 0x80;
    uint32_t       h_acc    = 0;
    uint32_t       v_pos;
    uint32_t       v_frac;
    uint32_t       src;
    uint32_t       next;
    uint32_t       c;
    int            idx;

    if (chips->overlay.video && (line >= chips->overlay.y_top) && (line <= chips->overlay.y_bottom)) {
        idx = line - chips->overlay.y_top;
        /* Interlaced playback shows the alternate source lines in each field, otherwise
           both fields show the same ones. */
        if (interlace && !(mr[0x1e] & 0x10))
            idx >>= 1;

        v_pos  = idx * chips->overlay.v_step;
        v_frac = v_pos & 0xff;
        if (mr[0x1e] & 0x02) {
            src  = addr - (v_pos >> 8) * pitch;
            next = src - pitch;
        } else {
            src  = addr + (v_pos >> 8) * pitch;
            next = src + pitch;
        }
        /* Do not interpolate past the last line of the window. */
        if (line == chips->overlay.y_bottom)
            next = src;

        if (x_start < 0) {
            h_acc   = -x_start * chips->overlay.h_step;
            x_start = 0;
        }
        if (x_end >= hdisp)
            x_end = hdisp - 1;

        for (int x = x_start; x <= x_end; x++, h_acc += chips->overlay.h_step) {
            int sx = h_acc >> 8;

            if (keyed && !chips_69000_overlay_key_match(chips, gfx_ma, x))
                continue;

            c = chips_69000_overlay_pixel(chips, src, sx);
            if (h_interp && (h_acc & 0xff))
                c = chips_69000_overlay_mix(c, chips_69000_overlay_pixel(chips, src, sx + 1), h_acc & 0xff);

            if (v_interp) {
                uint32_t n = chips_69000_overlay_pixel(chips, next, sx);

                if (h_interp && (h_acc & 0xff))
                    n = chips_69000_overlay_mix(n, chips_69000_overlay_pixel(chips, next, sx + 1), h_acc & 0xff);

                /* Running average blends lines equally, de-blocking by position. */
                c = chips_69000_overlay_mix(c, n, (mr[0x1f] & 0x40) ? 0x80 : v_frac);
            }

            /* XR82 bit 2: the video goes through the palette (its gamma). */
            if (chips->ext_regs[0x82] & 0x04) {
                const uint32_t *pal = chips->svga.pallook;

                c = (pal[(c >> 16) & 0xff] & 0xff0000) | (pal[(c >> 8) & 0xff] & 0x00ff00) | (pal[c & 0xff] & 0x0000ff);
            }

            p[x] = c;
        }
    }

    if (mr[0x3c] & 0x80) {
        /* Bit 0 of each colour is forced to 0 at the output, hiding a key in it. */
        for (int x = 0; x < hdisp; x++)
            p[x] &= 0xfefefe;
    }
}

static void
chips_69000_overlay_draw(svga_t *svga, int displine)
{
    chips_69000_overlay_line((chips_69000_t *) svga->priv, &svga->monitor->target_buffer->line[displine][svga->x_add],
                             svga->memaddr_backup, svga->displine, svga->hdisp, svga->interlace,
                             svga->overlay_latch.addr, svga->overlay_latch.pitch);
}

static void
chips_69000_hwcursor_draw_64x64(svga_t *svga, int displine)
{
    chips_69000_t    *chips  = (chips_69000_t *) svga->priv;
    uint64_t          dat[2];
    int               offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;

    dat[1] = bswap64(*(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr]));
    dat[0] = bswap64(*(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr + 8]));
    svga->hwcursor_latch.addr += 16;

    for (uint8_t x = 0; x < 64; x++) {
        if (!(dat[1] & (1ULL << 63)))
            svga->monitor->target_buffer->line[displine][(offset + svga->x_add) & 2047] = (dat[0] & (1ULL << 63)) ? svga_lookup_lut_ram(svga, chips->cursor_pallook[5]) : svga_lookup_lut_ram(svga, chips->cursor_pallook[4]);
        else if (dat[0] & (1ULL << 63))
            svga->monitor->target_buffer->line[displine][(offset + svga->x_add) & 2047] ^= 0xffffff;

        offset++;
        dat[0] <<= 1;
        dat[1] <<= 1;
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;
}

static void
chips_69000_hwcursor_draw(svga_t *svga, int displine)
{
    chips_69000_t    *chips  = (chips_69000_t *) svga->priv;
    uint64_t          dat[2];
    int               offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;

    if ((chips->ext_regs[0xa0] & 7) == 0b101)
        return chips_69000_hwcursor_draw_64x64(svga, displine);

    if (svga->interlace) {
        dat[1] = bswap64(*(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr]));
        dat[0] = bswap64(*(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr + 8]));
        svga->hwcursor_latch.addr += 16;
        if (svga->hwcursor_oddeven) {
            dat[1] <<= 32ULL;
            dat[0] <<= 32ULL;
        }
        for (uint8_t x = 0; x < 32; x++) {
            if (!(dat[1] & (1ULL << 63)))
                svga->monitor->target_buffer->line[displine & 2047][(offset + svga->x_add) & 2047] = (dat[0] & (1ULL << 63)) ? svga_lookup_lut_ram(svga, chips->cursor_pallook[5]) : svga_lookup_lut_ram(svga, chips->cursor_pallook[4]);
            else if (dat[0] & (1ULL << 63))
                svga->monitor->target_buffer->line[displine & 2047][(offset + svga->x_add) & 2047] ^= 0xffffff;

            offset++;
            dat[0] <<= 1;
            dat[1] <<= 1;
        }
        return;
    }

    if ((svga->hwcursor_on & 1)) {
        dat[1] = bswap64(*(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr - 16]));
        dat[0] = bswap64(*(uint64_t *) (&svga->vram[(svga->hwcursor_latch.addr - 16) + 8]));
        dat[1] <<= 32ULL;
        dat[0] <<= 32ULL;
    }
    else {
        dat[1] = bswap64(*(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr]));
        dat[0] = bswap64(*(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr + 8]));
        svga->hwcursor_latch.addr += 16;
    }

    for (uint8_t x = 0; x < 32; x++) {
        if (!(dat[1] & (1ULL << 63)))
            svga->monitor->target_buffer->line[displine & 2047][(offset + svga->x_add) & 2047] = (dat[0] & (1ULL << 63)) ? svga_lookup_lut_ram(svga, chips->cursor_pallook[5]) : svga_lookup_lut_ram(svga, chips->cursor_pallook[4]);
        else if (dat[0] & (1ULL << 63))
            svga->monitor->target_buffer->line[displine & 2047][(offset + svga->x_add) & 2047] ^= 0xffffff;

        offset++;
        dat[0] <<= 1;
        dat[1] <<= 1;
    }
}

static float
chips_69000_getclock(int clock, void *priv)
{
    const chips_69000_t *chips = (chips_69000_t *) priv;

    if (clock == 0)
        return 25175000.0;
    if (clock == 1)
        return 28322000.0;

    int m  = chips->ext_regs[0xc8];
    int n  = chips->ext_regs[0xc9];
    int pl = ((chips->ext_regs[0xcb] >> 4) & 7);

    float fvco = 14318181.0 * ((float)(m + 2) / (float)(n + 2));
    if (!(chips->ext_regs[0xcb] & 4))
        fvco *= 4.0;
    float fo   = fvco / (float)(1 << pl);

    return fo;
}

uint32_t
chips_69000_conv_16to32(svga_t* svga, uint16_t color, uint8_t bpp)
{
    uint32_t ret = 0x00000000;

    if (svga->lut_map) {
        /* Each field indexes the palette widened by repeating its top bits,
           as on the core (hicolor_lut in chips_core_timing()). */
        const uint32_t *pal = svga->pallook;
        const uint32_t  b5  = color & 0x1f;
        const uint32_t  r5  = (color >> ((bpp == 15) ? 10 : 11)) & 0x1f;
        const uint32_t  gi  = (bpp == 15) ? (((color >> 2) & 0xf8) | ((color >> 7) & 0x07)) :
                                            (((color >> 3) & 0xfc) | ((color >> 9) & 0x03));

        ret = (((bpp == 15) ? video_15to32[color] : video_16to32[color]) & 0xff000000) |
              (pal[(r5 << 3) | (r5 >> 2)] & 0xff0000) | (pal[gi] & 0x00ff00) | (pal[(b5 << 3) | (b5 >> 2)] & 0x0000ff);
    } else
        ret = (bpp == 15) ? video_15to32[color] : video_16to32[color];

    return ret;
}

static int
chips_69000_line_compare(svga_t* svga)
{
    const chips_69000_t *chips = (chips_69000_t *) svga->priv;
    if (chips->ext_regs[0x81] & 0xF) {
        return 0;
    }

    return 1;
}

/* ---- The new VGA core ----------------------------------------------------------- */

/* A monochrome CRTC address was moved to the colour one (and back) for the switches on it:
   the core decodes the one the guest used. */
static inline uint16_t
chips_core_port(const chips_69000_t *chips, uint16_t addr)
{
    if (chips_69000_mono_port(addr) && !(chips->svga.miscout & 1))
        addr ^= 0x60;
    return addr;
}

static uint8_t
chips_vga_port_in(chips_69000_t *chips, uint16_t addr)
{
    if (chips->core)
        return vgacore_in(chips_core_port(chips, addr), &chips->svga);
    return svga_in(addr, &chips->svga);
}

/* XR0E's 64 KB page, and XR40 bit 1: clear, every address wraps at 256 KB. */
static void
chips_core_set_banks(chips_69000_t *chips)
{
    svga_t  *svga = &chips->svga;
    /* XR40 bit 1's wrap at 256 KB leaves the pages alone: the 65550's and 65554's BIOSes
       size their memory through them with that bit clear. */
    uint32_t page = (chips->ext_regs[0x0a] & 0x01) ? (chips->ext_regs[0x0e] & 0x7f) : 0;

    svga->read_bank = svga->write_bank = page << 16;
}

/* The start address. In the extended modes (XR09 bit 0) CR40 bit 7 hands a new one over at the
   next vertical sync; without it the display keeps the one it has. The core takes CR0C and CR0D
   there at every one, so it is given what those lack. */
static void
chips_core_start(chips_69000_t *chips)
{
    const uint8_t *cr = chips->svga.crtc;
    vgacore_t     *c  = (vgacore_t *) chips->svga.vgacore;
    const uint32_t lo = ((uint32_t) cr[0x0c] << 8) | cr[0x0d];

    if (c == NULL)
        return;
    if (!(chips->ext_regs[0x09] & 0x01))
        chips->start_held = lo;
    else if (cr[0x40] & 0x80)
        chips->start_held = lo | ((uint32_t) (cr[0x40] & 0x0f) << 16);
    c->ext.start_add = (int) chips->start_held - (int) lo;
}

/* The panel path, where it cuts the picture (see chips_69000_recalctimings()). */
static int
chips_core_panel(const chips_69000_t *chips)
{
    return (chips->ext_regs[0x09] & 0x01) && (chips->flat_panel_regs[0x01] & 0x02) && (chips->chip == CHIPS_69000);
}

static double
chips_core_clock(svga_t *svga, int sel)
{
    chips_69000_t *chips = (chips_69000_t *) svga->priv;

    if (chips_core_panel(chips))
        sel = (chips->flat_panel_regs[0x03] >> 2) & 3;
    return chips_69000_getclock(sel, chips);
}

static void
chips_core_timing(svga_t *svga)
{
    chips_69000_t *chips = (chips_69000_t *) svga->priv;
    vgacore_t     *c     = (vgacore_t *) svga->vgacore;
    const uint8_t *xr    = chips->ext_regs;
    const uint8_t *cr    = svga->crtc;
    const uint8_t *fr    = chips->flat_panel_regs;
    const int      mode  = xr[0x81] & 0x0f;

    /* Horizontal or vertical sync held still: the monitor sleeps. */
    svga->dpms = ((xr[0x61] & 0x08) && !(xr[0x61] & 0x04)) || ((xr[0x61] & 0x02) && !(xr[0x61] & 0x01));

    /* XR0A bit 2: packed pixels whatever the sequencer says. Bits 0 and 1, the paged window
       and the linear one, address chained memory in its own order: the BIOSes' VBE modes set
       bit 0 alone while they draw, the Windows drivers bit 1 alone. */
    if (xr[0x0a] & 0x03)
        c->flags |= VGACORE_PACKED_C4;
    else
        c->flags &= ~VGACORE_PACKED_C4;
    if (xr[0x0a] & 0x04) {
        c->flags |= VGACORE_PACKED_C4;
        c->ext.chain4 = 1;
    }
    if (!(xr[0x40] & 0x02))
        c->ext.ma_mask = 0xffff; /* 256 KB */
    if (xr[0x81] & 0x10)
        c->htotal -= 5; /* no delay against the syncs: the register is the count */
    svga->bpp = 8;

    if (xr[0x09] & 0x01) {
        /* CR30 to CR33 in place of the bits in CR07 and CR09. */
        c->vtotal       = (cr[0x06] | ((cr[0x30] & 0x0f) << 8)) + 2;
        c->vdispend     = (cr[0x12] | ((cr[0x31] & 0x0f) << 8)) + 1;
        c->vsync_start  = cr[0x10] | ((cr[0x32] & 0x0f) << 8);
        c->vblank_start = cr[0x15] | ((cr[0x33] & 0x0f) << 8);
        c->ext.row_hi   = (cr[0x41] & 0x0f) << 8;
        if ((chips->chip == CHIPS_69000) || (chips->chip == CHIPS_69030)) {
            /* CR38 and CR3C are the 69000's: the 65550 and 65554 have the VGA's bits, and
               their BIOSes leave CR3C at 0. */
            if (cr[0x38] & 0x01)
                c->htotal += 0x100;
            c->hblank_end      = (cr[0x03] & 0x1f) | ((cr[0x05] & 0x80) >> 2) | (cr[0x3c] & 0xc0);
            c->hblank_end_mask = 0xff;
        }

        if (cr[0x70] & 0x80) {
            /* Interlaced: the registers count the lines of a frame, the core those of a field. */
            int len = (c->vsync_end - c->vsync_start) & 0x0f;

            if (!len)
                len = 16;
            c->ext.ilace = 1;
            c->vtotal >>= 1;
            c->vdispend >>= 1;
            c->vsync_start >>= 1;
            c->vsync_end = (c->vsync_start + ((len + 1) >> 1)) & 0x0f;
            c->vblank_start >>= 1;
            c->vblank_end >>= 1;
            c->vblank_end_mask >>= 1;
        }

        switch (mode) {
            case 0x02:
                c->ext.pix8 = 1;
                break;
            case 0x04:
                c->ext.pix8    = 3;
                c->ext.hicolor = svga->bpp = 15;
                break;
            case 0x05:
                c->ext.pix8    = 3;
                c->ext.hicolor = svga->bpp = 16;
                break;
            case 0x06:
                c->ext.pix8    = 3;
                c->ext.hicolor = svga->bpp = 24;
                break;
            case 0x07:
                c->ext.pix8    = 3;
                c->ext.hicolor = svga->bpp = 32;
                break;
            default:
                break;
        }
        /* XR82 bit 3: high colour through the palette. A 15/16 bpp field
           indexes it widened by repeating its top bits, as the i740's: C&T's
           Win98 driver 6.2.4 sets the bit and loads a 64-step ramp whose last
           step is FCh-FFh, which F8h (white's red and blue as top bits
           alone) falls short of. */
        c->ext.hicolor_lut = (c->ext.hicolor && (xr[0x82] & 0x08)) ? 2 : 0;

        if (chips_core_panel(chips)) {
            const int w = (fr[0x20] | ((fr[0x25] & 0x0f) << 8)) + 1;
            int       h = (fr[0x30] | ((fr[0x35] & 0x0f) << 8)) + 1;

            if (c->ext.ilace)
                h >>= 1;
            if (c->hdispend > w) {
                c->hdispend = w;
                if (c->hblank_start > w)
                    c->hblank_start = w;
            }
            if (c->vdispend > h) {
                c->vdispend = h;
                if (c->vblank_start >= h)
                    c->vblank_start = h - 1;
            }
        }
    }
    {
        const double hz = chips_65550_panel_clock(chips, (double) c->htotal * (c->dots * c->dot_div) * c->vtotal);

        if (hz > 0.0)
            svga->clock = (cpuclock * (double) (1ULL << 32)) / hz;
    }
    if (mode)
        c->line_compare = 0xffff; /* the VGA's split screen is not in the extended pipeline */

    c->ext.own_border = !!(xr[0x80] & 0x02);
    c->ext.border_rgb = chips_core_cursor_rgb(chips, 6);

    chips_core_set_banks(chips);
    chips_core_start(chips);
    chips_69000_update_overlay(chips);
}

/* The position registers (A4h to A7h, ACh to AFh) count once all four were written in order. */
static void
chips_core_cursor_write(chips_69000_t *chips, uint8_t index)
{
    const int n = !!(index & 0x08);
    const int r = index & 0x07;

    if (r < 4)
        return;
    if (r == 4)
        chips->cur_pos[n] = 1;
    else
        chips->cur_pos[n] = (chips->cur_pos[n] == (r - 4)) ? (r - 3) : 0;
    if (chips->cur_pos[n] == 4) {
        chips->cur_pos[n] = 0;
        chips->cur_new[n] = 1;
    }
}

/* The start of vertical sync. */
static void
chips_core_vsync(chips_69000_t *chips)
{
    vgacore_t     *c = (vgacore_t *) chips->svga.vgacore;
    const uint8_t *xr;
    int            half;
    int            at;

    /* The cursors' addresses and positions change over. */
    for (int n = 0; n < 2; n++) {
        xr = &chips->ext_regs[0xa0 + (n << 3)];
        chips->cur[n][2] = xr[2];
        chips->cur[n][3] = xr[3];
        if (chips->cur_new[n]) {
            chips->cur_new[n] = 0;
            memcpy(&chips->cur[n][4], &xr[4], 4);
        }
    }

    /* FR19: the blink rates, in vertical syncs. */
    half = (chips->flat_panel_regs[0x19] & 0x3f) + 1;
    c->cursor_blink_on = !((c->frame / half) & 1);
    if (chips->flat_panel_regs[0x19] & 0xc0) {
        at               = (c->frame % (half << 2)) / half; /* quarter of the period */
        c->attr_blink_on = at < (chips->flat_panel_regs[0x19] >> 6);
    } else
        c->attr_blink_on = c->cursor_blink_on;
}

/* One of the cursor colours: 4 to 7 are cursor 1's, 0 to 3 cursor 2's. */
static uint32_t
chips_core_cursor_rgb(const chips_69000_t *chips, int i)
{
    const rgb_t *p = &chips->cursor_palette[i];

    if (chips->svga.ramdac_type == RAMDAC_8BIT)
        return makecol32(p->r, p->g, p->b);
    return makecol32(video_6to8[p->r & 0x3f], video_6to8[p->g & 0x3f], video_6to8[p->b & 0x3f]);
}

/* XR80 bit 1: the border's colour is cursor 1's colour 2 (position 6), not AR11. */
static void
chips_core_border(chips_69000_t *chips)
{
    vgacore_set_border(&chips->svga, !!(chips->ext_regs[0x80] & 0x02), chips_core_cursor_rgb(chips, 6));
}

/* A cursor on a line of the picture: is it there, and draw it. */
static int
chips_core_cursor(chips_69000_t *chips, int n, int line, int draw)
{
    svga_t        *svga = &chips->svga;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    const uint8_t *xr   = &chips->ext_regs[0xa0 + (n << 3)];
    const uint8_t *cur  = chips->cur[n];
    const int      mode = xr[0] & 0x07;
    const int      col  = n ? 0 : 4;
    const int      dpc  = c->dots * c->dot_div;
    const int      size = (mode == 1) ? 32 : (((mode == 2) || (mode == 3)) ? 128 : 64);
    int            h    = (xr[0] & 0x08) ? ((xr[1] + 1) << 2) : size;
    int            x    = cur[4] | ((cur[5] & 0x07) << 8);
    int            y    = cur[6] | ((cur[7] & 0x07) << 8);
    uint32_t       rgb[4];
    uint32_t       a;

    if ((mode == 0) || (mode == 7) || (!n && !(chips->ext_regs[0x80] & 0x10)))
        return 0;
    if ((xr[0] & 0x80) && !c->cursor_blink_on)
        return 0;
    if (cur[5] & 0x80)
        x = -x;
    if (cur[7] & 0x80)
        y = -y;
    if (!(xr[0] & 0x10)) {
        /* From the corner of the border. */
        x -= c->act_x * c->out_div / c->dot_div;
        y -= c->act_y;
    }
    y = line - y;
    if ((y < 0) || (y >= h))
        return 0;
    if (!draw)
        return 1;

    a = ((uint32_t) cur[2] << 8) | ((uint32_t) (cur[3] & 0x3f) << 16);
    if (mode == 1)
        a += ((y >> 1) << 4) + ((y & 1) << 2); /* two rows' first planes, then their second ones */
    else
        a += (uint32_t) y << 4;
    for (int i = 0; i < 4; i++)
        rgb[i] = chips_core_cursor_rgb(chips, col + i);

    for (int px = 0; px < size; px++) {
        const uint32_t at = a + (px >> 3);
        const int      sh = 7 - (px & 7);
        const int      p0 = (svga->vram[at & svga->vram_mask] >> sh) & 1;
        int            idx;

        if (size == 128) {
            if (!p0 && (mode == 3))
                continue;
            idx = (mode == 3) ? 2 : (2 + p0);
        } else {
            idx = (p0 << 1) | ((svga->vram[(at + 8) & svga->vram_mask] >> sh) & 1);
            if ((idx == 2) && (mode != 6))
                continue;
        }
        if ((x + px) < 0)
            continue;
        for (int d = (x + px) * c->dot_div; d < ((x + px + 1) * c->dot_div); d++) {
            uint32_t *o = vgacore_char_cell(svga, d / dpc);

            if (o == NULL)
                break;
            o += d % dpc;
            *o = ((idx == 3) && ((mode == 1) || (mode == 5))) ? (*o ^ 0xffffff) : rgb[idx];
        }
    }
    return 1;
}

/* What goes over the graphics: the video window (MR registers), then the cursors. */
static int
chips_core_pointer(svga_t *svga, int line, int draw)
{
    chips_69000_t *chips = (chips_69000_t *) svga->priv;
    vgacore_t     *c     = (vgacore_t *) svga->vgacore;
    const uint8_t *mr    = chips->mm_regs;
    const int      hdisp = c->hdispend * c->dots * c->dot_div;
    const int      first = (chips->overlay.y_top < 0) ? 0 : chips->overlay.y_top;
    const int      video = chips->overlay.video && (line >= first) && (line <= chips->overlay.y_bottom);
    uint32_t      *o;
    int            ret = 0;

    if (video && !draw) {
        if (chips->ov_frame != c->frame) {
            chips->ov_frame = c->frame;
            chips->ov_addr  = svga->overlay.addr;
            chips->ov_pitch = svga->overlay.pitch;
        }
        c->keep_idx = (mr[0x3c] & 0x02) && !(chips->ext_regs[0x81] & 0x0f);
    } else if (!draw)
        c->keep_idx = 0;

    if (video || (mr[0x3c] & 0xa0)) {
        ret = 1;
        o   = draw ? vgacore_char_cell(svga, 0) : NULL;
        if (o != NULL) {
            int n = (int) (&c->line_buf[VGACORE_LINE_MAX] - o);

            if (n > hdisp)
                n = hdisp;
            if (mr[0x3c] & 0x20)
                memset(o, 0, n * sizeof(uint32_t)); /* MR3C bit 5 blanks both graphics and playback */
            else {
                chips->ov_idx = c->keep_idx ? &c->line_idx[o - c->line_buf] : NULL;
                chips_69000_overlay_line(chips, o, vgacore_char_addr(svga, 0) << 2, line, n, c->ext.ilace,
                                         chips->ov_addr, chips->ov_pitch);
                chips->ov_idx = NULL;
            }
        }
    }
    if (!(mr[0x3c] & 0x20)) {
        ret |= chips_core_cursor(chips, 1, line, draw);
        ret |= chips_core_cursor(chips, 0, line, draw);
    }
    return ret;
}

static void
chips_core_out(chips_69000_t *chips, uint16_t addr, uint8_t val)
{
    svga_t       *svga = &chips->svga;
    const uint8_t sr4  = svga->seqregs[4];
    const uint8_t idx  = svga->crtcreg;

    addr = chips_core_port(chips, addr);
    switch (addr) {
        case 0x3c0:
        case 0x3c1:
            if (chips->ext_regs[0x09] & 0x02) {
                /* The index at 3C0h, the data at 3C1h. */
                svga->attrff = addr & 1;
                vgacore_out(0x3c0, val, svga);
                svga->attrff = 0;
                return;
            }
            break;

        case 0x3b5:
        case 0x3d5:
            if (((addr & 0xfff0) == 0x3d0) != (svga->miscout & 1))
                return;
            if (idx <= 0x18) {
                vgacore_out(addr, val, svga);
                if ((idx == 0x0c) || (idx == 0x0d))
                    chips_core_start(chips);
                return;
            }
            if (svga->crtc[idx] == val)
                return;
            vgacore_catch_up(svga);
            svga->crtc[idx] = val;
            if (idx == 0x40)
                chips_core_start(chips);
            else if (((idx >= 0x30) && (idx <= 0x3f)) || (idx == 0x41) || (idx == 0x70))
                svga_recalctimings(svga);
            return;

        default:
            break;
    }
    vgacore_out(addr, val, svga);
    if (sr4 != svga->seqregs[4])
        chips_core_set_banks(chips);
}

static void
chips_core_init(chips_69000_t *chips)
{
    svga_t    *svga = &chips->svga;
    vgacore_t *c;

    vgacore_init(svga, chips->vlb ? 0 : VGACORE_NO_IRQ);
    c              = (vgacore_t *) svga->vgacore;
    c->clock_hz    = chips_core_clock;
    c->timing_hook = chips_core_timing;
    c->pointer     = chips_core_pointer;
    c->card        = chips;
    chips->ov_frame = -1;
    svga_recalctimings(svga);
}

static void
chips_69000_disable_handlers(chips_69000_t *chips)
{
    io_removehandler(0x03a0, 0x0040, chips_69000_in, NULL, NULL, chips_69000_out, NULL, NULL, chips);

    mem_mapping_disable(&chips->linear_mapping);
    mem_mapping_disable(&chips->svga.mapping);
    if (!chips->on_board)
        mem_mapping_disable(&chips->bios_rom.mapping);

    chips->linear_mapping.base = 0;

    /* Save all the mappings and the timers because they are part of linked lists. */
    chips->reset_state->linear_mapping   = chips->linear_mapping;
    chips->reset_state->svga.mapping     = chips->svga.mapping;
    chips->reset_state->bios_rom.mapping = chips->bios_rom.mapping;

    chips->reset_state->decrement_timer  = chips->decrement_timer;
    chips->reset_state->svga.timer       = chips->svga.timer;
    svga_reset_keep_attached(&chips->reset_state->svga, &chips->svga);
}

static void
chips_69000_reset(void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;

    if (chips->reset_state != NULL) {
        chips_69000_disable_handlers(chips);
        chips->reset_state->slot = chips->slot;

        *chips = *chips->reset_state;

        if (chips->core) {
            /* The core works out again what it keeps of the registers. */
            const int type = chips->svga.ramdac_type;

            chips->svga.ramdac_type = -1;
            vgacore_set_ramdac_type(&chips->svga, type);
            svga_recalctimings(&chips->svga);
        }

        if (chips->vlb)
            chips_65550_vlb_enable(chips);
    }
}

/* Debug dump for tests (debug_cmd "dev"): the XR, FR and CR registers and the
   timings worked out from them. */
static chips_69000_t *chips_debug;

static void
chips_69000_debug_hook(UNUSED(const char *args))
{
    const chips_69000_t *chips = chips_debug;
    char                 line[128];

    if (chips == NULL)
        return;
    for (int bank = 0; bank < 3; bank++) {
        const uint8_t *regs = (bank == 0) ? chips->ext_regs : ((bank == 1) ? chips->flat_panel_regs : chips->svga.crtc);
        const char    *name = (bank == 0) ? "XR" : ((bank == 1) ? "FR" : "CR");

        for (int row = 0; row < ((bank == 2) ? 0x80 : 0x100); row += 16) {
            int pos = sprintf(line, "%s%02X:", name, row);

            for (int i = 0; i < 16; i++)
                pos += sprintf(line + pos, " %02x", regs[row + i]);
            always_log("chips: %s\n", line);
        }
    }
    always_log("chips: misc %02x hdisp %d htotal %d dispend %d vtotal %d bpp %d rowoffset %d ma_latch %06x vram %d KB\n",
               chips->svga.miscout, chips->svga.hdisp, chips->svga.htotal, chips->svga.dispend, chips->svga.vtotal,
               chips->svga.bpp, chips->svga.rowoffset, chips->svga.memaddr_latch, chips->svga.vram_max >> 10);
    always_log("chips: SR %02x %02x %02x %02x %02x GR %02x %02x %02x %02x %02x %02x %02x %02x %02x "
               "AR10-14 %02x %02x %02x %02x %02x chain4 %d packed_chain4 %d lowres %d\n",
               chips->svga.seqregs[0], chips->svga.seqregs[1], chips->svga.seqregs[2], chips->svga.seqregs[3],
               chips->svga.seqregs[4], chips->svga.gdcreg[0], chips->svga.gdcreg[1], chips->svga.gdcreg[2],
               chips->svga.gdcreg[3], chips->svga.gdcreg[4], chips->svga.gdcreg[5], chips->svga.gdcreg[6],
               chips->svga.gdcreg[7], chips->svga.gdcreg[8], chips->svga.attrregs[0x10], chips->svga.attrregs[0x11],
               chips->svga.attrregs[0x12], chips->svga.attrregs[0x13], chips->svga.attrregs[0x14],
               chips->svga.chain4, chips->svga.packed_chain4, chips->svga.lowres);
}

static void *
chips_69000_init(const device_t *info)
{
    chips_69000_t *chips = calloc(1, sizeof(chips_69000_t));

    uint32_t vram_size;

    chips->chip    = (info->local >> 8) & 0xff;
    chips->on_board = !!(info->local & 1);
    if (chips->chip == CHIPS_65554) {
        /* External DRAM; the BIOS sizes it by where the banked window wraps (XR0E). */
        vram_size        = device_get_config_int("memory") << 20;
        chips->device_id = 0x00e4;
        chips->rev       = 0x00;
    } else if (chips->chip == CHIPS_65550) {
        /* External DRAM on a 32-bit bus, 1 or 2 MB, sized by the BIOS the same way.
           The data sheet leaves the revision open ("??h"). */
        vram_size        = device_get_config_int("memory") << 20;
        chips->device_id = 0x00e0;
        chips->rev       = 0x00;
        chips->vlb       = !!(info->local & CHIPS_LOCAL_VLB);
    } else if (chips->chip == CHIPS_69030) {
        vram_size        = 1 << 22; /* 4 MB embedded */
        chips->device_id = 0x0c30;
        chips->rev       = 0x61;
    } else {
        vram_size        = 1 << 21; /*2048kb*/
        chips->device_id = 0x00c0;
        chips->rev       = 0x62;
    }

    if (!chips->on_board) {
        /* The 69000 appears to have an odd VBIOS size; the 65554's is 32 KB. */
        if (chips->chip == CHIPS_65554)
            rom_init(&chips->bios_rom, ROM_STB_MONOCLE_65554, 0xc0000, 0x8000, 0x7fff, 0x0000, MEM_MAPPING_EXTERNAL);
        else if (chips->chip == CHIPS_65550)
            rom_init(&chips->bios_rom, ROM_CHIPS_65550, 0xc0000, 0x10000, 0xffff, 0x0000, MEM_MAPPING_EXTERNAL);
        else
            rom_init(&chips->bios_rom, ROM_CHIPS_69000, 0xc0000, 0x10000, 0xffff, 0x0000, MEM_MAPPING_EXTERNAL);
        mem_mapping_disable(&chips->bios_rom.mapping);
    }

    video_inform_card(&chips->svga.timing, chips->vlb ? &timing_chips_vlb : &timing_chips, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    chips->core = !vgacore_legacy_forced();
    svga_init(info, &chips->svga, chips, vram_size,
              chips->core ? NULL : chips_69000_recalctimings,
              chips_69000_in, chips_69000_out,
              chips->core ? NULL : chips_69000_hwcursor_draw,
              chips->core ? NULL : chips_69000_overlay_draw);

    /* Addresses past the DRAM wrap around; the 65554's BIOS sizes its memory by that. */
    if ((chips->chip == CHIPS_65554) || (chips->chip == CHIPS_65550))
        chips->svga.decode_mask = vram_size - 1;

    io_sethandler(0x03a0, 0x0040, chips_69000_in, NULL, NULL, chips_69000_out, NULL, NULL, chips);

    if (!chips->vlb)
        pci_add_card(chips->on_board ? PCI_ADD_VIDEO : PCI_ADD_NORMAL, chips_69000_pci_read, chips_69000_pci_write, chips, &chips->slot);

    chips->svga.bpp              = 8;
    chips->svga.miscout          = 1;
    chips->svga.vsync_callback   = chips_69000_vblank_start;
    chips->svga.getclock         = chips_69000_getclock;
    chips->svga.conv_16to32      = chips_69000_conv_16to32;
    chips->svga.line_compare     = chips_69000_line_compare;

    mem_mapping_add(&chips->linear_mapping, 0, 0, chips_69000_readb_linear, chips_69000_readw_linear, chips_69000_readl_linear, chips_69000_writeb_linear, chips_69000_writew_linear, chips_69000_writel_linear, NULL, MEM_MAPPING_EXTERNAL, chips);

    chips->quit            = 0;
    chips->engine_active   = 0;

    chips->svga.packed_chain4 = 1;

    timer_add(&chips->decrement_timer, chips_69000_decrement_timer, chips, 0);
    timer_on_auto(&chips->decrement_timer, 1000000. / 2000.);

    chips->i2c = i2c_gpio_init("ddc_chips_69000");
    chips->ddc = ddc_init(i2c_gpio_get_bus(chips->i2c));

    chips->flat_panel_regs[0x01] = 1;
    chips->flat_panel_regs[0x19] = 0x83;

    if (chips->core)
        chips_core_init(chips);

    chips->pci_conf_status = 0x00;
    chips->pci_rom_enable  = 0x00;
    chips->rom_addr        = 0x0000;
    chips->subsys_vid      = 0x102c;
    chips->subsys_pid      = chips->device_id;

    io_removehandler(0x03a0, 0x0040, chips_69000_in, NULL, NULL, chips_69000_out, NULL, NULL, chips);
    mem_mapping_disable(&chips->linear_mapping);
    mem_mapping_disable(&chips->svga.mapping);
    if (!chips->on_board)
        mem_mapping_disable(&chips->bios_rom.mapping);

    chips_debug = chips;
    debug_cmd_set_device_hook(chips_69000_debug_hook);

    chips->reset_state = malloc(sizeof(*chips->reset_state));
    *chips->reset_state = *chips;

    if (chips->vlb)
        chips_65550_vlb_enable(chips);

    return chips;
}

static int
chips_69000_available(void)
{
    return rom_present(ROM_CHIPS_69000);
}

static int
chips_65554_available(void)
{
    return rom_present(ROM_STB_MONOCLE_65554);
}

void
chips_69000_close(void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;

    chips->quit = 1;

    if (chips_debug == chips) {
        debug_cmd_set_device_hook(NULL);
        chips_debug = NULL;
    }
//    thread_set_event(chips->fifo_event);
 //   thread_wait(chips->accel_thread);
    ddc_close(chips->ddc);
    i2c_gpio_close(chips->i2c);
    vgacore_close(&chips->svga);
    svga_close(&chips->svga);

    free(chips->reset_state);

    free(chips);
}

void
chips_69000_speed_changed(void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;

    svga_recalctimings(&chips->svga);
}

void
chips_69000_force_redraw(void *priv)
{
    chips_69000_t *chips = (chips_69000_t *) priv;

    if (chips->core)
        vgacore_invalidate(&chips->svga);
    chips->svga.fullchange = chips->svga.monitor->mon_changeframecount;
}

const device_t chips_69000_device = {
    .name          = "Chips & Technologies B69000",
    .internal_name = "chips_69000",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = chips_69000_init,
    .close         = chips_69000_close,
    .reset         = chips_69000_reset,
    .available     = chips_69000_available,
    .speed_changed = chips_69000_speed_changed,
    .force_redraw  = chips_69000_force_redraw,
    .config        = NULL
};

const device_t chips_69000_onboard_device = {
    .name          = "Chips & Technologies B69000 On-Board",
    .internal_name = "chips_69000_onboard",
    .flags         = DEVICE_PCI,
    .local         = 1,
    .init          = chips_69000_init,
    .close         = chips_69000_close,
    .reset         = chips_69000_reset,
    .available     = chips_69000_available,
    .speed_changed = chips_69000_speed_changed,
    .force_redraw  = chips_69000_force_redraw,
    .config        = NULL
};

/* RadiSys Endura EM440: the system BIOS carries the 69030's video BIOS. */
const device_t chips_69030_onboard_device = {
    .name          = "Chips & Technologies 69030 On-Board",
    .internal_name = "chips_69030_onboard",
    .flags         = DEVICE_PCI,
    .local         = (CHIPS_69030 << 8) | 1,
    .init          = chips_69000_init,
    .close         = chips_69000_close,
    .reset         = chips_69000_reset,
    .available     = NULL,
    .speed_changed = chips_69000_speed_changed,
    .force_redraw  = chips_69000_force_redraw,
    .config        = NULL
};

static const device_config_t chips_65554_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t chips_65550_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static int
chips_65550_available(void)
{
    return rom_present(ROM_CHIPS_65550);
}

/* The 65550's PCI and VL-Bus cards both run CHIPS' 65550 BIOS 2.5.5 (a notebook BIOS:
   it runs the panel path and Beige shows the CRT timing, as on the 65554). */
const device_t chips_65550_pci_device = {
    .name          = "Chips & Technologies 65550 (PCI)",
    .internal_name = "chips_65550_pci",
    .flags         = DEVICE_PCI,
    .local         = CHIPS_65550 << 8,
    .init          = chips_69000_init,
    .close         = chips_69000_close,
    .reset         = chips_69000_reset,
    .available     = chips_65550_available,
    .speed_changed = chips_69000_speed_changed,
    .force_redraw  = chips_69000_force_redraw,
    .config        = chips_65550_config
};

const device_t chips_65550_vlb_device = {
    .name          = "Chips & Technologies 65550 (VLB)",
    .internal_name = "chips_65550_vlb",
    .flags         = DEVICE_VLB,
    .local         = (CHIPS_65550 << 8) | CHIPS_LOCAL_VLB,
    .init          = chips_69000_init,
    .close         = chips_69000_close,
    .reset         = chips_69000_reset,
    .available     = chips_65550_available,
    .speed_changed = chips_69000_speed_changed,
    .force_redraw  = chips_69000_force_redraw,
    .config        = chips_65550_config
};

const device_t chips_65554_device = {
    .name          = "Chips & Technologies 65554 (STB Monocle)",
    .internal_name = "chips_65554_stb_monocle",
    .flags         = DEVICE_PCI,
    .local         = CHIPS_65554 << 8,
    .init          = chips_69000_init,
    .close         = chips_69000_close,
    .reset         = chips_69000_reset,
    .available     = chips_65554_available,
    .speed_changed = chips_69000_speed_changed,
    .force_redraw  = chips_69000_force_redraw,
    .config        = chips_65554_config
};
