/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Voodoo Banshee and 3 specific emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *
 *          Copyright 2008-2020 Sarah Walker.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>
#include <wchar.h>
#include <math.h>
#ifdef __aarch64__
#    include <arm_neon.h>
#elif defined(__x86_64__)
#    include <tmmintrin.h>
#endif
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/machine.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/dma.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/plat.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>
#include <beige/vid_vpx3225.h>
#include <beige/vid_tv.h>
#include <beige/vid_xga.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_voodoo_common.h>
#include <beige/vid_voodoo_display.h>
#include <beige/vid_voodoo_fb.h>
#include <beige/vid_voodoo_fifo.h>
#include <beige/vid_voodoo_regs.h>
#include <beige/vid_voodoo_render.h>
#include <beige/vid_voodoo_gpu.h>
#include <beige/vid_voodoo_texture.h>

#define ROM_BANSHEE                 "roms/video/voodoo/Pci_sg.rom"
#define ROM_BANSHEE_AGP             "roms/video/voodoo/Agp_sg.rom"
#define ROM_CREATIVE_BANSHEE        "roms/video/voodoo/BlasterPCI.rom"
#define ROM_CREATIVE_BANSHEE_AGP    "roms/video/voodoo/BlasterAGP.rom"
#define ROM_QUANTUM3D_RAVEN         "roms/video/voodoo/RVPD0224.rom"
#define ROM_VOODOO3_1000            "roms/video/voodoo/1k11sg.rom"
#define ROM_VOODOO3_2000            "roms/video/voodoo/2k11sd.rom"
#define ROM_VOODOO3_3000            "roms/video/voodoo/3k12sd.rom"
#define ROM_VOODOO3_3500_AGP_NTSC   "roms/video/voodoo/35k05n.rom"
#define ROM_VOODOO3_3500_AGP_PAL    "roms/video/voodoo/35k05p.rom"
#define ROM_VOODOO3_3500_AGP_COMPAQ "roms/video/voodoo/V3_3500_AGP_SD_2.15.05_Compaq.rom"
#define ROM_VOODOO3_3500_SE_AGP     "roms/video/voodoo/V3_3500_AGP_SD_2.15.06_NTSC_Falcon_Northwest.rom"
#define ROM_VOODOO3_3500_SI_AGP     "roms/video/voodoo/V3_3500_AGP_SD_2.15.07_PAL_3500TV-SI.rom"
#define ROM_VELOCITY_100            "roms/video/voodoo/Velocity100.VBI"
#define ROM_VELOCITY_200            "roms/video/voodoo/Velocity200sg.rom"

static video_timings_t timing_banshee     = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 20, .read_w = 20, .read_l = 21 };
static video_timings_t timing_banshee_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 20, .read_w = 20, .read_l = 21 };

#ifdef CLAMP
#    undef CLAMP
#endif

static uint8_t vb_filter_v1_rb[256][256];
static uint8_t vb_filter_v1_g[256][256];

static uint8_t vb_filter_bx_rb[256][256];
static uint8_t vb_filter_bx_g[256][256];

enum {
    TYPE_BANSHEE = 0,
    TYPE_QUANTUM3D_RAVEN,
    TYPE_V3_1000,
    TYPE_V3_2000,
    TYPE_V3_3000,
    TYPE_V3_3500,
    TYPE_V3_3500_COMPAQ,
    TYPE_V3_3500_SI,
    TYPE_VELOCITY100,
    TYPE_VELOCITY200
};

/* A finished line of a video overlay, with what it was made from. */
typedef struct banshee_kept_line_t {
    uint32_t key[5];
    uint8_t  src[2][2048];
    uint32_t out[2048];
} banshee_kept_line_t;

typedef struct banshee_t {
    svga_t svga;

    rom_t bios_rom;

    uint8_t pci_regs[256];

    uint32_t memBaseAddr0;
    uint32_t memBaseAddr1;
    uint32_t ioBaseAddr;

    uint32_t agpInit0;
    uint32_t dramInit0, dramInit1;
    uint32_t lfbMemoryConfig;
    uint32_t miscInit0, miscInit1;
    uint32_t pciInit0;
    uint32_t vgaInit0, vgaInit1;

    uint32_t command_2d;
    uint32_t srcBaseAddr_2d;

    uint32_t pllCtrl0, pllCtrl1, pllCtrl2;

    uint32_t dacMode;
    int      dacAddr;

    uint32_t vidDesktopOverlayStride;
    uint32_t vidDesktopStartAddr;
    uint32_t vidProcCfg;
    uint32_t vidScreenSize;
    uint32_t vidSerialParallelPort;
    uint32_t vidChromaKeyMin;
    uint32_t vidChromaKeyMax;

    uint32_t agpReqSize;
    uint32_t agpHostAddressHigh;
    uint32_t agpHostAddressLow;
    uint32_t agpGraphicsAddress;
    uint32_t agpGraphicsStride;
    uint32_t agpMoveCMD;

    int overlay_pix_fmt;

    uint32_t hwCurPatAddr, hwCurLoc, hwCurC0, hwCurC1;

    uint32_t intrCtrl;

    /* One more than the widest line, as filters read the next pixel too. */
    uint32_t overlay_buffer[2][4096 + 1];

    mem_mapping_t linear_mapping;

    mem_mapping_t reg_mapping_low;  /*0000000-07fffff*/
    mem_mapping_t reg_mapping_high; /*0c00000-1ffffff - Windows 2000 puts the BIOS ROM in between these two areas*/

    voodoo_t *voodoo;

    uint32_t desktop_addr;
    int      desktop_y;
    uint32_t desktop_stride_tiled;

    int type, agp;
    int has_bios, vblank_irq;

    uint8_t pci_slot;
    uint8_t irq_state;

    bool chroma_key_enabled;

    /* Beige: video-in / TV-out registers (the
       video registers). VMI capture runs on the 3500 TV, its
       VPX 3225D feeding the port; no TV-out timing. */
    uint32_t vidInFormat;
    uint32_t vidTvOutBlankHCount, vidTvOutBlankVCount;
    uint32_t vidInXDecimDeltas, vidInDecimInitErrs, vidInYDecimDeltas;
    uint32_t vidPixelBufThold;
    uint32_t vidInAddr[3], vidInStride;

    void *i2c, *i2c_ddc, *ddc;
    void *bt868; /* Beige: the 3500 TV's Bt869 TV encoder */
    /* Beige: the 3500 TV's VPX 3225D decoder (86h) and its TV part: tuner
       (C0h), MSP 3440G (80h), channel list and audio-out (vid_tvmod.c) */
    vpx3225_t    *vpx;
    tv_module_t  *tv;
    vinput_src_t *vin_test; /* the vin_source option's picture, on the composite socket */

    /* Beige: VMI capture of the video input */
    vinput_t  *vin;
    pc_timer_t vin_timer;
    int        vin_done;       /* buffer VMI last finished, 3 = none yet */
    int        vin_done_even;  /* that frame's field: 1 = even */
    int        vin_buf;        /* buffer being filled */
    int        vin_weave_odd;  /* weave: the odd field of this frame is in */
    int        vmi_irq;        /* intrCtrl bit 23 */
    uint32_t   vin_cpu_reads;  /* log: CPU dword reads from the VMI buffers */
    int        vin_log_fields; /* log: fields since the last read count */
    int        vmi_pld;        /* the 3500 TV's PLD on the VMI host bus */
    uint8_t    vmi_pld_regs[16];
    int        overlay_even;   /* leftOverlayBuf bit 31 of the buffer shown: an even field (Bob) */
    uint32_t   vsync_irq;      /* intrCtrl bits 9:8, vertical sync interrupts generated */
    uint8_t    vin_line[1024 * 2];
    /* Beige: the new VGA core (vid_vga_core.c), chosen at init; the old svga path otherwise */
    int core;
    int vga_asleep; /* 3C3h bit 0 clear, with vgaInit0 bit 8 set: the VGA answers nothing but 3C3h */
    struct {
        int      frame; /* the core's frame these were latched for */
        int      cur_ena, cur_x, cur_y, cur_x11;
        uint32_t cur_addr, cur_c0, cur_c1;
        int      ov_ena, ov_x, ov_y, ov_w, ov_h, ov_tiled;
        uint32_t ov_addr, ov_pitch;
        uint32_t src_y; /* the overlay's source line (20.20), stepped per shown line */
    } shown;
    uint32_t core_lin;  /* the line about to be drawn: its first byte in VRAM */
    uint32_t core_len;  /* and how many bytes it spans */
    int      core_line; /* its output line */
    int      core_fb;   /* the desktop is the frame buffer (EXTENDED_SHIFT_OUT) */
    int      core_bpp;  /* its bytes a pixel */
    int      core_tiled;
    uint32_t core_stride; /* bytes from one desktop line to the next (linear) or the tile row's pitch */
    uint32_t ov_line[2048 + 16];

    banshee_kept_line_t *kept_lines; /* overlay lines, by display line */
} banshee_t;

enum {
    Init_status          = 0x00,
    Init_pciInit0        = 0x04,
    Init_lfbMemoryConfig = 0x0c,
    Init_miscInit0       = 0x10,
    Init_miscInit1       = 0x14,
    Init_dramInit0       = 0x18,
    Init_dramInit1       = 0x1c,
    Init_agpInit0        = 0x20,
    Init_vgaInit0        = 0x28,
    Init_vgaInit1        = 0x2c,
    Init_2dCommand       = 0x30,
    Init_2dSrcBaseAddr   = 0x34,
    Init_strapInfo       = 0x38,

    PLL_pllCtrl0 = 0x40,
    PLL_pllCtrl1 = 0x44,
    PLL_pllCtrl2 = 0x48,

    DAC_dacMode = 0x4c,
    DAC_dacAddr = 0x50,
    DAC_dacData = 0x54,

    Video_vidProcCfg                   = 0x5c,
    Video_maxRgbDelta                  = 0x58,
    Video_hwCurPatAddr                 = 0x60,
    Video_hwCurLoc                     = 0x64,
    Video_hwCurC0                      = 0x68,
    Video_hwCurC1                      = 0x6c,
    Video_vidTvOutBlankVCount          = 0x3c, /* Voodoo3 */
    Video_vidInFormat                  = 0x70,
    Video_vidInStatus                  = 0x74, /* Banshee: vidInStatus (read only); Voodoo3: vidTvOutBlankHCount */
    Video_vidSerialParallelPort        = 0x78,
    Video_vidInXDecimDeltas            = 0x7c,
    Video_vidInDecimInitErrs           = 0x80,
    Video_vidInYDecimDeltas            = 0x84,
    Video_vidPixelBufThold             = 0x88,
    Video_vidChromaKeyMin              = 0x8c,
    Video_vidChromaKeyMax              = 0x90,
    Video_vidCurrentLine               = 0x94, /* Voodoo3: vidInStatusCurrentLine */
    Video_vidScreenSize                = 0x98,
    Video_vidOverlayStartCoords        = 0x9c,
    Video_vidOverlayEndScreenCoords    = 0xa0,
    Video_vidOverlayDudx               = 0xa4,
    Video_vidOverlayDudxOffsetSrcWidth = 0xa8,
    Video_vidOverlayDvdy               = 0xac,
    Video_vidOverlayDvdyOffset         = 0xe0,
    Video_vidDesktopStartAddr          = 0xe4,
    Video_vidDesktopOverlayStride      = 0xe8,
    Video_vidInAddr0                   = 0xec,
    Video_vidInAddr1                   = 0xf0,
    Video_vidInAddr2                   = 0xf4,
    Video_vidInStride                  = 0xf8,
    Video_vidCurrOverlayStartAddr      = 0xfc,
};

/* Beige: vidInStatus (Banshee 0x74 bits 2:0, Voodoo3 0x94 bits 18:16): the
   buffer VMI last finished (3 = none ready yet) and that frame's field (1 = even).
   Only the 3500 TV has a VMI device (its VPX 3225D); until it sends a field
   the status says none ready, odd field. */
#define VIDIN_STATUS_NONE_READY 3

static inline int
banshee_vidin_field_even(const banshee_t *banshee)
{
    return banshee->vin_done_even;
}

static inline uint32_t
banshee_vidin_status(const banshee_t *banshee)
{
    return banshee->vin_done | (banshee_vidin_field_even(banshee) << 2);
}

enum {
    cmdBaseAddr0  = 0x20,
    cmdBaseSize0  = 0x24,
    cmdBump0      = 0x28,
    cmdRdPtrL0    = 0x2c,
    cmdRdPtrH0    = 0x30,
    cmdAMin0      = 0x34,
    cmdAMax0      = 0x3c,
    cmdStatus0    = 0x40,
    cmdFifoDepth0 = 0x44,
    cmdHoleCnt0   = 0x48,

    cmdBaseAddr1  = 0x50,
    cmdBaseSize1  = 0x50 + 0x4,
    cmdBump1      = 0x50 + 0x8,
    cmdRdPtrL1    = 0x50 + 0xc,
    cmdRdPtrH1    = 0x50 + 0x10,
    cmdAMin1      = 0x50 + 0x14,
    cmdAMax1      = 0x50 + 0x1c,
    cmdStatus1    = 0x50 + 0x20,
    cmdFifoDepth1 = 0x50 + 0x24,
    cmdHoleCnt1   = 0x50 + 0x28,

    Agp_agpReqSize         = 0x00,
    Agp_agpHostAddressLow  = 0x04,
    Agp_agpHostAddressHigh = 0x08,
    Agp_agpGraphicsAddress = 0x0C,
    Agp_agpGraphicsStride  = 0x10,
    Agp_agpMoveCMD         = 0x14,
};

#define VGAINIT0_VGA_DISABLE                (1 << 0)
#define VGAINIT0_RAMDAC_8BIT                (1 << 2)
#define VGAINIT0_EXTENSIONS                 (1 << 6)
#define VGAINIT0_WAKEUP_3C3                 (1 << 8)
#define VGAINIT0_LEGACY_OFF                 (1 << 9)
#define VGAINIT0_ALT_READBACK               (1 << 10)
#define VGAINIT0_EXTENDED_SHIFT_OUT         (1 << 12)
#define VGAINIT0_VGA_BASE                   ((banshee->vgaInit0 >> 14) & 0xff) /* 64 KB units */

#define VGAINIT1_PACKED_CHAIN4              (1 << 20)
#define VGAINIT1_LOCK_HTIMING               (1 << 21) /* CR00-CR05, CR1A */
#define VGAINIT1_LOCK_VTIMING               (1 << 22) /* CR06, CR07 bits 7, 5, 3, 2, 0, CR09, CR10, CR11 bits 3:0, CR15, CR16, CR1B */
#define VGAINIT1_LOCK_H2                    (1 << 23) /* CR17 bit 2 */
#define VGAINIT1_LOCK_VSYNC                 (1 << 24) /* Misc Output bit 7 */
#define VGAINIT1_LOCK_HSYNC                 (1 << 25) /* Misc Output bit 6 */
#define VGAINIT1_LOCK_CLOCK                 (1 << 26) /* Misc Output bits 3:2 */
#define VGAINIT1_LOCK_RAM                   (1 << 27) /* Misc Output bit 1 */
#define VGAINIT1_LOCK_CHAR                  (1 << 28) /* SR01 bit 0 */

#define VIDPROCCFG_VIDPROC_ENABLE           (1 << 0)
#define VIDPROCCFG_CURSOR_MODE              (1 << 1)
#define VIDPROCCFG_INTERLACE                (1 << 3)
#define VIDPROCCFG_HALF_MODE                (1 << 4)
#define VIDPROCCFG_OVERLAY_ENABLE           (1 << 8)
#define VIDPROCCFG_DESKTOP_CLUT_BYPASS      (1 << 10)
#define VIDPROCCFG_OVERLAY_CLUT_BYPASS      (1 << 11)
#define VIDPROCCFG_DESKTOP_CLUT_SEL         (1 << 12)
#define VIDPROCCFG_OVERLAY_CLUT_SEL         (1 << 13)
#define VIDPROCCFG_H_SCALE_ENABLE           (1 << 14)
#define VIDPROCCFG_V_SCALE_ENABLE           (1 << 15)
#define VIDPROCCFG_FILTER_MODE_MASK         (3 << 16)
#define VIDPROCCFG_FILTER_MODE_POINT        (0 << 16)
#define VIDPROCCFG_FILTER_MODE_DITHER_2X2   (1 << 16)
#define VIDPROCCFG_FILTER_MODE_DITHER_4X4   (2 << 16)
#define VIDPROCCFG_FILTER_MODE_BILINEAR     (3 << 16)
#define VIDPROCCFG_DESKTOP_PIX_FORMAT       ((banshee->vidProcCfg >> 18) & 7)
#define VIDPROCCFG_OVERLAY_PIX_FORMAT       ((banshee->vidProcCfg >> 21) & 7)
#define VIDPROCCFG_OVERLAY_PIX_FORMAT_SHIFT (21)
#define VIDPROCCFG_OVERLAY_PIX_FORMAT_MASK  (7 << VIDPROCCFG_OVERLAY_PIX_FORMAT_SHIFT)
#define VIDPROCCFG_DESKTOP_TILE             (1 << 24)
#define VIDPROCCFG_OVERLAY_TILE             (1 << 25)
#define VIDPROCCFG_2X_MODE                  (1 << 26)
#define VIDPROCCFG_HWCURSOR_ENA             (1 << 27)
#define VIDPROCCFG_BOB_DEINTERLACE          (1u << 31)
#define VIDPROCCFG_VIDIN_AS_OVERLAY         (1 << 9)

/* Beige: vidInFormat */
#define VIDIN_FORMAT_SHIFT     1 /* 3:1: 110 UYVY, 101 YUYV, 100 YUV 4:1:1 */
#define VIDIN_DEINTERLACE      (1 << 4) /* weave two fields into one buffer */
#define VIDIN_BUFFERS_SHIFT    9 /* 10:9: single, double, triple */
#define VIDIN_TILED            (1 << 11)
#define VIDIN_VMI_ENABLE       (1 << 14)
#define VIDIN_H_DECIMATE       (1 << 20)
#define VIDIN_V_DECIMATE       (1 << 21)

#define INTRCTRL_VMI_ENABLE    (1 << 21)
#define INTRCTRL_VMI_GENERATED (1 << 23)
#define INTRCTRL_VSYNC_ENABLE  (3 << 2) /* rising, falling edge */
#define INTRCTRL_VSYNC_GEN     (3 << 8)
#define INTRCTRL_PCI_INTA_OFF  (1u << 31) /* the pin, active low */

#define OVERLAY_FMT_565                     (1)
#define OVERLAY_FMT_YUYV422                 (5)
#define OVERLAY_FMT_UYVY422                 (6)
#define OVERLAY_FMT_565_DITHER              (7)

#define OVERLAY_START_X_MASK                (0xfff)
#define OVERLAY_START_Y_SHIFT               (12)
#define OVERLAY_START_Y_MASK                (0xfff << OVERLAY_START_Y_SHIFT)

#define OVERLAY_END_X_MASK                  (0xfff)
#define OVERLAY_END_Y_SHIFT                 (12)
#define OVERLAY_END_Y_MASK                  (0xfff << OVERLAY_END_Y_SHIFT)

#define OVERLAY_SRC_WIDTH_SHIFT             (19)
#define OVERLAY_SRC_WIDTH_MASK              (0x1fff << OVERLAY_SRC_WIDTH_SHIFT)

#define VID_STRIDE_OVERLAY_SHIFT            (16)
#define VID_STRIDE_OVERLAY_MASK             (0x7fff << VID_STRIDE_OVERLAY_SHIFT)

#define VID_DUDX_MASK                       (0xffffff)
#define VID_DVDY_MASK                       (0xffffff)

#define PIX_FORMAT_8                        0
#define PIX_FORMAT_RGB565                   1
#define PIX_FORMAT_RGB24                    2
#define PIX_FORMAT_RGB32                    3

/* Beige: the VMI host bus in vidSerialParallelPort bits 17:0, driven bit by
   bit by 3dfxv3.vxd (its PLD read is at 433CC0h). */
#define VIDSERIAL_VMI_EN                    (1 << 0)
#define VIDSERIAL_VMI_CS_N                  (1 << 1)
#define VIDSERIAL_VMI_DS_N                  (1 << 2)
#define VIDSERIAL_VMI_RW_N                  (1 << 3)
#define VIDSERIAL_VMI_DTACK_N               (1 << 4)
#define VIDSERIAL_VMI_DATA_OE_N             (1 << 5)
#define VIDSERIAL_VMI_DATA_SHIFT            6
#define VIDSERIAL_VMI_DATA_MASK             (0xff << VIDSERIAL_VMI_DATA_SHIFT)
#define VIDSERIAL_VMI_ADDR_SHIFT            14
#define VIDSERIAL_VMI_ADDR_MASK             (0xf << VIDSERIAL_VMI_ADDR_SHIFT)

#define VIDSERIAL_DDC_EN                    (1 << 18)
#define VIDSERIAL_DDC_DCK_W                 (1 << 19)
#define VIDSERIAL_DDC_DDA_W                 (1 << 20)
#define VIDSERIAL_DDC_DCK_R                 (1 << 21)
#define VIDSERIAL_DDC_DDA_R                 (1 << 22)
#define VIDSERIAL_I2C_EN                    (1 << 23)
#define VIDSERIAL_I2C_SCK_W                 (1 << 24)
#define VIDSERIAL_I2C_SDA_W                 (1 << 25)
#define VIDSERIAL_I2C_SCK_R                 (1 << 26)
#define VIDSERIAL_I2C_SDA_R                 (1 << 27)

/* Beige: the 3500 TV's PLD on the VMI host bus (the idea from upstream 86Box
   PR 9317, checked against the installed 3dfxv3.vxd). The VxD looks for it
   at start (433EB0h: register 1 bits 7:5 = 100b, register 3 bits 7:2 a
   revision of 1..3Eh) and keeps the revision as PLDRevisionID. Without it
   the DirectDraw HAL offers no video port capture (kernel caps 20h, no VPORT
   interrupts), so the VCR and VfW capture got no frames; and the capture
   interrupt hands a buffer over only while register 0 bit 5 says a stream
   comes in. Registers: 0 bits 3:0 mode (R/W), bit 4 last field odd, bit 5
   stream valid; 1 bits 7:5 ID, 4:0 R/W; 2 field line count 7:0 (R/W); 3 bits
   7:2 revision, 1:0 line count 9:8 (R/W). */
#define V3TV_PLD_ID       0x80
#define V3TV_PLD_REVISION 0x01

static uint8_t
banshee_vmi_pld_read(const banshee_t *banshee, int addr)
{
    const uint8_t *regs = banshee->vmi_pld_regs;

    switch (addr) {
        case 0:
            {
                const int stream = (banshee->vidInFormat & VIDIN_VMI_ENABLE) && vpx3225_port_active(banshee->vpx);

                return (regs[0] & 0x0f) | (stream ? 0x20 : 0x00) | (banshee_vidin_field_even(banshee) ? 0x00 : 0x10);
            }
        case 1:
            return V3TV_PLD_ID | (regs[1] & 0x1f);
        case 3:
            return (V3TV_PLD_REVISION << 2) | (regs[3] & 0x03);
        default:
            return regs[addr & 0xf];
    }
}

/* a write cycle: CS_N, RW_N and DATA_OE_N low; the byte is latched as RW_N falls */
static void
banshee_vmi_host_write(banshee_t *banshee, uint32_t old, uint32_t val)
{
    static const uint8_t writable[4] = { 0x0f, 0x1f, 0xff, 0x03 };
    int                  addr;

    if (!banshee->vmi_pld || !(val & VIDSERIAL_VMI_EN))
        return;
    if (val & (VIDSERIAL_VMI_CS_N | VIDSERIAL_VMI_RW_N | VIDSERIAL_VMI_DATA_OE_N))
        return;
    if ((old & VIDSERIAL_VMI_EN) && !(old & (VIDSERIAL_VMI_CS_N | VIDSERIAL_VMI_RW_N)))
        return;

    addr = (val & VIDSERIAL_VMI_ADDR_MASK) >> VIDSERIAL_VMI_ADDR_SHIFT;
    banshee->vmi_pld_regs[addr] = ((val & VIDSERIAL_VMI_DATA_MASK) >> VIDSERIAL_VMI_DATA_SHIFT) & ((addr < 4) ? writable[addr] : 0xff);
}

/* a read cycle: CS_N and DS_N low, RW_N high; the PLD drives the data and
   acknowledges at once */
static uint32_t
banshee_vmi_host_read(const banshee_t *banshee, uint32_t ret)
{
    const uint32_t reg = banshee->vidSerialParallelPort;

    if (!banshee->vmi_pld || !(reg & VIDSERIAL_VMI_EN) || (reg & (VIDSERIAL_VMI_CS_N | VIDSERIAL_VMI_DS_N)) || !(reg & VIDSERIAL_VMI_RW_N))
        return ret;

    ret &= ~(VIDSERIAL_VMI_DATA_MASK | VIDSERIAL_VMI_DTACK_N);
    return ret | ((uint32_t) banshee_vmi_pld_read(banshee, (reg & VIDSERIAL_VMI_ADDR_MASK) >> VIDSERIAL_VMI_ADDR_SHIFT) << VIDSERIAL_VMI_DATA_SHIFT);
}

#define MISCINIT0_Y_ORIGIN_SWAP_SHIFT       (18)
#define MISCINIT0_Y_ORIGIN_SWAP_MASK        (0xfff << MISCINIT0_Y_ORIGIN_SWAP_SHIFT)

#ifdef ENABLE_BANSHEE_LOG
int banshee_do_log = ENABLE_BANSHEE_LOG;

static void
banshee_log(const char *fmt, ...)
{
    va_list ap;

    if (banshee_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define banshee_log(fmt, ...)
#endif

/* Beige: BEIGE_V3VIN_LOG=1 logs the video-in (VMI) and overlay register writes
   that change a value, and the first fields VMI stores; 2 also every overlay
   address the vertical sync interrupt flips to. */
static int banshee_vin_do_log = -1;

static int
banshee_vin_log_level(void)
{
    if (banshee_vin_do_log < 0) {
        const char *e      = getenv("BEIGE_V3VIN_LOG");
        banshee_vin_do_log = e ? atoi(e) : 0;
    }
    return banshee_vin_do_log;
}

static void
banshee_vin_log(const char *fmt, ...)
{
    va_list ap;

    if (banshee_vin_log_level()) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static uint32_t banshee_status(banshee_t *banshee);
static uint8_t  banshee_pci_read(int func, int addr, int len, void *priv);

static int
banshee_vga_vsync_enabled(banshee_t *banshee)
{
    if (!(banshee->svga.crtc[0x11] & 0x20) && (banshee->svga.crtc[0x11] & 0x10) && ((banshee->pciInit0 >> 18) & 1) != 0)
        return 1;
    return 0;
}

static int
banshee_irq_pending(banshee_t *banshee)
{
    return (banshee->vblank_irq > 0 && banshee_vga_vsync_enabled(banshee)) ||
           (banshee->vmi_irq && (banshee->intrCtrl & INTRCTRL_VMI_ENABLE)) || banshee->vsync_irq;
}

static void
banshee_update_irqs(banshee_t *banshee)
{
    if (banshee_irq_pending(banshee)) {
        pci_set_irq(banshee->pci_slot, PCI_INTA, &banshee->irq_state);
    } else {
        pci_clear_irq(banshee->pci_slot, PCI_INTA, &banshee->irq_state);
    }
}

/* Beige: a generated interrupt is cleared by writing 0 to its bit;
   only the VMI one is kept here. */
static void
banshee_write_intrctrl(banshee_t *banshee, uint32_t val)
{
    if ((val & 0x0030003f) != banshee->intrCtrl)
        banshee_vin_log("V3 intrCtrl: %08X (was %08X, vsync gen %03X, vmi gen %i)\n", val, banshee->intrCtrl,
                        banshee->vsync_irq, banshee->vmi_irq);
    banshee->intrCtrl = val & 0x0030003f;
    if (!(val & INTRCTRL_VMI_GENERATED))
        banshee->vmi_irq = 0;
    banshee->vsync_irq &= val & INTRCTRL_VSYNC_GEN;
    banshee_update_irqs(banshee);
}

/* Beige: intrCtrl as read: the enables, the interrupts generated and bit 31,
   the PCI INTA pin (0 while it is asserted) */
static uint32_t
banshee_read_intrctrl(banshee_t *banshee)
{
    uint32_t ret = (banshee->intrCtrl & 0x0030003f) | banshee->vsync_irq | (banshee->vmi_irq ? INTRCTRL_VMI_GENERATED : 0);

    if (!banshee_irq_pending(banshee))
        ret |= INTRCTRL_PCI_INTA_OFF;
    return ret;
}

static void
banshee_vblank_start(svga_t *svga)
{
    banshee_t *banshee = (banshee_t *) svga->priv;
    if (banshee->vblank_irq >= 0)
        banshee->vblank_irq = 1;
    /* Beige: intrCtrl's vertical sync interrupts, both
       edges taken at the start of vertical blanking */
    banshee->vsync_irq |= ((banshee->intrCtrl & INTRCTRL_VSYNC_ENABLE) >> 2) << 8;
    banshee_update_irqs(banshee);
}

/* Beige: the VGA ports on the new VGA core (vid_vga_core.c), which decodes 3Bxh/3Dxh by Misc
   Output bit 0 itself. CR19 and up are the Banshee's own (CR1A/CR1B the counts' high bits, CR1C
   and on stored): kept as written, the timing worked out again when they change. */
/* vgaInit1's lock bits: the bits of a VGA register that a write leaves as they are,
   so that a VGA program run in a window cannot change the timing. */
static uint8_t
banshee_core_locked(const banshee_t *banshee, uint16_t addr, int crtc_data)
{
    const uint32_t lock = banshee->vgaInit1;
    uint8_t        mask = 0;

    if (crtc_data) {
        switch (banshee->svga.crtcreg & 0x3f) {
            case 0x00 ... 0x05:
            case 0x1a:
                return (lock & VGAINIT1_LOCK_HTIMING) ? 0xff : 0;
            case 0x06:
            case 0x09:
            case 0x10:
            case 0x15:
            case 0x16:
            case 0x1b:
                return (lock & VGAINIT1_LOCK_VTIMING) ? 0xff : 0;
            case 0x07:
                return (lock & VGAINIT1_LOCK_VTIMING) ? 0xad : 0;
            case 0x11:
                return (lock & VGAINIT1_LOCK_VTIMING) ? 0x0f : 0;
            case 0x17:
                return (lock & VGAINIT1_LOCK_H2) ? 0x04 : 0;
            default:
                return 0;
        }
    }
    if (addr == 0x3c2) {
        if (lock & VGAINIT1_LOCK_VSYNC)
            mask |= 0x80;
        if (lock & VGAINIT1_LOCK_HSYNC)
            mask |= 0x40;
        if (lock & VGAINIT1_LOCK_CLOCK)
            mask |= 0x0c;
        if (lock & VGAINIT1_LOCK_RAM)
            mask |= 0x02;
    } else if ((addr == 0x3c5) && (banshee->svga.seqaddr == 1) && (lock & VGAINIT1_LOCK_CHAR))
        mask = 0x01;
    return mask;
}

/* The VGA's memory window answers: not with the VGA disabled or its legacy decode off (vgaInit0
   bits 0 and 9), nor while it sleeps (3C3h). The core maps the window at GR06 and Misc Output
   writes whatever the card says, so this is asked after each. */
static void
banshee_core_window(banshee_t *banshee)
{
    if ((banshee->vgaInit0 & (VGAINIT0_VGA_DISABLE | VGAINIT0_LEGACY_OFF)) || banshee->vga_asleep ||
        !(banshee->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        if (banshee->svga.mapping.enable)
            mem_mapping_disable(&banshee->svga.mapping);
    } else if (!banshee->svga.mapping.enable)
        mem_mapping_enable(&banshee->svga.mapping);
}

static void
banshee_core_out(banshee_t *banshee, uint16_t addr, uint8_t val)
{
    svga_t   *svga = &banshee->svga;
    const int data = (addr == ((svga->miscout & 1) ? 0x3d5 : 0x3b5));
    uint8_t   lock;

    if (banshee->vgaInit0 & VGAINIT0_VGA_DISABLE)
        return;
    if (addr == 0x3c3) {
        /* The motherboard VGA's enable, if vgaInit0 bit 8 picks it over 46E8h; no BIOS of
           these cards writes 46E8h. */
        banshee->vga_asleep = (banshee->vgaInit0 & VGAINIT0_WAKEUP_3C3) && !(val & 1);
        banshee_core_window(banshee);
    } else if (banshee->vga_asleep)
        return;

    lock = banshee_core_locked(banshee, addr, data);
    if (lock) {
        const uint8_t old = data ? svga->crtc[svga->crtcreg & 0x3f] : ((addr == 0x3c2) ? svga->miscout : svga->seqregs[1]);

        val = (val & ~lock) | (old & lock);
    }

    if (data && ((svga->crtcreg & 0x3f) > 0x18)) {
        const int idx = svga->crtcreg & 0x3f;

        if (svga->crtc[idx] != val) {
            vgacore_catch_up(svga);
            svga->crtc[idx] = val;
            svga_recalctimings(svga);
        }
        return;
    }
    if (data && ((svga->crtcreg & 0x3f) == 0x11)) {
        /* The card's retrace interrupt (pciInit0 bit 18): bit 4 clear clears and holds it. */
        if (!(val & 0x10)) {
            if (banshee->vblank_irq > 0)
                banshee->vblank_irq = -1;
        } else if (banshee->vblank_irq < 0)
            banshee->vblank_irq = 0;
        banshee_update_irqs(banshee);
    }
    vgacore_out(addr, val, svga);
    if ((addr == 0x3cf) || (addr == 0x3c2))
        banshee_core_window(banshee);
}

static uint8_t
banshee_core_in(banshee_t *banshee, uint16_t addr)
{
    svga_t   *svga = &banshee->svga;
    const int data = (addr == ((svga->miscout & 1) ? 0x3d5 : 0x3b5));
    uint8_t   ret;

    if ((banshee->vgaInit0 & VGAINIT0_VGA_DISABLE) || (banshee->vga_asleep && (addr != 0x3c3)))
        return 0xff;
    if (data) {
        const int idx = svga->crtcreg & 0x3f;

        /* CR1C with the extensions off: the byte of the PCI configuration it names. */
        if ((idx == 0x1c) && !(banshee->vgaInit0 & (VGAINIT0_EXTENSIONS | VGAINIT0_ALT_READBACK)))
            return banshee_pci_read(0, svga->crtc[0x1c], 1, banshee);
        if ((idx > 0x18) && (idx != 0x22) && (idx != 0x24) && (idx != 0x26))
            return svga->crtc[idx];
    }
    ret = vgacore_in(addr, svga);
    if (addr == 0x3c2) {
        /* Bit 4: the DAC's sense of palette entry 0 (the BIOS's monitor check), bit 7 the card's
           retrace interrupt. */
        ret &= 0x6f;
        if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) < 0x40)
            ret |= 0x10;
        if (banshee->vblank_irq > 0)
            ret |= 0x80;
    }
    return ret;
}

static void
banshee_out(uint16_t addr, uint8_t val, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
    svga_t    *svga    = &banshee->svga;
    uint8_t    old;

    if (banshee->core) {
        banshee_core_out(banshee, addr, val);
        return;
    }
#if 0
    if (addr != 0x3c9)
        banshee_log("banshee_out : %04X %02X  %04X:%04X\n", addr, val, CS,cpu_state.pc);
#endif
    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3D4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3D5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (old != val) {
                if (svga->crtcreg == 0x11) {
                    if (!(val & 0x10)) {
                        if (banshee->vblank_irq > 0)
                            banshee->vblank_irq = -1;
                    } else if (banshee->vblank_irq < 0) {
                        banshee->vblank_irq = 0;
                    }
                    banshee_update_irqs(banshee);
                    if ((val & ~0x30) == (old & ~0x30))
                        old = val;
                }
                if (svga->crtcreg < 0xe || svga->crtcreg > 0x11 || (svga->crtcreg == 0x11 && old != val)) {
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

        default:
            break;
    }
    svga_out(addr, val, svga);
}

static uint8_t
banshee_in(uint16_t addr, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
    svga_t    *svga    = &banshee->svga;
    uint8_t    temp;

    if (banshee->core)
        return banshee_core_in(banshee, addr);
#if 0
    if (addr != 0x3da)
        banshee_log("banshee_in : %04X ", addr);
#endif

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x40)
                temp = 0;
            else
                temp = 0x10;
            if (banshee->vblank_irq > 0)
                temp |= 0x80;
            break;
        case 0x3D4:
            temp = svga->crtcreg;
            break;
        case 0x3D5:
            temp = svga->crtc[svga->crtcreg];
            break;
        default:
            temp = svga_in(addr, svga);
            break;
    }
#if 0
    if (addr != 0x3da)
        banshee_log("%02X  %04X:%04X %i\n", temp, CS,cpu_state.pc, ins);
#endif
    return temp;
}

/* The VGA's ports at their PC addresses. The same registers at the I/O base + B0h-DFh stay when
   vgaInit0 bit 9 turns these off. */
static void
banshee_legacy_out(uint16_t addr, uint8_t val, void *priv)
{
    const banshee_t *banshee = (const banshee_t *) priv;

    if (!(banshee->vgaInit0 & VGAINIT0_LEGACY_OFF))
        banshee_out(addr, val, priv);
}

static uint8_t
banshee_legacy_in(uint16_t addr, void *priv)
{
    const banshee_t *banshee = (const banshee_t *) priv;

    return (banshee->vgaInit0 & VGAINIT0_LEGACY_OFF) ? 0xff : banshee_in(addr, priv);
}

static void
banshee_updatemapping(banshee_t *banshee)
{
    svga_t *svga = &banshee->svga;
    xga_t  *xga  = (xga_t *) svga->xga;

    if (!(banshee->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
#if 0
        banshee_log("Update mapping - PCI disabled\n");
#endif
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&banshee->linear_mapping);
        mem_mapping_disable(&banshee->reg_mapping_low);
        mem_mapping_disable(&banshee->reg_mapping_high);
        return;
    }

    banshee_log("Update mapping - bank %02X ", svga->gdcreg[6] & 0xc);
    switch (svga->gdcreg[6] & 0xc) { /*Banked framebuffer*/
        case 0x0: /*128k at A0000*/
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
            svga->banked_mask = 0xffff;
            break;
        case 0x4: /*64k at A0000*/
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
            svga->banked_mask = 0xffff;
            if (!banshee->core && xga_active && (svga->xga != NULL)) {
                xga->on = 0;
                mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, svga->readl, svga->write, svga->writew, svga->writel);
            }
            break;
        case 0x8: /*32k at B0000*/
            mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
        case 0xC: /*32k at B8000*/
            mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;

        default:
            break;
    }
    if (banshee->core)
        banshee_core_window(banshee);

    banshee_log("Linear framebuffer %08X  ", banshee->memBaseAddr1);
    mem_mapping_set_addr(&banshee->linear_mapping, banshee->memBaseAddr1, 32 << 20);
    banshee_log("registers %08X\n", banshee->memBaseAddr0);
    mem_mapping_set_addr(&banshee->reg_mapping_low, banshee->memBaseAddr0, 8 << 20);
    mem_mapping_set_addr(&banshee->reg_mapping_high, banshee->memBaseAddr0 + 0xc00000, 20 << 20);
}

uint32_t
banshee_conv_16to32(svga_t* svga, uint16_t color, UNUSED(uint8_t bpp))
{
    banshee_t *banshee = (banshee_t *) svga->priv;
    uint32_t ret = 0x00000000;
    uint16_t src_b = (color & 0x1f) << 3;
    uint16_t src_g = (color & 0x7e0) >> 3;
    uint16_t src_r = (color & 0xf800) >> 8;

    if (banshee->vidProcCfg & VIDPROCCFG_DESKTOP_CLUT_SEL) {
        src_b += 256;
        src_g += 256;
        src_r += 256;
    }

    if (svga->lut_map) {
        uint8_t b = getcolb(svga->pallook[src_b]);
        uint8_t g = getcolg(svga->pallook[src_g]);
        uint8_t r = getcolr(svga->pallook[src_r]);
        ret = (video_16to32[color] & 0xFF000000) | makecol(r, g, b);
    } else
        ret = video_16to32[color];

    return ret;
}

/* The palette entries an RGB565 pixel can select, in their place in the output:
   32 for blue, 64 for green, 32 for red. NULL if the palette is linear, as each
   entry is then just the bits that select it. */
static const uint32_t *
banshee_565_lut(uint32_t *lut, const uint32_t *pal)
{
    uint32_t diff = 0;

    for (uint32_t i = 0; i < 32; i++) {
        const uint32_t color = pal[i << 3];

        lut[i]      = getcolb(color);
        lut[96 + i] = getcolr(color) << 16;
        diff |= (lut[i] ^ (i << 3)) | (lut[96 + i] ^ (i << 19));
    }
    for (uint32_t i = 0; i < 64; i++) {
        lut[32 + i] = pal[i << 2] & 0x00ff00;
        diff |= lut[32 + i] ^ (i << 10);
    }

    return diff ? lut : NULL;
}

#ifdef __aarch64__
/* The loop with a table below, 16 pixels at a time. Returns the pixels done. */
static int
banshee_565_to_32_neon(uint32_t *dst, const uint8_t *src, const int count, const uint32_t *lut, const uint32_t alpha)
{
    uint8x16x2_t blue;
    uint8x16x4_t green;
    uint8x16x2_t red;
    uint8x16x4_t out;
    int          x;

    for (int i = 0; i < 2; i++) {
        blue.val[i] = vld4q_u8((const uint8_t *) &lut[i * 16]).val[0];
        red.val[i]  = vld4q_u8((const uint8_t *) &lut[96 + (i * 16)]).val[2];
    }
    for (int i = 0; i < 4; i++)
        green.val[i] = vld4q_u8((const uint8_t *) &lut[32 + (i * 16)]).val[1];
    out.val[3] = vdupq_n_u8(alpha >> 24);

    for (x = 0; (x + 16) <= count; x += 16) {
        const uint8x16x2_t c = vld2q_u8(&src[x * 2]);

        out.val[0] = vqtbl2q_u8(blue, vandq_u8(c.val[0], vdupq_n_u8(0x1f)));
        out.val[1] = vqtbl4q_u8(green, vandq_u8(vsliq_n_u8(vshrq_n_u8(c.val[0], 5), c.val[1], 3), vdupq_n_u8(0x3f)));
        out.val[2] = vqtbl2q_u8(red, vshrq_n_u8(c.val[1], 3));
        vst4q_u8((uint8_t *) &dst[x], out);
    }

    return x;
}
#elif defined(__x86_64__)
/* As the NEON version, with SSSE3 if the processor has it. PSHUFB looks up 16
   bytes and gives 0 for a negative index, so each part of a table is XORed with
   the one before it and the results are XORed. */
__attribute__((target("ssse3"))) static int
banshee_565_to_32_ssse3(uint32_t *dst, const uint8_t *src, const int count, const uint32_t *lut, const uint32_t alpha)
{
    const __m128i mask_b = _mm_set1_epi16(0x1f);
    const __m128i mask_g = _mm_set1_epi16(0x3f);
    const __m128i sub    = _mm_set1_epi8(16);
    const __m128i a      = _mm_set1_epi8(alpha >> 24);
    __m128i       table[8]; /* 2 for blue, 4 for green, 2 for red */
    int           x;

    for (int i = 0; i < 8; i++) {
        const __m128i shift = _mm_cvtsi32_si128((i < 2) ? 0 : ((i < 6) ? 8 : 16));
        __m128i       part[4];

        for (int j = 0; j < 4; j++)
            part[j] = _mm_srl_epi32(_mm_loadu_si128((const __m128i *) &lut[(i * 16) + (j * 4)]), shift);
        table[i] = _mm_packus_epi16(_mm_packs_epi32(part[0], part[1]), _mm_packs_epi32(part[2], part[3]));
    }
    table[1] = _mm_xor_si128(table[1], table[0]);
    table[5] = _mm_xor_si128(table[5], table[4]);
    table[4] = _mm_xor_si128(table[4], table[3]);
    table[3] = _mm_xor_si128(table[3], table[2]);
    table[7] = _mm_xor_si128(table[7], table[6]);

    for (x = 0; (x + 16) <= count; x += 16) {
        const __m128i c0 = _mm_loadu_si128((const __m128i *) &src[x * 2]);
        const __m128i c1 = _mm_loadu_si128((const __m128i *) &src[(x * 2) + 16]);
        __m128i       b  = _mm_packus_epi16(_mm_and_si128(c0, mask_b), _mm_and_si128(c1, mask_b));
        __m128i       g  = _mm_packus_epi16(_mm_and_si128(_mm_srli_epi16(c0, 5), mask_g), _mm_and_si128(_mm_srli_epi16(c1, 5), mask_g));
        __m128i       r  = _mm_packus_epi16(_mm_srli_epi16(c0, 11), _mm_srli_epi16(c1, 11));
        __m128i       index;
        __m128i       bg;
        __m128i       ra;

        b     = _mm_xor_si128(_mm_shuffle_epi8(table[0], b), _mm_shuffle_epi8(table[1], _mm_sub_epi8(b, sub)));
        r     = _mm_xor_si128(_mm_shuffle_epi8(table[6], r), _mm_shuffle_epi8(table[7], _mm_sub_epi8(r, sub)));
        index = g;
        g     = _mm_shuffle_epi8(table[2], index);
        for (int i = 3; i < 6; i++) {
            index = _mm_sub_epi8(index, sub);
            g     = _mm_xor_si128(g, _mm_shuffle_epi8(table[i], index));
        }

        bg = _mm_unpacklo_epi8(b, g);
        ra = _mm_unpacklo_epi8(r, a);
        _mm_storeu_si128((__m128i *) &dst[x], _mm_unpacklo_epi16(bg, ra));
        _mm_storeu_si128((__m128i *) &dst[x + 4], _mm_unpackhi_epi16(bg, ra));
        bg = _mm_unpackhi_epi8(b, g);
        ra = _mm_unpackhi_epi8(r, a);
        _mm_storeu_si128((__m128i *) &dst[x + 8], _mm_unpacklo_epi16(bg, ra));
        _mm_storeu_si128((__m128i *) &dst[x + 12], _mm_unpackhi_epi16(bg, ra));
    }

    return x;
}
#endif

/* Without a table the compiler can vectorize the loop. */
static void
banshee_565_to_32(uint32_t *restrict dst, const uint8_t *restrict src, const int count, const uint32_t *restrict lut, const uint32_t alpha)
{
    uint16_t c;

    if (lut) {
        int x = 0;

#ifdef __aarch64__
        x = banshee_565_to_32_neon(dst, src, count, lut, alpha);
#elif defined(__x86_64__)
        if ((count >= 16) && __builtin_cpu_supports("ssse3"))
            x = banshee_565_to_32_ssse3(dst, src, count, lut, alpha);
#endif
        for (; x < count; x++) {
            memcpy(&c, &src[x * 2], 2);
            dst[x] = lut[c & 0x1f] | lut[32 + ((c >> 5) & 0x3f)] | lut[96 + (c >> 11)] | alpha;
        }
    } else {
        for (int x = 0; x < count; x++) {
            memcpy(&c, &src[x * 2], 2);
            dst[x] = ((c & 0x001f) << 3) | ((c & 0x07e0) << 5) | ((c & 0xf800) << 8) | alpha;
        }
    }
}

static void
banshee_render_16bpp_tiled(svga_t *svga)
{
    banshee_t      *banshee = (banshee_t *) svga->priv;
    uint32_t       *p = &(svga->monitor->target_buffer->line[svga->displine + svga->y_add])[svga->x_add];
    uint32_t        addr;
    int             drawn = 0;
    uint32_t        lut_buf[128];
    const uint32_t *lut = NULL;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (banshee->vidProcCfg & VIDPROCCFG_HALF_MODE)
        addr = banshee->desktop_addr + ((banshee->desktop_y >> 1) & 31) * 128 + ((banshee->desktop_y >> 6) * banshee->desktop_stride_tiled);
    else
        addr = banshee->desktop_addr + (banshee->desktop_y & 31) * 128 + ((banshee->desktop_y >> 5) * banshee->desktop_stride_tiled);

    if (addr >= svga->vram_max)
        return;

    for (int x = 0; x < svga->hdisp; x += 64) {
        addr &= svga->vram_display_mask;
        if (svga->hwcursor_on || svga->overlay_on)
            svga->changedvram[addr >> 12] = 2;
        if (svga->changedvram[addr >> 12] || svga->fullchange) {
            const uint8_t *vram_p = &svga->vram[addr];

            if (svga->lut_map) {
                if (!drawn)
                    lut = banshee_565_lut(lut_buf, &svga->pallook[(banshee->vidProcCfg & VIDPROCCFG_DESKTOP_CLUT_SEL) ? 256 : 0]);
                banshee_565_to_32(p, vram_p, 64, lut, 0xff000000);
            } else {
                for (uint8_t xx = 0; xx < 64; xx++)
                    p[xx] = video_16to32[((const uint16_t *) vram_p)[xx]];
            }

            drawn = 1;
        }
        p += 64;
        addr += 128 * 32;
    }

    if (drawn) {
        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;
    }

    banshee->desktop_y++;
}

static void
banshee_recalctimings(svga_t *svga)
{
    banshee_t      *banshee = (banshee_t *) svga->priv;
    const voodoo_t *voodoo  = banshee->voodoo;

    /*7 R/W Horizontal Retrace End bit 5. -
      6 R/W Horizontal Retrace Start bit 8 0x4
      5 R/W Horizontal Blank End bit 6. -
      4 R/W Horizontal Blank Start bit 8. 0x3 ---- Erratum: Actually, 0x02!
      3 R/W Reserved. -
      2 R/W Horizontal Display Enable End bit 8. 0x1
      1 R/W Reserved. -
      0 R/W Horizontal Total bit 8. 0x0*/
    if (svga->crtc[0x1a] & 0x01)
        svga->htotal += 0x100;
    if (svga->crtc[0x1a] & 0x04)
        svga->hdisp += 0x100;

     if (banshee->vidProcCfg & VIDPROCCFG_VIDPROC_ENABLE) {
        /* Video processing mode - assume timings akin to Cirrus' special blanking mode,
           that is, no overscan and relying on display end to blank. */
        if (banshee->vgaInit0 & 0x40) {
            svga->hblankstart     = svga->crtc[1]/* + ((svga->crtc[3] >> 5) & 3)*/ +
                                   (((svga->crtc[0x1a] & 0x04) >> 2) << 8);
            svga->hblank_end_mask = 0x0000007f;
        } else {
            svga->hblankstart     = svga->crtc[1]/* + ((svga->crtc[3] >> 5) & 3)*/;
            svga->hblank_end_mask = 0x0000003f;
        }
        svga->hblank_end_val = svga->htotal - 1 /* + ((svga->crtc[3] >> 5) & 3)*/;

        /* In this mode, the dots per clock are always 8 or 16, never 9 or 18. */
        if (!svga->scrblank && svga->attr_palette_enable)
            svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;

        svga->monitor->mon_overscan_y = 0;
        svga->monitor->mon_overscan_x = 0;

        /* Also make sure vertical blanking starts on display end. */
        svga->vblankstart = svga->dispend;

        svga->linedbl     = 0;
     } else {
        if (banshee->vgaInit0 & 0x40) {
            svga->hblankstart     = (((svga->crtc[0x1a] & 0x10) >> 4) << 8) + svga->crtc[2];
            svga->hblank_end_val  = (svga->crtc[3] & 0x1f) | (((svga->crtc[5] & 0x80) >> 7) << 5) |
                                    (((svga->crtc[0x1a] & 0x20) >> 5) << 6);
            svga->hblank_end_mask = 0x0000007f;
        } else {
            svga->hblankstart     =  svga->crtc[2];
            svga->hblank_end_val  =  (svga->crtc[3] & 0x1f) | (((svga->crtc[5] & 0x80) >> 7) << 5);
            svga->hblank_end_mask =  0x0000003f;
        }
    }

    /*6 R/W Vertical Retrace Start bit 10 0x10
      5 R/W Reserved. -
      4 R/W Vertical Blank Start bit 10. 0x15
      3 R/W Reserved. -
      2 R/W Vertical Display Enable End bit 10 0x12
      1 R/W Reserved. -
      0 R/W Vertical Total bit 10. 0x6*/
    if (svga->crtc[0x1b] & 0x01)
        svga->vtotal += 0x400;
    if (svga->crtc[0x1b] & 0x04)
        svga->dispend += 0x400;
    if (svga->crtc[0x1b] & 0x10)
        svga->vblankstart += 0x400;
    if (svga->crtc[0x1b] & 0x40)
        svga->vsyncstart += 0x400;

#if 0
    banshee_log("svga->hdisp=%i\n", svga->hdisp);
#endif

    svga->interlace = 0;

    if (banshee->vgaInit0 & VGAINIT0_EXTENDED_SHIFT_OUT) {
        switch (VIDPROCCFG_DESKTOP_PIX_FORMAT) {
            case PIX_FORMAT_8:
                svga->render = svga_render_8bpp_highres;
                svga->bpp    = 8;
                break;
            case PIX_FORMAT_RGB565:
                svga->render = (banshee->vidProcCfg & VIDPROCCFG_DESKTOP_TILE) ? banshee_render_16bpp_tiled : svga_render_16bpp_highres;
                svga->bpp    = 16;
                break;
            case PIX_FORMAT_RGB24:
                svga->render = svga_render_24bpp_highres;
                svga->bpp    = 24;
                break;
            case PIX_FORMAT_RGB32:
                svga->render = svga_render_32bpp_highres;
                svga->bpp    = 32;
                break;
            default:
                /* Beige: a guest's value, so no fatal(): nothing shown */
                banshee_log("Unknown pixel format %08x (vgaInit0=%08x)\n", VIDPROCCFG_DESKTOP_PIX_FORMAT, banshee->vgaInit0);
                svga->render = svga_render_blank;
                break;
        }
        if (!(banshee->vidProcCfg & VIDPROCCFG_DESKTOP_TILE) && (banshee->vidProcCfg & VIDPROCCFG_HALF_MODE))
            svga->rowcount = 1;
        else
            svga->rowcount = 0;
        if (banshee->vidProcCfg & VIDPROCCFG_DESKTOP_TILE)
            svga->rowoffset = ((banshee->vidDesktopOverlayStride & 0x3fff) * 128) >> 3;
        else
            svga->rowoffset = (banshee->vidDesktopOverlayStride & 0x3fff) >> 3;
        svga->memaddr_latch                = banshee->vidDesktopStartAddr >> 2;
        banshee->desktop_stride_tiled = (banshee->vidDesktopOverlayStride & 0x3fff) * 128 * 32;
#if 0
        banshee_log("Extended shift out %i rowoffset=%i %02x\n", VIDPROCCFG_DESKTOP_PIX_FORMAT, svga->rowoffset, svga->crtc[1]);
#endif

        svga->char_width = 8;
        svga->split      = 99999;

        if (banshee->vidProcCfg & VIDPROCCFG_2X_MODE) {
            svga->hdisp *= 2;
            svga->dots_per_clock *= 2;
        }

        svga->interlace = !!(banshee->vidProcCfg & VIDPROCCFG_INTERLACE);

        svga->overlay.ena = banshee->vidProcCfg & VIDPROCCFG_OVERLAY_ENABLE;

        svga->overlay.x         = voodoo->overlay.start_x;
        svga->overlay.y         = voodoo->overlay.start_y;
        svga->overlay.cur_xsize = voodoo->overlay.size_x;
        svga->overlay.cur_ysize = voodoo->overlay.size_y;
        svga->overlay.pitch     = (banshee->vidDesktopOverlayStride & VID_STRIDE_OVERLAY_MASK) >> VID_STRIDE_OVERLAY_SHIFT;
        if (banshee->vidProcCfg & VIDPROCCFG_OVERLAY_TILE)
            svga->overlay.pitch *= 128 * 32;
        if (svga->overlay.cur_xsize <= 0 || svga->overlay.cur_ysize <= 0)
            svga->overlay.ena = 0;
        if (svga->overlay.ena) {
#if 0
            banshee_log("Overlay enabled : start=%i,%i end=%i,%i size=%i,%i pitch=%x\n",
                        voodoo->overlay.start_x, voodoo->overlay.start_y,
                        voodoo->overlay.end_x, voodoo->overlay.end_y,
                        voodoo->overlay.size_x, voodoo->overlay.size_y,
                        svga->overlay.pitch);
#endif
            if (!voodoo->overlay.start_x && !voodoo->overlay.start_y && svga->hdisp == voodoo->overlay.size_x && svga->dispend == voodoo->overlay.size_y) {
                /*Overlay is full screen, so don't bother rendering the desktop
                  behind it*/
                svga->render = svga_render_null;
                svga->bpp    = 0;
            }
        }
    } else {
#if 0
        banshee_log("Normal shift out\n");
#endif
        svga->bpp = 8;
    }

    svga->fb_only = (banshee->vidProcCfg & VIDPROCCFG_VIDPROC_ENABLE);

    if (((svga->miscout >> 2) & 3) == 3) {
        int    k    = banshee->pllCtrl0 & 3;
        int    m    = (banshee->pllCtrl0 >> 2) & 0x3f;
        int    n    = (banshee->pllCtrl0 >> 8) & 0xff;
        double freq = (((double) n + 2) / (((double) m + 2) * (double) (1 << k))) * 14318184.0;

        svga->clock = (cpuclock * (float) (1ULL << 32)) / freq;

#if 0
        svga->clock = cpuclock / freq;
#endif

#if 0
        banshee_log("svga->clock = %g %g  m=%i k=%i n=%i\n", freq, freq / 1000000.0, m, k, n);
#endif
    }
}

static void banshee_overlay_line(svga_t *svga, uint32_t *p, int room, int ky, int last, int skip_same);
static void banshee_vsync_callback(svga_t *svga);

/* ---------------------------------------------------------------------------
   Beige: the new VGA core (vid_vga_core.c).
   ------------------------------------------------------------------------- */

/* The dot clock for Misc Output bits 3:2: pllCtrl0 for 3, else the VGA's. */
static double
banshee_core_clock(svga_t *svga, int sel)
{
    const banshee_t *banshee = (const banshee_t *) svga->priv;

    if (sel == 3) {
        const int k = banshee->pllCtrl0 & 3;
        const int m = (banshee->pllCtrl0 >> 2) & 0x3f;
        const int n = (banshee->pllCtrl0 >> 8) & 0xff;

        return (((double) n + 2.0) / (((double) m + 2.0) * (double) (1 << k))) * 14318184.0;
    }
    return (sel == 1) ? 28322000.0 : 25175000.0;
}

/* Byte offsets of a tiled desktop (vidProcCfg bit 24): tiles of 128 bytes by 32 lines,
   4 KB each, stride counting tiles. rel is the byte from the frame's start in a linear view of
   stride x 128 bytes a line. */
static uint32_t
banshee_core_tiled(uint32_t base, uint32_t stride_tiles, uint32_t rel)
{
    const uint32_t lbytes = stride_tiles << 7;
    const uint32_t row    = rel / lbytes;
    const uint32_t col    = rel - row * lbytes;

    return base + ((row & 31) << 7) + (row >> 5) * (stride_tiles << 12) + ((col >> 7) << 12) + (col & 127);
}

static uint32_t
banshee_core_fb_map(svga_t *svga, uint32_t ma)
{
    const banshee_t *banshee = (const banshee_t *) svga->priv;
    const vgacore_t *c       = (const vgacore_t *) svga->vgacore;

    return banshee_core_tiled(c->fb_latch, banshee->core_stride, (ma << 2) - c->fb_latch) >> 2;
}

/* vgaInit0 bits 21:14: the VGA stands at this 64 KB page of the card's memory. Whether the
   vgaInit1 apertures count from there or from the start of memory is not said; taken as part of the
   VGA's address (inferred: 3dfx's drivers and BIOSes leave the base at 0). */
static uint32_t
banshee_core_mem_map(uint32_t a, void *priv)
{
    const svga_t    *svga    = (const svga_t *) priv;
    const banshee_t *banshee = (const banshee_t *) svga->priv;

    return (a + (VGAINIT0_VGA_BASE << 16)) & svga->vram_mask;
}

static void
banshee_core_timing(svga_t *svga)
{
    banshee_t     *banshee = (banshee_t *) svga->priv;
    vgacore_t     *c       = (vgacore_t *) svga->vgacore;
    const uint8_t *cr      = svga->crtc;
    const int      vmul    = (cr[0x17] & 0x04) ? 2 : 1;
    const uint32_t cfg     = banshee->vidProcCfg;
    /* CR1A and CR1B are "only active when VGAINIT0 bit 6 is 1". */
    const uint8_t cr1a = (banshee->vgaInit0 & VGAINIT0_EXTENSIONS) ? cr[0x1a] : 0;
    const uint8_t cr1b = (banshee->vgaInit0 & VGAINIT0_EXTENSIONS) ? cr[0x1b] : 0;

    banshee->core_fb    = 0;
    banshee->core_tiled = 0;
    svga->overlay.ena   = 0;

    /* CR1A: bit 8 of the horizontal total, display end, blank start and sync start (bits 0, 2,
       4, 6); bit 5 the blank end's bit 6, a 7-bit compare. */
    if (cr1a & 0x01)
        c->htotal += 0x100;
    if (cr1a & 0x04)
        c->hdispend += 0x100;
    if (cr1a & 0x10)
        c->hblank_start += 0x100;
    if (cr1a & 0x40)
        c->hsync_start += 0x100;
    if (banshee->vgaInit0 & VGAINIT0_EXTENSIONS) {
        c->hblank_end      = (c->hblank_end & 0x3f) | ((cr1a & 0x20) << 1);
        c->hblank_end_mask = 0x7f;
    }
    /* CR1B: bit 10 of the vertical total, display end, blank start and retrace start. */
    if (cr1b & 0x01)
        c->vtotal += 0x400 * vmul;
    if (cr1b & 0x04)
        c->vdispend += 0x400 * vmul;
    if (cr1b & 0x10)
        c->vblank_start += 0x400 * vmul;
    if (cr1b & 0x40)
        c->vsync_start += 0x400 * vmul;

    /* vgaInit1 bit 20: chain 4 packed, byte A at offset A for the CPU and the CRTC alike (the old
       code's packed_chain4). */
    c->ext.packed = !!(banshee->vgaInit1 & VGAINIT1_PACKED_CHAIN4);

    if (VGAINIT0_VGA_BASE) {
        c->ext.disp_add = VGAINIT0_VGA_BASE << 14;
        c->ext.mem_map  = banshee_core_mem_map;
    }

    if (cfg & VIDPROCCFG_VIDPROC_ENABLE) {
        /* The video processor: the CPU sees the memory as a plain array of bytes (the old code's
           fb_only). */
        c->ext.chain4 = 1;
    }

    if (banshee->vgaInit0 & VGAINIT0_EXTENDED_SHIFT_OUT) {
        const int      fmt    = (cfg >> 18) & 7;
        const uint32_t stride = banshee->vidDesktopOverlayStride & 0x7fff; /* bits 14:0 (V3) */
        const int      tiled  = !!(cfg & VIDPROCCFG_DESKTOP_TILE);
        int            bpp;
        int            pix_w;

        switch (fmt) {
            case PIX_FORMAT_RGB565:
                bpp = 16;
                break;
            case PIX_FORMAT_RGB24:
                bpp = 24;
                break;
            case PIX_FORMAT_RGB32:
                bpp = 32;
                break;
            default:
                bpp = 8;
                break;
        }
        banshee->core_bpp    = bpp >> 3;
        banshee->core_fb     = 1;
        banshee->core_tiled  = tiled;
        banshee->core_stride = stride;
        /* The overlay's colour key reads a tiled desktop by tile rows (banshee_chroma_key()). */
        banshee->desktop_stride_tiled = stride * 128 * 32;

        c->dots         = 8;
        c->dot_div      = 1;
        c->ext.fb       = 1;
        c->ext.gfx      = 1;
        c->ext.dword    = 0;
        c->ext.row_step = 0;
        c->ext.pix8     = (bpp > 8) ? 3 : 1;
        c->ext.hicolor  = (bpp > 8) ? bpp : 0;
        /* The desktop's CLUT (vidProcCfg bits 10, 12): 8 bpp always through it, 16 bpp
           unless bypassed; 24/32 bpp never (the old code's lut_map). */
        c->ext.hicolor_lut = ((bpp == 16) && !(cfg & VIDPROCCFG_DESKTOP_CLUT_BYPASS)) ? 1 : 0;
        c->ext.lut_base    = (cfg & VIDPROCCFG_DESKTOP_CLUT_SEL) ? 256 : 0;
        c->ext.fb_start    = banshee->vidDesktopStartAddr & 0xffffff;
        c->ext.fb_step     = tiled ? (stride << 7) : stride;
        c->ext.fb_mapped   = tiled && stride;
        /* Half mode: the stride is added every other line (V3). */
        c->ext.fb_half = !!(cfg & VIDPROCCFG_HALF_MODE);
        /* 2X mode: "two screen pixels per video clock" (V3 vidProcCfg bit 26), so a character is 16
           pixels at twice the PLL's rate and the line keeps its time; the horizontal counts are half
           the pixels (tdfxfb). */
        if (cfg & VIDPROCCFG_2X_MODE) {
            c->ext.hmul  = 2;
            c->dot_clock = c->dot_clock * 2.0;
            svga->clock /= 2.0;
        }
        /* Interlace is "not supported" (V3); kept as the old code has it. */
        c->ext.ilace = !!(cfg & VIDPROCCFG_INTERLACE);

        /* The overlay window (the old code's, from vidOverlayStartCoords/EndScreenCoord). */
        {
            const voodoo_t *voodoo = banshee->voodoo;

            svga->overlay.ena       = !!(cfg & VIDPROCCFG_OVERLAY_ENABLE);
            svga->overlay.x         = voodoo->overlay.start_x;
            svga->overlay.y         = voodoo->overlay.start_y;
            svga->overlay.cur_xsize = voodoo->overlay.size_x;
            svga->overlay.cur_ysize = voodoo->overlay.size_y;
            svga->overlay.pitch     = (banshee->vidDesktopOverlayStride & VID_STRIDE_OVERLAY_MASK) >> VID_STRIDE_OVERLAY_SHIFT;
            if (cfg & VIDPROCCFG_OVERLAY_TILE)
                svga->overlay.pitch *= 128 * 32;
            if ((svga->overlay.cur_xsize <= 0) || (svga->overlay.cur_ysize <= 0))
                svga->overlay.ena = 0;
        }

        /* A double-scanned low resolution mode (320 pixels on 400 or more lines, or 400 on 600
           scanned twice) shows each pixel twice, as the old core does for the picture's shape. */
        pix_w = c->hdispend * 8 * c->ext.hmul;
        if (!disable_doubling && !svga->override && (c->dot_div == 1) &&
            (((pix_w == 320) && (c->vdispend >= 400)) ||
             ((pix_w == 400) && (c->vdispend >= 600) && (c->ext.fb_half || (cr[0x09] & 0x80))))) {
            c->dot_div   = 2;
            c->dot_clock = c->dot_clock * 2.0;
            svga->clock /= 2.0;
        }
    }

    c->ext.spare_disp = 1;
    if (c->hblank_start == (c->hdispend - 1))
        c->hblank_start++;

    if (cfg & VIDPROCCFG_VIDPROC_ENABLE) {
        /* With the video processor on, blanking is the display enable's inverse: no border (the
           old code's). */
        c->hblank_start    = c->hdispend;
        c->hblank_end      = 0;
        c->hblank_end_mask = 0xffff;
        c->vblank_start    = c->vdispend - 1;
        c->vblank_end      = (c->vtotal / vmul) - 1;
        c->vblank_end_mask = 0xffff;
        c->ext.no_border   = 1;
    }
}

/* Dot d of the display line, or NULL. */
static uint32_t *
banshee_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* The dots a desktop pixel takes in the core's line. */
static int
banshee_core_dpp(const vgacore_t *c)
{
    return c->dot_div;
}

/* The blitter, the 3D engine and the linear aperture mark changedvram (4 KB pages for
   mon_changeframecount frames), not the core's blocks: a desktop line whose pages are marked is
   drawn again. A tiled line's bytes are spread over its tile row. */
static int
banshee_core_changed(banshee_t *banshee, const vgacore_t *c)
{
    svga_t  *svga = &banshee->svga;
    uint32_t base;
    uint32_t len;
    uint32_t lo;
    uint32_t hi;

    if (!banshee->core_fb)
        return 0;
    if (banshee->core_tiled) {
        const uint32_t rel = banshee->core_lin - c->fb_latch;
        const uint32_t row = banshee->core_stride ? (rel / (banshee->core_stride << 7)) : 0;

        base = c->fb_latch + (row >> 5) * (banshee->core_stride << 12);
        len  = (banshee->core_stride << 12) ? (banshee->core_stride << 12) : 4096;
    } else {
        base = banshee->core_lin;
        len  = (uint32_t) c->hdispend * 8 * (uint32_t) c->ext.hmul * (uint32_t) banshee->core_bpp + 64;
    }
    lo = (base & svga->vram_mask) >> 12;
    hi = ((base + len - 1) & svga->vram_mask) >> 12;
    if (hi < lo)
        return 1;
    for (uint32_t pg = lo; pg <= hi; pg++) {
        if (svga->changedvram[pg])
            return 1;
    }
    return 0;
}

/* A new frame: the cursor's registers and the overlay, as they are now. The cursor's pattern
   ends at hwCurLoc (its bottom right; tdfxfb writes x + 63, y + 63). */
static void
banshee_core_new_frame(banshee_t *banshee, int frame)
{
    svga_t *svga = &banshee->svga;

    banshee->shown.frame   = frame;
    banshee->shown.cur_ena = !!(banshee->vidProcCfg & VIDPROCCFG_HWCURSOR_ENA);
    banshee->shown.cur_x   = (int) (banshee->hwCurLoc & 0x7ff) - 63;
    banshee->shown.cur_y   = (int) ((banshee->hwCurLoc >> 16) & 0x7ff) - 63;
    banshee->shown.cur_x11 = !!(banshee->vidProcCfg & VIDPROCCFG_CURSOR_MODE);
    banshee->shown.cur_addr = banshee->hwCurPatAddr & 0xfffff0;
    banshee->shown.cur_c0  = banshee->hwCurC0 & 0xffffff;
    banshee->shown.cur_c1  = banshee->hwCurC1 & 0xffffff;

    svga->overlay_latch   = svga->overlay;
    banshee->shown.ov_ena = banshee->core_fb && svga->overlay.ena;
    banshee->shown.ov_x   = svga->overlay.x;
    banshee->shown.ov_y   = svga->overlay.y;
    banshee->shown.ov_w   = svga->overlay.cur_xsize;
    banshee->shown.ov_h   = svga->overlay.cur_ysize - svga->overlay.yoff;
}

/* One line of the cursor: 16 bytes a row, plane 0 then plane 1, the leftmost pixel in bit 7.
   Windows mode: plane 0 clear shows C0/C1, both set inverts; X11 mode: plane 0 set shows
   C0/C1. Clipped to the line in both (the old code's X11 mode was not). */
static void
banshee_core_cursor(banshee_t *banshee, int row)
{
    svga_t          *svga = &banshee->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    const uint32_t   a    = banshee->shown.cur_addr + ((uint32_t) row << 4);
    const int        dpp  = banshee_core_dpp(c);

    for (int x = 0; x < 64; x++) {
        const int b  = 7 - (x & 7);
        const int p0 = (svga->vram[(a + (x >> 3)) & svga->vram_mask] >> b) & 1;
        const int p1 = (svga->vram[(a + 8 + (x >> 3)) & svga->vram_mask] >> b) & 1;
        uint32_t  col;
        int       mode; /* 0 transparent, 1 colour, 2 invert */

        if (banshee->shown.cur_x11)
            mode = p0 ? 1 : 0;
        else
            mode = !p0 ? 1 : (p1 ? 2 : 0);
        if (!mode)
            continue;
        col = p1 ? banshee->shown.cur_c1 : banshee->shown.cur_c0;
        for (int k = 0; k < dpp; k++) {
            uint32_t *dot = banshee_core_dot(svga, (banshee->shown.cur_x + x) * dpp + k);

            if (dot)
                *dot = (mode == 2) ? (*dot ^ 0xffffff) : col;
        }
    }
}

/* One line of the overlay: the old code's pass (banshee_overlay_line()) into a copy of the
   line's dots, keyed against the desktop line it shows over, then back. */
static void
banshee_core_video(banshee_t *banshee, int line)
{
    svga_t          *svga = &banshee->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    const int        dpp  = banshee_core_dpp(c);
    const int        w    = (banshee->shown.ov_w > 2048) ? 2048 : banshee->shown.ov_w;
    const int        half = !!(banshee->vidProcCfg & VIDPROCCFG_HALF_MODE);
    const int        left = banshee->shown.ov_y + banshee->shown.ov_h - line;

    for (int x = 0; x < w; x++) {
        const uint32_t *dot = banshee_core_dot(svga, (banshee->shown.ov_x + x) * dpp);

        banshee->ov_line[x] = dot ? *dot : 0;
    }
    banshee->desktop_addr = c->fb_latch;
    banshee->desktop_y    = line + 1;
    banshee_overlay_line(svga, banshee->ov_line, w, half ? (line >> 1) : line, left <= (c->ext.ilace ? 2 : 1), 0);
    for (int x = 0; x < w; x++) {
        for (int k = 0; k < dpp; k++) {
            uint32_t *dot = banshee_core_dot(svga, (banshee->shown.ov_x + x) * dpp + k);

            if (dot)
                *dot = banshee->ov_line[x];
        }
    }
}

static int
banshee_core_pointer(svga_t *svga, int line, int draw)
{
    banshee_t       *banshee = (banshee_t *) svga->priv;
    const vgacore_t *c       = (const vgacore_t *) svga->vgacore;
    int              row;
    int              cursor;
    int              video;

    if (banshee->shown.frame != c->frame)
        banshee_core_new_frame(banshee, c->frame);

    row    = line - banshee->shown.cur_y;
    cursor = banshee->shown.cur_ena && (row >= 0) && (row < 64);
    video  = banshee->shown.ov_ena && (banshee->shown.ov_h > 0) && (line >= banshee->shown.ov_y) &&
             (line < (banshee->shown.ov_y + banshee->shown.ov_h));
    if (!draw) {
        banshee->core_line = line;
        banshee->core_lin  = (uint32_t) c->ma_line << 2;
        return cursor || video || banshee_core_changed(banshee, c);
    }
    if (video)
        banshee_core_video(banshee, line);
    if (cursor)
        banshee_core_cursor(banshee, row);
    return 1;
}

/* The start of vertical retrace: the old code's swap and overlay work, then the change marks age
   a frame (the old core's frame-end step); in VGA modes what the blitter or the linear aperture
   wrote is drawn again in full. */
static void
banshee_core_vsync(svga_t *svga)
{
    banshee_t     *banshee = (banshee_t *) svga->priv;
    const uint32_t pages   = (svga->vram_mask >> 12) + 1;
    int            any     = 0;

    banshee_vsync_callback(svga);
    for (uint32_t pg = 0; pg < pages; pg++) {
        if (svga->changedvram[pg]) {
            svga->changedvram[pg]--;
            any = 1;
        }
    }
    if (any && !banshee->core_fb)
        vgacore_invalidate(svga);
}

static void
banshee_core_init(banshee_t *banshee)
{
    svga_t    *svga = &banshee->svga;
    vgacore_t *c;

    /* The retrace interrupt stays the card's (banshee_vblank_start(), pciInit0 bit 18). */
    vgacore_init(svga, VGACORE_NO_IRQ);
    c                    = (vgacore_t *) svga->vgacore;
    c->clock_hz          = banshee_core_clock;
    c->timing_hook       = banshee_core_timing;
    c->pointer           = banshee_core_pointer;
    c->fb_map            = banshee_core_fb_map;
    c->card              = banshee;
    svga->vsync_callback = banshee_core_vsync;
    banshee->shown.frame = -1;
    vgacore_set_ramdac_type(svga, (banshee->vgaInit0 & VGAINIT0_RAMDAC_8BIT) ? RAMDAC_8BIT : RAMDAC_6BIT);
    svga_recalctimings(svga);
}

static uint32_t banshee_ext_inl(uint16_t addr, void *priv);
static void     banshee_ext_outl(uint16_t addr, uint32_t val, void *priv);

static void
banshee_ext_out(uint16_t addr, uint8_t val, void *priv)
{
    uint32_t reg;
    uint32_t shift;

#if 0
    banshee_log("banshee_ext_out: addr=%04x val=%02x\n", addr, val);
#endif

    switch (addr & 0xff) {
        case 0xb0 ... 0xdf:
            banshee_out((addr & 0xff) + 0x300, val, priv);
            break;

        default:
            /* Windows XP banshee.sys sets extended shift out bit with
               an OR m8, imm8 - so byte accesses are in fact possible. */
            shift = (addr & 3) << 3;
            reg   = banshee_ext_inl(addr & 0xfc, priv);
            banshee_ext_outl(addr & 0xfc, (reg & ~(0xff << shift)) | (val << shift), priv);
            break;
    }
}

static void
banshee_ext_outw(uint16_t addr, uint16_t val, void *priv)
{
    uint32_t reg;
    uint32_t shift;

#if 0
    banshee_log("banshee_ext_outw: addr=%04x val=%04x\n", addr, val);
#endif

    switch (addr & 0xff) {
        case 0xb0 ... 0xdf:
            banshee_ext_out(addr, val & 0xff, priv);
            banshee_ext_out(addr + 1, val >> 8, priv);
            break;

        default:
            shift = (addr & 2) << 3;
            reg   = banshee_ext_inl(addr & 0xfc, priv);
            banshee_ext_outl(addr & 0xfc, (reg & ~(0xffff << shift)) | (val << shift), priv);
            break;
    }
}

static void
banshee_ext_outl(uint16_t addr, uint32_t val, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
    voodoo_t  *voodoo  = banshee->voodoo;
    svga_t    *svga    = &banshee->svga;

#if 0
    banshee_log("banshee_ext_outl: addr=%04x val=%08x %04x(%08x):%08x\n", addr, val, CS,cs,cpu_state.pc);
#endif

    if (banshee_vin_log_level()) {
        static uint32_t last[64];
        static uint8_t  seen[64];
        const int       r = (addr & 0xff) >> 2;

        switch (addr & 0xff) {
            case Video_vidProcCfg:
            case Video_vidInFormat:
            case Video_vidInXDecimDeltas:
            case Video_vidInDecimInitErrs:
            case Video_vidInYDecimDeltas:
            case Video_vidInAddr0:
            case Video_vidInAddr1:
            case Video_vidInAddr2:
            case Video_vidInStride:
            case Video_vidOverlayStartCoords:
            case Video_vidOverlayEndScreenCoords:
            case Video_vidOverlayDudx:
            case Video_vidOverlayDudxOffsetSrcWidth:
            case Video_vidOverlayDvdy:
            case Video_vidOverlayDvdyOffset:
            case Video_vidDesktopOverlayStride:
                if (!seen[r] || (last[r] != val))
                    banshee_vin_log("V3 vin: [%02X] = %08X\n", addr & 0xff, val);
                seen[r] = 1;
                last[r] = val;
                break;
            default:
                break;
        }
    }

    /* Beige: on the new VGA core a register the display reads is drawn up to the beam first,
       so a change made in mid-line shows from where the beam is (vgacore_catch_up()). */
    if (banshee->core) {
        switch (addr & 0xff) {
            case Init_vgaInit0:
            case Init_vgaInit1:
            case PLL_pllCtrl0:
            case DAC_dacMode:
            case DAC_dacData:
            case Video_vidProcCfg:
            case Video_hwCurPatAddr:
            case Video_hwCurLoc:
            case Video_hwCurC0:
            case Video_hwCurC1:
            case Video_vidChromaKeyMin:
            case Video_vidChromaKeyMax:
            case Video_vidScreenSize:
            case Video_vidOverlayStartCoords:
            case Video_vidOverlayEndScreenCoords:
            case Video_vidOverlayDudx:
            case Video_vidOverlayDudxOffsetSrcWidth:
            case Video_vidOverlayDvdy:
            case Video_vidOverlayDvdyOffset:
            case Video_vidDesktopStartAddr:
            case Video_vidDesktopOverlayStride:
                vgacore_catch_up(svga);
                break;
            default:
                break;
        }
    }

    switch (addr & 0xff) {
        case Init_pciInit0:
            banshee->pciInit0  = val;
            voodoo->read_time  = (banshee->agp ? agp_nonburst_time : pci_nonburst_time) + (banshee->agp ? agp_burst_time : pci_burst_time) * ((val & 0x100) ? 2 : 1);
            voodoo->burst_time = (banshee->agp ? agp_burst_time : pci_burst_time) * ((val & 0x200) ? 1 : 0);
            voodoo->write_time = (banshee->agp ? agp_nonburst_time : pci_nonburst_time) + voodoo->burst_time;
            break;

        case Init_lfbMemoryConfig:
            banshee->lfbMemoryConfig = val;
#if 0
            banshee_log("lfbMemoryConfig=%08x\n", val);
#endif
            voodoo->tile_base         = (val & 0x1fff) << 12;
            voodoo->tile_stride       = 1024 << ((val >> 13) & 7);
            voodoo->tile_stride_shift = 10 + ((val >> 13) & 7);
            voodoo->tile_x            = ((val >> 16) & 0x7f) * 128;
            voodoo->tile_x_real       = ((val >> 16) & 0x7f) * 128 * 32;
            break;

        case Init_miscInit0:
            banshee->miscInit0    = val;
            voodoo->y_origin_swap = (val & MISCINIT0_Y_ORIGIN_SWAP_MASK) >> MISCINIT0_Y_ORIGIN_SWAP_SHIFT;
            break;
        case Init_miscInit1:
            banshee->miscInit1 = val;
            break;
        case Init_dramInit0:
            banshee->dramInit0 = val;
            break;
        case Init_dramInit1:
            banshee->dramInit1 = val;
            break;
        case Init_agpInit0:
            banshee->agpInit0 = val;
            break;

        case Init_2dCommand:
            banshee->command_2d = val;
            break;
        case Init_2dSrcBaseAddr:
            banshee->srcBaseAddr_2d = val;
            break;
        case Init_vgaInit0:
            banshee->vgaInit0 = val;
            if (banshee->core)
                vgacore_set_ramdac_type(svga, (val & VGAINIT0_RAMDAC_8BIT ? RAMDAC_8BIT : RAMDAC_6BIT));
            else
                svga_set_ramdac_type(svga, (val & VGAINIT0_RAMDAC_8BIT ? RAMDAC_8BIT : RAMDAC_6BIT));
            if (banshee->core) {
                if (!(val & VGAINIT0_WAKEUP_3C3))
                    banshee->vga_asleep = 0;
                banshee_core_window(banshee);
            }
            svga_recalctimings(svga);
            break;
        case Init_vgaInit1:
            if (banshee->core && ((banshee->vgaInit1 ^ val) & 0x00100000)) {
                banshee->vgaInit1 = val;
                svga_recalctimings(svga);
            }
            banshee->vgaInit1   = val;
            svga->write_bank    = (val & 0x3ff) << 15;
            svga->read_bank     = ((val >> 10) & 0x3ff) << 15;
            svga->packed_chain4 = !!(val & 0x00100000);
            svga->fast          = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                                  ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) &&
                                  !(svga->adv_flags & FLAG_ADDR_BY8);
            if (banshee->core)
                vgacore_path_changed(svga);
            break;

        case PLL_pllCtrl0:
            banshee->pllCtrl0 = val;
            if (banshee->core)
                svga_recalctimings(svga);
            break;
        case PLL_pllCtrl1:
            banshee->pllCtrl1 = val;
            break;
        case PLL_pllCtrl2:
            banshee->pllCtrl2 = val;
            break;

        case DAC_dacMode:
            banshee->dacMode = val;
            svga->dpms       = !!(val & 0x0a);
            svga_recalctimings(svga);
            break;
        case DAC_dacAddr:
            banshee->dacAddr = val & 0x1ff;
            break;
        case DAC_dacData:
            svga->pallook[banshee->dacAddr] = val & 0xffffff;
            svga->fullchange                = voodoo->monitor->mon_changeframecount;
            if (banshee->core)
                vgacore_invalidate(svga);
            break;

        case Video_vidProcCfg:
            banshee->vidProcCfg = val;
#if 0
            banshee_log("vidProcCfg=%08x\n", val);
#endif
            banshee->overlay_pix_fmt = (val & VIDPROCCFG_OVERLAY_PIX_FORMAT_MASK) >> VIDPROCCFG_OVERLAY_PIX_FORMAT_SHIFT;
            svga->hwcursor.ena       = val & VIDPROCCFG_HWCURSOR_ENA;
            svga->fullchange         = voodoo->monitor->mon_changeframecount;
            svga->lut_map            = !(val & VIDPROCCFG_DESKTOP_CLUT_BYPASS) && (svga->bpp < 24);
            svga_recalctimings(svga);
            break;

        case Video_maxRgbDelta:
            banshee->voodoo->scrfilterThreshold = val;
            if (val > 0x00)
                banshee->voodoo->scrfilterEnabled = 1;
            else
                banshee->voodoo->scrfilterEnabled = 0;
            voodoo_threshold_check(banshee->voodoo);
            banshee_log("Banshee Filter: %06x\n", val);
            break;

        case Video_hwCurPatAddr:
            banshee->hwCurPatAddr = val;
            svga->hwcursor.addr   = (val & 0xfffff0) + (svga->hwcursor.yoff * 16);
            break;
        case Video_hwCurLoc:
            banshee->hwCurLoc = val;
            svga->hwcursor.x  = (val & 0x7ff) - 64;
            svga->hwcursor.y  = ((val >> 16) & 0x7ff) - 64;
            if (svga->hwcursor.y < 0) {
                svga->hwcursor.yoff = -svga->hwcursor.y;
                svga->hwcursor.y    = 0;
            } else
                svga->hwcursor.yoff = 0;
            svga->hwcursor.addr      = (banshee->hwCurPatAddr & 0xfffff0) + (svga->hwcursor.yoff * 16);
            svga->hwcursor.cur_xsize = 64;
            svga->hwcursor.cur_ysize = 64;
#if 0
            banshee_log("hwCurLoc %08x %i\n", val, svga->hwcursor.y);
#endif
            break;
        case Video_hwCurC0:
            banshee->hwCurC0 = val;
            break;
        case Video_hwCurC1:
            banshee->hwCurC1 = val;
            break;

        case Video_vidSerialParallelPort:
            banshee_vmi_host_write(banshee, banshee->vidSerialParallelPort, val);
            banshee->vidSerialParallelPort = val;
#if 0
            banshee_log("vidSerialParallelPort: write %08x %08x %04x(%08x):%08x\n", val, val & (VIDSERIAL_DDC_DCK_W | VIDSERIAL_DDC_DDA_W), CS,cs,cpu_state.pc);
#endif
            i2c_gpio_set(banshee->i2c_ddc, !!(val & VIDSERIAL_DDC_DCK_W), !!(val & VIDSERIAL_DDC_DDA_W));
            i2c_gpio_set(banshee->i2c, !!(val & VIDSERIAL_I2C_SCK_W), !!(val & VIDSERIAL_I2C_SDA_W));
            break;

        case Video_vidChromaKeyMin:
            banshee->vidChromaKeyMin = val;
            break;

        case Video_vidChromaKeyMax:
            banshee->vidChromaKeyMax = val;
            break;

        /* Beige: video-in / TV-out registers, held */
        case Video_vidTvOutBlankVCount:
            banshee->vidTvOutBlankVCount = val;
            break;
        case Video_vidInFormat:
            if (!(val & VIDIN_VMI_ENABLE) || ((val ^ banshee->vidInFormat) & (3 << VIDIN_BUFFERS_SHIFT))) {
                banshee->vin_done      = VIDIN_STATUS_NONE_READY;
                banshee->vin_done_even = 0;
                banshee->vin_buf       = 0;
                banshee->vin_weave_odd = 0;
            }
            banshee->vidInFormat = val;
            break;
        case Video_vidInStatus: /* read only on the Banshee */
            if (banshee->type != TYPE_BANSHEE)
                banshee->vidTvOutBlankHCount = val;
            break;
        case Video_vidInXDecimDeltas:
            banshee->vidInXDecimDeltas = val;
            break;
        case Video_vidInDecimInitErrs:
            banshee->vidInDecimInitErrs = val;
            break;
        case Video_vidInYDecimDeltas:
            banshee->vidInYDecimDeltas = val;
            break;
        case Video_vidPixelBufThold:
            banshee->vidPixelBufThold = val & 0x3ffff;
            break;
        case Video_vidInAddr0:
        case Video_vidInAddr1:
        case Video_vidInAddr2:
            banshee->vidInAddr[((addr & 0xff) - Video_vidInAddr0) >> 2] = val & 0xffffff;
            break;
        case Video_vidInStride:
            banshee->vidInStride = val & 0x7fff;
            break;

        case Video_vidScreenSize:
            banshee->vidScreenSize = val;
            voodoo->h_disp         = (val & 0xfff) + 1;
            voodoo->v_disp         = (val >> 12) & 0xfff;
            break;
        case Video_vidOverlayStartCoords:
            voodoo->overlay.vidOverlayStartCoords = val;
            voodoo->overlay.start_x               = val & OVERLAY_START_X_MASK;
            voodoo->overlay.start_y               = (val & OVERLAY_START_Y_MASK) >> OVERLAY_START_Y_SHIFT;
            voodoo->overlay.size_x                = (voodoo->overlay.end_x - voodoo->overlay.start_x) + 1;
            voodoo->overlay.size_y                = (voodoo->overlay.end_y - voodoo->overlay.start_y) + 1;
            svga_recalctimings(svga);
            break;
        case Video_vidOverlayEndScreenCoords:
            voodoo->overlay.vidOverlayEndScreenCoords = val;
            voodoo->overlay.end_x                     = val & OVERLAY_END_X_MASK;
            voodoo->overlay.end_y                     = (val & OVERLAY_END_Y_MASK) >> OVERLAY_END_Y_SHIFT;
            voodoo->overlay.size_x                    = (voodoo->overlay.end_x - voodoo->overlay.start_x) + 1;
            voodoo->overlay.size_y                    = (voodoo->overlay.end_y - voodoo->overlay.start_y) + 1;
            svga_recalctimings(svga);
            break;
        case Video_vidOverlayDudx:
            voodoo->overlay.vidOverlayDudx = val & VID_DUDX_MASK;
#if 0
            banshee_log("vidOverlayDudx=%08x\n", val);
#endif
            break;
        case Video_vidOverlayDudxOffsetSrcWidth:
            voodoo->overlay.vidOverlayDudxOffsetSrcWidth = val;
            voodoo->overlay.overlay_bytes                = (val & OVERLAY_SRC_WIDTH_MASK) >> OVERLAY_SRC_WIDTH_SHIFT;
#if 0
            banshee_log("vidOverlayDudxOffsetSrcWidth=%08x\n", val);
#endif
            break;
        case Video_vidOverlayDvdy:
            voodoo->overlay.vidOverlayDvdy = val & VID_DVDY_MASK;
#if 0
            banshee_log("vidOverlayDvdy=%08x\n", val);
#endif
            break;
        case Video_vidOverlayDvdyOffset:
            voodoo->overlay.vidOverlayDvdyOffset = val;
            break;

        case Video_vidDesktopStartAddr:
            banshee->vidDesktopStartAddr = val & 0xffffff;
#if 0
            banshee_log("vidDesktopStartAddr=%08x\n", val);
#endif
            svga->fullchange = voodoo->monitor->mon_changeframecount;
            svga_recalctimings(svga);
            break;
        case Video_vidDesktopOverlayStride:
            banshee->vidDesktopOverlayStride = val;
#if 0
            banshee_log("vidDesktopOverlayStride=%08x\n", val);
#endif
            svga->fullchange = voodoo->monitor->mon_changeframecount;
            svga_recalctimings(svga);
            break;
        default:
#if 0
            fatal("bad banshee_ext_outl: addr=%04x val=%08x\n", addr, val);
#endif
            break;
    }
}

static uint8_t
banshee_ext_in(uint16_t addr, void *priv)
{
    uint8_t ret = 0xff;

    switch (addr & 0xff) {
        case 0xb0 ... 0xdf:
            ret = banshee_in((addr & 0xff) + 0x300, priv);
            break;

        default:
            ret = banshee_ext_inl(addr & 0xfc, priv) >> ((addr & 3) << 3);
            break;
    }

#if 0
    banshee_log("banshee_ext_in: addr=%04x val=%02x\n", addr, ret);
#endif

    return ret;
}

static uint16_t
banshee_ext_inw(uint16_t addr, void *priv)
{
    uint16_t ret;

    switch (addr & 0xff) {
        case 0xb0 ... 0xdf:
            ret = banshee_ext_in(addr, priv);
            ret |= banshee_ext_in(addr + 1, priv) << 8;
            break;

        default:
            ret = banshee_ext_inl(addr & 0xfc, priv) >> ((addr & 2) << 3);
            break;
    }

    return ret;
}

/* Whether the card still works on what it was given. What waits in the register
   FIFO counts too: until its thread wakes up, voodoo_busy is still 0 and a
   queued 2D command would read as done. The render threads come last, as the
   FIFO thread gives them work until it goes idle. */
static int
banshee_busy(const voodoo_t *voodoo)
{
    return !FIFO_EMPTY || (voodoo->cmdfifo_depth_rd != voodoo->cmdfifo_depth_wr) ||
           (voodoo->cmdfifo_depth_rd_2 != voodoo->cmdfifo_depth_wr_2) ||
           voodoo->voodoo_busy || voodoo_render_busy(voodoo);
}

static uint32_t
banshee_status(banshee_t *banshee)
{
    voodoo_t     *voodoo       = banshee->voodoo;
    const svga_t *svga         = &banshee->svga;
    int           fifo_entries = FIFO_ENTRIES;
    int           swap_count   = voodoo->swap_count;
    int           written      = voodoo->cmd_written + voodoo->cmd_written_fifo + voodoo->cmd_written_fifo_2;
    int           busy;
    uint32_t      ret          = 0;

    voodoo_cmdfifo_publish(voodoo);
    busy = (written - voodoo->cmd_read) || banshee_busy(voodoo);

    if (fifo_entries < 0x20)
        ret |= 0x1f - fifo_entries;
    else
        ret |= 0x1f;
    if (fifo_entries)
        ret |= 0x20;
    if (swap_count < 7)
        ret |= (swap_count << 28);
    else
        ret |= (7 << 28);
    /* The new core only works cgastat out when 3DAh is read. */
    if (!(svga->vgacore ? vgacore_vretrace(&banshee->svga) : (svga->cgastat & 8)))
        ret |= 0x40;

    if (busy)
        ret |= 0x780; /*Busy*/

    if (voodoo->cmdfifo_depth_rd != voodoo->cmdfifo_depth_wr)
        ret |= (1 << 11);

    if (voodoo->cmdfifo_depth_rd_2 != voodoo->cmdfifo_depth_wr_2)
        ret |= (1 << 12);

    if (!voodoo->voodoo_busy)
        voodoo_wake_fifo_thread(voodoo);

#if 0
    banshee_log("banshee_status: busy %i  %i (%i %i)  %i   %i %i  %04x(%08x):%08x %08x\n", busy, written, voodoo->cmd_written, voodoo->cmd_written_fifo, voodoo->cmd_read, voodoo->cmdfifo_depth_rd, voodoo->cmdfifo_depth_wr, CS,cs,cpu_state.pc, ret);
#endif

    return ret;
}

static uint32_t
banshee_ext_inl(uint16_t addr, void *priv)
{
    banshee_t      *banshee = (banshee_t *) priv;
    const voodoo_t *voodoo  = banshee->voodoo;
    const svga_t   *svga    = &banshee->svga;
    uint32_t        ret     = 0xffffffff;

    cycles -= voodoo->read_time;

    switch (addr & 0xff) {
        case Init_status:
            ret = banshee_status(banshee);
#if 0
            banshee_log("Read status reg! %04x(%08x):%08x\n", CS, cs, cpu_state.pc);
#endif
            break;
        case Init_pciInit0:
            ret = banshee->pciInit0;
            break;
        case Init_lfbMemoryConfig:
            ret = banshee->lfbMemoryConfig;
            break;

        case Init_miscInit0:
            ret = banshee->miscInit0;
            break;
        case Init_miscInit1:
            ret = banshee->miscInit1;
            break;
        case Init_dramInit0:
            ret = banshee->dramInit0;
            break;
        case Init_dramInit1:
            ret = banshee->dramInit1;
            break;
        case Init_agpInit0:
            ret = banshee->agpInit0;
            break;

        case Init_vgaInit0:
            ret = banshee->vgaInit0;
            break;
        case Init_vgaInit1:
            ret = banshee->vgaInit1;
            break;

        case Init_2dCommand:
            ret = banshee->command_2d;
            break;
        case Init_2dSrcBaseAddr:
            ret = banshee->srcBaseAddr_2d;
            break;
        case Init_strapInfo:
            ret = 0x00000040; /*8 MB SGRAM, PCI, IRQ enabled, 32kB BIOS*/
            break;

        case PLL_pllCtrl0:
            ret = banshee->pllCtrl0;
            break;
        case PLL_pllCtrl1:
            ret = banshee->pllCtrl1;
            break;
        case PLL_pllCtrl2:
            ret = banshee->pllCtrl2;
            break;

        case DAC_dacMode:
            ret = banshee->dacMode;
            break;
        case DAC_dacAddr:
            ret = banshee->dacAddr;
            break;
        case DAC_dacData:
            ret = svga->pallook[banshee->dacAddr];
            break;

        case Video_maxRgbDelta:
            ret = voodoo->scrfilterThreshold;
            break;

        case Video_vidProcCfg:
            ret = banshee->vidProcCfg;
            break;

        case Video_hwCurPatAddr:
            ret = banshee->hwCurPatAddr;
            break;
        case Video_hwCurLoc:
            ret = banshee->hwCurLoc;
            break;
        case Video_hwCurC0:
            ret = banshee->hwCurC0;
            break;
        case Video_hwCurC1:
            ret = banshee->hwCurC1;
            break;

        case Video_vidSerialParallelPort:
            ret = banshee->vidSerialParallelPort & ~(VIDSERIAL_DDC_DCK_R | VIDSERIAL_DDC_DDA_R | VIDSERIAL_I2C_SCK_R | VIDSERIAL_I2C_SDA_R);
            if (banshee->vidSerialParallelPort & VIDSERIAL_DDC_EN) {
                if (i2c_gpio_get_scl(banshee->i2c_ddc))
                    ret |= VIDSERIAL_DDC_DCK_R;
                if (i2c_gpio_get_sda(banshee->i2c_ddc))
                    ret |= VIDSERIAL_DDC_DDA_R;
            }
            if (banshee->vidSerialParallelPort & VIDSERIAL_I2C_EN) {
                if (i2c_gpio_get_scl(banshee->i2c))
                    ret |= VIDSERIAL_I2C_SCK_R;
                if (i2c_gpio_get_sda(banshee->i2c))
                    ret |= VIDSERIAL_I2C_SDA_R;
            }
            ret = banshee_vmi_host_read(banshee, ret);
#if 0
            banshee_log("vidSerialParallelPort: read %08x %08x  %04x(%08x):%08x\n", ret, ret & (VIDSERIAL_DDC_DCK_R | VIDSERIAL_DDC_DDA_R), CS,cs,cpu_state.pc);
#endif
            break;

        case Video_vidChromaKeyMin:
            ret = banshee->vidChromaKeyMin;
            break;
        case Video_vidChromaKeyMax:
            ret = banshee->vidChromaKeyMax;
            break;

        /* Beige: video-in / TV-out registers */
        case Video_vidTvOutBlankVCount:
            ret = banshee->vidTvOutBlankVCount;
            break;
        case Video_vidInFormat:
            ret = banshee->vidInFormat;
            break;
        case Video_vidInStatus:
            if (banshee->type == TYPE_BANSHEE)
                ret = banshee_vidin_status(banshee);
            else
                ret = banshee->vidTvOutBlankHCount;
            break;
        case Video_vidInXDecimDeltas:
            ret = banshee->vidInXDecimDeltas;
            break;
        case Video_vidInDecimInitErrs:
            ret = banshee->vidInDecimInitErrs;
            break;
        case Video_vidInYDecimDeltas:
            ret = banshee->vidInYDecimDeltas;
            break;
        case Video_vidPixelBufThold:
            ret = banshee->vidPixelBufThold;
            break;
        case Video_vidCurrentLine:
            if (banshee->core) {
                /* The line the beam is on. */
                int hc;
                int vc;

                vgacore_beam(&banshee->svga, &hc, &vc);
                ret = vc & 0x7ff;
            } else
                ret = svga->vc & 0x7ff;
            if (banshee->type != TYPE_BANSHEE)
                ret |= banshee_vidin_status(banshee) << 16;
            break;
        case Video_vidInAddr0:
        case Video_vidInAddr1:
        case Video_vidInAddr2:
            ret = banshee->vidInAddr[((addr & 0xff) - Video_vidInAddr0) >> 2];
            break;
        case Video_vidInStride:
            ret = banshee->vidInStride;
            break;
        case Video_vidCurrOverlayStartAddr:
            ret = svga->overlay.addr & 0xffffff;
            break;

        case Video_vidScreenSize:
            ret = banshee->vidScreenSize;
            break;
        case Video_vidOverlayStartCoords:
            ret = voodoo->overlay.vidOverlayStartCoords;
            break;
        case Video_vidOverlayEndScreenCoords:
            ret = voodoo->overlay.vidOverlayEndScreenCoords;
            break;
        case Video_vidOverlayDudx:
            ret = voodoo->overlay.vidOverlayDudx;
            break;
        case Video_vidOverlayDudxOffsetSrcWidth:
            ret = voodoo->overlay.vidOverlayDudxOffsetSrcWidth;
            break;
        case Video_vidOverlayDvdy:
            ret = voodoo->overlay.vidOverlayDvdy;
            break;
        case Video_vidOverlayDvdyOffset:
            ret = voodoo->overlay.vidOverlayDvdyOffset;
            break;

        case Video_vidDesktopStartAddr:
            ret = banshee->vidDesktopStartAddr;
            break;
        case Video_vidDesktopOverlayStride:
            ret = banshee->vidDesktopOverlayStride;
            break;

        default:
#if 0
            fatal("bad banshee_ext_inl: addr=%04x\n", addr);
#endif
            break;
    }

#if 0
    if (addr)
        banshee_log("banshee_ext_inl: addr=%04x val=%08x\n", addr, ret);
#endif

    return ret;
}

static uint32_t banshee_reg_readl(uint32_t addr, void *priv);

static uint8_t
banshee_reg_read(uint32_t addr, void *priv)
{
#if 0
    banshee_log("banshee_reg_read: addr=%08x\n", addr);
#endif
    return banshee_reg_readl(addr & ~3, priv) >> (8 * (addr & 3));
}

static uint16_t
banshee_reg_readw(uint32_t addr, void *priv)
{
#if 0
    banshee_log("banshee_reg_readw: addr=%08x\n", addr);
#endif
    return banshee_reg_readl(addr & ~3, priv) >> (8 * (addr & 2));
}

static uint32_t
banshee_cmd_read(banshee_t *banshee, uint32_t addr)
{
    const voodoo_t *voodoo = banshee->voodoo;
    uint32_t        ret    = 0xffffffff;

    switch (addr & 0x1fc) {
        case Agp_agpHostAddressLow:
            ret = banshee->agpHostAddressLow;
            break;

        case Agp_agpHostAddressHigh:
            ret = banshee->agpHostAddressHigh;
            break;

        case Agp_agpGraphicsAddress:
            ret = banshee->agpGraphicsAddress;
            break;

        case Agp_agpGraphicsStride:
            ret = banshee->agpGraphicsStride;
            break;

        case Agp_agpReqSize:
            ret = banshee->agpReqSize;
            break;

        case Agp_agpMoveCMD:
            ret = banshee->agpMoveCMD;
            break;

        case cmdBaseAddr0:
            ret = voodoo->cmdfifo_base >> 12;
#if 0
            banshee_log("Read cmdfifo_base %08x\n", ret);
#endif
            break;

        case cmdRdPtrL0:
            ret = voodoo->cmdfifo_rp;
#if 0
            banshee_log("Read cmdfifo_rp %08x\n", ret);
#endif
            break;

        case cmdFifoDepth0:
            ret = voodoo->cmdfifo_depth_wr - voodoo->cmdfifo_depth_rd;
#if 0
            banshee_log("Read cmdfifo_depth %08x\n", ret);
#endif
            break;

        case cmdStatus0:
            ret = voodoo->cmd_status;
            break;

        case cmdBaseSize0:
            ret = voodoo->cmdfifo_size;
            if (voodoo->cmdfifo_enabled)
                ret |= 0x100;
            if (voodoo->cmdfifo_in_agp)
                ret |= 0x200;
            break;

        case cmdBaseAddr1:
            ret = voodoo->cmdfifo_base_2 >> 12;
#if 0
            banshee_log("Read cmdfifo_base %08x\n", ret);
#endif
            break;

        case cmdRdPtrL1:
            ret = voodoo->cmdfifo_rp_2;
#if 0
            banshee_log("Read cmdfifo_rp %08x\n", ret);
#endif
            break;

        case cmdFifoDepth1:
            ret = voodoo->cmdfifo_depth_wr_2 - voodoo->cmdfifo_depth_rd_2;
#if 0
            banshee_log("Read cmdfifo_depth %08x\n", ret);
#endif
            break;

        case cmdStatus1:
            ret = voodoo->cmd_status_2;
            break;

        case cmdBaseSize1:
            ret = voodoo->cmdfifo_size_2;
            if (voodoo->cmdfifo_enabled_2)
                ret |= 0x100;
            if (voodoo->cmdfifo_in_agp_2)
                ret |= 0x200;
            break;

        case 0x108:
            break;

        default:
            /* Beige: a guest's read, so no fatal() */
            banshee_log("Unknown banshee_cmd_read 0x%08x (reg 0x%03x)\n", addr, addr & 0x1fc);
            break;
    }

    return ret;
}

static uint32_t
banshee_reg_readl(uint32_t addr, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
    voodoo_t  *voodoo  = banshee->voodoo;
    uint32_t   ret     = 0xffffffff;

    cycles -= voodoo->read_time;

    switch (addr & 0x1f00000) {
        case 0x0000000: /*IO remap*/
            if (!(addr & 0x80000))
                ret = banshee_ext_inl(addr & 0xff, banshee);
            else {
                voodoo_cmdfifo_publish(voodoo);
                ret = banshee_cmd_read(banshee, addr);
            }
            break;

        case 0x0100000: /*2D registers*/
            voodoo_flush(voodoo);
            switch (addr & 0x1fc) {
                case SST_status:
                    ret = banshee_status(banshee);
                    break;

                case SST_intrCtrl:
                    ret = banshee_read_intrctrl(banshee);
                    break;

                case 0x08:
                    ret = voodoo->banshee_blt.clip0Min;
                    break;
                case 0x0c:
                    ret = voodoo->banshee_blt.clip0Max;
                    break;
                case 0x10:
                    ret = voodoo->banshee_blt.dstBaseAddr;
                    break;
                case 0x14:
                    ret = voodoo->banshee_blt.dstFormat;
                    break;
                case 0x34:
                    ret = voodoo->banshee_blt.srcBaseAddr;
                    break;
                case 0x38:
                    ret = voodoo->banshee_blt.commandExtra;
                    break;
                case 0x5c:
                    ret = voodoo->banshee_blt.srcXY;
                    break;
                case 0x60:
                    ret = voodoo->banshee_blt.colorBack;
                    break;
                case 0x64:
                    ret = voodoo->banshee_blt.colorFore;
                    break;
                case 0x68:
                    ret = voodoo->banshee_blt.dstSize;
                    break;
                case 0x6c:
                    ret = voodoo->banshee_blt.dstXY;
                    break;
                case 0x70:
                    ret = voodoo->banshee_blt.command;
                    break;
                default:
                    banshee_log("banshee_reg_readl: addr=%08x\n", addr);
            }
            break;

        case 0x0200000:
        case 0x0300000:
        case 0x0400000:
        case 0x0500000: /*3D registers*/
            switch (addr & 0x3fc) {
                case SST_status:
                    ret = banshee_status(banshee);
                    break;

                case SST_intrCtrl:
                    ret = banshee_read_intrctrl(banshee);
                    break;

                case SST_fbzColorPath:
                    voodoo_flush(voodoo);
                    ret = voodoo->params.fbzColorPath;
                    break;
                case SST_fogMode:
                    voodoo_flush(voodoo);
                    ret = voodoo->params.fogMode;
                    break;
                case SST_alphaMode:
                    voodoo_flush(voodoo);
                    ret = voodoo->params.alphaMode;
                    break;
                case SST_fbzMode:
                    voodoo_flush(voodoo);
                    ret = voodoo->params.fbzMode;
                    break;
                case SST_lfbMode:
                    voodoo_flush(voodoo);
                    ret = voodoo->lfbMode;
                    break;
                case SST_clipLeftRight:
                    ret = voodoo->params.clipRight | (voodoo->params.clipLeft << 16);
                    break;
                case SST_clipLowYHighY:
                    ret = voodoo->params.clipHighY | (voodoo->params.clipLowY << 16);
                    break;

                case SST_clipLeftRight1:
                    ret = voodoo->params.clipRight1 | (voodoo->params.clipLeft1 << 16);
                    break;
                case SST_clipTopBottom1:
                    ret = voodoo->params.clipHighY1 | (voodoo->params.clipLowY1 << 16);
                    break;

                case SST_stipple:
                    voodoo_flush(voodoo);
                    ret = voodoo->params.stipple;
                    break;
                case SST_color0:
                    voodoo_flush(voodoo);
                    ret = voodoo->params.color0;
                    break;
                case SST_color1:
                    voodoo_flush(voodoo);
                    ret = voodoo->params.color1;
                    break;

                case SST_fbiPixelsIn:
                    ret = voodoo->fbiPixelsIn & 0xffffff;
                    break;
                case SST_fbiChromaFail:
                    ret = voodoo->fbiChromaFail & 0xffffff;
                    break;
                case SST_fbiZFuncFail:
                    ret = voodoo->fbiZFuncFail & 0xffffff;
                    break;
                case SST_fbiAFuncFail:
                    ret = voodoo->fbiAFuncFail & 0xffffff;
                    break;
                case SST_fbiPixelsOut:
                    ret = voodoo->fbiPixelsOut & 0xffffff;
                    break;

                default:
                    banshee_log("banshee_reg_readl: 3D addr=%08x\n", addr);
                    break;
            }
            break;

        default:
            break;
    }

#if 0
    if (addr != 0xe0000000)
        banshee_log("banshee_reg_readl: addr=%08x ret=%08x %04x(%08x):%08x\n", addr, ret, CS,cs,cpu_state.pc);
#endif

    return ret;
}

static void
banshee_reg_write(uint32_t addr, uint8_t val, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;

#if 0
    banshee_log("banshee_reg_writeb: addr=%08x val=%02x\n", addr, val);
#endif
    if (!(addr & 0x1f80000)) /*IO remap*/
        banshee_ext_out(addr & 0xff, val, banshee);
}

static void
banshee_reg_writew(uint32_t addr, uint16_t val, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
    voodoo_t  *voodoo  = banshee->voodoo;

    cycles -= voodoo->write_time;

#if 0
    banshee_log("banshee_reg_writew: addr=%08x val=%04x\n", addr, val);
#endif
    switch (addr & 0x1f00000) {
        case 0x0000000: /*IO remap*/
            if (!(addr & 0x80000))
                banshee_ext_outw(addr & 0xff, val, banshee);
            break;

        case 0x1000000:
        case 0x1100000:
        case 0x1200000:
        case 0x1300000: /*3D LFB*/
        case 0x1400000:
        case 0x1500000:
        case 0x1600000:
        case 0x1700000:
        case 0x1800000:
        case 0x1900000:
        case 0x1a00000:
        case 0x1b00000:
        case 0x1c00000:
        case 0x1d00000:
        case 0x1e00000:
        case 0x1f00000:
            voodoo_queue_command(voodoo, (addr & 0xffffff) | FIFO_WRITEW_FB, val);
            break;

        default:
            break;
    }
}

void
banshee_cmd_write(void *priv, uint32_t addr, uint32_t val)
{
    banshee_t *banshee = (banshee_t *) priv;
    voodoo_t *voodoo   = banshee->voodoo;
#if 0
    banshee_log("banshee_cmd_write: addr=%03x val=%08x\n", addr & 0x1fc, val);
#endif
    switch (addr & 0x1fc) {
        case Agp_agpHostAddressLow:
            banshee->agpHostAddressLow = val;
            break;

        case Agp_agpHostAddressHigh:
            banshee->agpHostAddressHigh = val;
            break;

        case Agp_agpGraphicsAddress:
            banshee->agpGraphicsAddress = val;
            break;

        case Agp_agpGraphicsStride:
            banshee->agpGraphicsStride = val;
            break;

        case Agp_agpReqSize:
            banshee->agpReqSize = val;
            break;

        case Agp_agpMoveCMD: {
            uint32_t src_addr = banshee->agpHostAddressLow;
            uint32_t src_width = banshee->agpHostAddressHigh & 0x3fff;
            uint32_t src_stride = (banshee->agpHostAddressHigh >> 14) & 0x3fff;
            uint32_t src_end = src_addr + (banshee->agpReqSize & 0xfffff); /* don't know whether or not stride is accounted for! */
            uint32_t dest_addr = banshee->agpGraphicsAddress & 0x3ffffff;
            uint32_t dest_stride = banshee->agpGraphicsStride & 0x7fff;
#if 0
            banshee_log("AGP: %d bytes W%d from %08x S%d to %d:%08x S%d\n", src_end - src_addr, src_width, src_addr, src_stride, (val >> 3) & 3, dest_addr, dest_stride);
#endif
            banshee->agpMoveCMD = val;
            switch ((val >> 3) & 3) {
                case 0: /*Linear framebuffer (Banshee)*/
                case 1: /*Planar YUV*/
                    if (voodoo->texture_present[0][(dest_addr & voodoo->texture_mask) >> TEX_DIRTY_SHIFT]) {
#if 0
                        banshee_log("texture_present at %08x %i\n", dest_addr, (dest_addr & voodoo->texture_mask) >> TEX_DIRTY_SHIFT);
#endif
                        flush_texture_cache(voodoo, dest_addr & voodoo->texture_mask, 0);
                    }
                    if (voodoo->texture_present[1][(dest_addr & voodoo->texture_mask) >> TEX_DIRTY_SHIFT]) {
#if 0
                        banshee_log("texture_present at %08x %i\n", dest_addr, (dest_addr & voodoo->texture_mask) >> TEX_DIRTY_SHIFT);
#endif
                        flush_texture_cache(voodoo, dest_addr & voodoo->texture_mask, 1);
                    }
                    while ((src_addr < src_end) && (dest_addr <= voodoo->fb_mask)) {
                        dma_bm_read(src_addr, &voodoo->fb_mem[dest_addr], MIN(src_width, voodoo->fb_mask - dest_addr), 4);
                        src_addr += src_stride;
                        dest_addr += dest_stride;
                    }
                    break;
                case 2: /*Framebuffer*/
                    src_width &= ~3;
                    while (src_addr < src_end) {
                        for (uint32_t i = 0; i < src_width; i += 4)
                            voodoo_fb_writel(dest_addr + i, mem_readl_phys(src_addr + i), voodoo);
                        src_addr += src_stride;
                        dest_addr += dest_stride;
                    }
                    break;
                case 3: /*Texture*/
                    src_width &= ~3;
                    while (src_addr < src_end) {
                        for (uint32_t i = 0; i < src_width; i += 4)
                            voodoo_tex_writel(dest_addr + i, mem_readl_phys(src_addr + i), voodoo);
                        src_addr += src_stride;
                        dest_addr += dest_stride;
                    }
                    break;

                default:
                    break;
            }
            break;
        }

        case cmdBaseAddr0:
            voodoo->cmdfifo_base = (val & 0xfff) << 12;
            voodoo->cmdfifo_end  = voodoo->cmdfifo_base + (((voodoo->cmdfifo_size & 0xff) + 1) << 12);
#if 0
            banshee_log("cmdfifo_base=%08x  cmdfifo_end=%08x %08x\n", voodoo->cmdfifo_base, voodoo->cmdfifo_end, val);
#endif
            break;

        case cmdBaseSize0:
            voodoo->cmdfifo_size    = val;
            voodoo->cmdfifo_end     = voodoo->cmdfifo_base + (((voodoo->cmdfifo_size & 0xff) + 1) << 12);
            voodoo->cmdfifo_enabled = val & 0x100;
            if (!voodoo->cmdfifo_enabled)
                voodoo->cmdfifo_in_sub = 0; /*Not sure exactly when this should be reset*/
            voodoo->cmdfifo_in_agp = val & 0x200;
#if 0
            banshee_log("cmdfifo_base=%08x  cmdfifo_end=%08x\n", voodoo->cmdfifo_base, voodoo->cmdfifo_end);
#endif
            break;

#if 0
            voodoo->cmdfifo_end = ((val >> 16) & 0x3ff) << 12;
            banshee_log("CMDFIFO base=%08x end=%08x\n", voodoo->cmdfifo_base, voodoo->cmdfifo_end);
            break;
#endif

        case cmdRdPtrL0:
            voodoo->cmdfifo_rp = val;
            break;
        case cmdAMin0:
            voodoo->cmdfifo_amin = val;
            break;
        case cmdAMax0:
            voodoo->cmdfifo_amax = val;
            break;
        case cmdFifoDepth0:
            voodoo->cmdfifo_depth_rd = 0;
            voodoo->cmdfifo_depth_wr = val & 0xffff;
            break;

        case cmdBaseAddr1:
            voodoo->cmdfifo_base_2 = (val & 0xfff) << 12;
            voodoo->cmdfifo_end_2  = voodoo->cmdfifo_base_2 + (((voodoo->cmdfifo_size_2 & 0xff) + 1) << 12);
#if 0
            banshee_log("cmdfifo_base=%08x  cmdfifo_end=%08x %08x\n", voodoo->cmdfifo_base, voodoo->cmdfifo_end, val);
#endif
            break;

        case cmdBaseSize1:
            voodoo->cmdfifo_size_2    = val;
            voodoo->cmdfifo_end_2     = voodoo->cmdfifo_base_2 + (((voodoo->cmdfifo_size_2 & 0xff) + 1) << 12);
            voodoo->cmdfifo_enabled_2 = val & 0x100;
            if (!voodoo->cmdfifo_enabled_2)
                voodoo->cmdfifo_in_sub_2 = 0; /*Not sure exactly when this should be reset*/
            voodoo->cmdfifo_in_agp_2 = val & 0x200;
#if 0
            banshee_log("cmdfifo_base=%08x  cmdfifo_end=%08x\n", voodoo->cmdfifo_base, voodoo->cmdfifo_end);
#endif
            break;

#if 0
            voodoo->cmdfifo_end = ((val >> 16) & 0x3ff) << 12;
            banshee_log("CMDFIFO base=%08x end=%08x\n", voodoo->cmdfifo_base, voodoo->cmdfifo_end);
            break;
#endif

        case cmdRdPtrL1:
            voodoo->cmdfifo_rp_2 = val;
            break;
        case cmdAMin1:
            voodoo->cmdfifo_amin_2 = val;
            break;
        case cmdAMax1:
            voodoo->cmdfifo_amax_2 = val;
            break;
        case cmdFifoDepth1:
            voodoo->cmdfifo_depth_rd_2 = 0;
            voodoo->cmdfifo_depth_wr_2 = val & 0xffff;
            break;

        default:
            banshee_log("Unknown banshee_cmd_write: addr=%08x val=%08x reg=0x%03x\n", addr, val, addr & 0x1fc);
            break;
    }

#if 0
    cmdBaseSize0  = 0x24,
    cmdBump0      = 0x28,
    cmdRdPtrL0    = 0x2c,
    cmdRdPtrH0    = 0x30,
    cmdAMin0      = 0x34,
    cmdAMax0      = 0x3c,
    cmdFifoDepth0 = 0x44,
    cmdHoleCnt0   = 0x48
    }
#endif
}

static void
banshee_reg_writel(uint32_t addr, uint32_t val, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
    voodoo_t  *voodoo  = banshee->voodoo;

    if (addr == voodoo->last_write_addr + 4)
        cycles -= voodoo->burst_time;
    else
        cycles -= voodoo->write_time;
    voodoo->last_write_addr = addr;

#if 0
    banshee_log("banshee_reg_writel: addr=%08x val=%08x\n", addr, val);
#endif

    switch (addr & 0x1f00000) {
        case 0x0000000: /*IO remap*/
            if (!(addr & 0x80000))
                banshee_ext_outl(addr & 0xff, val, banshee);
            else {
                voodoo_cmdfifo_publish(voodoo);
                banshee_cmd_write(banshee, addr, val);
            }
#if 0
            banshee_log("CMD!!! write %08x %08x\n", addr, val);
#endif
            break;

        case 0x0100000: /*2D registers*/
            if ((addr & 0x3fc) == SST_intrCtrl) {
                banshee_write_intrctrl(banshee, val);
            } else {
                voodoo_queue_command(voodoo, (addr & 0x1fc) | FIFO_WRITEL_2DREG, val);
            }
            break;

        case 0x0200000:
        case 0x0300000:
        case 0x0400000:
        case 0x0500000: /*3D registers*/
            switch (addr & 0x3fc) {
                case SST_intrCtrl:
                    banshee_write_intrctrl(banshee, val);
#if 0
                    banshee_log("intrCtrl=%08x\n", val);
#endif
                    break;

                case SST_userIntrCMD:
                    /* Beige: not emulated; a guest's write, so no fatal() */
                    banshee_log("userIntrCMD write %08x\n", val);
                    break;

                case SST_swapbufferCMD:
                    voodoo->cmd_written++;
                    voodoo_queue_command(voodoo, (addr & 0x3fc) | FIFO_WRITEL_REG, val);
                    if (!voodoo->voodoo_busy)
                        voodoo_wake_fifo_threads(voodoo->set, voodoo);
#if 0
                    banshee_log("SST_swapbufferCMD write: %i %i\n", voodoo->cmd_written, voodoo->cmd_written_fifo);
#endif
                    break;
                case SST_triangleCMD:
                    voodoo->cmd_written++;
                    voodoo_queue_command(voodoo, (addr & 0x3fc) | FIFO_WRITEL_REG, val);
                    if (!voodoo->voodoo_busy)
                        voodoo_wake_fifo_threads(voodoo->set, voodoo);
                    break;
                case SST_ftriangleCMD:
                    voodoo->cmd_written++;
                    voodoo_queue_command(voodoo, (addr & 0x3fc) | FIFO_WRITEL_REG, val);
                    if (!voodoo->voodoo_busy)
                        voodoo_wake_fifo_threads(voodoo->set, voodoo);
                    break;
                case SST_fastfillCMD:
                    voodoo->cmd_written++;
                    voodoo_queue_command(voodoo, (addr & 0x3fc) | FIFO_WRITEL_REG, val);
                    if (!voodoo->voodoo_busy)
                        voodoo_wake_fifo_threads(voodoo->set, voodoo);
                    break;
                case SST_nopCMD:
                    voodoo->cmd_written++;
                    voodoo_queue_command(voodoo, (addr & 0x3fc) | FIFO_WRITEL_REG, val);
                    if (!voodoo->voodoo_busy)
                        voodoo_wake_fifo_threads(voodoo->set, voodoo);
                    break;

                case SST_swapPending:
                    thread_wait_mutex(voodoo->swap_mutex);
                    voodoo->swap_count++;
                    thread_release_mutex(voodoo->swap_mutex);
#if 0
                    voodoo->cmd_written++;
#endif
                    break;

                default:
                    voodoo_queue_command(voodoo, (addr & 0x3ffffc) | FIFO_WRITEL_REG, val);
                    break;
            }
            break;

        case 0x0600000:
        case 0x0700000: /*TMU0 Texture download*/
            voodoo_queue_command(voodoo, (addr & 0x1ffffc) | FIFO_WRITEL_TEX, val);
            break;

        case 0x1000000:
        case 0x1100000:
        case 0x1200000:
        case 0x1300000: /*3D LFB*/
        case 0x1400000:
        case 0x1500000:
        case 0x1600000:
        case 0x1700000:
        case 0x1800000:
        case 0x1900000:
        case 0x1a00000:
        case 0x1b00000:
        case 0x1c00000:
        case 0x1d00000:
        case 0x1e00000:
        case 0x1f00000:
            voodoo_queue_command(voodoo, (addr & 0xfffffc) | FIFO_WRITEL_FB, val);
            break;

        default:
            break;
    }
}

/* A linear frame buffer read gets no data until the card is done with what it
   was given (voodoo_wait_for_fifo_idle()). The command FIFO's own memory is
   left out: drivers read it back while they fill it. */
static void
banshee_read_wait(voodoo_t *voodoo, uint32_t addr)
{
    voodoo_cmdfifo_publish(voodoo);
    if (!banshee_busy(voodoo))
        return;
    if ((voodoo->cmdfifo_enabled && (addr >= voodoo->cmdfifo_base) && (addr < voodoo->cmdfifo_end)) ||
        (voodoo->cmdfifo_enabled_2 && (addr >= voodoo->cmdfifo_base_2) && (addr < voodoo->cmdfifo_end_2)))
        return;
    voodoo_wait_for_fifo_idle(voodoo);
}

static uint8_t
banshee_read_linear(uint32_t addr, void *priv)
{
    banshee_t      *banshee = (banshee_t *) priv;
    voodoo_t       *voodoo  = banshee->voodoo;
    const svga_t   *svga    = &banshee->svga;

    cycles -= voodoo->read_time;

    if ((banshee->pci_regs[0x30] & 0x01) && addr >= banshee->bios_rom.mapping.base && addr < (banshee->bios_rom.mapping.base + banshee->bios_rom.sz)) {
        return rom_read(addr & (banshee->bios_rom.sz - 1), &banshee->bios_rom);
    }
    addr &= svga->decode_mask;
    banshee_read_wait(voodoo, addr);
    if (addr >= voodoo->tile_base) {
        int x;
        int y;

        addr -= voodoo->tile_base;
        x = addr & (voodoo->tile_stride - 1);
        y = addr >> voodoo->tile_stride_shift;

        addr = voodoo->tile_base + (x & 127) + ((x >> 7) * 128 * 32) + ((y & 31) * 128) + (y >> 5) * voodoo->tile_x_real;
#if 0
        banshee_log("  Tile rb %08x->%08x %i %i\n", old_addr, addr, x, y);
#endif
    }
    if (addr >= svga->vram_max)
        return 0xff;

    cycles -= video_timing_get(&svga->timing)->read_b;

#if 0
    banshee_log("read_linear: addr=%08x val=%02x\n", addr, svga->vram[addr & svga->vram_mask]);
#endif

    return svga->vram[addr & svga->vram_mask];
}

static uint16_t
banshee_read_linear_w(uint32_t addr, void *priv)
{
    banshee_t      *banshee = (banshee_t *) priv;
    voodoo_t       *voodoo  = banshee->voodoo;
    svga_t         *svga    = &banshee->svga;

    if (addr & 1)
        return banshee_read_linear(addr, priv) | (banshee_read_linear(addr + 1, priv) << 8);

    cycles -= voodoo->read_time;
    if ((banshee->pci_regs[0x30] & 0x01) && addr >= banshee->bios_rom.mapping.base && addr < (banshee->bios_rom.mapping.base + banshee->bios_rom.sz)) {
        return rom_readw(addr & (banshee->bios_rom.sz - 1), &banshee->bios_rom);
    }
    addr &= svga->decode_mask;
    banshee_read_wait(voodoo, addr);
    if (addr >= voodoo->tile_base) {
        int x;
        int y;

        addr -= voodoo->tile_base;
        x = addr & (voodoo->tile_stride - 1);
        y = addr >> voodoo->tile_stride_shift;

        addr = voodoo->tile_base + (x & 127) + ((x >> 7) * 128 * 32) + ((y & 31) * 128) + (y >> 5) * voodoo->tile_x_real;
#if 0
        banshee_log("  Tile rb %08x->%08x %i %i\n", old_addr, addr, x, y);
#endif
    }
    if (addr >= svga->vram_max)
        return 0xff;

    cycles -= video_timing_get(&svga->timing)->read_w;

#if 0
    banshee_log("read_linear: addr=%08x val=%02x\n", addr, svga->vram[addr & svga->vram_mask]);
#endif

    return *(uint16_t *) &svga->vram[addr & svga->vram_mask];
}

static uint32_t
banshee_read_linear_l(uint32_t addr, void *priv)
{
    banshee_t      *banshee = (banshee_t *) priv;
    voodoo_t       *voodoo  = banshee->voodoo;
    svga_t         *svga    = &banshee->svga;

    if (addr & 3)
        return banshee_read_linear_w(addr, priv) | (banshee_read_linear_w(addr + 2, priv) << 16);

    cycles -= voodoo->read_time;

    if ((banshee->pci_regs[0x30] & 0x01) && addr >= banshee->bios_rom.mapping.base && addr < (banshee->bios_rom.mapping.base + banshee->bios_rom.sz)) {
        return rom_readl(addr & (banshee->bios_rom.sz - 1), &banshee->bios_rom);
    }
    addr &= svga->decode_mask;
    banshee_read_wait(voodoo, addr);
    if (addr >= voodoo->tile_base) {
        int x;
        int y;

        addr -= voodoo->tile_base;
        x = addr & (voodoo->tile_stride - 1);
        y = addr >> voodoo->tile_stride_shift;

        addr = voodoo->tile_base + (x & 127) + ((x >> 7) * 128 * 32) + ((y & 31) * 128) + (y >> 5) * voodoo->tile_x_real;
#if 0
        banshee_log("  Tile rb %08x->%08x %i %i\n", old_addr, addr, x, y);
#endif
    }
    if (addr >= svga->vram_max)
        return 0xff;

    /* Beige: BEIGE_V3VIN_LOG counts CPU reads from the VMI buffers (3dfx's
       miniVDD copies captured fields out of them for DirectDraw's capture) */
    if (banshee->vin && (banshee->vidInFormat & VIDIN_VMI_ENABLE) && banshee_vin_log_level()) {
        const uint32_t len = (banshee->vidInStride & 0x7fff) * 256;

        for (int b = 0; b < 2; b++) {
            if ((addr - (banshee->vidInAddr[b] & 0xffffff)) < len) {
                banshee->vin_cpu_reads++;
                break;
            }
        }
    }

    cycles -= video_timing_get(&svga->timing)->read_l;

#if 0
    banshee_log("read_linear: addr=%08x val=%02x\n", addr, svga->vram[addr & svga->vram_mask]);
#endif

    return *(uint32_t *) &svga->vram[addr & svga->vram_mask];
}

static void
banshee_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    banshee_t      *banshee = (banshee_t *) priv;
    const voodoo_t *voodoo  = banshee->voodoo;
    svga_t         *svga    = &banshee->svga;

    cycles -= voodoo->write_time;

#if 0
    banshee_log("write_linear: addr=%08x val=%02x\n", addr, val);
#endif
    addr &= svga->decode_mask;
    if (addr >= voodoo->tile_base) {
        int x;
        int y;

        addr -= voodoo->tile_base;
        x = addr & (voodoo->tile_stride - 1);
        y = addr >> voodoo->tile_stride_shift;

        addr = voodoo->tile_base + (x & 127) + ((x >> 7) * 128 * 32) + ((y & 31) * 128) + (y >> 5) * voodoo->tile_x_real;
#if 0
        banshee_log("  Tile b %08x->%08x %i %i\n", old_addr, addr, x, y);
#endif
    }
    if (addr >= svga->vram_max)
        return;

    cycles -= video_timing_get(&svga->timing)->write_b;

    svga->changedvram[addr >> 12]      = voodoo->monitor->mon_changeframecount;
    svga->vram[addr & svga->vram_mask] = val;
}

static void
banshee_write_linear_w(uint32_t addr, uint16_t val, void *priv)
{
    banshee_t      *banshee = (banshee_t *) priv;
    const voodoo_t *voodoo  = banshee->voodoo;
    svga_t         *svga    = &banshee->svga;

    if (addr & 1) {
        banshee_write_linear(addr, val, priv);
        banshee_write_linear(addr + 1, val >> 8, priv);
        return;
    }

    cycles -= voodoo->write_time;
#if 0
    banshee_log("write_linear: addr=%08x val=%02x\n", addr, val);
#endif
    addr &= svga->decode_mask;
    if (addr >= voodoo->tile_base) {
        int x;
        int y;

        addr -= voodoo->tile_base;
        x = addr & (voodoo->tile_stride - 1);
        y = addr >> voodoo->tile_stride_shift;

        addr = voodoo->tile_base + (x & 127) + ((x >> 7) * 128 * 32) + ((y & 31) * 128) + (y >> 5) * voodoo->tile_x_real;
#if 0
        banshee_log("  Tile b %08x->%08x %i %i\n", old_addr, addr, x, y);
#endif
    }
    if (addr >= svga->vram_max)
        return;

    cycles -= video_timing_get(&svga->timing)->write_w;

    svga->changedvram[addr >> 12]                     = voodoo->monitor->mon_changeframecount;
    *(uint16_t *) &svga->vram[addr & svga->vram_mask] = val;
}

/* The count is handed over in batches: one per dword would make both threads
   wait for its cache line. The wake timer hands over what is left. */
static __inline void
banshee_cmdfifo_add(voodoo_t *voodoo, int num)
{
    voodoo->cmdfifo_pending += num;
    if (voodoo->cmdfifo_pending >= 32)
        voodoo_cmdfifo_publish(voodoo);
    voodoo_wake_fifo_thread(voodoo);
}

static void
banshee_write_linear_l(uint32_t addr, uint32_t val, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
    voodoo_t  *voodoo  = banshee->voodoo;
    svga_t    *svga    = &banshee->svga;
    int        timing;

    if (addr & 3) {
        banshee_write_linear_w(addr, val, priv);
        banshee_write_linear_w(addr + 2, val >> 16, priv);
        return;
    }

    if (addr == voodoo->last_write_addr + 4)
        timing = voodoo->burst_time;
    else
        timing = voodoo->write_time;
    cycles -= timing;
    voodoo->last_write_addr = addr;

#if 0
    if (val)
        banshee_log("write_linear_l: addr=%08x val=%08x  %08x\n", addr, val, voodoo->tile_base);
#endif
    addr &= svga->decode_mask;
    if (addr >= voodoo->tile_base) {
        int x;
        int y;

        addr -= voodoo->tile_base;
        x = addr & (voodoo->tile_stride - 1);
        y = addr >> voodoo->tile_stride_shift;

        addr = voodoo->tile_base + (x & 127) + ((x >> 7) * 128 * 32) + ((y & 31) * 128) + (y >> 5) * voodoo->tile_x_real;
#if 0
        banshee_log("  Tile %08x->%08x->%08x->%08x %i %i  tile_x=%i\n", old_addr, addr_off, addr2, addr, x, y, voodoo->tile_x_real);
#endif
    }

    if (addr >= svga->vram_max)
        return;

    cycles -= video_timing_get(&svga->timing)->write_l;

    svga->changedvram[addr >> 12]                     = voodoo->monitor->mon_changeframecount;
    *(uint32_t *) &svga->vram[addr & svga->vram_mask] = val;
    if (voodoo->cmdfifo_enabled && addr >= voodoo->cmdfifo_base && addr < voodoo->cmdfifo_end) {
#if 0
        banshee_log("CMDFIFO write %08x %08x  old amin=%08x amax=%08x hlcnt=%i depth_wr=%i rp=%08x\n", addr, val, voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, voodoo->cmdfifo_holecount, voodoo->cmdfifo_depth_wr, voodoo->cmdfifo_rp);
#endif
        if (addr == voodoo->cmdfifo_base && !voodoo->cmdfifo_holecount) {
#if 0
            if (voodoo->cmdfifo_holecount)
                fatal("CMDFIFO reset pointers while outstanding holes\n");
#endif
            /*Reset pointers*/
            voodoo->cmdfifo_amin = voodoo->cmdfifo_base;
            voodoo->cmdfifo_amax = voodoo->cmdfifo_base;
            banshee_cmdfifo_add(voodoo, 1);
        } else if (voodoo->cmdfifo_holecount) {
#if 0
            if ((addr <= voodoo->cmdfifo_amin && voodoo->cmdfifo_amin != -4) || addr >= voodoo->cmdfifo_amax)
                fatal("CMDFIFO holecount write outside of amin/amax - amin=%08x amax=%08x holecount=%i\n", voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, voodoo->cmdfifo_holecount);
            banshee_log("holecount %i\n", voodoo->cmdfifo_holecount);
#endif
            voodoo->cmdfifo_holecount--;
            if (!voodoo->cmdfifo_holecount) {
                /*Filled in holes, resume normal operation*/
                banshee_cmdfifo_add(voodoo, (voodoo->cmdfifo_amax - voodoo->cmdfifo_amin) >> 2);
                voodoo->cmdfifo_amin = voodoo->cmdfifo_amax;
#if 0
                banshee_log("hole filled! amin=%08x amax=%08x added %i words\n", voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, words_to_add);
#endif
            }
        } else if (addr == voodoo->cmdfifo_amax + 4) {
            /*In-order write*/
            voodoo->cmdfifo_amin = addr;
            voodoo->cmdfifo_amax = addr;
            banshee_cmdfifo_add(voodoo, 1);
        } else {
            /*Out-of-order write*/
            if (addr < voodoo->cmdfifo_amin) {
                /*Reset back to start. Note that write is still out of order!*/
                voodoo->cmdfifo_amin = voodoo->cmdfifo_base - 4;
            }
#if 0
            else if (addr < voodoo->cmdfifo_amax)
                fatal("Out-of-order write really out of order\n");
#endif
            voodoo->cmdfifo_amax      = addr;
            voodoo->cmdfifo_holecount = ((voodoo->cmdfifo_amax - voodoo->cmdfifo_amin) >> 2) - 1;
#if 0
            banshee_log("CMDFIFO out of order: amin=%08x amax=%08x holecount=%i\n", voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, voodoo->cmdfifo_holecount);
#endif
        }
    }

    if (voodoo->cmdfifo_enabled_2 && addr >= voodoo->cmdfifo_base_2 && addr < voodoo->cmdfifo_end_2) {
#if 0
        banshee_log("CMDFIFO write %08x %08x  old amin=%08x amax=%08x hlcnt=%i depth_wr=%i rp=%08x\n", addr, val, voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, voodoo->cmdfifo_holecount, voodoo->cmdfifo_depth_wr, voodoo->cmdfifo_rp);
#endif
        if (addr == voodoo->cmdfifo_base_2 && !voodoo->cmdfifo_holecount_2) {
#if 0
            if (voodoo->cmdfifo_holecount)
                fatal("CMDFIFO reset pointers while outstanding holes\n");
#endif
            /*Reset pointers*/
            voodoo->cmdfifo_amin_2 = voodoo->cmdfifo_base_2;
            voodoo->cmdfifo_amax_2 = voodoo->cmdfifo_base_2;
            voodoo->cmdfifo_depth_wr_2++;
            voodoo_wake_fifo_thread(voodoo);
        } else if (voodoo->cmdfifo_holecount_2) {
#if 0
            if ((addr <= voodoo->cmdfifo_amin && voodoo->cmdfifo_amin != -4) || addr >= voodoo->cmdfifo_amax)
                fatal("CMDFIFO holecount write outside of amin/amax - amin=%08x amax=%08x holecount=%i\n", voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, voodoo->cmdfifo_holecount);
            banshee_log("holecount %i\n", voodoo->cmdfifo_holecount);
#endif
            voodoo->cmdfifo_holecount_2--;
            if (!voodoo->cmdfifo_holecount_2) {
                /*Filled in holes, resume normal operation*/
                voodoo->cmdfifo_depth_wr_2 += ((voodoo->cmdfifo_amax_2 - voodoo->cmdfifo_amin_2) >> 2);
                voodoo->cmdfifo_amin_2 = voodoo->cmdfifo_amax_2;
                voodoo_wake_fifo_thread(voodoo);
#if 0
                banshee_log("hole filled! amin=%08x amax=%08x added %i words\n", voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, words_to_add);
#endif
            }
        } else if (addr == voodoo->cmdfifo_amax_2 + 4) {
            /*In-order write*/
            voodoo->cmdfifo_amin_2 = addr;
            voodoo->cmdfifo_amax_2 = addr;
            voodoo->cmdfifo_depth_wr_2++;
            voodoo_wake_fifo_thread(voodoo);
        } else {
            /*Out-of-order write*/
            if (addr < voodoo->cmdfifo_amin_2) {
                /*Reset back to start. Note that write is still out of order!*/
                voodoo->cmdfifo_amin_2 = voodoo->cmdfifo_base_2 - 4;
            }
#if 0
            else if (addr < voodoo->cmdfifo_amax)
                fatal("Out-of-order write really out of order\n");
#endif
            voodoo->cmdfifo_amax_2      = addr;
            voodoo->cmdfifo_holecount_2 = ((voodoo->cmdfifo_amax_2 - voodoo->cmdfifo_amin_2) >> 2) - 1;
#if 0
            banshee_log("CMDFIFO out of order: amin=%08x amax=%08x holecount=%i\n", voodoo->cmdfifo_amin, voodoo->cmdfifo_amax, voodoo->cmdfifo_holecount);
#endif
        }
    }
}

void
banshee_hwcursor_draw(svga_t *svga, int displine)
{
    const banshee_t *banshee = (banshee_t *) svga->priv;
    int              x;
    int              x_off;
    int              xx;
    uint32_t         col0 = banshee->hwCurC0;
    uint32_t         col1 = banshee->hwCurC1;
    uint8_t          plane0[8];
    uint8_t          plane1[8];
    const uint8_t   *pattern = &svga->vram[svga->hwcursor_latch.addr & svga->vram_mask];

    for (uint8_t c = 0; c < 8; c++)
        plane0[c] = pattern[c];
    for (uint8_t c = 0; c < 8; c++)
        plane1[c] = pattern[c + 8];
    svga->hwcursor_latch.addr += 16;

    x_off = svga->hwcursor_latch.x;

    if (banshee->vidProcCfg & VIDPROCCFG_CURSOR_MODE) {
        /*X11 mode*/
        for (x = 0; x < 64; x += 8) {
            if (x_off > -8) {
                for (xx = 0; xx < 8; xx++) {
                    if (plane0[x >> 3] & (1 << 7))
                        (svga->monitor->target_buffer->line[displine])[x_off + xx + svga->x_add] = (plane1[x >> 3] & (1 << 7)) ? col1 : col0;

                    plane0[x >> 3] <<= 1;
                    plane1[x >> 3] <<= 1;
                }
            }

            x_off += 8;
        }
    } else {
        /*Windows mode*/
        for (x = 0; x < 64; x += 8) {
            if (x_off > -8) {
                for (xx = 0; xx < 8; xx++) {
                    if (((x_off + xx + svga->x_add) >= 0) && ((x_off + xx + svga->x_add) <= 2047)) {
                        if (!(plane0[x >> 3] & (1 << 7)))
                            (svga->monitor->target_buffer->line[displine])[x_off + xx + svga->x_add] = (plane1[x >> 3] & (1 << 7)) ? col1 : col0;
                        else if (plane1[x >> 3] & (1 << 7))
                            (svga->monitor->target_buffer->line[displine])[x_off + xx + svga->x_add] ^= 0xffffff;
                    }

                    plane0[x >> 3] <<= 1;
                    plane1[x >> 3] <<= 1;
                }
            }

            x_off += 8;
        }
    }
}

#define CLAMP(x) (((x) < 0) ? 0 : (((x) > 0xff) ? 0xff : (x)))

static void
banshee_overlay_line_565(const svga_t *svga, uint32_t *buf, const uint8_t *src, const uint32_t addr)
{
    const banshee_t *banshee = (const banshee_t *) svga->priv;
    const int        count   = (banshee->voodoo->overlay.overlay_bytes + 1) / 2;
    uint32_t         lut_buf[128];
    const uint32_t  *lut = NULL;

    if (!(banshee->vidProcCfg & VIDPROCCFG_OVERLAY_CLUT_BYPASS))
        lut = banshee_565_lut(lut_buf, &svga->pallook[(banshee->vidProcCfg & VIDPROCCFG_OVERLAY_CLUT_SEL) ? 256 : 0]);

    if (!(banshee->vidProcCfg & VIDPROCCFG_OVERLAY_TILE)) {
        banshee_565_to_32(buf, src, count, lut, 0);
        return;
    }

    for (int x = 0; x < count; x += 64) {
        const uint32_t tile = (addr + (x >> 6) * 128 * 32) & svga->vram_mask;
        const int      run  = MIN(count - x, 64);

        if ((tile + 126) <= svga->vram_mask)
            banshee_565_to_32(&buf[x], &svga->vram[tile], run, lut, 0);
        else {
            /* The end of the video memory is within this tile. */
            for (int i = 0; i < run; i++)
                banshee_565_to_32(&buf[x + i], &svga->vram[(tile + i * 2) & svga->vram_mask], 1, lut, 0);
        }
    }
}

/* Two pixels at a time, which share Cb and Cr. The compiler can vectorize the
   loop, as everything fits in 16 bits: 359, 183 and 453 are used less 256, 256
   and 512, and Cr or Cb are added after the shift instead. */
static void
banshee_yuv422_to_32(const voodoo_t *voodoo, uint32_t *restrict dst, const uint8_t *restrict src, const bool uyvy)
{
    const int count = (voodoo->overlay.overlay_bytes + 3) / 4;
    const int luma  = uyvy ? 1 : 0;

    for (int x = 0; x < count; x++) {
        const int16_t y1 = src[x * 4 + luma];
        const int16_t y2 = src[x * 4 + luma + 2];
        const int16_t cb = src[x * 4 + 1 - luma] - 0x80;
        const int16_t cr = src[x * 4 + 3 - luma] - 0x80;
        const int16_t dr = cr + ((int16_t) (103 * cr) >> 8);
        const int16_t dg = cr + ((int16_t) (88 * cb - 73 * cr) >> 8);
        const int16_t db = 2 * cb + ((int16_t) (-59 * cb) >> 8);
        int16_t       c[6] = { y1 + db, y1 - dg, y1 + dr, y2 + db, y2 - dg, y2 + dr };

        for (int i = 0; i < 6; i++)
            c[i] = CLAMP(c[i]);

        dst[x * 2]     = c[0] | (c[1] << 8) | (c[2] << 16);
        dst[x * 2 + 1] = c[3] | (c[4] << 8) | (c[5] << 16);
    }
}

#define OVERLAY_SAMPLE(buf, addr)                                                \
    do {                                                                         \
        switch (banshee->overlay_pix_fmt) {                                      \
            case 0:                                                              \
                break;                                                           \
                                                                                 \
            case OVERLAY_FMT_YUYV422:                                            \
                banshee_yuv422_to_32(voodoo, buf, src, false);                   \
                break;                                                           \
                                                                                 \
            case OVERLAY_FMT_UYVY422:                                            \
                banshee_yuv422_to_32(voodoo, buf, src, true);                    \
                break;                                                           \
                                                                                 \
            case OVERLAY_FMT_565:                                                \
            case OVERLAY_FMT_565_DITHER:                                         \
                banshee_overlay_line_565(svga, buf, src, addr);                  \
                break;                                                           \
                                                                                 \
            default: /* Beige: e.g. YUV411, not emulated: black, no fatal() */  \
                for (int c_ = 0; c_ < voodoo->overlay.overlay_bytes; c_ += 2)    \
                    buf[c_ >> 1] = 0;                                            \
                break;                                                           \
        }                                                                        \
    } while (0)

/* generate both filters for the static table here */
void
voodoo_generate_vb_filters(voodoo_t *voodoo, int fcr, int fcg)
{
    float difference;
    float diffg;
    float thiscol;
    float thiscolg;
    float clr;
    float clg = 0;
    float hack = 1.0f;
    // pre-clamping

    fcr *= hack;
    fcg *= hack;

    /* box prefilter */
    for (uint16_t g = 0; g < 256; g++) { // pixel 1 - our target pixel we want to bleed into
        for (uint16_t h = 0; h < 256; h++) { // pixel 2 - our main pixel
            float avg;
            float avgdiff;

            difference = (float) (g - h);
            avg        = g;
            avgdiff    = avg - h;

            avgdiff = avgdiff * 0.75f;
            if (avgdiff < 0)
                avgdiff *= -1;
            if (difference < 0)
                difference *= -1;

            thiscol = thiscolg = g;

            if (h > g) {
                clr = clg = avgdiff;

                if (clr > fcr)
                    clr = fcr;
                if (clg > fcg)
                    clg = fcg;

                thiscol  = g;
                thiscolg = g;

                if (thiscol > g + fcr)
                    thiscol = g + fcr;
                if (thiscolg > g + fcg)
                    thiscolg = g + fcg;

                if (thiscol > g + difference)
                    thiscol = g + difference;
                if (thiscolg > g + difference)
                    thiscolg = g + difference;

                // hmm this might not be working out..
                int ugh = g - h;
                if (ugh < fcr)
                    thiscol = h;
                if (ugh < fcg)
                    thiscolg = h;
            }

            if (difference > fcr)
                thiscol = g;
            if (difference > fcg)
                thiscolg = g;

            // clamp
            if (thiscol < 0)
                thiscol = 0;
            if (thiscolg < 0)
                thiscolg = 0;

            if (thiscol > 255)
                thiscol = 255;
            if (thiscolg > 255)
                thiscolg = 255;

            vb_filter_bx_rb[g][h] = thiscol;
            vb_filter_bx_g[g][h]  = thiscolg;
        }
        float lined = g + 4;
        if (lined > 255)
            lined = 255;
        voodoo->purpleline[g][0] = lined;
        voodoo->purpleline[g][2] = lined;

        lined = g + 0;
        if (lined > 255)
            lined = 255;
        voodoo->purpleline[g][1] = lined;
    }

    /* 4x1 and 2x2 filter */
#if 0
    fcr *= 5;
    fcg *= 6;
#endif

    for (uint16_t g = 0; g < 256; g++) { // pixel 1
        for (uint16_t h = 0; h < 256; h++) { // pixel 2
            difference = (float) (h - g);
            diffg      = difference;

            thiscol = thiscolg = g;

            if (difference > fcr)
                difference = fcr;
            if (difference < -fcr)
                difference = -fcr;

            if (diffg > fcg)
                diffg = fcg;
            if (diffg < -fcg)
                diffg = -fcg;

            if ((difference < fcr) || (-difference > -fcr))
                thiscol = g + (difference / 2);
            if ((diffg < fcg) || (-diffg > -fcg))
                thiscolg = g + (diffg / 2);

            if (thiscol < 0)
                thiscol = 0;
            if (thiscol > 255)
                thiscol = 255;

            if (thiscolg < 0)
                thiscolg = 0;
            if (thiscolg > 255)
                thiscolg = 255;

            vb_filter_v1_rb[g][h] = thiscol;
            vb_filter_v1_g[g][h]  = thiscolg;
        }
    }
}

/* 1 = render overlay, 0 = render desktop */
static bool
banshee_chroma_key(banshee_t* banshee, uint32_t x, uint32_t y)
{
    uint32_t src_addr_desktop = banshee->desktop_addr + y * (banshee->vidDesktopOverlayStride & 0x3fff);
    bool res = true;
    uint8_t chromaKeyMaxIndex = banshee->vidChromaKeyMax & 0xff;
    uint8_t chromaKeyMinIndex = banshee->vidChromaKeyMin & 0xff;
    uint32_t desktop_pixel = 0;
    uint8_t desktop_r = 0;
    uint8_t desktop_g = 0;
    uint8_t desktop_b = 0;
    uint32_t prev_desktop_y = banshee->desktop_y - 1;

    if (!banshee->chroma_key_enabled)
        return true;

    if (y > 2048)
        return true;

    if (!(banshee->vidProcCfg & (1 << 5))) {
        return true;
    }

    switch (VIDPROCCFG_DESKTOP_PIX_FORMAT) {
        case PIX_FORMAT_8:
        {
            desktop_pixel = banshee->svga.vram[(src_addr_desktop + x) & banshee->svga.vram_mask];
            res = (desktop_pixel & 0xFF) >= chromaKeyMinIndex && (desktop_pixel & 0xFF) <= chromaKeyMaxIndex;
            break;
        }
        case PIX_FORMAT_RGB565:
        {
            if (banshee->vidProcCfg & VIDPROCCFG_DESKTOP_TILE) {
                uint32_t addr = 0;
                if (prev_desktop_y & 0x80000000)
                    return false;
                if (banshee->vidProcCfg & VIDPROCCFG_HALF_MODE)
                    addr = banshee->desktop_addr + ((prev_desktop_y >> 1) & 31) * 128 + ((prev_desktop_y >> 6) * banshee->desktop_stride_tiled);
                else
                    addr = banshee->desktop_addr + (prev_desktop_y & 31) * 128 + ((prev_desktop_y >> 5) * banshee->desktop_stride_tiled);

                addr += 128 * 32 * (x >> 6);
                addr += (x & 63) * 2;
                desktop_pixel = *(uint16_t*)&banshee->svga.vram[addr & banshee->svga.vram_mask];
            } else {
                desktop_pixel = *(uint16_t*)&banshee->svga.vram[(src_addr_desktop + x * 2) & banshee->svga.vram_mask];
            }

            desktop_b = (desktop_pixel & 0x1f);
            desktop_g = (desktop_pixel & 0x7e0) >> 5;
            desktop_r = (desktop_pixel & 0xf800) >> 11;

            res = (desktop_r >= ((banshee->vidChromaKeyMin >> 11) & 0x1F) && desktop_r <= ((banshee->vidChromaKeyMax >> 11) & 0x1F)) &&
                (desktop_g >= ((banshee->vidChromaKeyMin >> 5) & 0x3F) && desktop_g <= ((banshee->vidChromaKeyMax >> 5) & 0x3F)) &&
                (desktop_b >= ((banshee->vidChromaKeyMin) & 0x1F) && desktop_b <= ((banshee->vidChromaKeyMax) & 0x1F));
            break;
        }
        case PIX_FORMAT_RGB24:
        {
            desktop_b = banshee->svga.vram[(src_addr_desktop + x * 3) & banshee->svga.vram_mask];
            desktop_g = banshee->svga.vram[(src_addr_desktop + x * 3 + 1) & banshee->svga.vram_mask];
            desktop_r = banshee->svga.vram[(src_addr_desktop + x * 3 + 2) & banshee->svga.vram_mask];
            res = (desktop_r >= ((banshee->vidChromaKeyMin >> 16) & 0xFF) && desktop_r <= ((banshee->vidChromaKeyMax >> 16) & 0xFF)) &&
                (desktop_g >= ((banshee->vidChromaKeyMin >> 8) & 0xFF) && desktop_g <= ((banshee->vidChromaKeyMax >> 8) & 0xFF)) &&
                (desktop_b >= ((banshee->vidChromaKeyMin) & 0xFF) && desktop_b <= ((banshee->vidChromaKeyMax) & 0xFF));
            break;
        }
        case PIX_FORMAT_RGB32:
        {
            desktop_b = banshee->svga.vram[(src_addr_desktop + x * 4) & banshee->svga.vram_mask];
            desktop_g = banshee->svga.vram[(src_addr_desktop + x * 4 + 1) & banshee->svga.vram_mask];
            desktop_r = banshee->svga.vram[(src_addr_desktop + x * 4 + 2) & banshee->svga.vram_mask];
            res = (desktop_r >= ((banshee->vidChromaKeyMin >> 16) & 0xFF) && desktop_r <= ((banshee->vidChromaKeyMax >> 16) & 0xFF)) &&
                (desktop_g >= ((banshee->vidChromaKeyMin >> 8) & 0xFF) && desktop_g <= ((banshee->vidChromaKeyMax >> 8) & 0xFF)) &&
                (desktop_b >= ((banshee->vidChromaKeyMin) & 0xFF) && desktop_b <= ((banshee->vidChromaKeyMax) & 0xFF));
            break;
        }
    }

    res ^= !!(banshee->vidProcCfg & (1 << 6));
    return res;
}

/* Write a line of the overlay where the chroma key lets it through. The key is
   mostly painted in one color: a run of equal desktop pixels is tested once,
   and so is any run if the test does not depend on the desktop. */
static void
banshee_overlay_put_line(const svga_t *svga, uint32_t *restrict p, const uint32_t *restrict line, const int room, const int ky)
{
    banshee_t     *banshee = (banshee_t *) svga->priv;
    int            count   = svga->overlay_latch.cur_xsize;
    const uint32_t y       = ky;
    const int      bpp     = VIDPROCCFG_DESKTOP_PIX_FORMAT + 1;
    const bool     tiled   = (bpp == 2) && (banshee->vidProcCfg & VIDPROCCFG_DESKTOP_TILE);
    const uint32_t row     = banshee->desktop_y - 1;
    const int      half    = (banshee->vidProcCfg & VIDPROCCFG_HALF_MODE) ? 1 : 0;
    uint32_t       base    = banshee->desktop_addr + y * (banshee->vidDesktopOverlayStride & 0x3fff);
    int            run;

    /* Without horizontal scaling the source line may end before the overlay
       does. Format 0 has no pixels. */
    if (!(banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE))
        count = banshee->overlay_pix_fmt ? MIN(count, (banshee->voodoo->overlay.overlay_bytes + 1) / 2) : 0;

    /* What is right of the picture must not get into its next line. */
    count = MIN(count, room);

    if (tiled)
        base = banshee->desktop_addr + ((row >> half) & 31) * 128 + (row >> (5 + half)) * banshee->desktop_stride_tiled;

    for (int i = 0; i < count; i += run) {
        const uint32_t x    = svga->overlay_latch.x + i;
        const uint32_t addr = (base + (tiled ? ((x >> 6) * 128 * 32 + (x & 63) * 2) : (x * bpp))) & svga->vram_mask;
        bool           same;

        run = MIN(count - i, 64 - (int) (x & 63));
        if (!banshee->chroma_key_enabled || !(banshee->vidProcCfg & (1 << 5)) || (y > 2048) || (bpp > 4))
            same = true;
        else
            same = ((addr + run * bpp) <= svga->vram_mask) && !memcmp(&svga->vram[addr], &svga->vram[addr + bpp], (run - 1) * bpp);

        if (!same) {
            for (int j = 0; j < run; j++) {
                if (banshee_chroma_key(banshee, x + j, y))
                    p[i + j] = line[i + j];
            }
        } else if (banshee_chroma_key(banshee, x, y))
            memcpy(&p[i], &line[i], run * sizeof(uint32_t));
    }
}

/* Bilinear filter with horizontal scaling. The four pixels to mix are collected
   first, so that the compiler can vectorize the rest. */
static void
banshee_overlay_bilinear(uint32_t *restrict dst, const uint32_t *line0, const uint32_t *line1, const int count, const uint32_t dudx, const unsigned int y_coeff)
{
    uint32_t src_x = 0;
    uint32_t top[64][2];
    uint32_t bottom[64][2];
    uint16_t coeffs[4][64];

    for (int x = 0; x < count; x += 64) {
        const int run = MIN(count - x, 64);

        for (int i = 0; i < run; i++) {
            const uint32_t pos = src_x + i * dudx;

            memcpy(top[i], &line0[pos >> 20], 8);
            memcpy(bottom[i], &line1[pos >> 20], 8);
        }
        for (int i = 0; i < 64; i++) {
            const uint32_t x_coeff = ((src_x + i * dudx) & 0xfffff) >> 4;

            coeffs[0][i] = ((0x10000 - x_coeff) * (0x10000 - y_coeff)) >> 16;
            coeffs[1][i] = (x_coeff * (0x10000 - y_coeff)) >> 16;
            coeffs[2][i] = ((0x10000 - x_coeff) * y_coeff) >> 16;
            coeffs[3][i] = (x_coeff * y_coeff) >> 16;
        }
        for (int i = 0; i < run; i++) {
            uint32_t pixel = 0;

            for (int shift = 0; shift < 24; shift += 8) {
                const uint32_t sum = ((top[i][0] >> shift) & 0xff) * coeffs[0][i] + ((top[i][1] >> shift) & 0xff) * coeffs[1][i] + ((bottom[i][0] >> shift) & 0xff) * coeffs[2][i] + ((bottom[i][1] >> shift) & 0xff) * coeffs[3][i];

                pixel |= (sum >> 16) << shift;
            }
            dst[x + i] = pixel;
        }
        /* Exactly on a source pixel its coefficient, 0x10000, has wrapped to 0. */
        if (y_coeff == 0) {
            for (int i = 0; i < run; i++) {
                if ((((src_x + i * dudx) & 0xfffff) >> 4) == 0)
                    dst[x + i] = top[i][0] & 0xffffff;
            }
        }
        src_x += 64 * dudx;
    }
}

/* The pixels that horizontal scaling without a filter picks. */
static void
banshee_overlay_scale_h(uint32_t *restrict dst, const uint32_t *restrict src, const int count, const uint32_t dudx)
{
    uint32_t src_x = 0;

    for (int x = 0; x < count; x++) {
        dst[x] = src[src_x >> 20];
        src_x += dudx;
    }
}

/* Video has fewer pictures than the display has refreshes, so most lines come
   out as they did last time: YUV lines with bilinear filter and horizontal
   scaling are kept, and made again only if a source byte or the scaling differs.
   Returns NULL for lines that are not kept. */
static const uint32_t *
banshee_overlay_kept_line(banshee_t *banshee, const uint8_t *src0, const uint8_t *src1, const unsigned int y_coeff, const int row)
{
    const voodoo_t      *voodoo = banshee->voodoo;
    const bool           uyvy   = (banshee->overlay_pix_fmt == OVERLAY_FMT_UYVY422);
    const uint32_t       bytes  = (voodoo->overlay.overlay_bytes + 3) & ~3;
    const uint32_t       count  = banshee->svga.overlay_latch.cur_xsize;
    const uint32_t       dudx   = voodoo->overlay.vidOverlayDudx;
    const uint32_t       key[5] = { uyvy, bytes, count, dudx, y_coeff };
    banshee_kept_line_t *kept;

    if (!uyvy && (banshee->overlay_pix_fmt != OVERLAY_FMT_YUYV422))
        return NULL;
    if (((banshee->vidProcCfg & VIDPROCCFG_FILTER_MODE_MASK) != VIDPROCCFG_FILTER_MODE_BILINEAR) || !(banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE))
        return NULL;
    /* The last pixel must not read past the source line. */
    if ((bytes > sizeof(kept->src[0])) || (count > 2048) || ((((uint64_t) (count - 1) * dudx) >> 20) + 1 >= bytes / 2))
        return NULL;

    if (!banshee->kept_lines)
        banshee->kept_lines = calloc(2048, sizeof(banshee_kept_line_t));
    if (!banshee->kept_lines)
        return NULL;

    kept = &banshee->kept_lines[row & 2047];
    if (memcmp(kept->key, key, sizeof(key)) || memcmp(kept->src[0], src0, bytes) || memcmp(kept->src[1], src1, bytes)) {
        /* Convert the copy, as the source may be written meanwhile. */
        memcpy(kept->key, key, sizeof(key));
        memcpy(kept->src[0], src0, bytes);
        memcpy(kept->src[1], src1, bytes);
        banshee_yuv422_to_32(voodoo, banshee->overlay_buffer[0], kept->src[0], uyvy);
        banshee_yuv422_to_32(voodoo, banshee->overlay_buffer[1], kept->src[1], uyvy);
        banshee_overlay_bilinear(kept->out, banshee->overlay_buffer[0], banshee->overlay_buffer[1], count, dudx, y_coeff);
    }
    return kept->out;
}

/* The filters also read the pixel right of the last one: repeat the last one
   there, or they would get what an earlier line has left. */
static void
banshee_overlay_line_end(banshee_t *banshee)
{
    const int  bytes = banshee->voodoo->overlay.overlay_bytes;
    const bool yuv   = (banshee->overlay_pix_fmt == OVERLAY_FMT_YUYV422) || (banshee->overlay_pix_fmt == OVERLAY_FMT_UYVY422);
    const int  count = yuv ? ((bytes + 3) / 4 * 2) : ((bytes + 1) / 2);

    if (count > 0) {
        for (int i = 0; i < 2; i++)
            banshee->overlay_buffer[i][count] = banshee->overlay_buffer[i][count - 1];
    }
}

/* The bytes of an overlay line at addr. A line that runs past the end of the video
   memory is read from a copy that goes on at its start: at up to 8 KB, it can be
   longer than the padding behind the memory. */
static const uint8_t *
banshee_overlay_src(const svga_t *svga, const uint32_t addr, uint8_t *copy)
{
    const banshee_t *banshee = (const banshee_t *) svga->priv;
    const uint32_t   bytes   = (banshee->voodoo->overlay.overlay_bytes + 3) & ~3;
    const uint32_t   start   = addr & svga->vram_mask;
    const uint32_t   room    = svga->vram_mask + 1 - start;

    if (bytes <= room)
        return &svga->vram[start];

    memcpy(copy, &svga->vram[start], room);
    memcpy(&copy[room], svga->vram, bytes - room);
    return copy;
}

/* One line of the overlay into p (its first pixel, with room for that many up to the end of the
   picture's line), keyed against desktop line ky. last: the window's bottom line (of the field).
   With skip_same, a line the old core shows unchanged is passed over. */
static void
banshee_overlay_line(svga_t *svga, uint32_t *p, int room, int ky, int last, int skip_same)
{
    banshee_t      *banshee = (banshee_t *) svga->priv;
    voodoo_t       *voodoo  = banshee->voodoo;
    int             x;
    int             y         = voodoo->overlay.src_y >> 20;
    uint32_t        src_addr  = svga->overlay_latch.addr + ((banshee->vidProcCfg & VIDPROCCFG_OVERLAY_TILE) ? ((y & 31) * 128 + (y >> 5) * svga->overlay_latch.pitch) : y * svga->overlay_latch.pitch);
    uint32_t        src_addr2 = svga->overlay_latch.addr + ((banshee->vidProcCfg & VIDPROCCFG_OVERLAY_TILE) ? (((y + 1) & 31) * 128 + ((y + 1) >> 5) * svga->overlay_latch.pitch) : (y + 1) * svga->overlay_latch.pitch);
    uint8_t         src_copy[2][8192];
    const uint8_t  *src       = banshee_overlay_src(svga, src_addr, src_copy[0]);
    uint32_t        src_x     = 0;
    unsigned int    y_coeff   = (voodoo->overlay.src_y & 0xfffff) >> 4;
    uint32_t        out[4096];
    const uint32_t *line = out;
    const uint32_t *kept;

    if (skip_same && svga->render == svga_render_null && !svga->changedvram[(src_addr & svga->vram_mask) >> 12] && !svga->changedvram[(src_addr2 & svga->vram_mask) >> 12] && !svga->fullchange && ((voodoo->overlay.src_y >> 20) < 2048 && !voodoo->dirty_line[voodoo->overlay.src_y >> 20]) && !(banshee->vidProcCfg & VIDPROCCFG_V_SCALE_ENABLE)) {
        voodoo->overlay.src_y += (1 << 20);
        return;
    }

    if ((voodoo->overlay.src_y >> 20) < 2048)
        voodoo->dirty_line[voodoo->overlay.src_y >> 20] = 0;
#if 0
    pclog("ky=%i addr=%08x %08x  %08x  %08x\n", ky, svga->overlay_latch.addr, src_addr, voodoo->overlay.vidOverlayDvdy, *(uint32_t *)src);
    if (src_addr >= 0x800000)
        fatal("overlay out of range!\n");
#endif
    if ((kept = banshee_overlay_kept_line(banshee, src, banshee_overlay_src(svga, src_addr2, src_copy[1]), y_coeff, banshee->core ? banshee->desktop_y : ky)) != NULL) {
        banshee_overlay_put_line(svga, p, kept, room, ky);
    } else {
        OVERLAY_SAMPLE(banshee->overlay_buffer[0], src_addr);

        switch (banshee->vidProcCfg & VIDPROCCFG_FILTER_MODE_MASK) {
            case VIDPROCCFG_FILTER_MODE_BILINEAR:
                src = banshee_overlay_src(svga, src_addr2, src_copy[1]);
                OVERLAY_SAMPLE(banshee->overlay_buffer[1], src_addr2);
                banshee_overlay_line_end(banshee);
                if (banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE) {
                    banshee_overlay_bilinear(out, banshee->overlay_buffer[0], banshee->overlay_buffer[1], svga->overlay_latch.cur_xsize, voodoo->overlay.vidOverlayDudx, y_coeff);
                } else {
                    for (x = 0; x < svga->overlay_latch.cur_xsize; x++) {
                        uint32_t samp0     = banshee->overlay_buffer[0][x];
                        uint32_t samp1     = banshee->overlay_buffer[1][x];
                        int      r         = (((samp0 >> 16) & 0xff) * (0x10000 - y_coeff) + ((samp1 >> 16) & 0xff) * y_coeff) >> 16;
                        int      g         = (((samp0 >> 8) & 0xff) * (0x10000 - y_coeff) + ((samp1 >> 8) & 0xff) * y_coeff) >> 16;
                        int      b         = ((samp0 & 0xff) * (0x10000 - y_coeff) + (samp1 & 0xff) * y_coeff) >> 16;

                        out[x] = (r << 16) | (g << 8) | b;
                    }
                }
                break;

            case VIDPROCCFG_FILTER_MODE_DITHER_4X4:
                if (banshee->voodoo->scrfilter && banshee->voodoo->scrfilterEnabled) {
                    uint8_t fil[4096 * 3];
                    uint8_t fil3[4096 * 3];

                    banshee_overlay_line_end(banshee);
                    if (banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE) /* leilei HACK - don't know of real 4x1 hscaled behavior yet, double for now */
                    {
                        for (x = 0; x < svga->overlay_latch.cur_xsize; x++) {
                            fil[x * 3]      = (banshee->overlay_buffer[0][src_x >> 20]);
                            fil[x * 3 + 1]  = (banshee->overlay_buffer[0][src_x >> 20] >> 8);
                            fil[x * 3 + 2]  = (banshee->overlay_buffer[0][src_x >> 20] >> 16);
                            fil3[x * 3 + 0] = fil[x * 3 + 0];
                            fil3[x * 3 + 1] = fil[x * 3 + 1];
                            fil3[x * 3 + 2] = fil[x * 3 + 2];
                            src_x += voodoo->overlay.vidOverlayDudx;
                        }
                    } else {
                        for (x = 0; x < svga->overlay_latch.cur_xsize; x++) {
                            fil[x * 3]      = (banshee->overlay_buffer[0][x]);
                            fil[x * 3 + 1]  = (banshee->overlay_buffer[0][x] >> 8);
                            fil[x * 3 + 2]  = (banshee->overlay_buffer[0][x] >> 16);
                            fil3[x * 3 + 0] = fil[x * 3 + 0];
                            fil3[x * 3 + 1] = fil[x * 3 + 1];
                            fil3[x * 3 + 2] = fil[x * 3 + 2];
                        }
                    }
                    if (y % 2 == 0) {
                        for (x = 0; x < svga->overlay_latch.cur_xsize; x++) {
                            fil[x * 3]     = banshee->voodoo->purpleline[fil[x * 3 + 0]][0];
                            fil[x * 3 + 1] = banshee->voodoo->purpleline[fil[x * 3 + 1]][1];
                            fil[x * 3 + 2] = banshee->voodoo->purpleline[fil[x * 3 + 2]][2];
                        }
                    }

                    for (x = 1; x < svga->overlay_latch.cur_xsize; x++) {
                        fil3[x * 3]     = vb_filter_v1_rb[fil[x * 3]][fil[(x - 1) * 3]];
                        fil3[x * 3 + 1] = vb_filter_v1_g[fil[x * 3 + 1]][fil[(x - 1) * 3 + 1]];
                        fil3[x * 3 + 2] = vb_filter_v1_rb[fil[x * 3 + 2]][fil[(x - 1) * 3 + 2]];
                    }
                    for (x = 1; x < svga->overlay_latch.cur_xsize; x++) {
                        fil[x * 3]     = vb_filter_v1_rb[fil[x * 3]][fil3[(x - 1) * 3]];
                        fil[x * 3 + 1] = vb_filter_v1_g[fil[x * 3 + 1]][fil3[(x - 1) * 3 + 1]];
                        fil[x * 3 + 2] = vb_filter_v1_rb[fil[x * 3 + 2]][fil3[(x - 1) * 3 + 2]];
                    }
                    for (x = 1; x < svga->overlay_latch.cur_xsize; x++) {
                        fil3[x * 3]     = vb_filter_v1_rb[fil[x * 3]][fil[(x - 1) * 3]];
                        fil3[x * 3 + 1] = vb_filter_v1_g[fil[x * 3 + 1]][fil[(x - 1) * 3 + 1]];
                        fil3[x * 3 + 2] = vb_filter_v1_rb[fil[x * 3 + 2]][fil[(x - 1) * 3 + 2]];
                    }
                    /* The last pixel has no right neighbour. */
                    for (x = 0; x < svga->overlay_latch.cur_xsize - 1; x++) {
                        fil[x * 3]     = vb_filter_v1_rb[fil[x * 3]][fil3[(x + 1) * 3]];
                        fil[x * 3 + 1] = vb_filter_v1_g[fil[x * 3 + 1]][fil3[(x + 1) * 3 + 1]];
                        fil[x * 3 + 2] = vb_filter_v1_rb[fil[x * 3 + 2]][fil3[(x + 1) * 3 + 2]];
                    }
                    for (x = 0; x < svga->overlay_latch.cur_xsize; x++)
                        out[x] = (fil[x * 3 + 2] << 16) | (fil[x * 3 + 1] << 8) | fil[x * 3];
                } else /* filter disabled by emulator option */
                {
                    if (banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE)
                        banshee_overlay_scale_h(out, banshee->overlay_buffer[0], svga->overlay_latch.cur_xsize, voodoo->overlay.vidOverlayDudx);
                    else
                        line = banshee->overlay_buffer[0];
                }
                break;

            case VIDPROCCFG_FILTER_MODE_DITHER_2X2:
                if (banshee->voodoo->scrfilter && banshee->voodoo->scrfilterEnabled) {
                    uint8_t fil[4096 * 3];
                    uint8_t soak[3];
                    uint8_t soak2[3];

                    uint8_t samp1[3];
                    uint8_t samp2[3];
                    uint8_t samp3[3];
                    uint8_t samp4[3];

                    int     count = svga->overlay_latch.cur_xsize;

                    /* A scaled line needs all source pixels up to the last one it shows. */
                    if (banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE)
                        count = MIN((((uint64_t) (count - 1) * voodoo->overlay.vidOverlayDudx) >> 20) + 1, 4096);

                    /* The card takes the right and bottom edges of the window for
                       those of the picture and filters nothing from beyond them. */
                    if (last)
                        src_addr2 = src_addr;

                    src = banshee_overlay_src(svga, src_addr2, src_copy[1]);
                    OVERLAY_SAMPLE(banshee->overlay_buffer[1], src_addr2);
                    banshee_overlay_line_end(banshee);
                    for (int i = 0; i < 2; i++)
                        banshee->overlay_buffer[i][count] = banshee->overlay_buffer[i][count - 1];
                    for (x = 0; x < count; x++) {
                        samp1[0] = (banshee->overlay_buffer[0][x]);
                        samp1[1] = (banshee->overlay_buffer[0][x] >> 8);
                        samp1[2] = (banshee->overlay_buffer[0][x] >> 16);

                        samp2[0] = (banshee->overlay_buffer[0][x + 1]);
                        samp2[1] = (banshee->overlay_buffer[0][x + 1] >> 8);
                        samp2[2] = (banshee->overlay_buffer[0][x + 1] >> 16);

                        samp3[0] = (banshee->overlay_buffer[1][x]);
                        samp3[1] = (banshee->overlay_buffer[1][x] >> 8);
                        samp3[2] = (banshee->overlay_buffer[1][x] >> 16);

                        samp4[0] = (banshee->overlay_buffer[1][x + 1]);
                        samp4[1] = (banshee->overlay_buffer[1][x + 1] >> 8);
                        samp4[2] = (banshee->overlay_buffer[1][x + 1] >> 16);

                        /* sample two lines */

                        soak[0] = vb_filter_bx_rb[samp1[0]][samp2[0]];
                        soak[1] = vb_filter_bx_g[samp1[1]][samp2[1]];
                        soak[2] = vb_filter_bx_rb[samp1[2]][samp2[2]];

                        soak2[0] = vb_filter_bx_rb[samp3[0]][samp4[0]];
                        soak2[1] = vb_filter_bx_g[samp3[1]][samp4[1]];
                        soak2[2] = vb_filter_bx_rb[samp3[2]][samp4[2]];

                        /* then pour it on the rest */

                        fil[x * 3 + 0] = vb_filter_v1_rb[soak[0]][soak2[0]];
                        fil[x * 3 + 1] = vb_filter_v1_g[soak[1]][soak2[1]];
                        fil[x * 3 + 2] = vb_filter_v1_rb[soak[2]][soak2[2]];
                    }

                    if (banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE) /* 2x2 on a scaled low res */
                    {
                        for (x = 0; x < svga->overlay_latch.cur_xsize; x++) {
                            out[x] = (fil[(src_x >> 20) * 3 + 2] << 16) | (fil[(src_x >> 20) * 3 + 1] << 8) | fil[(src_x >> 20) * 3];

                            src_x += voodoo->overlay.vidOverlayDudx;
                        }
                    } else {
                        for (x = 0; x < svga->overlay_latch.cur_xsize; x++) {
                            out[x] = (fil[x * 3 + 2] << 16) | (fil[x * 3 + 1] << 8) | fil[x * 3];
                        }
                    }
                } else /* filter disabled by emulator option */
                {
                    if (banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE)
                        banshee_overlay_scale_h(out, banshee->overlay_buffer[0], svga->overlay_latch.cur_xsize, voodoo->overlay.vidOverlayDudx);
                    else
                        line = banshee->overlay_buffer[0];
                }
                break;

            case VIDPROCCFG_FILTER_MODE_POINT:
            default:
                if (banshee->vidProcCfg & VIDPROCCFG_H_SCALE_ENABLE)
                    banshee_overlay_scale_h(out, banshee->overlay_buffer[0], svga->overlay_latch.cur_xsize, voodoo->overlay.vidOverlayDudx);
                else
                    line = banshee->overlay_buffer[0];
                break;
        }

        banshee_overlay_put_line(svga, p, line, room, ky);
    }

    if (banshee->vidProcCfg & VIDPROCCFG_V_SCALE_ENABLE)
        voodoo->overlay.src_y += voodoo->overlay.vidOverlayDvdy;
    else
        voodoo->overlay.src_y += (1 << 20);
}

static void
banshee_overlay_draw(svga_t *svga, int displine)
{
    const int x = svga->overlay_latch.x + svga->x_add;

    banshee_overlay_line(svga, &(svga->monitor->target_buffer->line[displine])[x], 2048 - x, displine - svga->y_add,
                         svga->overlay_on <= (svga->interlace ? 2 : 1), 1);
}

void
banshee_set_overlay_addr(void *priv, UNUSED(uint32_t addr))
{
    banshee_t *banshee = (banshee_t *) priv;
    voodoo_t  *voodoo  = banshee->voodoo;

    /* Beige: vidProcCfg bit 9 shows the video-in buffer VMI last finished instead */
    if ((banshee->vidProcCfg & VIDPROCCFG_VIDIN_AS_OVERLAY) && (banshee->vin_done != VIDIN_STATUS_NONE_READY))
        return;

    if (banshee_vin_log_level() >= 2)
        banshee_vin_log("V3 vin: overlay flip %08X (VMI done %i, even %i)\n", banshee->voodoo->leftOverlayBuf,
                        banshee->vin_done, banshee->vin_done_even);
    banshee->svga.overlay.addr       = banshee->voodoo->leftOverlayBuf & 0xfffffff;
    banshee->svga.overlay_latch.addr = banshee->voodoo->leftOverlayBuf & 0xfffffff;
    banshee->overlay_even            = !!(banshee->voodoo->leftOverlayBuf & 0x80000000);
    memset(voodoo->dirty_line, 1, sizeof(voodoo->dirty_line));
}

/* Beige: VMI capture. The
   3500 TV's VPX 3225D sends each field through its window; VMI decimates it by
   the Bresenham terms, stores it in the buffer being filled (linear or tiled,
   lines doubled up when weaving two fields), then reports the buffer and its
   field in vidInStatus, moves on to the next buffer, raises the VMI interrupt
   and, with vidProcCfg bit 9, makes it the overlay. YUV 4:1:1 input is not
   captured (its byte layout on the port is not documented). The VPX's
   bytes are stored as they come; bits 3:1 say which of them are luma. */
static uint32_t
banshee_vidin_addr(const banshee_t *banshee, uint32_t base, int x, int row)
{
    if (banshee->vidInFormat & VIDIN_TILED) {
        const uint32_t tile_row = (banshee->vidInStride & 0x7fff) * 128 * 32;

        return base + (x & 127) + ((x >> 7) * 128 * 32) + ((row & 31) * 128) + ((row >> 5) * tile_row);
    }
    return base + (row * (banshee->vidInStride & 0x7fff)) + x;
}

static void
banshee_vidin_capture(banshee_t *banshee)
{
    svga_t        *svga  = &banshee->svga;
    const uint32_t fmt   = (banshee->vidInFormat >> VIDIN_FORMAT_SHIFT) & 7;
    const int      weave = !!(banshee->vidInFormat & VIDIN_DEINTERLACE);
    const int      field = vpx3225_field(banshee->vpx); /* 0: the frame's top line */
    /* The field's parity as VMI reports it: odd is field 1 (lines 1-263 /
       1-312, the VPX's VBI window defaults). In 625-line video that is the
       top field; in 525-line video, digitised as 480 lines, field 2 (even)
       holds the top line (bottom field first). 3dfx's Bob relies on it: the
       even field gets +0.5 line and is the one at the frame's top. */
    const int      even  = vinput_is_pal(banshee->vin) ? field : !field;
    int            nbuf  = ((banshee->vidInFormat >> VIDIN_BUFFERS_SHIFT) & 3) + 1;
    int            w = 0, h, row = 0;
    int32_t        yerr;
    uint32_t       base;

    if ((fmt != 5) && (fmt != 6))
        return;
    if (nbuf > 3)
        nbuf = 3;
    if (weave && field && !banshee->vin_weave_odd)
        return; /* weaving starts with an odd field */

    h = vpx3225_field_lines(banshee->vpx);
    if (!h)
        return;

    /* Double buffering without weave: the frame's top field goes to buffer
       0, the other to buffer 1. 3dfx's VPE code (3dfx32v3.dll and its
       miniVDD) interleaves a frame that way: vidInAddr1 = vidInAddr0 + one
       line (1440 bytes), vidInStride two lines (2880), each field's
       interrupt moves the buffer just finished on to the next frame, and the
       overlay shows buffer 0 + 2880 with leftOverlayBuf bit 31 (even: Bob's
       +0.5 line) and buffer 1 + 2880 without -- right only with the even
       (top, NTSC) field in buffer 0. Alternating by arrival put either field
       in either buffer. Inferred from the driver. */
    if (!weave && (nbuf == 2))
        banshee->vin_buf = field;

    base = banshee->vidInAddr[banshee->vin_buf] & 0xffffff;
    yerr = (int32_t) (banshee->vidInDecimInitErrs << 3) >> 19; /* 28:16, signed */

    for (int l = 0; l < h; l++) {
        int32_t xerr;
        int     dx = 0;

        if (banshee->vidInFormat & VIDIN_V_DECIMATE) {
            if (yerr < 0) {
                yerr += banshee->vidInYDecimDeltas & 0xfff;
                continue;
            }
            yerr -= (banshee->vidInYDecimDeltas >> 16) & 0xfff;
        }

        w = vpx3225_line(banshee->vpx, l, banshee->vin_line) / 2;

        const int dst_row = weave ? ((row << 1) + field) : row;
        const int y_first = (fmt == 5) ? 0 : 1; /* YUYV: Y at 0 and 2; UYVY: at 1 and 3 */

        xerr = (int32_t) (banshee->vidInDecimInitErrs << 19) >> 19; /* 12:0, signed */
        for (int x = 0; x < w; x++) {
            if (banshee->vidInFormat & VIDIN_H_DECIMATE) {
                if (xerr < 0) {
                    xerr += banshee->vidInXDecimDeltas & 0xfff;
                    continue;
                }
                xerr -= (banshee->vidInXDecimDeltas >> 16) & 0xfff;
            }

            /* a destination pixel: its own Y, its source pair's chroma, at its
               place in a destination pair */
            const uint8_t *sp = &banshee->vin_line[(x & ~1) * 2];
            const uint32_t a  = banshee_vidin_addr(banshee, base, (dx & ~1) * 2, dst_row);
            uint8_t       *d  = &svga->vram[a & svga->vram_mask];

            d[y_first + ((dx & 1) << 1)] = sp[y_first + ((x & 1) << 1)];
            d[(y_first ^ 1) + ((dx & 1) << 1)] = sp[(y_first ^ 1) + ((dx & 1) << 1)];
            svga->changedvram[(a & svga->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
            dx++;
        }
        row++;
    }

    if (banshee_vin_log_level()) {
        static int      logged;
        static uint32_t last_key;
        const uint32_t  key = (uint32_t) (row | (w << 12) | (weave << 24)) ^ banshee->vidInFormat;

        if ((logged < 24) || (key != last_key)) {
            banshee_vin_log("V3 vin: field %i -> buffer %i at %06X: %i of %i lines, %i pixels in, stride %i, fmt %08X\n",
                            field, banshee->vin_buf, base, row, h, w, banshee->vidInStride, banshee->vidInFormat);
            logged++;
            last_key = key;
        }
    }

    if (weave && !field) {
        banshee->vin_weave_odd = 1;
        return;
    }
    banshee->vin_weave_odd = 0;

    banshee->vin_done      = banshee->vin_buf;
    banshee->vin_done_even = even;
    banshee->vin_buf       = (banshee->vin_buf + 1) % nbuf;

    if (banshee->vidProcCfg & VIDPROCCFG_VIDIN_AS_OVERLAY) {
        svga->overlay.addr = banshee->vidInAddr[banshee->vin_done] & 0xffffff;
        memset(banshee->voodoo->dirty_line, 1, sizeof(banshee->voodoo->dirty_line));
    }
    svga->fullchange = svga->monitor->mon_changeframecount;

    banshee->vmi_irq = 1;
    banshee_update_irqs(banshee);

    if (banshee_vin_log_level() && (++banshee->vin_log_fields >= 60)) {
        if (banshee->vin_cpu_reads)
            banshee_vin_log("V3 vin: %u CPU dword reads from the VMI buffers in 60 fields\n", banshee->vin_cpu_reads);
        banshee->vin_cpu_reads  = 0;
        banshee->vin_log_fields = 0;
    }
}

static void
banshee_vidin_timer(void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;

    timer_on_auto(&banshee->vin_timer, vinput_field_period(banshee->vin));
    if (banshee->tv) {
        /* the VPX's input selector (FP 021h; 3dfx's ITT.INI "For V3TV"):
           VIN3 the tuner, VIN2 the composite socket, VIN1 with CIN the
           S-Video socket */
        int       svhs;
        const int insel = vpx3225_input(banshee->vpx, &svhs);
        int       input = TV_INPUT_TUNER;

        if (insel == 1)
            input = TV_INPUT_COMPOSITE;
        else if (insel == 2)
            input = svhs ? TV_INPUT_SVIDEO : TV_INPUT_COMPOSITE;
        tv_module_update(banshee->tv, input);
    }
    vpx3225_next_field(banshee->vpx);
    /* with the VPX's port tri-stated (3dfx FM turns it off) no field
       arrives, and VMI leaves its buffers alone */
    if ((banshee->vidInFormat & VIDIN_VMI_ENABLE) && vpx3225_port_active(banshee->vpx))
        banshee_vidin_capture(banshee);
}

static void
banshee_vsync_callback(svga_t *svga)
{
    banshee_t *banshee = (banshee_t *) svga->priv;
    voodoo_t  *voodoo  = banshee->voodoo;

    voodoo->retrace_count++;
    thread_wait_mutex(voodoo->swap_mutex);
    if (voodoo->swap_pending && (voodoo->retrace_count > voodoo->swap_interval)) {
        if (voodoo->swap_count > 0)
            voodoo->swap_count--;
        voodoo->swap_pending = 0;
        thread_release_mutex(voodoo->swap_mutex);

        memset(voodoo->dirty_line, 1, sizeof(voodoo->dirty_line));
        voodoo->retrace_count = 0;
        banshee_set_overlay_addr(banshee, voodoo->swap_offset);
        thread_set_event(voodoo->wake_fifo_thread);
    } else
        thread_release_mutex(voodoo->swap_mutex);

    /* Beige: with vertical scaling the scaler starts at the initial dvdy offset
       (vidOverlayDvdyOffset, 0.19; src_y is 0.20). Bob deinterlacing (vidProcCfg
       bit 31) adds 0.5 to it while the even field is shown (vidProcCfg).
       Which field is shown: with vidProcCfg bit 9 the one VMI
       last delivered; else, on the Voodoo3, bit 31 of the leftOverlayBuf the
       buffer came from (3dfx's miniVDD sets it for the
       even field's flips). With no VMI device the video-in status stays on
       odd, so the Banshee's Bob adds nothing */
    voodoo->overlay.src_y = 0;
    if (banshee->vidProcCfg & VIDPROCCFG_V_SCALE_ENABLE) {
        voodoo->overlay.src_y = (voodoo->overlay.vidOverlayDvdyOffset & 0x7ffff) << 1;
        int even = banshee_vidin_field_even(banshee);

        if (!(banshee->vidProcCfg & VIDPROCCFG_VIDIN_AS_OVERLAY) && (banshee->type != TYPE_BANSHEE))
            even = banshee->overlay_even;

        if ((banshee->vidProcCfg & VIDPROCCFG_BOB_DEINTERLACE) && even)
            voodoo->overlay.src_y += 1 << 19;
    }
    banshee->desktop_addr = banshee->vidDesktopStartAddr;
    banshee->desktop_y    = 0;
}

static uint8_t
banshee_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const banshee_t *banshee = (banshee_t *) priv;
#if 0
    svga_t *svga = &banshee->svga;
#endif
    uint8_t ret = 0;

    if (func)
        return 0xff;
#if 0
    banshee_log("Banshee PCI read %08X  ", addr);
#endif
    switch (addr) {
        case 0x00:
            ret = 0x1a;
            break; /*3DFX*/
        case 0x01:
            ret = 0x12;
            break;

        case 0x02:
            ret = (banshee->type == TYPE_BANSHEE) ? 0x03 : 0x05;
            break;
        case 0x03:
            ret = 0x00;
            break;

        case 0x04:
            ret = banshee->pci_regs[0x04] & 0x27;
            break;

        case 0x06:
            ret = PCI_STATUS_L_CAPAB | (banshee->agp ? PCI_STATUS_L_66MHZ : 0);
            break;

        case 0x07:
            ret = banshee->pci_regs[0x07] & 0x36;
            break;

        case 0x08:
            ret = (banshee->type == TYPE_BANSHEE) ? 3 : 1;
            break; /*Revision ID*/
        case 0x09:
            ret = 0;
            break; /*Programming interface*/

        case 0x0a:
            ret = 0x00;
            break; /*Supports VGA interface*/
        case 0x0b:
            ret = 0x03;
            break;

        case 0x0d:
            ret = banshee->pci_regs[0x0d] & 0xf8;
            break;

        case 0x10:
            ret = 0x00;
            break; /*memBaseAddr0*/
        case 0x11:
            ret = 0x00;
            break;
        case 0x12:
            ret = 0x00;
            break;
        case 0x13:
            ret = banshee->memBaseAddr0 >> 24;
            break;

        case 0x14:
            ret = 0x00;
            break; /*memBaseAddr1*/
        case 0x15:
            ret = 0x00;
            break;
        case 0x16:
            ret = 0x00;
            break;
        case 0x17:
            ret = banshee->memBaseAddr1 >> 24;
            break;

        case 0x18:
            ret = 0x01;
            break; /*ioBaseAddr*/
        case 0x19:
            ret = banshee->ioBaseAddr >> 8;
            break;
        case 0x1a:
            ret = banshee->ioBaseAddr >> 16;
            break;
        case 0x1b:
            ret = banshee->ioBaseAddr >> 24;
            break;

        /*Subsystem vendor ID*/
        case 0x2c:
            ret = banshee->pci_regs[0x2c];
            break;
        case 0x2d:
            ret = banshee->pci_regs[0x2d];
            break;
        case 0x2e:
            ret = banshee->pci_regs[0x2e];
            break;
        case 0x2f:
            ret = banshee->pci_regs[0x2f];
            break;

        case 0x30:
            ret = banshee->pci_regs[0x30] & 0x01;
            break; /*BIOS ROM address*/
        case 0x31:
            ret = 0x00;
            break;
        case 0x32:
            ret = banshee->pci_regs[0x32];
            break;
        case 0x33:
            ret = banshee->pci_regs[0x33];
            break;

        case 0x34:
            ret = banshee->agp ? 0x54 : 0x60;
            break;

        case 0x3c:
            ret = banshee->pci_regs[0x3c];
            break;

        case 0x3d:
            ret = 0x01;
            break; /*INTA*/

        case 0x3e:
            ret = 0x04;
            break;
        case 0x3f:
            ret = 0xff;
            break;

        case 0x40:
            ret = 0x01;
            break;

        case 0x50:
            ret = banshee->pci_regs[0x50];
            break;

        case 0x54:
            ret = 0x02;
            break;
        case 0x55:
            ret = 0x60;
            break;
        case 0x56:
            ret = 0x10;
            break; /* assumed AGP 1.0 */

        case 0x58:
            ret = (banshee->type == TYPE_BANSHEE) ? 0x21 : 0x23;
            break;
        case 0x59:
            ret = 0x02;
            break;
        case 0x5b:
            ret = 0x07;
            break;

        case 0x5c:
            ret = banshee->pci_regs[0x5c];
            break;
        case 0x5d:
            ret = banshee->pci_regs[0x5d];
            break;
        case 0x5e:
            ret = banshee->pci_regs[0x5e];
            break;
        case 0x5f:
            ret = banshee->pci_regs[0x5f];
            break;

        case 0x60:
            ret = 0x01;
            break;
        case 0x62:
            ret = 0x21;
            break;

        case 0x64:
            ret = banshee->pci_regs[0x64];
            break;
        case 0x65:
            ret = banshee->pci_regs[0x65];
            break;
        case 0x66:
            ret = banshee->pci_regs[0x66];
            break;
        case 0x67:
            ret = banshee->pci_regs[0x67];
            break;

        default:
            break;
    }
#if 0
    banshee_log("%02X\n", ret);
#endif
    return ret;
}

static void
banshee_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;
#if 0
    svga_t *svga = &banshee->svga;
#endif

    if (func)
        return;
#if 0
    banshee_log("Banshee write %08X %02X %04X:%08X\n", addr, val, CS, cpu_state.pc);
#endif
    switch (addr) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x08:
        case 0x09:
        case 0x0a:
        case 0x0b:
        case 0x3d:
        case 0x3e:
        case 0x3f:
            return;

        case PCI_REG_COMMAND:
            if (val & PCI_COMMAND_IO) {
                io_removehandler(0x03a0, 0x0040, banshee_in, NULL, NULL, banshee_out, NULL, NULL, banshee);
                io_removehandler(0x03b0, 0x0030, banshee_legacy_in, NULL, NULL, banshee_legacy_out, NULL, NULL, banshee);
                if (banshee->ioBaseAddr)
                    io_removehandler(banshee->ioBaseAddr, 0x0100, banshee_ext_in, banshee_ext_inw, banshee_ext_inl, banshee_ext_out, banshee_ext_outw, banshee_ext_outl, banshee);

                /* On the core 3B0h-3BFh stay installed: it decodes them by Misc Output bit 0. */
                if (banshee->core)
                    io_sethandler(0x03b0, 0x0030, banshee_legacy_in, NULL, NULL, banshee_legacy_out, NULL, NULL, banshee);
                else {
                    if (!(banshee->svga.miscout & 0x01))
                        io_sethandler(0x03a0, 0x0020, banshee_in, NULL, NULL, banshee_out, NULL, NULL, banshee);
                    io_sethandler(0x03c0, 0x0020, banshee_in, NULL, NULL, banshee_out, NULL, NULL, banshee);
                }
                if (banshee->ioBaseAddr)
                    io_sethandler(banshee->ioBaseAddr, 0x0100, banshee_ext_in, banshee_ext_inw, banshee_ext_inl, banshee_ext_out, banshee_ext_outw, banshee_ext_outl, banshee);
            } else {
                io_removehandler(0x03a0, 0x0040, banshee_in, NULL, NULL, banshee_out, NULL, NULL, banshee);
                io_removehandler(0x03b0, 0x0030, banshee_legacy_in, NULL, NULL, banshee_legacy_out, NULL, NULL, banshee);
                io_removehandler(banshee->ioBaseAddr, 0x0100, banshee_ext_in, banshee_ext_inw, banshee_ext_inl, banshee_ext_out, banshee_ext_outw, banshee_ext_outl, banshee);
            }
            banshee->pci_regs[PCI_REG_COMMAND] = val & 0x27;
            banshee_updatemapping(banshee);
            return;
        case 0x07:
            banshee->pci_regs[0x07] = val & 0x3e;
            return;
        case 0x0d:
            banshee->pci_regs[0x0d] = val & 0xf8;
            return;

        case 0x13:
            banshee->memBaseAddr0 = (val & 0xfe) << 24;
            banshee_updatemapping(banshee);
            return;

        case 0x17:
            banshee->memBaseAddr1 = (val & 0xfe) << 24;
            banshee_updatemapping(banshee);
            return;

        case 0x19:
            if (banshee->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO)
                io_removehandler(banshee->ioBaseAddr, 0x0100, banshee_ext_in, banshee_ext_inw, banshee_ext_inl, banshee_ext_out, banshee_ext_outw, banshee_ext_outl, banshee);
            banshee->ioBaseAddr &= 0xffff00ff;
            banshee->ioBaseAddr |= val << 8;
            if ((banshee->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO) && banshee->ioBaseAddr)
                io_sethandler(banshee->ioBaseAddr, 0x0100, banshee_ext_in, banshee_ext_inw, banshee_ext_inl, banshee_ext_out, banshee_ext_outw, banshee_ext_outl, banshee);
            banshee_log("Banshee ioBaseAddr=%08x\n", banshee->ioBaseAddr);
            return;

        case 0x1a:
            banshee->ioBaseAddr &= 0xff00ffff;
            banshee->ioBaseAddr |= val << 16;
            break;

        case 0x1b:
            banshee->ioBaseAddr &= 0x00ffffff;
            banshee->ioBaseAddr |= val << 24;
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            if (!banshee->has_bios)
                return;
            banshee->pci_regs[addr] = val;
            if (banshee->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (banshee->pci_regs[0x32] << 16) | (banshee->pci_regs[0x33] << 24);
                banshee_log("Banshee bios_rom enabled at %08x\n", biosaddr);
                mem_mapping_set_addr(&banshee->bios_rom.mapping, biosaddr, 0x10000);
                mem_mapping_enable(&banshee->bios_rom.mapping);
            } else {
                banshee_log("Banshee bios_rom disabled\n");
                mem_mapping_disable(&banshee->bios_rom.mapping);
            }
            return;
        case 0x3c:
        case 0x50:
        case 0x65:
        case 0x67:
            banshee->pci_regs[addr] = val;
            return;

        case 0x5c:
            /* Beige: the rates the status register (58h) offers and 4G; 4x is
               not one of them (AGP 2.0 6.1.10: unimplemented fields read 0). */
            banshee->pci_regs[0x5c] = val & ((banshee->type == TYPE_BANSHEE) ? 0x21 : 0x23);
            return;

        case 0x5d:
            banshee->pci_regs[0x5d] = val & 0x03;
            return;

        case 0x5f:
            banshee->pci_regs[0x5f] = val;
            return;

        case 0x64:
            banshee->pci_regs[0x64] = val & 0x03;
            return;

        case 0x66:
            banshee->pci_regs[0x66] = val & 0xc0;
            return;

        default:
            break;
    }
}

/* Beige: the 3500 TV's video input and TV parts. The board's standard comes
   from its BIOS: the PAL and SI BIOSes are the PAL boards (FI1216 MK2), the
   others NTSC (FM1236 with FM radio). Options: tv_plan (the board's own:
   NTSC cable / PAL B/G), tv_tuner (the board's own or another), tv_channels,
   tv_audio_out; vin_source/vin_file, when set, put their picture on the
   composite socket instead of the channel list's entry. */
static void
banshee_tv_init(banshee_t *banshee, int type)
{
    void       *bus   = i2c_gpio_get_bus(banshee->i2c);
    const char *bios  = (type == TYPE_V3_3500_SI) ? "voodoo3_3500_si_agp" : device_get_config_bios("bios");
    const int   board_pal = bios && (!strcmp(bios, "voodoo3_3500_agp_pal") || !strcmp(bios, "voodoo3_3500_si_agp"));
    const int   plan_opt  = device_get_config_int("tv_plan");
    const int   tuner_opt = device_get_config_int("tv_tuner");
    const int   source    = device_get_config_int("vin_source");
    const int   plan      = (plan_opt > 0) ? (plan_opt - 1) : (board_pal ? TV_PLAN_PAL_BG : TV_PLAN_NTSC_CABLE);
    const int   pal       = (plan != TV_PLAN_NTSC_AIR) && (plan != TV_PLAN_NTSC_CABLE);
    int         tuner     = board_pal ? TUNER_PHILIPS_FI1216MK2 : TUNER_PHILIPS_FM1236;

    if ((tuner_opt > 0) && (tuner_opt <= TUNER_COUNT))
        tuner = tuner_opt - 1;

    banshee->bt868 = bt868_init(bus, BT868_I2C_ADDR, BT868_ID_BT869);
    banshee->vin   = vinput_init_port(pal);
    banshee->vpx   = vpx3225_init(bus, VPX3225_I2C_ADDR, banshee->vin);
    banshee->vmi_pld = 1; /* the 3500 TV board has the PLD on the VMI host bus */
    banshee->tv    = tv_module_init("Voodoo3 3500 TV", banshee->vin, plan, device_get_config_string("tv_channels"),
                                    device_get_config_int("tv_audio_out"));
    tv_module_add_tuner(banshee->tv, bus, 0x60, tuner);
    /* On a PAL D/K plan 3dfx's WDM driver puts the picture carrier at 40.125 MHz, not the FI1216's 38.9 MHz
       of B/G (upstream 86Box, commit d7412896f4: divider 059Ah for DS-1's 49.5 MHz, 1FF6h for DS-13's
       471.25 MHz, in steps of 62.5 kHz). */
    if (board_pal && ((plan == TV_PLAN_PAL_DK) || (plan == TV_PLAN_PAL_DK_CN)) && ((tuner == TUNER_PHILIPS_FI1216) || (tuner == TUNER_PHILIPS_FI1216MK2)))
        tvtuner_set_if(tv_module_tuner(banshee->tv), 40125);
    /* Beige: the US board's MSP decodes BTSC: 3dfxV3TV.sys selects standard
       20h (BTSC stereo), VisualReality offers SAP, and the driver knows the
       34x0G family by product code (28h/32h); the 3405D has no BTSC. The PAL
       boards' sound decoder is the NICAM one, the MSP 3415D: 3dfx's
       MSPAPI.DLL does its PAL sound set-up (standard autodetect, NICAM or
       dual FM) only when the product code reads 0Fh. */
    tv_module_add_msp(banshee->tv, bus, 0x40, board_pal ? MSP_3415D : MSP_3440G);

    if (source == VINPUT_BARS)
        banshee->vin_test = vinput_src_open("bars:", pal);
    else if (source == VINPUT_FILE) {
        const char *fn = device_get_config_string("vin_file");

        banshee->vin_test = vinput_src_open((fn && fn[0]) ? fn : "bars:", pal);
    }
    tv_module_set_socket(banshee->tv, TV_INPUT_COMPOSITE, banshee->vin_test);

    timer_add(&banshee->vin_timer, banshee_vidin_timer, banshee, 0);
    timer_on_auto(&banshee->vin_timer, vinput_field_period(banshee->vin));
}

static void *
banshee_init_common(const device_t *info, const char *fn, const int has_sgram,
                    const int type, const int voodoo_type, const int agp, const int clamp)
{
    int        mem_size;
    banshee_t *banshee = calloc(1, sizeof(banshee_t));

    banshee->type     = type;
    banshee->agp      = agp;
    banshee->has_bios = !!fn;

    banshee->chroma_key_enabled = device_get_config_int("chromakey");

    if (banshee->has_bios) {
        rom_init(&banshee->bios_rom, fn, 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL);
        mem_mapping_disable(&banshee->bios_rom.mapping);
    }

    const uint64_t bios_flags = clamp ? device_get_bios_flags(info, device_get_config_bios("bios")) :
                                        0x0000000000000000ULL;

    if (!banshee->has_bios)
#if 0
        mem_size = info->local; /* fixed size for on-board chips */
#endif
        mem_size = device_get_config_int("memory"); /* MS-6168 / Bora Pro can do both 8 and 16 MB. */
    else if (has_sgram) {
        if ((banshee->type == TYPE_V3_1000) || (banshee->type == TYPE_VELOCITY200))
            mem_size = 16; /* Our Voodoo 3 1000 and Velocity 200 bios'es are hardcoded to 16 MB. */
        else if (banshee->type == TYPE_VELOCITY100)
            mem_size = 8; /* Velocity 100 only supports 8 MB */
        else
            mem_size = device_get_config_int("memory");
    } else
        mem_size = 16; /* SDRAM Banshee only supports 16 MB */

    if (clamp)
        video_clamp_vram(bios_flags, &mem_size);

    /* Beige: the new VGA core unless Preferences > Cores (or BEIGE_VGA_LEGACY_CORE) asks for
       the old code. On the core the core draws everything: the cursor and the overlay through
       its pointer hook (banshee_core_pointer()). */
    banshee->core = !vgacore_legacy_forced();
    svga_init(info, &banshee->svga, banshee, mem_size << 20,
              banshee_recalctimings,
              banshee_in, banshee_out,
              banshee->core ? NULL : banshee_hwcursor_draw,
              banshee->core ? NULL : banshee_overlay_draw);
    banshee->svga.vsync_callback = banshee_vsync_callback;

    mem_mapping_add(&banshee->linear_mapping, 0, 0, banshee_read_linear,
                    banshee_read_linear_w,
                    banshee_read_linear_l,
                    banshee_write_linear,
                    banshee_write_linear_w,
                    banshee_write_linear_l,
                    NULL,
                    MEM_MAPPING_EXTERNAL,
                    &banshee->svga);
    mem_mapping_add(&banshee->reg_mapping_low, 0, 0, banshee_reg_read,
                    banshee_reg_readw,
                    banshee_reg_readl,
                    banshee_reg_write,
                    banshee_reg_writew,
                    banshee_reg_writel,
                    NULL,
                    MEM_MAPPING_EXTERNAL,
                    banshee);
    mem_mapping_add(&banshee->reg_mapping_high, 0, 0, banshee_reg_read,
                    banshee_reg_readw,
                    banshee_reg_readl,
                    banshee_reg_write,
                    banshee_reg_writew,
                    banshee_reg_writel,
                    NULL,
                    MEM_MAPPING_EXTERNAL,
                    banshee);

    banshee->svga.vblank_start = banshee_vblank_start;

    banshee->svga.bpp     = 8;
    banshee->svga.miscout = 0;

    banshee->dramInit0 = 1 << 27;
    if (has_sgram && mem_size == 16)
        banshee->dramInit0 |= (1 << 26); /*2xSGRAM = 16 MB*/
    if (!has_sgram)
        banshee->dramInit1 = 1 << 30; /*SDRAM*/
    banshee->svga.decode_mask = 0x1ffffff;

    if (banshee->has_bios)
        pci_add_card(banshee->agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, banshee_pci_read, banshee_pci_write, banshee, &banshee->pci_slot);
    else
        pci_add_card(banshee->agp ? PCI_ADD_AGP : PCI_ADD_VIDEO, banshee_pci_read, banshee_pci_write, banshee, &banshee->pci_slot);

    banshee->voodoo               = voodoo_2d3d_card_init(voodoo_type, banshee->svga.monitor);
    banshee->voodoo->priv         = banshee;
    banshee->voodoo->vram         = banshee->svga.vram;
    banshee->voodoo->vram_max     = banshee->svga.vram_max;
    banshee->voodoo->changedvram  = banshee->svga.changedvram;
    banshee->voodoo->fb_mem       = banshee->svga.vram;
    banshee->voodoo->fb_mask      = banshee->svga.vram_mask;
    banshee->voodoo->gpu_fb_alloc = banshee->svga.vram_max + 4096; /* svga allocates memsize + 4096 */
    if (banshee->voodoo->gpu_want)
        voodoo_gpu_init(banshee->voodoo);
    banshee->voodoo->tex_mem[0]   = banshee->svga.vram;
    banshee->voodoo->tex_mem_w[0] = (uint16_t *) banshee->svga.vram;
    banshee->voodoo->tex_mem[1]   = banshee->svga.vram;
    banshee->voodoo->tex_mem_w[1] = (uint16_t *) banshee->svga.vram;
    banshee->voodoo->texture_mask = banshee->svga.vram_mask;
    banshee->voodoo->cmd_status   = (1 << 28);
    banshee->voodoo->cmd_status_2 = (1 << 28);
    voodoo_generate_filter_v1(banshee->voodoo);

    banshee->vidSerialParallelPort = VIDSERIAL_DDC_DCK_W | VIDSERIAL_DDC_DDA_W;

    banshee->i2c     = i2c_gpio_init("i2c_voodoo_banshee");
    banshee->i2c_ddc = i2c_gpio_init("ddc_voodoo_banshee");
    banshee->ddc     = ddc_init(i2c_gpio_get_bus(banshee->i2c_ddc));

    /* Beige: the 3500 TV's parts on the I2C port (vidSerialParallelPort),
       where 3dfx's drivers look for them (driver9x ITT.INI: VPXAdr=43,
       VPXType=7230, [VPXTuner] I2c=0x60, [vpxcap.drv] I2CAdr=0x40; the
       Win2000 3dfxV3TV.inf I2cAddress 0x43): the Bt869 TV encoder, a Micronas
       VPX 3225D video decoder at 86h, a Philips tuner at C0h (FM1236 on the
       NTSC boards, with the FM radio; FI1216 MK2 on the PAL ones) and an
       MSP 3440G at 80h (an MSP 3415D on the PAL boards), the board's sound
       decoder (BTSC, which the driver selects). */
    if ((type == TYPE_V3_3500) || (type == TYPE_V3_3500_COMPAQ) || (type == TYPE_V3_3500_SI))
        banshee_tv_init(banshee, type);
    banshee->vin_done = VIDIN_STATUS_NONE_READY;

    banshee->svga.conv_16to32 = banshee_conv_16to32;

    switch (type) {
        case TYPE_BANSHEE:
            if (has_sgram) {
                banshee->pci_regs[0x2c] = 0x1a;
                banshee->pci_regs[0x2d] = 0x12;
                banshee->pci_regs[0x2e] = 0x04;
                banshee->pci_regs[0x2f] = 0x00;
            } else {
                banshee->pci_regs[0x2c] = 0x02;
                banshee->pci_regs[0x2d] = 0x11;
                banshee->pci_regs[0x2e] = 0x17;
                banshee->pci_regs[0x2f] = 0x10;
            }
            break;

        case TYPE_QUANTUM3D_RAVEN:
            /* This case basically exists only to set the subsystem ID correctly for SF: Rush, a vendor-locked game. */
            /*  We set the type back to TYPE_BANSHEE so the card behaves as a regular Banshee (no 3D glasses emulation). */
            banshee->pci_regs[0x2c] = 0x9c;
            banshee->pci_regs[0x2d] = 0x13;
            banshee->pci_regs[0x2e] = banshee->agp ? 0x16 : 0x17;
            banshee->pci_regs[0x2f] = 0x00;
            banshee->type = TYPE_BANSHEE;
            break;

        case TYPE_V3_1000:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x52;
            banshee->pci_regs[0x2f] = 0x00;
            break;

        case TYPE_V3_2000:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x30;
            banshee->pci_regs[0x2f] = 0x00;
            break;

        case TYPE_V3_3000:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x3a;
            banshee->pci_regs[0x2f] = 0x00;
            break;

        case TYPE_V3_3500:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x60;
            banshee->pci_regs[0x2f] = 0x00;
            /* Beige: also the "PAL" image (35k05p.rom), which is the NTSC
               image with the PAL board's part number (0794) in its VPD and
               still has 0060h at 9FF8h/FFF8h; its POST checks this ID and
               does not start the card with 0061h, the ID voodoo3.inf has
               for part 0794. So to Windows and to 3dfx's TV software this
               variant is a US board (V3TV_ID 60h: NTSC tuner set-up) unless
               V3TV_ID is set by hand; the SI BIOS is the board that reports
               0061h. */
            break;

        case TYPE_V3_3500_COMPAQ:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x4f;
            banshee->pci_regs[0x2f] = 0x12;
            break;

        case TYPE_V3_3500_SI:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x61;
            banshee->pci_regs[0x2f] = 0x00;
            break;

        case TYPE_VELOCITY100:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x4b;
            banshee->pci_regs[0x2f] = 0x00;
            break;

        case TYPE_VELOCITY200:
            banshee->pci_regs[0x2c] = 0x1a;
            banshee->pci_regs[0x2d] = 0x12;
            banshee->pci_regs[0x2e] = 0x54;
            banshee->pci_regs[0x2f] = 0x00;
            break;

        default:
            break;
    }

    video_inform_card(&banshee->svga.timing, banshee->agp ? &timing_banshee_agp : &timing_banshee, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    if (banshee->core)
        banshee_core_init(banshee);

    return banshee;
}

static void *
banshee_bios_init(const device_t *info)
{
    uint32_t local = device_get_bios_local(info, device_get_config_bios("bios"));

    return banshee_init_common(info, device_get_bios_file(info, device_get_config_bios("bios"), 0),
                               (uint8_t) ((local >> 8) & 0xff), (uint8_t) (local & 0xff),
                               VOODOO_BANSHEE, 0, 1);
}

static void *
banshee_bios_agp_init(const device_t *info)
{
    uint32_t local = device_get_bios_local(info, device_get_config_bios("bios"));

    return banshee_init_common(info, device_get_bios_file(info, device_get_config_bios("bios"), 0),
                               (uint8_t) ((local >> 8) & 0xff), (uint8_t) (local & 0xff),
                               VOODOO_BANSHEE, 1, 1);
}

static void *
v3_1000_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VOODOO3_1000, 1, TYPE_V3_1000, VOODOO_3, 0, 0);
}

static void *
v3_1000_agp_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VOODOO3_1000, 1, TYPE_V3_1000, VOODOO_3, 1, 0);
}

static void *
v3_2000_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VOODOO3_2000, 0, TYPE_V3_2000, VOODOO_3, 0, 0);
}

static void *
v3_2000_agp_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VOODOO3_2000, 0, TYPE_V3_2000, VOODOO_3, 1, 0);
}

static void *
v3_2000_agp_onboard_init(const device_t *info)
{
    return banshee_init_common(info, NULL, 1, TYPE_V3_2000, VOODOO_3, 1, 0);
}

static void *
v3_3000_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VOODOO3_3000, 0, TYPE_V3_3000, VOODOO_3, 0, 0);
}

static void *
v3_3000_agp_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VOODOO3_3000, 0, TYPE_V3_3000, VOODOO_3, 1, 0);
}

static void *
v3_3500_agp_bios_init(const device_t *info)
{
    return banshee_init_common(info, device_get_bios_file(info, device_get_config_bios("bios"), 0),
                               0, (int) device_get_bios_local(info, device_get_config_bios("bios")),
                               VOODOO_3, 1, 1);
}

static void *
velocity_100_agp_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VELOCITY_100, 1, TYPE_VELOCITY100, VOODOO_3, 1, 0);
}

static void *
velocity_200_agp_init(const device_t *info)
{
    return banshee_init_common(info, ROM_VELOCITY_200, 1, TYPE_VELOCITY200, VOODOO_3, 1, 0);
}

static int
v3_1000_available(void)
{
    return rom_present(ROM_VOODOO3_1000);
}
#define v3_1000_agp_available v3_1000_available

static int
v3_2000_available(void)
{
    return rom_present(ROM_VOODOO3_2000);
}
#define v3_2000_agp_available v3_2000_available

static int
v3_3000_available(void)
{
    return rom_present(ROM_VOODOO3_3000);
}
#define v3_3000_agp_available v3_3000_available

static int
velocity_100_available(void)
{
    return rom_present(ROM_VELOCITY_100);
}

static int
velocity_200_available(void)
{
    return rom_present(ROM_VELOCITY_200);
}

static void
banshee_close(void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;

    free(banshee->kept_lines);
    voodoo_card_close(banshee->voodoo);
    if (banshee->core)
        vgacore_close(&banshee->svga);
    svga_close(&banshee->svga);
    ddc_close(banshee->ddc);
    if (banshee->vin) {
        timer_disable(&banshee->vin_timer);
        tv_module_close(banshee->tv);
        vpx3225_close(banshee->vpx);
        vinput_src_close(banshee->vin_test);
        vinput_close(banshee->vin);
    }
    if (banshee->bt868)
        bt868_close(banshee->bt868);
    i2c_gpio_close(banshee->i2c_ddc);
    i2c_gpio_close(banshee->i2c);

    free(banshee);
}

/* Beige: PCI RST# (a warm restart): intrCtrl and the VMI port go back to
   their reset state. Without this a restart from Windows with the vertical
   sync interrupt generated kept INTA asserted into the next boot, with no
   driver to clear it: an interrupt storm at the Windows 98 logo. */
static void
banshee_reset(void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;

    banshee->intrCtrl    = 0;
    banshee->vsync_irq   = 0;
    banshee->vmi_irq     = 0;
    banshee->vidInFormat = 0;
    if (banshee->vblank_irq > 0)
        banshee->vblank_irq = 0;
    if (banshee->core) {
        /* vgaInit0 and vgaInit1 are 0 after a reset: an OS that turned the VGA's
           legacy decode off would leave the next boot without a picture. */
        banshee_ext_outl(Init_vgaInit0, 0, banshee);
        banshee_ext_outl(Init_vgaInit1, 0, banshee);
        banshee->vga_asleep = 0;
        banshee_core_window(banshee);
    }
    banshee_update_irqs(banshee);
}

static void
banshee_speed_changed(void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;

    svga_recalctimings(&banshee->svga);
}

static void
banshee_force_redraw(void *priv)
{
    banshee_t *banshee = (banshee_t *) priv;

    banshee->svga.fullchange = banshee->svga.monitor->mon_changeframecount;
    if (banshee->core)
        vgacore_invalidate(&banshee->svga);
}

// clang-format off
static const device_config_t voodoo_sgram_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 16,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "8 MB", .value =  8 },
            { .description = "16 MB", .value = 16 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "chromakey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithersub",
        .description    = "Dither subtraction",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dacfilter",
        .description    = "Screen Filter",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
#ifndef NO_CODEGEN
    {
        .name           = "recompiler",
        .description    = "Dynamic recompiler",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#endif
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t voodoo_banshee_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "voodoo_banshee_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "3Dfx Voodoo Banshee",
                .internal_name = "voodoo_banshee_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_BANSHEE | 0x100,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MIN_MEMORY | 16,
                .files         = { ROM_BANSHEE, "" }
            },
            {
                .name          = "Creative 3D Blaster Banshee",
                .internal_name = "ctl3d_banshee_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_BANSHEE,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_CREATIVE_BANSHEE, "" }
            },
            {
                .name          = "Quantum3D Raven",
                .internal_name = "q3d_raven_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_QUANTUM3D_RAVEN,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_QUANTUM3D_RAVEN, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 16,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "8 MB", .value =  8 },
            { .description = "16 MB", .value = 16 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "chromakey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithersub",
        .description    = "Dither subtraction",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dacfilter",
        .description    = "Screen Filter",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
#ifndef NO_CODEGEN
    {
        .name           = "recompiler",
        .description    = "Dynamic recompiler",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#endif
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t voodoo_banshee_agp_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "voodoo_banshee_agp",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "3Dfx Voodoo Banshee",
                .internal_name = "voodoo_banshee_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_BANSHEE | 0x100,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MIN_MEMORY | 16,
                .files         = { ROM_BANSHEE_AGP, "" }
            },
            {
                .name          = "Creative 3D Blaster Banshee",
                .internal_name = "ctl3d_banshee_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_BANSHEE,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_CREATIVE_BANSHEE_AGP, "" }
            },
            {
                .name          = "Quantum3D Raven",
                .internal_name = "q3d_raven_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_QUANTUM3D_RAVEN,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_QUANTUM3D_RAVEN, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 16,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "8 MB", .value =  8 },
            { .description = "16 MB", .value = 16 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "chromakey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithersub",
        .description    = "Dither subtraction",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dacfilter",
        .description    = "Screen Filter",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    #ifndef NO_CODEGEN
    {
        .name           = "recompiler",
        .description    = "Dynamic recompiler",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    #endif
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t voodoo_nomem_config[] = {
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "chromakey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithersub",
        .description    = "Dither subtraction",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dacfilter",
        .description    = "Screen Filter",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
#ifndef NO_CODEGEN
    {
        .name           = "recompiler",
        .description    = "Dynamic recompiler",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#endif
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t voodoo_3_3500_agp_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "voodoo3_3500_si_agp",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "3dfx Voodoo3 3500 TV (NTSC)",
                .internal_name = "voodoo3_3500_agp_ntsc",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_V3_3500,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VOODOO3_3500_AGP_NTSC, "" }
            },
            {
                .name          = "3dfx Voodoo3 3500 TV (PAL)",
                .internal_name = "voodoo3_3500_agp_pal",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_V3_3500,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VOODOO3_3500_AGP_PAL, "" }
            },
            {
                .name          = "Compaq Voodoo3 3500 TV",
                .internal_name = "compaq_voodoo3_3500_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_V3_3500_COMPAQ,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VOODOO3_3500_AGP_COMPAQ, "" }
            },
            {
                .name          = "Falcon Northwest Voodoo3 3500 SE",
                .internal_name = "voodoo3_3500_se_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_V3_3500,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VOODOO3_3500_SE_AGP, "" }
            },
            {
                .name          = "3dfx Voodoo3 3500 SI",
                .internal_name = "voodoo3_3500_si_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TYPE_V3_3500_SI,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VOODOO3_3500_SI_AGP, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "chromakey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithersub",
        .description    = "Dither subtraction",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dacfilter",
        .description    = "Screen Filter",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
#ifndef NO_CODEGEN
    {
        .name           = "recompiler",
        .description    = "Dynamic recompiler",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#endif
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    /* Beige: the 3500 TV's TV part (vid_tvmod.c) */
    {
        .name           = "tv_channels",
        .description    = "TV: channel list (M3U)",
        .type           = CONFIG_FNAME,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = "Channel lists (*.m3u *.m3u8)|*.m3u,*.m3u8",
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_plan",
        .description    = "TV: channel plan",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The board's own (NTSC cable, PAL B/G)",   .value = 0 },
            { .description = "PAL B/G (Western Europe: E2-E69, S1-S41)", .value = TV_PLAN_PAL_BG + 1 },
            { .description = "PAL I (UK, Ireland: 21-69)",              .value = TV_PLAN_PAL_I + 1 },
            { .description = "PAL D/K (Eastern Europe: R1-R12, 21-69)", .value = TV_PLAN_PAL_DK + 1 },
            { .description = "PAL D/K (China: DS-1 to DS-68)",          .value = TV_PLAN_PAL_DK_CN + 1 },
            { .description = "NTSC broadcast (2-69)",                   .value = TV_PLAN_NTSC_AIR + 1 },
            { .description = "NTSC cable (1-125)",                      .value = TV_PLAN_NTSC_CABLE + 1 },
            { .description = ""                                                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_tuner",
        .description    = "TV: tuner",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The board's own (FM1236 NTSC, FI1216 MK2 PAL)", .value = 0 },
            { .description = "Philips FM1236 (NTSC M, FM radio)",            .value = TUNER_PHILIPS_FM1236 + 1 },
            { .description = "Philips FI1236 (NTSC M)",                      .value = TUNER_PHILIPS_FI1236 + 1 },
            { .description = "Philips FI1216 MK2 (PAL B/G)",                 .value = TUNER_PHILIPS_FI1216MK2 + 1 },
            { .description = "Philips FI1216 (PAL B/G)",                     .value = TUNER_PHILIPS_FI1216 + 1 },
            { .description = "Philips FM1216 (PAL B/G, FM radio)",           .value = TUNER_PHILIPS_FM1216 + 1 },
            { .description = ""                                                                }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_audio_out",
        .description    = "TV: audio-out cable",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = TV_AOUT_LINE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "To the sound card's line input", .value = TV_AOUT_LINE },
            { .description = "To the sound card's CD input",   .value = TV_AOUT_CD   },
            { .description = "Straight to the host",           .value = TV_AOUT_HOST },
            { .description = "None",                           .value = TV_AOUT_NONE },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    VINPUT_CONFIG, /* Beige: a test picture on the composite socket */
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t voodoo_banshee_pci_device = {
    .name          = "3Dfx Voodoo Banshee PCI",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "voodoo_banshee_migrated_pci",
    .flags         = DEVICE_PCI | DEVICE_BIOS_ALIAS,
    .local         = 0,
    .init          = banshee_bios_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = NULL,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_banshee_pci_config
};

const device_t voodoo_banshee_agp_device = {
    .name          = "3dfx Voodoo Banshee",
    .internal_name = "voodoo_banshee_agp",
    .flags         = DEVICE_AGP | DEVICE_BIOS_ALIAS,
    .local         = 0,
    .init          = banshee_bios_agp_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = NULL,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_banshee_agp_config
};

const device_t voodoo_3_1000_device = {
    .name          = "3dfx Voodoo3 1000",
    .internal_name = "voodoo3_1k_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = v3_1000_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = v3_1000_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_sgram_config
};

const device_t voodoo_3_1000_agp_device = {
    .name          = "3dfx Voodoo3 1000",
    .internal_name = "voodoo3_1k_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = v3_1000_agp_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = v3_1000_agp_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_nomem_config
};

const device_t voodoo_3_2000_device = {
    .name          = "3dfx Voodoo3 2000",
    .internal_name = "voodoo3_2k_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = v3_2000_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = v3_2000_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_nomem_config
};

const device_t voodoo_3_2000_agp_device = {
    .name          = "3dfx Voodoo3 2000",
    .internal_name = "voodoo3_2k_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = v3_2000_agp_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = v3_2000_agp_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_nomem_config
};

const device_t voodoo_3_2000_agp_onboard_8m_device = {
    .name          = "3dfx Voodoo3 2000 (On-Board)",
    .internal_name = "voodoo3_2k_agp_onboard_8m",
    .flags         = DEVICE_AGP,
    .local         = 8,
    .init          = v3_2000_agp_onboard_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = NULL,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_sgram_config
};

const device_t voodoo_3_3000_device = {
    .name          = "3dfx Voodoo3 3000",
    .internal_name = "voodoo3_3k_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = v3_3000_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = v3_3000_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_nomem_config
};

const device_t voodoo_3_3000_agp_device = {
    .name          = "3dfx Voodoo3 3000",
    .internal_name = "voodoo3_3k_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = v3_3000_agp_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = v3_3000_agp_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_nomem_config
};

const device_t voodoo_3_3500_agp_device = {
    .name          = "3dfx Voodoo3 3500 AGP",
    .internal_name = "voodoo3_3500_agp",
    .flags         = DEVICE_AGP | DEVICE_BIOS_ALIAS,
    .local         = 0,
    .init          = v3_3500_agp_bios_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = NULL,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_3_3500_agp_config
};

const device_t velocity_100_agp_device = {
    .name          = "3dfx Velocity 100",
    .internal_name = "velocity100_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = velocity_100_agp_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = velocity_100_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_nomem_config
};

const device_t velocity_200_agp_device = {
    .name          = "3dfx Velocity 200",
    .internal_name = "velocity200_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = velocity_200_agp_init,
    .close         = banshee_close,
    .reset         = banshee_reset,
    .available     = velocity_200_available,
    .speed_changed = banshee_speed_changed,
    .force_redraw  = banshee_force_redraw,
    .config        = voodoo_nomem_config
};
