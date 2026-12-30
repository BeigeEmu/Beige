/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Emulation of select Cirrus Logic cards (CL-GD 5428,
 *          CL-GD 5429, CL-GD 5430, CL-GD 5434 and CL-GD 5436 are supported).
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          tonioni,
 *          TheCollector1995,
 *          BlueRain, <bluerain.debug@gmail.com>
 *
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2020      tonioni.
 *          Copyright 2016-2020 TheCollector1995.
 *          Copyright 2026 BlueRain.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/mca.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_xga.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_pc98_wab.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>
#include <beige/vid_vpx3225.h>
#include <beige/vid_tv.h>
#include <beige/plat_fallthrough.h>
#include <beige/plat_unused.h>
#include <beige/bswap.h>
#include "vid_cl54xx_pc98.h"
#include <beige/snd_pc98_wsn.h>

#define BIOS_GD5401_PATH                "roms/video/cirruslogic/avga1.rom"
#define BIOS_GD5401_ONBOARD_PATH        "roms/machines/drsm35286/qpaw01-6658237d5e3c2611427518.bin"
#define BIOS_GD5402_PATH                "roms/video/cirruslogic/avga2.rom"
#define BIOS_GD5402_ONBOARD_PATH        "roms/machines/cmdsl386sx25/c000.rom"
#define BIOS_GD5420_PATH                "roms/video/cirruslogic/5420.vbi"
#define BIOS_GD5422_PATH                "roms/video/cirruslogic/cl5422.bin"
#define BIOS_GD5422_BOCA_ISA_PATH_1     "roms/video/cirruslogic/boca_gd5428_1.30b_1.bin"
#define BIOS_GD5422_BOCA_ISA_PATH_2     "roms/video/cirruslogic/boca_gd5428_1.30b_2.bin"
#define BIOS_GD5426_DIAMOND_A1_ISA_PATH "roms/video/cirruslogic/diamond5426.vbi"
#define BIOS_GD5426_MCA_PATH            "roms/video/cirruslogic/Reply.BIN"
#define BIOS_GD5428_DIAMOND_B1_VLB_PATH "roms/video/cirruslogic/Diamond SpeedStar PRO VLB v3.04.bin"
#define BIOS_GD5428_ISA_PATH            "roms/video/cirruslogic/5428.bin"
#define BIOS_GD5428_MCA_JP_PATH         "roms/video/cirruslogic/84G7129.BIN"
#define BIOS_GD5428_MCA_US_PATH         "roms/video/cirruslogic/06H6915.BIN"
#define BIOS_GD5428_ONBOARD_ACER_PATH   "roms/machines/acera1g/4alo001.bin"
#define BIOS_GD5428_PATH                "roms/video/cirruslogic/vlbusjapan.BIN"
#define BIOS_GD5429_PATH                "roms/video/cirruslogic/5429.vbi"
#define BIOS_GD5430_DIAMOND_A8_VLB_PATH "roms/video/cirruslogic/diamondvlbus.bin"
#define BIOS_GD5430_ORCHID_VLB_PATH     "roms/video/cirruslogic/orchidvlbus.bin"
#define BIOS_GD5434_ORCHID_VLB_PATH     "roms/video/cirruslogic/CL5434_Kelvin.BIN"
#define BIOS_GD5430_PATH                "roms/video/cirruslogic/pci.bin"
#define BIOS_GD5434_DIAMOND_A3_ISA_PATH "roms/video/cirruslogic/Diamond Multimedia SpeedStar 64 v2.02 EPROM Backup from ST M27C256B-12F1.BIN"
#define BIOS_GD5434_PATH                "roms/video/cirruslogic/gd5434.BIN"
#define BIOS_GD5436_PATH                "roms/video/cirruslogic/5436.vbi"
#define BIOS_GD5440_PATH                "roms/video/cirruslogic/BIOS.BIN"
#define BIOS_GD5446_PATH                "roms/video/cirruslogic/5446bv.vbi"
#define BIOS_GD5446_STB_PATH            "roms/video/cirruslogic/stb nitro64v.BIN"
#define BIOS_GD5480_PATH                "roms/video/cirruslogic/clgd5480.rom"

#define CIRRUS_ID_CLGD5401              0x88
#define CIRRUS_ID_CLGD5402              0x89
#define CIRRUS_ID_CLGD5420              0x8a
#define CIRRUS_ID_CLGD5422              0x8c
#define CIRRUS_ID_CLGD5424              0x94
#define CIRRUS_ID_CLGD5426              0x90
#define CIRRUS_ID_CLGD5428              0x98
#define CIRRUS_ID_CLGD5429              0x9c
#define CIRRUS_ID_CLGD5430              0xa0
#define CIRRUS_ID_CLGD5432              0xa2
#define CIRRUS_ID_CLGD5434_4            0xa4
#define CIRRUS_ID_CLGD5434              0xa8
#define CIRRUS_ID_CLGD5436              0xac
#define CIRRUS_ID_CLGD5440              0xa0 /* Yes, the 5440 has the same ID as the 5430. */
#define CIRRUS_ID_CLGD5446              0xb8
#define CIRRUS_ID_CLGD5480              0xbc

#define CIRRUS_ID_USE_CONFIG_BIOS       0xff
/* Device-local flag: GD54xx built into a PC-98 motherboard (BX4-style). */
#define CIRRUS_PC98_BUILTIN             0x2000
/* Board ID returned by built-in PC-98 GD5430s (FAAh/FABh register 0). The
   BX4 ITF writes this value there; NP2kai reports it for the PC-9821Xe10
   family's built-in GD5430. */
#define CIRRUS_PC98_ID_BUILTIN          0x5b
#define CIRRUS_PC98_ID_96               0x60
/* Device-local fields of the third-party C-bus boards: the maker in bits
   17-16, the MELCO WSN in bit 18 and the board's VRAM in MB in bits 22-20. */
#define CIRRUS_PC98_MELCO               0x10000
#define CIRRUS_PC98_IODATA              0x20000
#define CIRRUS_PC98_WSN                 0x40000
#define CIRRUS_PC98_VRAM(mb)            ((mb) << 20)
#define CIRRUS_PC98_VENDOR(local)       (((local) >> 16) & 3)
#define CIRRUS_PC98_VRAM_MB(local)      (((local) >> 20) & 7)

enum {
    PC98_CL_NEC = 0, /* PC-9801-96 and the built-in GD54xx: FA2h/FAAh */
    PC98_CL_MELCO,   /* WAB-S, WSN-A2F/A4F */
    PC98_CL_IODATA   /* GA-98NB series */
};

/* sequencer 0x07 */
#define CIRRUS_SR7_BPP_VGA           0x00
#define CIRRUS_SR7_BPP_SVGA          0x01
#define CIRRUS_SR7_BPP_MASK          0x0e
#define CIRRUS_SR7_BPP_8             0x00
#define CIRRUS_SR7_BPP_16_DOUBLEVCLK 0x02
#define CIRRUS_SR7_BPP_24            0x04
#define CIRRUS_SR7_BPP_16            0x06
#define CIRRUS_SR7_BPP_32            0x08
#define CIRRUS_SR7_ISAADDR_MASK      0xe0

/* sequencer 0x12 */
#define CIRRUS_CURSOR_SHOW      0x01
#define CIRRUS_CURSOR_HIDDENPEL 0x02
#define CIRRUS_CURSOR_LARGE     0x04 /* 64x64 if set, 32x32 if clear */

/* sequencer 0x17 */
#define CIRRUS_BUSTYPE_VLBFAST   0x10
#define CIRRUS_BUSTYPE_PCI       0x20
#define CIRRUS_BUSTYPE_VLBSLOW   0x30
#define CIRRUS_BUSTYPE_ISA       0x38
#define CIRRUS_MMIO_ENABLE       0x04
#define CIRRUS_MMIO_USE_PCIADDR  0x40 /* 0xb8000 if cleared. */
#define CIRRUS_MEMSIZEEXT_DOUBLE 0x80

/* control 0x0b */
#define CIRRUS_BANKING_DUAL            0x01
#define CIRRUS_BANKING_GRANULARITY_16K 0x20 /* set:16k, clear:4k */

/* control 0x30 */
#define CIRRUS_BLTMODE_BACKWARDS       0x01
#define CIRRUS_BLTMODE_MEMSYSDEST      0x02
#define CIRRUS_BLTMODE_MEMSYSSRC       0x04
#define CIRRUS_BLTMODE_TRANSPARENTCOMP 0x08
#define CIRRUS_BLTMODE_PATTERNCOPY     0x40
#define CIRRUS_BLTMODE_COLOREXPAND     0x80
#define CIRRUS_BLTMODE_PIXELWIDTHMASK  0x30
#define CIRRUS_BLTMODE_PIXELWIDTH8     0x00
#define CIRRUS_BLTMODE_PIXELWIDTH16    0x10
#define CIRRUS_BLTMODE_PIXELWIDTH24    0x20
#define CIRRUS_BLTMODE_PIXELWIDTH32    0x30

/* control 0x31 */
#define CIRRUS_BLT_BUSY      0x01
#define CIRRUS_BLT_START     0x02
#define CIRRUS_BLT_RESET     0x04
#define CIRRUS_BLT_PROGRESS  0x08
#define CIRRUS_BLT_FIFOUSED  0x10
#define CIRRUS_BLT_PAUSED    0x20
#define CIRRUS_BLT_APERTURE2 0x40
#define CIRRUS_BLT_AUTOSTART 0x80

/* control 0x33 */
#define CIRRUS_BLTMODEEXT_COMMAND_LIST     0x80
#define CIRRUS_BLTMODEEXT_XY_POSITION_SPEC 0x40
#define CIRRUS_BLTMODEEXT_CLIP_RECTANGLE   0x20
#define CIRRUS_BLTMODEEXT_BACKGROUNDONLY   0x08
#define CIRRUS_BLTMODEEXT_SOLIDFILL        0x04
#define CIRRUS_BLTMODEEXT_COLOREXPINV      0x02
#define CIRRUS_BLTMODEEXT_DWORDGRANULARITY 0x01

#define CL_GD5428_SYSTEM_BUS_MCA           5
#define CL_GD5428_SYSTEM_BUS_VESA          6
#define CL_GD5428_SYSTEM_BUS_ISA           7

#define CL_GD5429_SYSTEM_BUS_VESA          5
#define CL_GD5429_SYSTEM_BUS_ISA           7

#define CL_GD543X_SYSTEM_BUS_PCI           4
#define CL_GD543X_SYSTEM_BUS_VESA          6
#define CL_GD543X_SYSTEM_BUS_ISA           7

typedef struct gd54xx_t {
    mem_mapping_t mmio_mapping;
    mem_mapping_t linear_mapping;
    mem_mapping_t aperture2_mapping;
    mem_mapping_t vgablt_mapping;

    svga_t svga;

    struct {
        int     present;
        int     builtin;
        uint8_t id;
        uint8_t index;
        uint8_t window;
        uint8_t dip_switches;
        uint8_t linear;
        uint8_t relay;
        uint8_t video_enable;

        /* MELCO and I-O DATA boards (vendor != PC98_CL_NEC). */
        uint8_t       vendor;
        uint8_t       wsn;
        uint8_t       maps_added;
        uint16_t      io_ofs;
        uint8_t       ctrl;    /* 40E1h */
        uint8_t       wnd;     /* 42E1h */
        uint8_t       setup;   /* 46E8h */
        uint8_t       check;   /* 51E3h */
        uint8_t       vram_id; /* 5BE1h */
        uint8_t       fm_ctrl;  /* 51E0h, WSN sound */
        uint8_t       mode;     /* 56E1h, WSN */
        uint8_t       snd_id;   /* 57E1h, WSN sound */
        uint8_t       pcm_ctrl; /* 5BE1h bits other than 3, WSN sound */
        void         *snd;      /* WSN sound part */
        mem_mapping_t ext_window;
        mem_mapping_t ext_window_mirror;
        mem_mapping_t ext_window3;
        mem_mapping_t ext_mmio;
    } pc98;

    int   onboard_disabled;
    int   has_bios;
    int   rev;
    int   bit32;
    rom_t bios_rom;

    uint32_t vram_size;
    uint32_t vram_mask;

    uint8_t vclk_n[4];
    uint8_t vclk_d[4];

    struct {
        uint8_t state;
        int     ctrl;
    } ramdac;

    struct {
        uint16_t width;
        uint16_t width_backup;
        uint16_t x_max_xy;
        uint16_t height;
        uint16_t height_backup;
        uint16_t dst_pitch;
        uint16_t dst_pitch_backup;
        uint16_t dst_start_x;
        uint16_t dst_start_y;
        uint16_t src_start_x;
        uint16_t src_start_y;
        uint16_t src_pitch;
        uint16_t src_pitch_backup;
        uint16_t trans_col;
        uint16_t trans_mask;
        uint16_t height_internal;
        uint16_t msd_buf_pos;
        uint16_t msd_buf_cnt;
        uint16_t clip_start_x;
        uint16_t clip_start_y;
        uint16_t clip_end_x;
        uint16_t clip_end_y;

        uint8_t status;
        uint8_t mask;
        uint8_t mode;
        uint8_t mode_backup;
        uint8_t rop;
        uint8_t rop_backup;
        uint8_t modeext;
        uint8_t modeext_backup;
        uint8_t ms_is_dest;
        uint8_t msd_buf[32];

        uint32_t fg_col;
        uint32_t bg_col;
        uint32_t dst_xy;
        uint32_t src_xy;
        uint32_t dst_addr_backup;
        uint32_t src_addr_backup;
        uint32_t dst_addr_xy;
        uint32_t src_addr_xy;
        uint32_t dst_addr;
        uint32_t src_addr;
        uint32_t src_addr_last;
        uint32_t sys_src32;
        uint32_t sys_cnt;
        uint32_t cmd_list;
        uint32_t cmd_list_dword[4];
        uint32_t cmd_list_backup;
        uint32_t width_xy;

        /* Internal state */
        int pixel_width;
        int pattern_x;
        int src_x_pos;
        int dst_x_pos;
        int src_y_pos;
        int dst_y_pos;
        int x_count;
        int y_count;
        int xx_count;
        int dir;
        int unlock_special;
        int blit_list_continue;
    } blt;

    struct gd54xx_overlay_t {
        int      mode;
        uint16_t stride;
        uint16_t r1sz;
        uint16_t r1adjust;
        uint16_t r2sz;
        uint16_t r2adjust;
        uint16_t r2sdz;
        uint16_t wvs;
        uint16_t wve;
        uint16_t hzoom;
        uint16_t vzoom;
        uint8_t  occlusion;
        uint8_t  colorkeycomparemask;
        uint8_t  colorkeycompare;
        int      region1size;
        int      region2size;
        int      start;  /* CR5D bits 3-2: the window's first byte */
        int      yyvu;   /* 5446, CR3F bit 4: the planar assist's byte order */
        int      colorkeymode;
        uint32_t ck;
    } overlay;

    int pci;
    int vlb;
    int mca;
    int countminusone;
    int vblank_irq;
    int vportsync;

    /* Beige: the CL-GD5446 V-Port and its video input source */
    vinput_t  *vin;
    pc_timer_t vin_timer;
    uint64_t   vref_end;  /* VREF reads high until this TSC */
    int        vport_irq; /* GR17[4] */
    int        vport_odd; /* the current field is odd (after CR58[6]) */
    int        vport_cap1; /* CR3F[2]: the capture buffer is video buffer 1 */
    int        vport_disp2; /* auto-switch: video buffer 2 is displayed */
    int        vport_alt;  /* alternate-field capture: skip the next one */
    void      *decoder;    /* an SAA711x on the DDC/I2C bus (option vin_decoder), NULL for none */
    void      *tvboard;    /* a TVTap board's CL-PX0002 controller, with a VPX decoder */
    void      *tvport;     /* its PCF8574 at 4Eh */
    tvtuner_t *tuner;      /* its tuner at C2h */

    uint8_t pci_regs[256];
    uint8_t int_line;
    uint8_t unlocked;
    uint8_t status;
    uint8_t extensions;
    uint8_t crtcreg_mask;
    uint8_t aperture_mask;

    uint8_t fc; /* Feature Connector */

    int companion; /* Beige: the VGA half of another card (gd5424_companion_add()) */

    int id;
    int rev_b; /* Beige: a GD5446 of revision B, the PC 97 one (cl_pci_read()) */

    uint8_t pci_slot;
    uint8_t irq_state;

    uint8_t pos_regs[8];

    uint32_t vlb_lfb_base;
    uint32_t linear_mask; /* an ISA-style aperture is 1 or 2 MB wide and need not sit on a 4 MB boundary */

    uint32_t lfb_base;
    uint32_t vgablt_base;

    int mmio_vram_overlap;

    uint32_t extpallook[256];
    PALETTE  extpal;

    void *i2c;
    void *ddc;

    /* The new VGA core (vid_vga_core.c) */
    int      core;       /* the card runs on it */
    uint32_t start_held; /* the start address the display has (CR1A bit 1) */
    struct {
        int      frame;  /* the one the rest is for */
        int      x;      /* the cursor; size 0: off */
        int      y;
        int      size;
        uint32_t addr;
        int      ov_ena; /* the video window */
        uint32_t ov_addr;
        uint32_t ov_uvaddr;
        uint32_t ov_pitch;
        int      ov_new; /* CR37 was written: CR31 to CR39 change over */
    } shown;
    struct gd54xx_overlay_t ov_shown;

    /* Beige: the 5480's YUV 4:2:0 window: CR3A-CR3C and CR60, CR61, CR63 of the chrominance
       matrix (reached while CR4C bit 4 is set) and the address they give, in dwords. */
    uint8_t  uv_regs[6];
    uint32_t ov_uvaddr;
} gd54xx_t;

static video_timings_t timing_gd54xx_isa = { .type = VIDEO_ISA,
                                             .write_b = 3, .write_w = 3, .write_l = 6,
                                             .read_b = 8, .read_w = 8, .read_l = 12 };
static video_timings_t timing_gd54xx_vlb = { .type = VIDEO_BUS,
                                             .write_b = 4, .write_w = 4, .write_l = 8,
                                             .read_b = 10, .read_w = 10, .read_l = 20 };
static video_timings_t timing_gd54xx_pci = { .type = VIDEO_PCI, .write_b = 4,
                                             .write_w = 4, .write_l = 8, .read_b = 10,
                                             .read_w = 10, .read_l = 20 };

static void
gd543x_mmio_write(uint32_t addr, uint8_t val, void *priv);
static void
gd543x_mmio_writeb(uint32_t addr, uint8_t val, void *priv);
static void
gd543x_mmio_writew(uint32_t addr, uint16_t val, void *priv);
static void
gd543x_mmio_writel(uint32_t addr, uint32_t val, void *priv);
static uint8_t
gd543x_mmio_read(uint32_t addr, void *priv);
static uint16_t
gd543x_mmio_readw(uint32_t addr, void *priv);
static uint32_t
gd543x_mmio_readl(uint32_t addr, void *priv);

static void
gd54xx_recalc_banking(gd54xx_t *gd54xx);

static void
gd543x_recalc_mapping(gd54xx_t *gd54xx);
static int
gd54xx_aperture2_enabled(gd54xx_t *gd54xx);

static void
gd54xx_reset_blit(gd54xx_t *gd54xx);
static void
pc98_wab_reset(gd54xx_t *gd54xx);
static void
pc98_cbus_reset(gd54xx_t *gd54xx);
static void
pc98_cbus_recalc_mapping(gd54xx_t *gd54xx);
static void
gd54xx_close(void *priv);
static void
gd54xx_command_list_blit(gd54xx_t *gd54xx, svga_t *svga);
static void
gd54xx_start_blit(uint32_t cpu_dat, uint32_t count, gd54xx_t *gd54xx, svga_t *svga);
static int gd54xx_blt_logging(void);

/* The new VGA core. */
static void gd54xx_core_start(gd54xx_t *gd54xx, int last);
static void gd54xx_core_catch_up(gd54xx_t *gd54xx);
static int  gd54xx_core_own_border(const svga_t *svga);

static void
gd54xx_normal_blit(uint32_t count, gd54xx_t *gd54xx, svga_t *svga);

#define CLAMP(x)                      \
    do {                              \
        if ((x) & ~0xff)              \
            x = ((x) < 0) ? 0 : 0xff; \
    } while (0)

/* Beige: the components the chroma key compares (CL-GD5446 TRM 9.5.8.2): Y, U, V for YUV video,
   red, green, blue (after the palette for 8-bit LUT) for RGB video. */
#define CK_SET(i, k0, k1, k2)  \
    do {                        \
        c0[i] = (k0) & 0xff;    \
        c1[i] = (k1) & 0xff;    \
        c2[i] = (k2) & 0xff;    \
    } while (0)

/*Both YUV formats are untested*/
/* Beige: r[] is the pixel's low byte, so blue, and b[] red, as the RGB formats below have them: YUV
   video had them the other way round (blue skin), and 309 for BT.601's 1.596 x 256 = 409. */
#define DECODE_YUV211()                  \
    do {                                 \
        int     y1, y2, y3, y4;          \
        int8_t  U, V;                    \
        int     dR, dG, dB;              \
                                         \
        U  = src[0] - 0x80;              \
        y1 = (298 * (src[1] - 16)) >> 8; \
        y2 = (298 * (src[2] - 16)) >> 8; \
        V  = src[3] - 0x80;              \
        y3 = (298 * (src[4] - 16)) >> 8; \
        y4 = (298 * (src[5] - 16)) >> 8; \
        CK_SET(x_write, src[1], src[0], src[3]);     \
        CK_SET(x_write + 1, src[2], src[0], src[3]); \
        CK_SET(x_write + 2, src[4], src[0], src[3]); \
        CK_SET(x_write + 3, src[5], src[0], src[3]); \
        src += 6;                        \
                                         \
        dR = (409 * V) >> 8;             \
        dG = (100 * U + 208 * V) >> 8;   \
        dB = (516 * U) >> 8;             \
                                         \
        r[x_write] = y1 + dB;            \
        CLAMP(r[x_write]);               \
        g[x_write] = y1 - dG;            \
        CLAMP(g[x_write]);               \
        b[x_write] = y1 + dR;            \
        CLAMP(b[x_write]);               \
                                         \
        r[x_write + 1] = y2 + dB;        \
        CLAMP(r[x_write + 1]);           \
        g[x_write + 1] = y2 - dG;        \
        CLAMP(g[x_write + 1]);           \
        b[x_write + 1] = y2 + dR;        \
        CLAMP(b[x_write + 1]);           \
                                         \
        r[x_write + 2] = y3 + dB;        \
        CLAMP(r[x_write + 2]);           \
        g[x_write + 2] = y3 - dG;        \
        CLAMP(g[x_write + 2]);           \
        b[x_write + 2] = y3 + dR;        \
        CLAMP(b[x_write + 2]);           \
                                         \
        r[x_write + 3] = y4 + dB;        \
        CLAMP(r[x_write + 3]);           \
        g[x_write + 3] = y4 - dG;        \
        CLAMP(g[x_write + 3]);           \
        b[x_write + 3] = y4 + dR;        \
        CLAMP(b[x_write + 3]);           \
                                         \
        x_write = (x_write + 4) & 7;     \
    } while (0)

#define DECODE_YUV422(ou, oy1, ov_, oy2, flip)                \
    do {                                                      \
        int c;                                                \
                                                              \
        for (c = 0; c < 2; c++) {                             \
            int     y1, y2;                                   \
            int8_t  U, V;                                     \
            int     dR, dG, dB;                               \
                                                              \
            U  = (src[ou] ^ (flip)) - 0x80;                   \
            y1 = (298 * (src[oy1] - 16)) >> 8;                \
            V  = (src[ov_] ^ (flip)) - 0x80;                  \
            y2 = (298 * (src[oy2] - 16)) >> 8;                \
            CK_SET(x_write, src[oy1], src[ou], src[ov_]);     \
            CK_SET(x_write + 1, src[oy2], src[ou], src[ov_]); \
            src += 4;                                         \
                                                              \
            dR = (409 * V) >> 8;                              \
            dG = (100 * U + 208 * V) >> 8;                    \
            dB = (516 * U) >> 8;                              \
                                                              \
            r[x_write] = y1 + dB;                             \
            CLAMP(r[x_write]);                                \
            g[x_write] = y1 - dG;                             \
            CLAMP(g[x_write]);                                \
            b[x_write] = y1 + dR;                             \
            CLAMP(b[x_write]);                                \
                                                              \
            r[x_write + 1] = y2 + dB;                         \
            CLAMP(r[x_write + 1]);                            \
            g[x_write + 1] = y2 - dG;                         \
            CLAMP(g[x_write + 1]);                            \
            b[x_write + 1] = y2 + dR;                         \
            CLAMP(b[x_write + 1]);                            \
                                                              \
            x_write = (x_write + 2) & 7;                      \
        }                                                     \
    } while (0)

/* Beige: the CL-GD5480's YUV 4:2:0 (TRM 9.4.1.8): a byte of Y a pixel from the luminance matrix,
   a U and V pair for two pixels (and two lines) from the chrominance matrix at uv. */
#define DECODE_YUV420()                                      \
    do {                                                     \
        for (int c = 0; c < 4; c++) {                        \
            const uint8_t *cc = &uv[c & 2];                  \
            const int8_t   U  = cc[0] - 0x80;                \
            const int8_t   V  = cc[1] - 0x80;                \
            const int      y  = (298 * (src[c] - 16)) >> 8;  \
            CK_SET(x_write + c, src[c], cc[0], cc[1]);       \
            r[x_write + c] = y + ((516 * U) >> 8);           \
            CLAMP(r[x_write + c]);                           \
            g[x_write + c] = y - ((100 * U + 208 * V) >> 8); \
            CLAMP(g[x_write + c]);                           \
            b[x_write + c] = y + ((409 * V) >> 8);           \
            CLAMP(b[x_write + c]);                           \
        }                                                    \
        src += 4;                                            \
        uv += 4;                                             \
        x_write = (x_write + 4) & 7;                         \
    } while (0)

#define DECODE_RGB555()                                                      \
    do {                                                                     \
        int c;                                                               \
                                                                             \
        for (c = 0; c < 4; c++) {                                            \
            uint16_t dat;                                                    \
                                                                             \
            dat = *(uint16_t *) src;                                         \
            src += 2;                                                        \
                                                                             \
            r[x_write + c] = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
            g[x_write + c] = ((dat & 0x03e0) >> 2) | ((dat & 0x03e0) >> 7);  \
            b[x_write + c] = ((dat & 0x7c00) >> 7) | ((dat & 0x7c00) >> 12); \
            CK_SET(x_write + c, b[x_write + c], g[x_write + c], r[x_write + c]); \
        }                                                                    \
        x_write = (x_write + 4) & 7;                                         \
    } while (0)

#define DECODE_RGB565()                                                      \
    do {                                                                     \
        int c;                                                               \
                                                                             \
        for (c = 0; c < 4; c++) {                                            \
            uint16_t dat;                                                    \
                                                                             \
            dat = *(uint16_t *) src;                                         \
            src += 2;                                                        \
                                                                             \
            r[x_write + c] = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
            g[x_write + c] = ((dat & 0x07e0) >> 3) | ((dat & 0x07e0) >> 9);  \
            b[x_write + c] = ((dat & 0xf800) >> 8) | ((dat & 0xf800) >> 13); \
            CK_SET(x_write + c, b[x_write + c], g[x_write + c], r[x_write + c]); \
        }                                                                    \
        x_write = (x_write + 4) & 7;                                         \
    } while (0)

#define DECODE_CLUT()                                  \
    do {                                               \
        int c;                                         \
                                                       \
        for (c = 0; c < 4; c++) {                      \
            uint8_t dat;                               \
                                                       \
            dat = *(uint8_t *) src;                    \
            src++;                                     \
                                                       \
            r[x_write + c] = svga->pallook[dat] >> 0;  \
            g[x_write + c] = svga->pallook[dat] >> 8;  \
            b[x_write + c] = svga->pallook[dat] >> 16; \
            CK_SET(x_write + c, b[x_write + c], g[x_write + c], r[x_write + c]); \
        }                                              \
        x_write = (x_write + 4) & 7;                   \
    } while (0)

/* Beige: 8-bpp AccuPak (CL-GD5446 TRM 9.3.2.4): four pixels in a dword, Y0-Y3
   5 bits each in 16:12, 21:17, 26:22, 31:27, a shared U in 11:6 and V in 5:0
   (excess 128), expanded to YUV 4:2:2 before the colour space conversion. */
#define DECODE_ACCUPAK(flip)                                                                     \
    do {                                                                                         \
        const uint32_t pk = src[0] | (src[1] << 8) | (src[2] << 16) | ((uint32_t) src[3] << 24); \
        const int8_t   U  = (int8_t) ((((pk >> 4) & 0xfc) ^ (flip)) - 0x80);                     \
        const int8_t   V  = (int8_t) ((((pk << 2) & 0xfc) ^ (flip)) - 0x80);                     \
        const int      dR = (409 * V) >> 8;                                                      \
        const int      dG = (100 * U + 208 * V) >> 8;                                            \
        const int      dB = (516 * U) >> 8;                                                      \
                                                                                                 \
        src += 4;                                                                                \
        for (int c = 0; c < 4; c++) {                                                            \
            const uint8_t yy = ((pk >> (12 + 5 * c)) & 0x1f) << 3;                               \
            const int     y  = (298 * (yy - 16)) >> 8;                                           \
                                                                                                 \
            CK_SET(x_write + c, yy, U + 0x80, V + 0x80);                                         \
            r[x_write + c] = y + dB;                                                             \
            CLAMP(r[x_write + c]);                                                               \
            g[x_write + c] = y - dG;                                                             \
            CLAMP(g[x_write + c]);                                                               \
            b[x_write + c] = y + dR;                                                             \
            CLAMP(b[x_write + c]);                                                               \
        }                                                                                        \
        x_write = (x_write + 4) & 7;                                                             \
    } while (0)

#define OVERLAY_SAMPLE()                                                   \
    do {                                                                   \
        switch (ov->mode) {                                                \
            case 0:                                                        \
                if (ov->yyvu)                                              \
                    DECODE_YUV422(3, 0, 2, 1, 0);                          \
                else                                                       \
                    DECODE_YUV422(0, 1, 2, 3, 0);                          \
                break;                                                     \
            case 1:                                                        \
                DECODE_ACCUPAK(0);                                         \
                break;                                                     \
            case 2:                                                        \
                DECODE_CLUT();                                             \
                break;                                                     \
            case 3:                                                        \
                if (uv != NULL)                                            \
                    DECODE_YUV420();                                       \
                else                                                       \
                    DECODE_YUV211();                                       \
                break;                                                     \
            case 4:                                                        \
                DECODE_RGB555();                                           \
                break;                                                     \
            case 5:                                                        \
                DECODE_RGB565();                                           \
                break;                                                     \
            case 6: /* the 5440's two's complement Cr and Cb (TRM 9.65) */ \
                DECODE_YUV422(0, 1, 2, 3, 0x80);                           \
                break;                                                     \
            case 7:                                                        \
                DECODE_ACCUPAK(0x80);                                      \
                break;                                                     \
        }                                                                  \
    } while (0)

static int
gd54xx_interrupt_enabled(gd54xx_t *gd54xx)
{
    return !gd54xx->pci || (gd54xx->svga.gdcreg[0x17] & 0x04);
}

static int
gd54xx_vga_vsync_enabled(gd54xx_t *gd54xx)
{
    if (!(gd54xx->svga.crtc[0x11] & 0x20) && (gd54xx->svga.crtc[0x11] & 0x10) &&
        gd54xx_interrupt_enabled(gd54xx))
        return 1;
    return 0;
}

static void
gd54xx_update_irqs(gd54xx_t *gd54xx)
{
    if (!gd54xx->pci)
        return;

    /* Beige: the 5480 also raises INTA# from CR62 (TRM 9.16.2, Table 9-58):
       its V-Port VREF status (bit 0), with GR17[2] the enable */
    if (gd54xx->vin && (gd54xx->svga.crtc[0x27] == CIRRUS_ID_CLGD5480) && (gd54xx->svga.gdcreg[0x17] & 0x04) &&
        (gd54xx->svga.crtc[0x62] & 0x01)) {
        pci_set_irq(gd54xx->pci_slot, PCI_INTA, &gd54xx->irq_state);
        return;
    }
    /* Beige: CR3F[5] makes the V-Port's VREF the interrupt request (TRM 9.13.2) */
    if (gd54xx->vin && (gd54xx->svga.crtc[0x3f] & 0x20)) {
        if (gd54xx->vport_irq && (gd54xx->svga.crtc[0x3f] & 0x02) && gd54xx_interrupt_enabled(gd54xx))
            pci_set_irq(gd54xx->pci_slot, PCI_INTA, &gd54xx->irq_state);
        else
            pci_clear_irq(gd54xx->pci_slot, PCI_INTA, &gd54xx->irq_state);
    } else if ((gd54xx->vblank_irq > 0) && gd54xx_vga_vsync_enabled(gd54xx))
        pci_set_irq(gd54xx->pci_slot, PCI_INTA, &gd54xx->irq_state);
    else
        pci_clear_irq(gd54xx->pci_slot, PCI_INTA, &gd54xx->irq_state);
}

static void
gd54xx_vblank_start(svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;

    /* Interlaced: at the end of the odd field alone (the old core counts whole frames). */
    if (gd54xx->core && ((vgacore_t *) svga->vgacore)->ext.ilace && !((vgacore_t *) svga->vgacore)->field)
        return;
    if (gd54xx->vblank_irq >= 0) {
        gd54xx->vblank_irq = 1;
        gd54xx_update_irqs(gd54xx);
    }
}

/* Returns 1 if the card is a 5422+ */
static int
gd54xx_is_5422(svga_t *svga)
{
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5422)
        return 1;
    else
        return 0;
}

/* ---- The new VGA core ----------------------------------------------------------- */

/* The VGA's own ports. A monochrome CRTC address was moved to the colour one (and back) for
   the switches on it: the core decodes the one the guest used. */
static inline uint16_t
gd54xx_core_port(const gd54xx_t *gd54xx, uint16_t addr)
{
    if ((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && !(gd54xx->svga.miscout & 1))
        addr ^= 0x60;
    return addr;
}

static void
gd54xx_vga_out(gd54xx_t *gd54xx, uint16_t addr, uint8_t val)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx->core) {
        vgacore_out(gd54xx_core_port(gd54xx, addr), val, svga);
        if ((addr == 0x3c5) && (svga->seqaddr == 3) && ((vgacore_t *) svga->vgacore)->ext.font_sel)
            svga_recalctimings(svga); /* the 132-column modes' character map */
    } else
        svga_out(addr, val, svga);
}

static uint8_t
gd54xx_vga_in(gd54xx_t *gd54xx, uint16_t addr)
{
    svga_t *svga = &gd54xx->svga;

    if (!gd54xx->core)
        return svga_in(addr, svga);
    if ((addr == 0x3cf) && (svga->gdcaddr > 8))
        return svga->gdcreg[svga->gdcaddr & 0x3f];
    addr = gd54xx_core_port(gd54xx, addr);
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5402) && ((addr == 0x3ba) || (addr == 0x3da))) {
        /* The AVGA2, interlaced: bit 6 is set in the even field. */
        const vgacore_t *c = (vgacore_t *) svga->vgacore;

        return vgacore_in(addr, svga) | ((c->ext.ilace && !c->field) ? 0x40 : 0x00);
    }
    return vgacore_in(addr, svga);
}

/* The display may show the byte of memory at addr: it, and the pixel that begins there. */
static void
gd54xx_mark(gd54xx_t *gd54xx, uint32_t addr)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx->core) {
        vgacore_mark(svga, addr);
        if (addr & 3)
            vgacore_mark(svga, (addr + 3) & gd54xx->vram_mask);
    } else
        svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
}

/* A line of the video window: p the line's first pixel, src2 the graphics under it, uvaddr the
   line of the chrominance matrix (5480, YUV 4:2:0), in dwords. */
static void
gd54xx_overlay_line(const gd54xx_t *gd54xx, const struct gd54xx_overlay_t *ov, uint32_t *p, const uint8_t *src2, int width,
                    uint32_t uvaddr)
{
    const svga_t   *svga   = &gd54xx->svga;
    int             shift  = (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446) ? 2 : 0;
    int             h_acc  = svga->overlay_latch.h_acc;
    /* Beige: with the 5480's DAC clock doubled (GR18 bit 5) the window has a pixel per VCLK, two on
       the screen. Not in the TRM; its Windows driver halves the zoom code then, and allows no
       stretch below two. */
    const int       hzoom  = ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && (svga->gdcreg[0x18] & 0x20)) ?
                             (ov->hzoom >> 1) : ov->hzoom;
    int             r[8];
    int             g[8];
    int             b[8];
    uint8_t         c0[8];
    uint8_t         c1[8];
    uint8_t         c2[8];
    int             x_read = 4;
    int             x_write = 4;
    uint8_t        *src         = &svga->vram[((svga->overlay_latch.addr << shift) + ov->start) & svga->vram_mask];
    const uint8_t  *uv          = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) ?
                                  &svga->vram[((uvaddr << shift) + (ov->start & ~1)) & svga->vram_mask] : NULL;
    int             bpp         = svga->bpp;
    int             bytesperpix = (bpp + 7) / 8;
    int             occl;
    int             ckval;

    p += ov->region1size;
    src2 += ov->region1size * bytesperpix;

    OVERLAY_SAMPLE();

    for (int x = 0; (x < ov->region2size) &&
                    ((x + ov->region1size) < width); x++) {
        if (ov->occlusion) {
            /* Beige: occlusion keys per CR1D[5:3] (CL-GD5446 TRM 8.22, 9.5.8). */
            const uint8_t grc = svga->gdcreg[0x0c];
            const uint8_t grd = svga->gdcreg[0x0d];
            uint16_t      gpix;

            occl = 0;
            if (ov->colorkeymode & 4) {
                /* Chroma key: video within all three ranges gives way to the graphics. */
                occl = (c0[x_read] >= grc) && (c0[x_read] <= grd) &&
                       (c1[x_read] >= svga->gdcreg[0x1c]) && (c1[x_read] <= svga->gdcreg[0x1d]) &&
                       (c2[x_read] >= svga->gdcreg[0x1e]) && (c2[x_read] <= svga->gdcreg[0x1f]);
            } else if ((bytesperpix == 1) || (bytesperpix == 2)) {
                /* Color key: graphics matching it gives way to the video. */
                gpix = (bytesperpix == 1) ? *src2 : *((const uint16_t *) src2);
                switch (ov->colorkeymode & 3) {
                    case 0: /* 8-bit compare under the GRD mask */
                        occl = ((gpix ^ grc) & ~grd & 0xff) != 0;
                        break;
                    case 1: /* 16-bit compare */
                        ckval = ov->ck;
                        occl  = (bytesperpix == 1) ? (gpix != (ckval & 0xff)) : (gpix != ckval);
                        break;
                    case 2: /* tag: GRD[7] against pixel bit 15 */
                        occl = (bytesperpix != 2) || (((gpix >> 15) & 1) != (grd >> 7));
                        break;
                    default:
                        break;
                }
            }
            if (!occl)
                *p = r[x_read] | (g[x_read] << 8) | (b[x_read] << 16);
            p++;
            src2 += bytesperpix;
        } else
            *p++ = r[x_read] | (g[x_read] << 8) | (b[x_read] << 16);

        h_acc += hzoom;
        if (h_acc >= 256) {
            if ((x_read ^ (x_read + 1)) & ~3)
                OVERLAY_SAMPLE();
            x_read = (x_read + 1) & 7;

            h_acc -= 256;
        }
    }
}

static void
gd54xx_overlay_draw(svga_t *svga, int displine)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    const uint32_t  pitch  = svga->overlay.pitch << 1;
    const uint32_t  row    = pitch ? ((svga->overlay_latch.addr - svga->overlay.addr) / pitch) : 0;

    gd54xx_overlay_line(gd54xx, &gd54xx->overlay, &(svga->monitor->target_buffer->line[displine])[svga->x_add],
                        &svga->vram[(svga->memaddr - (svga->hdisp * ((svga->bpp + 7) / 8))) & svga->vram_display_mask], svga->hdisp,
                        gd54xx->ov_uvaddr + (row >> 1) * pitch);

    svga->overlay_latch.v_acc += gd54xx->overlay.vzoom;
    if (svga->overlay_latch.v_acc >= 256) {
        svga->overlay_latch.v_acc -= 256;
        svga->overlay_latch.addr += svga->overlay.pitch << 1;
    }
}

/* Beige: the CL-GD5446 V-Port (TRM 9.6, CR50-CR5E, CR3F) fed by the card's
   video input. At each VREF (a field of the source): the field is decoded
   (CR58[6] inverts it), the VREF interrupt is raised (CR3F[1], GR17[4]),
   and, with capture on (CR51[3], CR50[1:0] = 1x), the fields CR50[7]/[2]
   choose are stored into the capture buffer (CR5E[5:4]: video buffer 2,
   buffer 1, or the one not displayed when auto-switching, which then shows
   it) at the video window offset (or 1024 with CR5C[7]), on alternate lines
   with the odd field one line down when interlaced (CR50[6]). Left (CR54)
   and top (CR56) clipping, data reduction (CR52/CR53, not with AccuPak) and
   the maximum height (CR57, CR58[5]) apply; formats YUV16 (U Y V Y), RGB16
   (5:5:5 when the window shows 5:5:5, else 5:6:5), AccuPak (the input is
   YUV, so 010 compresses as 011 does) and Y only; luminance-only capture
   (CR5C[6:5]) stores Y lines at the start of the buffer. Not modelled: the
   bit-level port options (CR50[5:3]) and AccuPak input. */
static uint32_t
gd54xx_vport_buf(const svga_t *svga, int buf2)
{
    if (buf2)
        return (((svga->crtc[0x58] & 0x0f) << 16) | (svga->crtc[0x5a] << 8) | svga->crtc[0x59]) << 2;
    return (((svga->crtc[0x3c] & 0x0f) << 16) | (svga->crtc[0x3b] << 8) | svga->crtc[0x3a]) << 2;
}

/* The display buffer CR5E[5:4] chooses (00 and the BitBLT switch: buffer 1). */
static void
gd54xx_vport_display(gd54xx_t *gd54xx)
{
    svga_t *svga = &gd54xx->svga;
    int     buf2;

    if ((svga->crtc[0x27] != CIRRUS_ID_CLGD5446) && (svga->crtc[0x27] != CIRRUS_ID_CLGD5480))
        return;
    switch ((svga->crtc[0x5e] >> 4) & 3) {
        case 1:
            buf2 = 1;
            break;
        case 2:
            buf2 = gd54xx->vport_disp2;
            break;
        default:
            buf2 = 0;
            break;
    }
    svga->overlay.addr = gd54xx_vport_buf(svga, buf2) >> 2;

    /* The 5480 (TRM 9.7.4, 9.7.12): with CR66 bit 6 the second buffer is Window 1 Source 2, and
       the chrominance matrix of a YUV 4:2:0 window has registers of its own for both sources. */
    if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
        const uint8_t *uv  = gd54xx->uv_regs;
        const int      src2 = buf2 && (svga->crtc[0x66] & 0x40);

        if (src2) {
            svga->overlay.addr = ((svga->crtc[0x63] & 0xf0) << 12) | (svga->crtc[0x61] << 8) | svga->crtc[0x60];
            gd54xx->ov_uvaddr  = ((uv[5] & 0xf0) << 12) | (uv[4] << 8) | uv[3];
        } else
            gd54xx->ov_uvaddr  = ((uv[2] & 0x0f) << 16) | (uv[1] << 8) | uv[0];
    }
}

/* CR4C bit 4 on the 5480: which chrominance start address register CRTC register reg is, or -1. */
static int
gd54xx_uv_reg(const gd54xx_t *gd54xx, int reg)
{
    if ((gd54xx->svga.crtc[0x27] != CIRRUS_ID_CLGD5480) || !(gd54xx->svga.crtc[0x4c] & 0x10))
        return -1;
    if ((reg >= 0x3a) && (reg <= 0x3c))
        return reg - 0x3a;
    if ((reg == 0x60) || (reg == 0x61))
        return reg - 0x60 + 3;
    return (reg == 0x63) ? 5 : -1;
}

static void
gd54xx_vport_store(gd54xx_t *gd54xx, uint32_t addr, uint8_t val)
{
    svga_t *svga = &gd54xx->svga;

    addr &= svga->vram_mask;
    svga->vram[addr]                = val;
    gd54xx_mark(gd54xx, addr);
}

static void
gd54xx_vport_capture(gd54xx_t *gd54xx, int buf2)
{
    svga_t        *svga    = &gd54xx->svga;
    const int      fmt     = svga->crtc[0x51] & 7;
    const int      accupak = (fmt == 2) || (fmt == 3);
    const int      yonly   = (fmt == 7);
    const int      rgb555  = (gd54xx->overlay.mode == 4);
    const int      hred    = accupak ? 0 : (svga->crtc[0x52] & 7);
    const int      vred    = accupak ? 0 : (svga->crtc[0x53] & 7);
    const int      is5480  = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480);
    /* the 5480's wider clipping fields (TRM 6-40..6-44): CR54 | CR5F[1:0],
       CR56 | CR58[7], CR57 | CR58[5] | CR58[4] as bit 9 */
    const int      hdelay  = is5480 ? (svga->crtc[0x54] | ((svga->crtc[0x5f] & 3) << 8)) : (svga->crtc[0x54] & 0x1f);
    const int      vdelay  = is5480 ? (svga->crtc[0x56] | ((svga->crtc[0x58] & 0x80) << 1)) : (svga->crtc[0x56] & 0x1f);
    const int      lum     = (svga->crtc[0x5c] >> 5) & 3;
    const int      maxh    = svga->crtc[0x57] | ((svga->crtc[0x58] & 0x20) << 3) | (is5480 ? ((svga->crtc[0x58] & 0x10) << 5) : 0);
    const int      inter   = !!(svga->crtc[0x50] & 0x40);
    const uint32_t offset  = (svga->crtc[0x5c] & 0x80) ? 1024 : (((svga->crtc[0x3c] & 0x20) << 3) | svga->crtc[0x3d]) << 3;
    const uint32_t step    = inter ? (offset << 1) : offset;
    const int      srcw    = vinput_width(gd54xx->vin);
    const int      slines  = vinput_field_lines(gd54xx->vin);
    int            width   = srcw;
    int            lines   = slines;
    uint32_t       line    = gd54xx_vport_buf(svga, buf2) & ~7;
    int            stored  = 0;
    int            kept    = 0;
    vpx_window_t   win;
    int            spix    = 0; /* Beige: pixels a VPX window line carries; 0: the source's lines */
    uint8_t        sline[2048];

    if ((fmt >= 4) && (fmt <= 6))
        return; /* reserved */
    if (inter && gd54xx->vport_odd)
        line += offset;

    /* Beige: a decoder with a window (the TVTap's VPX 3220A) sends the
       window's lines: scaled to NPixel, HLength pixels from HBegin, as the
       S3 LPB takes them (s3_lpb_field()). */
    if (saa711x_window(gd54xx->decoder, &win) && (win.lin > 0) && (win.lout > 0) && (win.npix >= 2) &&
        (win.hlen >= 2) && ((win.hlen * 2) <= (int) sizeof(sline))) {
        const int odd = (vinput_field(gd54xx->vin) == 0);

        spix  = win.hlen & ~1;
        width = spix;
        lines = (win.lout < win.lin) ? win.lout : win.lin;
        if ((win.fields == 3) || ((win.fields == 2) && !odd) || ((win.fields == 1) && odd))
            return;
    }

    for (int l = 0; l < lines; l++) {
        const uint8_t *src; /* Y0 U Y1 V */
        int            y_line;

        if (spix) {
            const int w  = (win.lout < win.lin) ? ((l * win.lin) / win.lout) : l;
            const int fl = w - win.lead;

            if ((fl < 0) || (fl >= slines)) {
                for (int p = 0; p < spix * 2; p += 2) {
                    sline[p]     = 16; /* black: Y 16, U/V 128 */
                    sline[p + 1] = 128;
                }
            } else {
                const uint8_t *in = vinput_line(gd54xx->vin, fl);

                for (int p = 0; p < spix; p += 2) {
                    const int sp = (((win.hbeg + p) * srcw) / win.npix) & ~1;

                    if (sp + 1 < srcw)
                        memcpy(&sline[p * 2], &in[sp * 2], 4);
                    else {
                        sline[p * 2] = sline[p * 2 + 2] = 16;
                        sline[p * 2 + 1] = sline[p * 2 + 3] = 128;
                    }
                }
            }
            src = sline;
        } else
            src = vinput_line(gd54xx->vin, l);

        /* CR5C[6:5]: 01 a Y line at CR56, 11 Y lines up to CR56, else CR56 clips the top */
        if (lum == 1) {
            if (l < vdelay)
                continue;
            y_line = (l == vdelay);
        } else if (lum == 3)
            y_line = (l < vdelay);
        else {
            if (l < vdelay)
                continue;
            y_line = 0;
        }
        /* reduction and the maximum height count only stored video lines */
        if (!y_line) {
            if (vred && ((kept++ & ((1 << vred) - 1)) != 0))
                continue;
            if (stored >= maxh)
                break;
            stored++;
        }
        const int y_only = y_line || yonly;

        uint32_t a  = line;
        int      dx = 0;

        if (accupak && !y_only) {
            for (int x = hdelay & ~3; (x + 3) < width; x += 4) {
                const uint8_t *p  = &src[x * 2];
                const uint8_t  u  = (p[1] + p[5] + 1) >> 1;
                const uint8_t  v  = (p[3] + p[7] + 1) >> 1;
                const uint32_t pk = ((uint32_t) (p[6] >> 3) << 27) | ((uint32_t) (p[4] >> 3) << 22) |
                                    ((uint32_t) (p[2] >> 3) << 17) | ((uint32_t) (p[0] >> 3) << 12) |
                                    ((uint32_t) (u >> 2) << 6) | (v >> 2);

                for (int i = 0; i < 4; i++)
                    gd54xx_vport_store(gd54xx, a++, pk >> (i * 8));
            }
        } else {
            for (int x = hdelay; x < width; x += 1 << hred) {
                const uint8_t *p = &src[(x & ~1) * 2];
                const uint8_t  y = p[(x & 1) << 1];

                if (y_only)
                    gd54xx_vport_store(gd54xx, a++, y);
                else if (fmt == 1) {
                    const int      U = p[1] - 128;
                    const int      V = p[3] - 128;
                    const int      Y = (298 * (y - 16)) >> 8;
                    int            r = Y + ((409 * V) >> 8);
                    int            g = Y - ((100 * U + 208 * V) >> 8);
                    int            b = Y + ((516 * U) >> 8);
                    uint16_t       px;

                    r  = (r < 0) ? 0 : ((r > 255) ? 255 : r);
                    g  = (g < 0) ? 0 : ((g > 255) ? 255 : g);
                    b  = (b < 0) ? 0 : ((b > 255) ? 255 : b);
                    px = rgb555 ? (((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)) :
                                  (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                    gd54xx_vport_store(gd54xx, a++, px & 0xff);
                    gd54xx_vport_store(gd54xx, a++, px >> 8);
                } else {
                    /* U Y V Y: the stored pixel's own Y, and U or V by its place */
                    gd54xx_vport_store(gd54xx, a++, (dx & 1) ? p[3] : p[1]);
                    gd54xx_vport_store(gd54xx, a++, y);
                }
                dx++;
            }
        }
        line += step;
    }
    svga->fullchange = svga->monitor->mon_changeframecount;
}

static void
gd54xx_vport_timer(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    timer_on_auto(&gd54xx->vin_timer, vinput_field_period(gd54xx->vin));

    /* VREF falling: a new field */
    vinput_next_field(gd54xx->vin);
    gd54xx->vref_end  = tsc + (uint64_t) (TIMER_USEC * 190.0); /* about three lines */
    gd54xx->vport_odd = (vinput_field(gd54xx->vin) == 0) ^ !!(svga->crtc[0x58] & 0x40);

    if (svga->crtc[0x3f] & 0x02) {
        gd54xx->vport_irq = 1;
        if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
            svga->crtc[0x62] |= 0x01; /* CR62[0]: VPORT VREF IRQ status */
        gd54xx_update_irqs(gd54xx);
    }

    if (!(svga->crtc[0x51] & 0x08) || ((svga->crtc[0x50] & 0x02) != 0x02))
        return;
    /* with a decoder, only what it sends: locked and its outputs on */
    if (!saa711x_output_ready(gd54xx->decoder))
        return;

    /* which fields: every one, only odd (CR50[7]), every other one (CR50[2]) */
    if ((svga->crtc[0x50] & 0x80) && !gd54xx->vport_odd)
        return;
    if (svga->crtc[0x50] & 0x04) {
        gd54xx->vport_alt ^= 1;
        if (!gd54xx->vport_alt)
            return;
    }

    int buf2;
    switch ((svga->crtc[0x5e] >> 4) & 3) {
        case 1:
            buf2 = 0;
            break;
        case 2:
            buf2 = !gd54xx->vport_disp2;
            break;
        default:
            buf2 = 1;
            break;
    }
    gd54xx->vport_cap1 = !buf2;
    gd54xx_vport_capture(gd54xx, buf2);

    if (((svga->crtc[0x5e] >> 4) & 3) == 2) { /* auto-switch: show what was captured */
        gd54xx->vport_disp2 = buf2;
        gd54xx_vport_display(gd54xx);
    }
}

static void
gd54xx_update_overlay(gd54xx_t *gd54xx)
{
    svga_t *svga = &gd54xx->svga;
    /* Beige: sizes count whole bytes: a 15 bpp pixel takes 16 bits (with 15
       a 320-pixel window came out 341 wide) */
    int     bpp  = ((svga->bpp + 7) / 8) * 8;

    /* Beige: CR5D, the window to the byte (5446 TRM 6.26, 5480 TRM 6.40). */
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446) {
        gd54xx->overlay.r1adjust = svga->crtc[0x5d] & 3;
        gd54xx->overlay.start    = (svga->crtc[0x5d] >> 2) & 3;
        gd54xx->overlay.r2adjust = (svga->crtc[0x5d] >> 4) & 3;
    }
    gd54xx->overlay.yyvu        = (svga->crtc[0x27] == CIRRUS_ID_CLGD5446) && (svga->crtc[0x3f] & 0x10);

    /* Beige: CR37-CR39 count the scanline counter, which CR17 bit 2 clocks every second line (1280x1024
       under the 5480's Windows driver, which halves the window's lines there). */
    svga->overlay.y             = gd54xx->overlay.wvs * ((svga->crtc[0x17] & 0x04) ? 2 : 1);
    svga->overlay.cur_ysize     = (gd54xx->overlay.wve - gd54xx->overlay.wvs + 1) * ((svga->crtc[0x17] & 0x04) ? 2 : 1);
    gd54xx->overlay.region1size = 32 * gd54xx->overlay.r1sz / bpp +
                                  (gd54xx->overlay.r1adjust * 8 / bpp);
    gd54xx->overlay.region2size = 32 * gd54xx->overlay.r2sz / bpp +
                                  (gd54xx->overlay.r2adjust * 8 / bpp);

    gd54xx->overlay.occlusion = (svga->crtc[0x3e] & 0x80) != 0 && svga->bpp <= 16;

    /* Beige: the 8-bit mask, the tag bit and the chroma key are worked out in
       gd54xx_overlay_draw(); CR1D[4:3] = 11 is unused (no keying, the video shows). */
    gd54xx->overlay.ck = gd54xx->overlay.colorkeycompare | (gd54xx->overlay.colorkeycomparemask << 8);
    if ((gd54xx->overlay.colorkeymode & 7) == 3)
        gd54xx->overlay.occlusion = 0;
}

/* Returns 1 if the card supports the 8-bpp/16-bpp transparency color or mask. */
static int
gd54xx_has_transp(svga_t *svga, int mask)
{
    if (((svga->crtc[0x27] == CIRRUS_ID_CLGD5446) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)) &&
        !mask)
        return 1; /* 5446 and 5480 have mask but not transparency. */
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5426) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5428))
        return 1; /* 5426 and 5428 have both. */
    else
        return 0; /* The rest have neither. */
}

/* Returns 1 if the card is a 5434, 5436/46, or 5480. */
/* The hidden DAC register is behind port 3C6h after four reads of it (ramdac.state 4). A read of
   the register shuts it again on the CL-GD542x, but for the 5428, and on the 5480. SciTech's
   driver for the 5434 and 5446 reads the pixel mask, then does the four reads, then writes: five
   reads, so there it stays open (state 5) until another port of the card is used. */
static int
gd54xx_hdr_stays_open(const svga_t *svga)
{
    return (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430) && (svga->crtc[0x27] <= CIRRUS_ID_CLGD5446);
}

static int
gd54xx_is_5434(svga_t *svga)
{
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5434)
        return 1;
    else
        return 0;
}

static void
gd54xx_set_svga_fast(gd54xx_t *gd54xx)
{
    svga_t   *svga   = &gd54xx->svga;

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5422) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5424))
        svga->fast = ((svga->gdcreg[8] == 0xff) && !(svga->gdcreg[3] & 0x18) &&
                      !svga->gdcreg[1]) &&
                      ((svga->chain4 && svga->packed_chain4) || svga->fb_only) &&
                      !(svga->adv_flags & FLAG_ADDR_BY8);
                      /* TODO: needs verification on other Cirrus chips */
    else
        svga->fast = ((svga->gdcreg[8] == 0xff) && !(svga->gdcreg[3] & 0x18) &&
                     !svga->gdcreg[1]) && ((svga->chain4 && svga->packed_chain4) ||
                     svga->fb_only);
}

/* The 5480's gamma tables (SR12 bit 6, direct colour only) hold 8 bits a colour (TRM 9.4.1.9; its
   Windows driver loads 00h to FFh), the palette of the other modes 6. */
static void
gd54xx_core_dac_width(gd54xx_t *gd54xx)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx->core)
        vgacore_set_ramdac_type(svga, ((vgacore_t *) svga->vgacore)->ext.hicolor_lut ? RAMDAC_8BIT : RAMDAC_6BIT);
}

static void
gd54xx_out(uint16_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint8_t   old;
    uint8_t   o;
    uint8_t   index;
    uint32_t  o32;
    int       uv;
    int       ov_addr = 0; /* a start address of the video window was written */

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    if ((gd54xx->ramdac.state == 5) && (addr != 0x3c6))
        gd54xx->ramdac.state = 0;

    switch (addr) {
        case 0x3c0:
        case 0x3c1:
            if (gd54xx->core) {
                if (svga->attrff && ((svga->attraddr & 31) > 0x14))
                    svga->attrff ^= 1; /* nothing there */
                else
                    gd54xx_vga_out(gd54xx, addr, val);
                return;
            }
            if (!svga->attrff) {
                svga->attraddr = val & 31;
                if ((val & 0x20) != svga->attr_palette_enable) {
                    svga->fullchange          = 3;
                    svga->attr_palette_enable = val & 0x20;
                    svga_recalctimings(svga);
                }
            } else {
                o                                   = svga->attrregs[svga->attraddr & 31];
                if ((svga->attraddr & 31) > 0x14)
                    val = o;
                svga->attrregs[svga->attraddr & 31] = val;
                if (svga->attraddr < 16)
                    svga->fullchange = svga->monitor->mon_changeframecount;
                if (svga->attraddr == 0x10 || svga->attraddr == 0x14 || svga->attraddr < 0x10) {
                    for (uint8_t c = 0; c < 16; c++) {
                        if (svga->attrregs[0x10] & 0x80)
                            svga->egapal[c] = (svga->attrregs[c] & 0xf) |
                                              ((svga->attrregs[0x14] & 0xf) << 4);
                        else
                            svga->egapal[c] = (svga->attrregs[c] & 0x3f) |
                                              ((svga->attrregs[0x14] & 0xc) << 4);
                    }
                }
                /*
                   Recalculate timings on change of attribute register
                   0x11 (overscan border color) too.
                 */
                if (svga->attraddr == 0x10) {
                    if (o != val)
                        svga_recalctimings(svga);
                } else if (svga->attraddr == 0x11) {
                    if (!(svga->seqregs[0x12] & 0x80)) {
                        svga->overscan_color = svga->pallook[svga->attrregs[0x11]];
                        if (o != val)
                            svga_recalctimings(svga);
                    }
                } else if (svga->attraddr == 0x12) {
                    if ((val & 0xf) != svga->plane_mask)
                        svga->fullchange = svga->monitor->mon_changeframecount;
                    svga->plane_mask = val & 0xf;
                }
            }
            svga->attrff ^= 1;
            return;

        case 0x3c4:
            svga->seqaddr = val;
            if (gd54xx->core)
                return;
            break;
        case 0x3c5:
            if ((svga->seqaddr == 2) && !gd54xx->unlocked) {
                o = svga->seqregs[svga->seqaddr & 0x1f];
                gd54xx_vga_out(gd54xx, addr, val);
                if (svga->gdcreg[0xb] & 0x04)
                    svga->seqregs[svga->seqaddr & 0x1f] = (o & 0xf0) | (val & 0x0f);
                return;
            } else if ((svga->seqaddr > 6) && !gd54xx->unlocked)
                return;

            if (svga->seqaddr > 5) {
                o                                   = svga->seqregs[svga->seqaddr & 0x1f];
                gd54xx_core_catch_up(gd54xx);
                svga->seqregs[svga->seqaddr & 0x1f] = val;
                switch (svga->seqaddr) {
                    case 6:
                        val &= 0x17;
                        if (val == 0x12)
                            svga->seqregs[6] = 0x12;
                        else
                            svga->seqregs[6] = 0x0f;
                        if (svga->crtc[0x27] < CIRRUS_ID_CLGD5429)
                            gd54xx->unlocked = (svga->seqregs[6] == 0x12);
                        else
                            gd54xx->unlocked = 1;
                        break;
                    case 0x08:
                        if (gd54xx_blt_logging() > 1)
                            pclog("CL: SR08 = %02X\n", val);
                        if (gd54xx->i2c)
                            i2c_gpio_set(gd54xx->i2c, !!(val & 0x01), !!(val & 0x02));
                        break;
                    case 0x0b:
                    case 0x0c:
                    case 0x0d:
                    case 0x0e: /* VCLK stuff */
                        gd54xx->vclk_n[svga->seqaddr - 0x0b] = val;
                        if (gd54xx->core && (o != val))
                            svga_recalctimings(svga);
                        break;
                    case 0x1b:
                    case 0x1c:
                    case 0x1d:
                    case 0x1e: /* VCLK stuff */
                        gd54xx->vclk_d[svga->seqaddr - 0x1b] = val;
                        if (gd54xx->core && (o != val))
                            svga_recalctimings(svga);
                        break;
                    case 0x1f:
                        if (gd54xx->core && ((o ^ val) & 0x7f))
                            svga_recalctimings(svga);
                        break;
                    case 0x10:
                    case 0x30:
                    case 0x50:
                    case 0x70:
                    case 0x90:
                    case 0xb0:
                    case 0xd0:
                    case 0xf0:
                        svga->hwcursor.x = (val << 3) | (svga->seqaddr >> 5);
                        break;
                    case 0x11:
                    case 0x31:
                    case 0x51:
                    case 0x71:
                    case 0x91:
                    case 0xb1:
                    case 0xd1:
                    case 0xf1:
                        svga->hwcursor.y = (val << 3) | (svga->seqaddr >> 5);
                        break;
                    case 0x12:
                        svga->ext_overscan = !!(val & 0x80);
                        if (svga->ext_overscan && (svga->crtc[0x27] >= CIRRUS_ID_CLGD5426))
                            svga->overscan_color = gd54xx->extpallook[2];
                        else
                            svga->overscan_color = svga->pallook[svga->attrregs[0x11]];
                        svga_recalctimings(svga);
                        gd54xx_core_dac_width(gd54xx);
                        svga->hwcursor.ena = val & CIRRUS_CURSOR_SHOW;
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5422)
                            svga->hwcursor.cur_xsize = svga->hwcursor.cur_ysize =
                                ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5422) &&
                                 (val & CIRRUS_CURSOR_LARGE)) ? 64 : 32;
                        else
                            svga->hwcursor.cur_xsize = 32;

                        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5422) &&
                            (svga->seqregs[0x12] & CIRRUS_CURSOR_LARGE))
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((svga->seqregs[0x13] & 0x3c) * 256));
                        else
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((svga->seqregs[0x13] & 0x3f) * 256));
                        break;
                    case 0x13:
                        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5422) &&
                            (svga->seqregs[0x12] & CIRRUS_CURSOR_LARGE))
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((val & 0x3c) * 256));
                        else
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((val & 0x3f) * 256));
                        break;
                    case 0x07:
                        svga->packed_chain4 = svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA;
                        if (gd54xx_is_5422(svga))
                            gd543x_recalc_mapping(gd54xx);
                        else
                            svga->seqregs[svga->seqaddr] &= 0x0f;
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)
                            svga->set_reset_disabled = svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA;

                        gd54xx_set_svga_fast(gd54xx);
                        svga_recalctimings(svga);
                        gd54xx_core_dac_width(gd54xx);
                        break;
                    case 0x17:
                        if (gd54xx_is_5422(svga))
                            gd543x_recalc_mapping(gd54xx);
                        else
                            return;
                        break;

                    default:
                        break;
                }
                return;
            }
            break;
        case 0x3c6:
            if (!gd54xx->unlocked)
                break;
            if (gd54xx->ramdac.state >= 4) {
                gd54xx->ramdac.state = 0;
                gd54xx_core_catch_up(gd54xx);
                gd54xx->ramdac.ctrl  = val;
                svga_recalctimings(svga);
                gd54xx_core_dac_width(gd54xx);
                return;
            }
            gd54xx->ramdac.state = 0;
            break;
        case 0x3c7:
        case 0x3c8:
            gd54xx->ramdac.state = 0;
            break;
        case 0x3c9:
            gd54xx->ramdac.state = 0;
            if (gd54xx->core && !(svga->seqregs[0x12] & 2))
                break;
            svga->dac_status     = 0;
            svga->fullchange     = svga->monitor->mon_changeframecount;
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
                    index = svga->dac_addr & 0xff;
                    if (svga->seqregs[0x12] & 2) {
                        index &= 0x0f;
                        gd54xx_core_catch_up(gd54xx);
                        gd54xx->extpal[index].r   = svga->dac_r;
                        gd54xx->extpal[index].g   = svga->dac_g;
                        gd54xx->extpal[index].b   = val;
                        gd54xx->extpallook[index] = makecol32(video_6to8[gd54xx->extpal[index].r & 0x3f],
                                                              video_6to8[gd54xx->extpal[index].g & 0x3f],
                                                              video_6to8[gd54xx->extpal[index].b & 0x3f]);
                        if (gd54xx->core) {
                            if (index == 2)
                                vgacore_set_border(svga, gd54xx_core_own_border(svga), gd54xx->extpallook[2]);
                        } else if (svga->ext_overscan && (index == 2)) {
                            o32                  = svga->overscan_color;
                            svga->overscan_color = gd54xx->extpallook[2];
                            if (o32 != svga->overscan_color)
                                svga_recalctimings(svga);
                        }
                    } else {
                        svga->vgapal[index].r = svga->dac_r;
                        svga->vgapal[index].g = svga->dac_g;
                        svga->vgapal[index].b = val;
                        svga->pallook[index]  = makecol32(video_6to8[svga->vgapal[index].r & 0x3f],
                                                          video_6to8[svga->vgapal[index].g & 0x3f],
                                                          video_6to8[svga->vgapal[index].b & 0x3f]);
                    }
                    svga->dac_addr = (svga->dac_addr + 1) & 255;
                    svga->dac_pos  = 0;
                    break;

                default:
                    break;
            }
            return;
        case 0x3ce:
            /* Per the CL-GD 5446 manual: bits 0-5 are the GDC register index, bits 6-7 are reserved. */
            svga->gdcaddr = val /* & 0x3f*/;
            return;
        case 0x3cf:
            if (((svga->crtc[0x27] <= CIRRUS_ID_CLGD5422) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5424)) &&
                (svga->gdcaddr > 0x1f))
                return;

            o = svga->gdcreg[svga->gdcaddr];

            if (gd54xx->core && (svga->gdcaddr <= 8))
                gd54xx_vga_out(gd54xx, addr, ((svga->gdcaddr < 2) && !gd54xx->unlocked) ? ((o & 0xf0) | (val & 0x0f)) : val);
            else if ((svga->gdcaddr < 2) && !gd54xx->unlocked)
                svga->gdcreg[svga->gdcaddr] = (svga->gdcreg[svga->gdcaddr] & 0xf0) | (val & 0x0f);
            else if ((svga->gdcaddr <= 8) || gd54xx->unlocked)
                svga->gdcreg[svga->gdcaddr] = val;

            if (svga->gdcaddr <= 8) {
                switch (svga->gdcaddr) {
                    case 0:
                        gd543x_mmio_write(0xb8000, val, gd54xx);
                        break;
                    case 1:
                        gd543x_mmio_write(0xb8004, val, gd54xx);
                        break;
                    case 2:
                        svga->colourcompare = val;
                        break;
                    case 4:
                        svga->readplane = val & 3;
                        break;
                    case 5:
                        if (svga->gdcreg[0xb] & 0x04)
                            svga->writemode = val & 7;
                        else
                            svga->writemode = val & 3;
                        svga->readmode    = val & 8;
                        svga->chain2_read = val & 0x10;
                        break;
                    case 6:
                        if ((o ^ val) & 0x0c)
                            gd543x_recalc_mapping(gd54xx);
                        break;
                    case 7:
                        svga->colournocare = val;
                        break;

                    default:
                        break;
                }

                gd54xx_set_svga_fast(gd54xx);

                if (((svga->gdcaddr == 5) && ((val ^ o) & 0x70)) ||
                    ((svga->gdcaddr == 6) && ((val ^ o) & 1)))
                    svga_recalctimings(svga);
            } else {
                switch (svga->gdcaddr) {
                    case 0x0b:
                        svga->adv_flags = 0;
                        if (svga->gdcreg[0xb] & 0x01)
                            svga->adv_flags = FLAG_EXTRA_BANKS;
                        if (svga->gdcreg[0xb] & 0x02)
                            svga->adv_flags |= FLAG_ADDR_BY8;
                        if (svga->gdcreg[0xb] & 0x04)
                            svga->adv_flags |= FLAG_EXT_WRITE;
                        if (svga->gdcreg[0xb] & 0x08)
                            svga->adv_flags |= FLAG_LATCH8;
                        if ((svga->gdcreg[0xb] & 0x10) && (svga->adv_flags & FLAG_EXT_WRITE))
                            svga->adv_flags |= FLAG_ADDR_BY16;
                        if (svga->gdcreg[0xb] & 0x04)
                            svga->writemode = svga->gdcreg[5] & 7;
                        else if (o & 0x4) {
                            svga->gdcreg[5] &= ~0x04;
                            svga->writemode = svga->gdcreg[5] & 3;
                            svga->adv_flags &= (FLAG_EXTRA_BANKS | FLAG_ADDR_BY8 | FLAG_LATCH8);
                            if (svga->crtc[0x27] != CIRRUS_ID_CLGD5436) {
                                svga->gdcreg[0] &= 0x0f;
                                gd543x_mmio_write(0xb8000, svga->gdcreg[0], gd54xx);
                                svga->gdcreg[1] &= 0x0f;
                                gd543x_mmio_write(0xb8004, svga->gdcreg[1], gd54xx);
                            }
                            svga->seqregs[2] &= 0x0f;
                        }
                        fallthrough;
                    case 0x09:
                    case 0x0a:
                        gd54xx_recalc_banking(gd54xx);
                        break;

                    case 0x0c:
                        gd54xx->overlay.colorkeycompare = val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x0d:
                        gd54xx->overlay.colorkeycomparemask = val;
                        gd54xx_update_overlay(gd54xx);
                        break;

                    case 0x0e:
                        if (gd54xx->core)
                            svga_recalctimings(svga);
                        else if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429) {
                            svga->dpms = (val & 0x06) && ((svga->miscout & ((val & 0x06) << 5)) != 0xc0);
                            svga_recalctimings(svga);
                        }
                        break;

                    case 0x10:
                        gd543x_mmio_write(0xb8001, val, gd54xx);
                        break;
                    case 0x11:
                        gd543x_mmio_write(0xb8005, val, gd54xx);
                        break;
                    case 0x12:
                        gd543x_mmio_write(0xb8002, val, gd54xx);
                        break;
                    case 0x13:
                        gd543x_mmio_write(0xb8006, val, gd54xx);
                        break;
                    case 0x14:
                        gd543x_mmio_write(0xb8003, val, gd54xx);
                        break;
                    case 0x15:
                        gd543x_mmio_write(0xb8007, val, gd54xx);
                        break;

                    case 0x20:
                        gd543x_mmio_write(0xb8008, val, gd54xx);
                        break;
                    case 0x21:
                        gd543x_mmio_write(0xb8009, val, gd54xx);
                        break;
                    case 0x22:
                        gd543x_mmio_write(0xb800a, val, gd54xx);
                        break;
                    case 0x23:
                        gd543x_mmio_write(0xb800b, val, gd54xx);
                        break;
                    case 0x24:
                        gd543x_mmio_write(0xb800c, val, gd54xx);
                        break;
                    case 0x25:
                        gd543x_mmio_write(0xb800d, val, gd54xx);
                        break;
                    case 0x26:
                        gd543x_mmio_write(0xb800e, val, gd54xx);
                        break;
                    case 0x27:
                        gd543x_mmio_write(0xb800f, val, gd54xx);
                        break;

                    case 0x28:
                        gd543x_mmio_write(0xb8010, val, gd54xx);
                        break;
                    case 0x29:
                        gd543x_mmio_write(0xb8011, val, gd54xx);
                        break;
                    case 0x2a:
                        gd543x_mmio_write(0xb8012, val, gd54xx);
                        break;

                    case 0x2c:
                        gd543x_mmio_write(0xb8014, val, gd54xx);
                        break;
                    case 0x2d:
                        gd543x_mmio_write(0xb8015, val, gd54xx);
                        break;
                    case 0x2e:
                        gd543x_mmio_write(0xb8016, val, gd54xx);
                        break;

                    case 0x2f:
                        gd543x_mmio_write(0xb8017, val, gd54xx);
                        break;
                    case 0x30:
                        gd543x_mmio_write(0xb8018, val, gd54xx);
                        break;

                    case 0x32:
                        gd543x_mmio_write(0xb801a, val, gd54xx);
                        break;

                    case 0x33:
                        gd543x_mmio_write(0xb801b, val, gd54xx);
                        break;

                    case 0x31:
                        gd543x_mmio_write(0xb8040, val, gd54xx);
                        break;

                    case 0x34:
                        gd543x_mmio_write(0xb801c, val, gd54xx);
                        break;

                    case 0x35:
                        gd543x_mmio_write(0xb801d, val, gd54xx);
                        break;

                    case 0x38:
                        gd543x_mmio_write(0xb8020, val, gd54xx);
                        break;

                    case 0x39:
                        gd543x_mmio_write(0xb8021, val, gd54xx);
                        break;

                    case 0x40:
                        gd543x_mmio_write(0xb8028, val, gd54xx);
                        break;

                    case 0x41:
                        gd543x_mmio_write(0xb8029, val, gd54xx);
                        break;

                    case 0x42:
                        gd543x_mmio_write(0xb802a, val, gd54xx);
                        break;

                    case 0x43:
                        gd543x_mmio_write(0xb802b, val, gd54xx);
                        break;

                    case 0x44:
                        gd543x_mmio_write(0xb802c, val, gd54xx);
                        break;

                    case 0x45:
                        gd543x_mmio_write(0xb802d, val, gd54xx);
                        break;

                    case 0x46:
                        gd543x_mmio_write(0xb802e, val, gd54xx);
                        break;

                    case 0x47:
                        gd543x_mmio_write(0xb802f, val, gd54xx);
                        break;

                    case 0x48:
                        gd543x_mmio_write(0xb8030, val, gd54xx);
                        break;

                    case 0x49:
                        gd543x_mmio_write(0xb8031, val, gd54xx);
                        break;

                    case 0x4a:
                        gd543x_mmio_write(0xb8032, val, gd54xx);
                        break;

                    case 0x4b:
                        gd543x_mmio_write(0xb8033, val, gd54xx);
                        break;

                    case 0x4c:
                        gd543x_mmio_write(0xb8034, val, gd54xx);
                        break;

                    case 0x4d:
                        gd543x_mmio_write(0xb8035, val, gd54xx);
                        break;

                    case 0x4e:
                        gd543x_mmio_write(0xb8036, val, gd54xx);
                        break;

                    case 0x4f:
                        gd543x_mmio_write(0xb8037, val, gd54xx);
                        break;

                    default:
                        break;
                }
            }
            return;

        case 0x3d4:
            svga->crtcreg = val & gd54xx->crtcreg_mask;
            return;
        case 0x3d5:
            if (!gd54xx->unlocked &&
                ((svga->crtcreg == 0x19) || (svga->crtcreg == 0x1a) ||
                 (svga->crtcreg == 0x1b) || (svga->crtcreg == 0x1d) ||
                 (svga->crtcreg == 0x25) || (svga->crtcreg == 0x27)))
                return;
            if ((svga->crtcreg == 0x25) || (svga->crtcreg == 0x27))
                return;
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            /* Beige: the 5480's CR62 Interrupt Source and Status (TRM 6-53):
               4:0 write 1 to clear, 7:5 read-only */
            if ((svga->crtcreg == 0x62) && (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)) {
                svga->crtc[0x62] = old & ~(val & 0x1f);
                gd54xx_update_irqs(gd54xx);
                return;
            }
            uv = gd54xx_uv_reg(gd54xx, svga->crtcreg);
            if (uv >= 0) {
                /* only the start address is doubled: CR3C bit 5 and CR63 bits 1-0 are not */
                const uint8_t mask = (svga->crtcreg == 0x3c) ? 0x0f : ((svga->crtcreg == 0x63) ? 0xf0 : 0xff);

                gd54xx_core_catch_up(gd54xx);
                gd54xx->uv_regs[uv] = val & mask;
                val = (val & ~mask) | (old & mask);
            }
            if (gd54xx->core && (svga->crtcreg <= 0x18))
                gd54xx_vga_out(gd54xx, addr, val);
            else {
                gd54xx_core_catch_up(gd54xx);
                svga->crtc[svga->crtcreg] = val;
            }

            if (svga->crtcreg == 0x11) {
                if (!(val & 0x10)) {
                    if (gd54xx->vblank_irq > 0)
                        gd54xx->vblank_irq = -1;
                } else if (gd54xx->vblank_irq < 0)
                    gd54xx->vblank_irq = 0;
                gd54xx_update_irqs(gd54xx);
                if ((val & ~0x30) == (old & ~0x30))
                    old = val;
            }

            if (((svga->crtcreg >= 0x3a) && (svga->crtcreg <= 0x3c)) ||
                ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && (svga->crtcreg >= 0x60) && (svga->crtcreg <= 0x66)))
                ov_addr = 1;

            if (old != val) {
                /* Overlay registers */
                switch (svga->crtcreg) {
                    case 0x17: /* bit 2 changes what the window's vertical registers count (the
                                  VGA core redoes the window in its timing hook) */
                        if (!gd54xx->core && ((old ^ val) & 0x04))
                            gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x1d:
                        if (((old >> 3) & 7) != ((val >> 3) & 7)) {
                            gd54xx->overlay.colorkeymode = (val >> 3) & 7;
                            gd54xx_update_overlay(gd54xx);
                        }
                        break;
                    case 0x31:
                        gd54xx->overlay.hzoom = val == 0 ? 256 : val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x32:
                        gd54xx->overlay.vzoom = val == 0 ? 256 : val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x33:
                        gd54xx->overlay.r1sz &= ~0xff;
                        gd54xx->overlay.r1sz |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x34:
                        gd54xx->overlay.r2sz &= ~0xff;
                        gd54xx->overlay.r2sz |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x35:
                        gd54xx->overlay.r2sdz &= ~0xff;
                        gd54xx->overlay.r2sdz |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x36:
                        gd54xx->overlay.r1sz &= 0xff;
                        gd54xx->overlay.r1sz |= (val << 8) & 0x300;
                        gd54xx->overlay.r2sz &= 0xff;
                        gd54xx->overlay.r2sz |= (val << 6) & 0x300;
                        gd54xx->overlay.r2sdz &= 0xff;
                        gd54xx->overlay.r2sdz |= (val << 4) & 0x300;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x37:
                        gd54xx->overlay.wvs &= ~0xff;
                        gd54xx->overlay.wvs |= val;
                        gd54xx_update_overlay(gd54xx); /* Beige: the height follows the start too */
                        break;
                    case 0x38:
                        gd54xx->overlay.wve &= ~0xff;
                        gd54xx->overlay.wve |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x39:
                        gd54xx->overlay.wvs &= 0xff;
                        gd54xx->overlay.wvs |= (val << 8) & 0x300;
                        gd54xx->overlay.wve &= 0xff;
                        gd54xx->overlay.wve |= (val << 6) & 0x300;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3a:
                        svga->overlay.addr &= ~0xff;
                        svga->overlay.addr |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3b:
                        svga->overlay.addr &= ~0xff00;
                        svga->overlay.addr |= val << 8;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3c:
                        svga->overlay.addr &= ~0x0f0000;
                        svga->overlay.addr |= (val << 16) & 0x0f0000;
                        svga->overlay.pitch &= ~0x100;
                        svga->overlay.pitch |= (val & 0x20) << 3;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3d:
                        svga->overlay.pitch &= ~0xff;
                        svga->overlay.pitch |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3e:
                        gd54xx->overlay.mode = (val >> 1) & 7;
                        svga->overlay.ena    = (val & 1) != 0;
                        gd54xx_update_overlay(gd54xx);
                        break;

                    /* Beige: the V-Port (5446) */
                    case 0x3f:
                        if (!(val & 0x02))
                            gd54xx->vport_irq = 0;
                        gd54xx_update_irqs(gd54xx);
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x5d:
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x58:
                    case 0x59:
                    case 0x5a:
                    case 0x5e:
                        gd54xx_vport_display(gd54xx);
                        break;

                    default:
                        break;
                }
                if (gd54xx->core) {
                    if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d))
                        gd54xx_core_start(gd54xx, 0);
                    else if ((svga->crtcreg > 0x18) && (svga->crtcreg < 0x20))
                        svga_recalctimings(svga);
                } else if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) |
                                                ((svga->crtc[0x1b] & 0x01) << 16);
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5420)
                            svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x04) << 15);
                        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) ||
                            (svga->crtc[0x27] >= CIRRUS_ID_CLGD5428))
                            svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x08) << 15);
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430)
                            svga->memaddr_latch |= ((svga->crtc[0x1d] & 0x80) << 12);
                        svga->memaddr_latch  += ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            if (ov_addr)
                gd54xx_vport_display(gd54xx);
            if (gd54xx->core) {
                /* CR1A bit 1: the last of a start address, and of a video window, whatever is written. */
                if (svga->crtcreg == 0x0d)
                    gd54xx_core_start(gd54xx, 1);
                else if (svga->crtcreg == 0x37)
                    gd54xx->shown.ov_new = 1;
                return;
            }
            break;

        default:
            break;
    }
    gd54xx_vga_out(gd54xx, addr, val);
    if (addr == 0x3c2)
        gd543x_recalc_mapping(gd54xx);
}

static uint8_t
gd54xx_in(uint16_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    uint8_t index;
    uint8_t ret = 0xff;
    int     uv;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    if ((gd54xx->ramdac.state == 5) && (addr != 0x3c6))
        gd54xx->ramdac.state = 0;

    switch (addr) {
        case 0x3c2:
            ret = gd54xx_vga_in(gd54xx, addr);
            ret |= gd54xx->vblank_irq > 0 ? 0x80 : 0x00;
            break;

        case 0x3c4:
            if (svga->seqregs[6] == 0x12) {
                ret = svga->seqaddr;
                if ((ret & 0x1e) == 0x10) {
                    if (ret & 1)
                        ret = ((svga->hwcursor.y & 7) << 5) | 0x11;
                    else
                        ret = ((svga->hwcursor.x & 7) << 5) | 0x10;
                }
            } else
                ret = svga->seqaddr;
            break;

        case 0x3c5:
            if ((svga->seqaddr == 2) && !gd54xx->unlocked)
                ret = gd54xx_vga_in(gd54xx, addr) & 0x0f;
            else if ((svga->seqaddr > 6) && !gd54xx->unlocked)
                ret = 0xff;
            else if (svga->seqaddr > 5) {
                ret = svga->seqregs[svga->seqaddr & 0x3f];
                switch (svga->seqaddr) {
                    case 6:
                        ret = svga->seqregs[6];
                        break;
                    case 0x08:
                        if (gd54xx->i2c) {
                            ret &= 0x7b;
                            if (i2c_gpio_get_scl(gd54xx->i2c))
                                ret |= 0x04;
                            if (i2c_gpio_get_sda(gd54xx->i2c))
                                ret |= 0x80;
                        }
                        break;
                    case 0x0a:
                        /* Scratch Pad 1 (Memory size for 5402/542x) */
                        ret = svga->seqregs[0x0a] & ~0x1a;
                        if (svga->crtc[0x27] == CIRRUS_ID_CLGD5402) {
                            if ((gd54xx->vram_size >> 10) == 512)
                                ret |= 0x01; /*512K of memory*/
                            else
                                ret &= 0xfe; /*256K of memory*/
                        } else if (svga->crtc[0x27] > CIRRUS_ID_CLGD5402) {
                            switch (gd54xx->vram_size >> 10) {
                                case 512:
                                    ret |= 0x08;
                                    break;
                                case 1024:
                                    ret |= 0x10;
                                    break;
                                case 2048:
                                    ret |= 0x18;
                                    break;

                                default:
                                    break;
                            }
                        }
                        break;
                    case 0x0b:
                    case 0x0c:
                    case 0x0d:
                    case 0x0e:
                        ret = gd54xx->vclk_n[svga->seqaddr - 0x0b];
                        break;
                    case 0x0f: /* DRAM control */
                        ret = svga->seqregs[0x0f] & ~0x98;
                        switch (gd54xx->vram_size >> 10) {
                            case 512:
                                ret |= 0x08; /* 16-bit DRAM data bus width */
                                break;
                            case 1024:
                                ret |= 0x10; /* 32-bit DRAM data bus width for 1M of memory */
                                break;
                            case 2048:
                                /*
                                   32-bit (Pre-5434)/64-bit (5434 and up) DRAM data bus width
                                   for 2M of memory
                                 */
                                ret |= 0x18;
                                break;
                            case 4096:
                                ret |= 0x98; /*64-bit (5434 and up) DRAM data bus width for 4M of memory*/
                                break;

                            default:
                                break;
                        }
                        break;
                    case 0x15: /*Scratch Pad 3 (Memory size for 543x)*/
                        ret = svga->seqregs[0x15] & ~0x0f;
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430) {
                            switch (gd54xx->vram_size >> 20) {
                                case 1:
                                    ret |= 0x02;
                                    break;
                                case 2:
                                    ret |= 0x03;
                                    break;
                                case 4:
                                    ret |= 0x04;
                                    break;

                                default:
                                    break;
                            }
                        }
                        break;
                    case 0x17:
                        ret = svga->seqregs[0x17] & ~(7 << 3);
                        if (svga->crtc[0x27] <= CIRRUS_ID_CLGD5429) {
                            if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5428) ||
                                (svga->crtc[0x27] == CIRRUS_ID_CLGD5426)) {
                                if (gd54xx->vlb)
                                    ret |= (CL_GD5428_SYSTEM_BUS_VESA << 3);
                                else if (gd54xx->mca)
                                    ret |= (CL_GD5428_SYSTEM_BUS_MCA << 3);
                                else
                                    ret |= (CL_GD5428_SYSTEM_BUS_ISA << 3);
                            } else {
                                if (gd54xx->vlb)
                                    ret |= (CL_GD5429_SYSTEM_BUS_VESA << 3);
                                else
                                    ret |= (CL_GD5429_SYSTEM_BUS_ISA << 3);
                            }
                        } else {
                            if (gd54xx->pci)
                                ret |= (CL_GD543X_SYSTEM_BUS_PCI << 3);
                            else if (gd54xx->vlb)
                                ret |= (CL_GD543X_SYSTEM_BUS_VESA << 3);
                            else
                                ret |= (CL_GD543X_SYSTEM_BUS_ISA << 3);
                        }
                        break;
                    case 0x18:
                        ret = svga->seqregs[0x18] & 0xfe;
                        break;
                    case 0x1b:
                    case 0x1c:
                    case 0x1d:
                    case 0x1e:
                        ret = gd54xx->vclk_d[svga->seqaddr - 0x1b];
                        break;

                    default:
                        break;
                }
                break;
            } else
                ret = gd54xx_vga_in(gd54xx, addr);
            break;
        case 0x3c6:
            if (!gd54xx->unlocked)
                ret = gd54xx_vga_in(gd54xx, addr);
            else if (gd54xx->ramdac.state >= 4) {
                /* CL-GD 5428 does not lock the register when it's read. */
                if (gd54xx_hdr_stays_open(svga))
                    gd54xx->ramdac.state = 5;
                else if (svga->crtc[0x27] != CIRRUS_ID_CLGD5428)
                    gd54xx->ramdac.state = 0;
                ret = gd54xx->ramdac.ctrl;
            } else {
                gd54xx->ramdac.state++;
                if (gd54xx->ramdac.state == 4)
                    ret = gd54xx->ramdac.ctrl;
                else
                    ret = gd54xx_vga_in(gd54xx, addr);
            }
            break;
        case 0x3c7:
        case 0x3c8:
            gd54xx->ramdac.state = 0;
            ret                  = gd54xx_vga_in(gd54xx, addr);
            break;
        case 0x3c9:
            gd54xx->ramdac.state = 0;
            if (gd54xx->core && !(svga->seqregs[0x12] & 2)) {
                ret = gd54xx_vga_in(gd54xx, addr);
                break;
            }
            svga->dac_status     = 3;
            index                = (svga->dac_addr - (gd54xx->core ? 0 : 1)) & 0xff;
            if (svga->seqregs[0x12] & 2)
                index &= 0x0f;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_pos++;
                    if (svga->seqregs[0x12] & 2)
                        ret = gd54xx->extpal[index].r & 0x3f;
                    else
                        ret = svga->vgapal[index].r & 0x3f;
                    break;
                case 1:
                    svga->dac_pos++;
                    if (svga->seqregs[0x12] & 2)
                        ret = gd54xx->extpal[index].g & 0x3f;
                    else
                        ret = svga->vgapal[index].g & 0x3f;
                    break;
                case 2:
                    svga->dac_pos  = 0;
                    svga->dac_addr = (svga->dac_addr + 1) & 255;
                    if (svga->seqregs[0x12] & 2)
                        ret = gd54xx->extpal[index].b & 0x3f;
                    else
                        ret = svga->vgapal[index].b & 0x3f;
                    break;

                default:
                    break;
            }
            break;
        case 0x3ce:
            ret = svga->gdcaddr & 0x3f;
            break;
        case 0x3cf:
            if (svga->gdcaddr >= 0x10) {
                if ((svga->gdcaddr > 8) && !gd54xx->unlocked)
                    ret = 0xff;
                else if (((svga->crtc[0x27] <= CIRRUS_ID_CLGD5422) ||
                          (svga->crtc[0x27] == CIRRUS_ID_CLGD5424)) &&
                         (svga->gdcaddr > 0x1f))
                    ret = 0xff;
                else
                    switch (svga->gdcaddr) {
                        case 0x10:
                            ret = gd543x_mmio_read(0xb8001, gd54xx);
                            break;
                        case 0x11:
                            ret = gd543x_mmio_read(0xb8005, gd54xx);
                            break;
                        case 0x12:
                            ret = gd543x_mmio_read(0xb8002, gd54xx);
                            break;
                        case 0x13:
                            ret = gd543x_mmio_read(0xb8006, gd54xx);
                            break;
                        case 0x14:
                            ret = gd543x_mmio_read(0xb8003, gd54xx);
                            break;
                        case 0x15:
                            ret = gd543x_mmio_read(0xb8007, gd54xx);
                            break;

                        /* Beige: the line being shown (5446 TRM 8.25-8.26, 5480 TRM 8.25-8.26). */
                        case 0x16:
                            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446)
                                ret = svga->vc & 0xff;
                            break;
                        case 0x17: /* bit 4: the V-Port interrupt (the 5480's CR62 is its second status) */
                            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446)
                                ret = (svga->gdcreg[0x17] & 0x6c) | ((svga->vc >> 8) & 0x03) |
                                      ((gd54xx->vin && gd54xx->vport_irq) ? 0x10 : 0x00);
                            break;
                        case 0x18: /* Beige: memory timing; the 5480's bit 5 doubles the DAC's clock */
                            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                                ret = svga->gdcreg[0x18] & 0xe8;
                            else if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                                ret = svga->gdcreg[0x18] & 0x7f;
                            else if (svga->crtc[0x27] == CIRRUS_ID_CLGD5430) /* and the 5440 */
                                ret = svga->gdcreg[0x18] & 0x03;
                            break;
                        case 0x19: /* GPIO timing */
                        case 0x1a: /* scratch pads 4 and 5 */
                        case 0x1b:
                            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446)
                                ret = svga->gdcreg[svga->gdcaddr];
                            break;
                        case 0x1c: /* chroma key, where there is a video window */
                        case 0x1d:
                        case 0x1e:
                        case 0x1f:
                            if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5440) || (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446))
                                ret = svga->gdcreg[svga->gdcaddr];
                            break;

                        case 0x20:
                            ret = gd543x_mmio_read(0xb8008, gd54xx);
                            break;
                        case 0x21:
                            ret = gd543x_mmio_read(0xb8009, gd54xx);
                            break;
                        case 0x22:
                            ret = gd543x_mmio_read(0xb800a, gd54xx);
                            break;
                        case 0x23:
                            ret = gd543x_mmio_read(0xb800b, gd54xx);
                            break;
                        case 0x24:
                            ret = gd543x_mmio_read(0xb800c, gd54xx);
                            break;
                        case 0x25:
                            ret = gd543x_mmio_read(0xb800d, gd54xx);
                            break;
                        case 0x26:
                            ret = gd543x_mmio_read(0xb800e, gd54xx);
                            break;
                        case 0x27:
                            ret = gd543x_mmio_read(0xb800f, gd54xx);
                            break;

                        case 0x28:
                            ret = gd543x_mmio_read(0xb8010, gd54xx);
                            break;
                        case 0x29:
                            ret = gd543x_mmio_read(0xb8011, gd54xx);
                            break;
                        case 0x2a:
                            ret = gd543x_mmio_read(0xb8012, gd54xx);
                            break;

                        case 0x2c:
                            ret = gd543x_mmio_read(0xb8014, gd54xx);
                            break;
                        case 0x2d:
                            ret = gd543x_mmio_read(0xb8015, gd54xx);
                            break;
                        case 0x2e:
                            ret = gd543x_mmio_read(0xb8016, gd54xx);
                            break;

                        case 0x2f:
                            ret = gd543x_mmio_read(0xb8017, gd54xx);
                            break;
                        case 0x30:
                            ret = gd543x_mmio_read(0xb8018, gd54xx);
                            break;

                        case 0x32:
                            ret = gd543x_mmio_read(0xb801a, gd54xx);
                            break;

                        case 0x33:
                            ret = gd543x_mmio_read(0xb801b, gd54xx);
                            break;

                        case 0x31:
                            ret = gd543x_mmio_read(0xb8040, gd54xx);
                            break;

                        case 0x34:
                            ret = gd543x_mmio_read(0xb801c, gd54xx);
                            break;

                        case 0x35:
                            ret = gd543x_mmio_read(0xb801d, gd54xx);
                            break;

                        case 0x38:
                            ret = gd543x_mmio_read(0xb8020, gd54xx);
                            break;

                        case 0x39:
                            ret = gd543x_mmio_read(0xb8021, gd54xx);
                            break;

                        case 0x2b: /* Beige: the 5480's command list, fill value, X-Y positions and clipping */
                        case 0x3a:
                        case 0x3b:
                            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                                ret = svga->gdcreg[svga->gdcaddr];
                            break;
                        case 0x40 ... 0x4f:
                            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                                ret = gd543x_mmio_read(0xb8028 + (svga->gdcaddr & 0x0f), gd54xx);
                            break;

                        case 0x3f:
                            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5446)
                                gd54xx->vportsync = !gd54xx->vportsync;

                            ret = gd54xx->vportsync ? 0x80 : 0x00;
                            break;

                        default:
                            break;
                    }
            } else {
                if ((svga->gdcaddr < 2) && !gd54xx->unlocked)
                    ret = (svga->gdcreg[svga->gdcaddr] & 0x0f);
                else {
                    if (svga->gdcaddr == 0)
                        ret = gd543x_mmio_read(0xb8000, gd54xx);
                    else if (svga->gdcaddr == 1)
                        ret = gd543x_mmio_read(0xb8004, gd54xx);
                    else
                        ret = svga->gdcreg[svga->gdcaddr];
                }
            }
            break;
        case 0x3d4:
            ret = svga->crtcreg;
            break;
        case 0x3d5:
            ret = svga->crtc[svga->crtcreg];
            uv  = gd54xx_uv_reg(gd54xx, svga->crtcreg);
            if (((svga->crtcreg == 0x19) || (svga->crtcreg == 0x1a) ||
                (svga->crtcreg == 0x1b) || (svga->crtcreg == 0x1d) ||
                (svga->crtcreg == 0x25) || (svga->crtcreg == 0x27)) &&
                !gd54xx->unlocked)
                ret = 0xff;
            else if (uv >= 0) {
                ret = gd54xx->uv_regs[uv];
                if (svga->crtcreg == 0x3c)
                    ret |= svga->crtc[0x3c] & 0xf0;
                else if (svga->crtcreg == 0x63)
                    ret |= svga->crtc[0x63] & 0x0f;
            } else
                switch (svga->crtcreg) {
                    case 0x22: /*Graphics Data Latches Readback Register*/
                        /*Should this be & 7 if 8 byte latch is enabled? */
                        ret = svga->latch.b[svga->gdcreg[4] & 3];
                        break;
                    case 0x24: /*Attribute controller toggle readback (R)*/
                        ret = svga->attrff << 7;
                        break;
                    case 0x25: /* Part ID */
                        if (svga->crtc[0x27] == CIRRUS_ID_CLGD5434)
                            ret = 0xb0;
                        else if (svga->crtc[0x27] == CIRRUS_ID_CLGD5446) /* Beige: 21h is the first chips', with another PCI ID */
                            ret = gd54xx->rev_b ? 0x23 : 0x22;
                        break;
                    case 0x3f: /* Beige: VREF state, field ID, current capture buffer */
                        if (gd54xx->vin)
                            ret = (ret & 0x3b) | ((tsc < gd54xx->vref_end) ? 0x80 : 0x00) |
                                  (gd54xx->vport_odd ? 0x40 : 0x00) | (gd54xx->vport_cap1 ? 0x04 : 0x00);
                        break;
                    case 0x26: /*Attribute controller index readback (R)*/
                        ret = svga->attraddr & 0x3f;
                        break;
                    case 0x27:                  /*ID*/
                        ret = svga->crtc[0x27]; /*GD542x/GD543x*/
                        break;
                    case 0x28: /*Class ID*/
                        /* NP2kai's MELCO WSN and I-O DATA GA-98NB return 03h. */
                        if ((gd54xx->pc98.vendor != PC98_CL_NEC) &&
                            (svga->crtc[0x27] == CIRRUS_ID_CLGD5434))
                            ret = 0x03;
                        else if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5430) ||
                            (svga->crtc[0x27] == CIRRUS_ID_CLGD5440))
                            ret = 0xff; /*Standard CL-GD5430/40*/
                        break;

                    default:
                        break;
                }
            break;
        default:
            ret = gd54xx_vga_in(gd54xx, addr);
            break;
    }

    return ret;
}

static void
gd54xx_recalc_banking(gd54xx_t *gd54xx)
{
    svga_t *svga = &gd54xx->svga;

    if (!gd54xx_is_5422(svga)) {
        svga->extra_banks[0] = (svga->gdcreg[0x09] & 0x7f) << 12;

        if (svga->gdcreg[0x0b] & CIRRUS_BANKING_DUAL)
            svga->extra_banks[1] = (svga->gdcreg[0x0a] & 0x7f) << 12;
        else
            svga->extra_banks[1] = svga->extra_banks[0] + 0x8000;
    } else {
        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) && (svga->crtc[0x27] != CIRRUS_ID_CLGD5424) &&
            (svga->gdcreg[0x0b] & CIRRUS_BANKING_GRANULARITY_16K))
            svga->extra_banks[0] = svga->gdcreg[0x09] << 14;
        else
            svga->extra_banks[0] = svga->gdcreg[0x09] << 12;

        if (svga->gdcreg[0x0b] & CIRRUS_BANKING_DUAL) {
            if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) && (svga->crtc[0x27] != CIRRUS_ID_CLGD5424) &&
                (svga->gdcreg[0x0b] & CIRRUS_BANKING_GRANULARITY_16K))
                svga->extra_banks[1] = svga->gdcreg[0x0a] << 14;
            else
                svga->extra_banks[1] = svga->gdcreg[0x0a] << 12;
        } else
            svga->extra_banks[1] = svga->extra_banks[0] + 0x8000;
    }
}

static uint32_t
pc98_wab_window_base(uint8_t window)
{
    switch (window) {
        case 0x10:
            return 0x0b0000;
        case 0x80:
            return 0xf20000;
        case 0xa0:
            return 0xf00000;
        case 0xc0:
            return 0xf60000;
        case 0xe0:
            return 0xf40000;
        default:
            return 0;
    }
}

/* Beige: the 5480 and revision B of the 5446 claim 32 MB of PCI memory, the second 16 MB for the
   CPU's data of a blit, and 4 KB more for the VGA and BitBLT registers. */
static int
gd54xx_has_32m(const gd54xx_t *gd54xx)
{
    return (gd54xx->svga.crtc[0x27] == CIRRUS_ID_CLGD5480) || gd54xx->rev_b;
}

static void
gd543x_recalc_mapping(gd54xx_t *gd54xx)
{
    svga_t  *svga = &gd54xx->svga;
    xga_t   *xga  = (xga_t *) svga->xga;
    uint32_t base;
    uint32_t size;

    gd54xx->aperture_mask = 0x00;

    if (gd54xx->pc98.vendor != PC98_CL_NEC) {
        pc98_cbus_recalc_mapping(gd54xx);
        return;
    }

    /* MISC[1] enables display-memory accesses on all GD54xx adapters. */
    if (!(svga->miscout & 0x02) ||
        (gd54xx->pci && !(gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&gd54xx->linear_mapping);
        mem_mapping_disable(&gd54xx->mmio_mapping);
        mem_mapping_disable(&gd54xx->aperture2_mapping);
        return;
    }

    if (gd54xx->pc98.present) {
        base = pc98_wab_window_base(gd54xx->pc98.window);
        svga->banked_mask = 0xffff;
        if (base)
            mem_mapping_set_addr(&svga->mapping, base, 0x10000);
        else
            mem_mapping_disable(&svga->mapping);

        mem_mapping_disable(&gd54xx->mmio_mapping);
        mem_mapping_disable(&gd54xx->aperture2_mapping);

        /* A built-in GD5430 also decodes a 4 MB linear aperture at the 16 MB
           boundary FAAh/FABh register 2 selects. The B3 board exposes only the
           banked C-Bus window. */
        base = 0;
        if (gd54xx->pc98.builtin && (gd54xx->pc98.linear != 0x00) && (gd54xx->pc98.linear != 0xff))
            base = (uint32_t) gd54xx->pc98.linear << 24;
        if (base) {
            gd54xx->linear_mask = 0x003fffff;
            mem_mapping_set_addr(&gd54xx->linear_mapping, base, 4 * 1024 * 1024);
        } else
            mem_mapping_disable(&gd54xx->linear_mapping);
        return;
    }

    gd54xx->mmio_vram_overlap = 0;

    if (!gd54xx_is_5422(svga) || !(svga->seqregs[0x07] & 0xf0) ||
        !(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        mem_mapping_disable(&gd54xx->linear_mapping);
        mem_mapping_disable(&gd54xx->aperture2_mapping);
        switch (svga->gdcreg[6] & 0x0c) {
            case 0x0: /*128k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x4: /*64k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                if (xga_active && (svga->xga != NULL)) {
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
                svga->banked_mask         = 0x7fff;
                gd54xx->mmio_vram_overlap = 1;
                break;

            default:
                break;
        }

        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5429) && (svga->seqregs[0x17] & CIRRUS_MMIO_ENABLE) &&
            (svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
            if (gd54xx->mmio_vram_overlap) {
                mem_mapping_disable(&svga->mapping);
                mem_mapping_set_addr(&gd54xx->mmio_mapping, 0xb8000, 0x08000);
            } else
                mem_mapping_set_addr(&gd54xx->mmio_mapping, 0xb8000, 0x00100);
        } else
            mem_mapping_disable(&gd54xx->mmio_mapping);
    } else {
        if ((svga->crtc[0x27] <= CIRRUS_ID_CLGD5429) ||
            (!gd54xx->pci && !gd54xx->vlb)) {
            if (svga->gdcreg[0x0b] & CIRRUS_BANKING_GRANULARITY_16K) {
                base = (svga->seqregs[0x07] & 0xf0) << 16;
                size = 1 * 1024 * 1024;
            } else {
                base = (svga->seqregs[0x07] & 0xe0) << 16;
                size = 2 * 1024 * 1024;
            }
            gd54xx->linear_mask = size - 1;
        } else if (gd54xx->pci) {
            base = gd54xx->lfb_base;
            if (gd54xx_has_32m(gd54xx))
                size = 32 * 1024 * 1024;
            else if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                size = 16 * 1024 * 1024;
            else
                size = 4 * 1024 * 1024;
        } else { /*VLB/ISA/MCA*/
            if (gd54xx->vlb_lfb_base != 0x00000000)
                base = gd54xx->vlb_lfb_base;
            else
                base = 128 * 1024 * 1024;
            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                size = 16 * 1024 * 1024;
            else
                size = 4 * 1024 * 1024;
        }

        if (size >= (4 * 1024 * 1024))
            gd54xx->linear_mask = 0x003fffff;
        if (size >= (16 * 1024 * 1024))
            gd54xx->aperture_mask = 0x03;

        mem_mapping_disable(&svga->mapping);
        mem_mapping_set_addr(&gd54xx->linear_mapping, base, size);
        if ((svga->seqregs[0x17] & CIRRUS_MMIO_ENABLE) &&
            (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)) {
            if (svga->seqregs[0x17] & CIRRUS_MMIO_USE_PCIADDR)
                /* MMIO is handled in the linear read/write functions */
                mem_mapping_disable(&gd54xx->mmio_mapping);
            else
                mem_mapping_set_addr(&gd54xx->mmio_mapping, 0xb8000, 0x00100);
        } else
            mem_mapping_disable(&gd54xx->mmio_mapping);

        if (gd54xx->rev_b) {
            if (gd54xx_aperture2_enabled(gd54xx))
                mem_mapping_set_addr(&gd54xx->aperture2_mapping, base + 0x1000000, 0x1000000);
            else
                mem_mapping_disable(&gd54xx->aperture2_mapping);
        } else if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5436) &&
            (gd54xx->blt.status & CIRRUS_BLT_APERTURE2) &&
            ((gd54xx->blt.mode & (CIRRUS_BLTMODE_COLOREXPAND | CIRRUS_BLTMODE_MEMSYSSRC)) ==
             (CIRRUS_BLTMODE_COLOREXPAND | CIRRUS_BLTMODE_MEMSYSSRC))) {
            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                mem_mapping_set_addr(&gd54xx->aperture2_mapping,
                                     gd54xx->lfb_base + 16777216, 16777216);
            else
                mem_mapping_set_addr(&gd54xx->aperture2_mapping, 0xbc000, 0x04000);
        } else
            mem_mapping_disable(&gd54xx->aperture2_mapping);
    }
}

static void
gd54xx_recalctimings(svga_t *svga)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    uint8_t         clocksel;
    uint8_t         rdmask;
    uint8_t         m = 0;
    int             d = 0;
    int             n = 0;

    if (svga->crtc[0x27] != CIRRUS_ID_CLGD5480) {
        svga->hblankstart = svga->crtc[2];

        if (svga->crtc[0x1b] & ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5424) ? 0xa0 : 0x20)) {
            /*
               Special blanking mode: the blank start and end become components
               of the window generator, and the actual blanking comes from the
               display enable signal.

               This means blanking during overscan, we already calculate it that
               way, so just use the same calculation and force otvercan to 0.
             */
            svga->hblank_end_val = (svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00) |
                                   (((svga->crtc[0x1a] >> 4) & 3) << 6);

            svga->hblank_end_mask = 0x000000ff;

            if (svga->crtc[0x1b] & 0x20) {
                svga->hblankstart = svga->crtc[1]/* + ((svga->crtc[3] >> 5) & 3) + 1*/;
                svga->hblank_end_val = svga->htotal - 1 /* + ((svga->crtc[3] >> 5) & 3)*/;

                /* In this mode, the dots per clock are always 8 or 16, never 9 or 18. */
                if (!svga->scrblank && svga->attr_palette_enable)
                    svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;

                svga->monitor->mon_overscan_y = 0;
                svga->monitor->mon_overscan_x = 0;

                /* Also make sure vertical blanking starts on display end. */
                svga->vblankstart = svga->dispend;
            }
        }
    } else
        svga->hoverride = 1;

    /* The GD5401's BIOS ends the horizontal blanking where the character counter
       wraps in its 800-dot modes (total 128, blanking end 0). The blanking is over
       by the line's first character then, which svga.c would count as blanked and
       take off the display: 792 dots instead of 800. */
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5401) && ((svga->hblank_end_val & 0x3f) == (svga->htotal & 0x3f)) &&
        (svga->hblankstart < svga->htotal))
        svga->hblank_end_val = (svga->htotal - 1) & 0x3f;

    svga->rowoffset = (svga->crtc[0x13]) | (((int) (uint32_t) (svga->crtc[0x1b] & 0x10)) << 4);

    svga->interlace = (svga->crtc[0x1a] & 0x01);

    if (!svga->scrblank && svga->attr_palette_enable) {
        if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) /*Text mode*/
            svga->interlace = 0;
    }

    clocksel = (svga->miscout >> 2) & 3;

    if (!gd54xx->vclk_n[clocksel] || !gd54xx->vclk_d[clocksel])
        svga->clock = (cpuclock * (float) (1ULL << 32)) /
                      ((svga->miscout & 0xc) ? 28322000.0 : 25175000.0);
    else {
        n    = gd54xx->vclk_n[clocksel] & 0x7f;
        d    = (gd54xx->vclk_d[clocksel] & 0x3e) >> 1;
        m    = gd54xx->vclk_d[clocksel] & 0x01 ? 2 : 1;
        float   freq = (14318184.0F * ((float) n / ((float) d * m)));
        if (gd54xx_is_5422(svga)) {
            switch (svga->seqregs[0x07] & (gd54xx_is_5434(svga) ? 0xe : 6)) {
                /* VCLK is the byte rate here; from the 5436 on, always the pixel rate. */
                case 2:
                    if (svga->crtc[0x27] < CIRRUS_ID_CLGD5436)
                        freq /= 2.0F;
                    break;
                case 4:
                    if (svga->crtc[0x27] < CIRRUS_ID_CLGD5436)
                        freq /= 3.0F;
                    break;
                default:
                    break;
            }
        }
        svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;
    }

    /* A 320-pixel mode on 400 lines or more is made twice as wide by svga_recalctimings(). */
    svga->bpp = 8;
    svga->map8 = svga->pallook;
    if (svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) {
        svga->render = svga_render_8bpp_highres;
    } else if (svga->gdcreg[5] & 0x40)
        svga->render = svga_render_8bpp_lowres;

    svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) |
                            ((svga->crtc[0x1b] & 0x01) << 16);
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5420)
        svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x04) << 15);
    if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) ||
        (svga->crtc[0x27] >= CIRRUS_ID_CLGD5428))
        svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x08) << 15);
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430)
        svga->memaddr_latch |= ((svga->crtc[0x1d] & 0x80) << 12);

    svga->memaddr_latch  += ((svga->crtc[8] & 0x60) >> 5);

    if (gd54xx->ramdac.ctrl & 0x80) {
        if (gd54xx->ramdac.ctrl & 0x40) {
            if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5428) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5426))
                rdmask = 0x0f;
            else
                rdmask = 0x07;

            switch (gd54xx->ramdac.ctrl & rdmask) {
                case 0:
                    svga->bpp = 15;
                    if (gd54xx->ramdac.ctrl & 0x10)
                        svga->render = svga_render_15bpp_mix_highres;
                    else
                        svga->render = svga_render_15bpp_highres;
                    break;

                case 1:
                    svga->bpp = 16;
                    svga->render = svga_render_16bpp_highres;
                    break;

                case 5:
                    if (gd54xx_is_5434(svga) && (svga->seqregs[0x07] & CIRRUS_SR7_BPP_32)) {
                        svga->bpp = 32;
                        svga->render = svga_render_32bpp_highres;
                        if (svga->crtc[0x27] < CIRRUS_ID_CLGD5436) {
                            svga->rowoffset *= 2;
                        }
                    } else {
                        svga->bpp = 24;
                        svga->render = svga_render_24bpp_highres;
                    }
                    break;

                case 8:
                    svga->bpp  = 8;
                    svga->map8 = video_8togs;
                    svga->render = svga_render_8bpp_highres;
                    break;

                case 9:
                    svga->bpp  = 8;
                    svga->map8 = video_8to32;
                    svga->render = svga_render_8bpp_highres;
                    break;

                case 0xf:
                    switch (svga->seqregs[0x07] & CIRRUS_SR7_BPP_MASK) {
                        case CIRRUS_SR7_BPP_32:
                            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430) {
                                svga->bpp = 32;
                                svga->render = svga_render_32bpp_highres;
                                svga->rowoffset *= 2;
                            }
                            break;

                        case CIRRUS_SR7_BPP_24:
                            svga->bpp = 24;
                            svga->render = svga_render_24bpp_highres;
                            break;

                        case CIRRUS_SR7_BPP_16:
                            if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5428) ||
                                (svga->crtc[0x27] == CIRRUS_ID_CLGD5426)) {
                                svga->bpp = 16;
                                svga->render = svga_render_16bpp_highres;
                            }
                            break;

                        case CIRRUS_SR7_BPP_16_DOUBLEVCLK:
                            svga->bpp = 16;
                            svga->render = svga_render_16bpp_highres;
                            break;

                        case CIRRUS_SR7_BPP_8:
                            svga->bpp = 8;
                            svga->render = svga_render_8bpp_highres;
                            break;

                        default:
                            break;
                    }
                    break;

                default:
                    break;
            }
        } else {
            svga->bpp = 15;
            if (gd54xx->ramdac.ctrl & 0x10)
                svga->render = svga_render_15bpp_mix_highres;
            else
                svga->render = svga_render_15bpp_highres;
        }
    }

    svga->vram_display_mask = (svga->crtc[0x1b] & 0x02) ? gd54xx->vram_mask : 0x3ffff;

    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430)
        svga->htotal += ((svga->crtc[0x1c] >> 3) & 0x07);

    if (!(svga->gdcreg[6] & 0x01) && !(svga->attrregs[0x10] & 0x01)) { /*Text mode*/
        if (svga->seqregs[1] & 8)
            svga->render = svga_render_text_40;
        else
            svga->render = svga_render_text_80;
    } else {
        if (svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) {
            switch (svga->seqregs[0x07] & (gd54xx_is_5434(svga) ? 0xe : 6)) {
                case 4:
                    if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                        if (svga->bpp == 24) {
                            if (svga->dispend == 1024) {
                                svga->clock /= 2.0;
                            }
                        }
                    }
                    break;
                case 6:
                    /*
                       Clock-doubled 8 bpp mode, used for pixel rates above ~85 MHz:
                       the sequencer uses the 16-bit data path with the palette DAC in
                       8 bpp mode, VCLK is programmed to half the pixel rate and the DAC
                       unpacks two pixels per VCLK, so each character clock is 16 pixels
                       wide and the CRTC horizontal timings are programmed halved.
                     */
                    if (gd54xx_is_5434(svga) && (svga->bpp == 8)) {
                        svga->render = svga_render_8bpp_highres;
                        svga->hdisp <<= 1;
                        svga->dots_per_clock <<= 1;
                    }
                    break;
                default:
                    break;
            }
        }
    }

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga->extra_banks[0] = 0;
        svga->extra_banks[1] = 0x8000;
    }
}

static void
gd54xx_hwcursor_draw(svga_t *svga, int displine)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    int             comb;
    int             b0;
    int             b1;
    uint8_t         dat[2];
    int             offset  = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    int             pitch   = (svga->hwcursor.cur_xsize == 64) ? 16 : 4;
    uint32_t        bgcol   = gd54xx->extpallook[0x00];
    uint32_t        fgcol   = gd54xx->extpallook[0x0f];

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += pitch;

    for (int x = 0; x < svga->hwcursor.cur_xsize; x += 8) {
        dat[0] = svga->vram[svga->hwcursor_latch.addr & gd54xx->vram_mask];
        if (svga->hwcursor.cur_xsize == 64)
            dat[1] = svga->vram[(svga->hwcursor_latch.addr + 0x08) & gd54xx->vram_mask];
        else
            dat[1] = svga->vram[(svga->hwcursor_latch.addr + 0x80) & gd54xx->vram_mask];
        for (uint8_t xx = 0; xx < 8; xx++) {
            b0   = (dat[0] >> (7 - xx)) & 1;
            b1   = (dat[1] >> (7 - xx)) & 1;
            comb = (b1 | (b0 << 1));
            if (offset >= svga->hwcursor_latch.x) {
                switch (comb) {
                    case 0:
                        /* The original screen pixel is shown (invisible cursor) */
                        break;
                    case 1:
                        /* The pixel is shown in the cursor background color */
                        (svga->monitor->target_buffer->line[displine])[offset + svga->x_add] = bgcol;
                        break;
                    case 2:
                        /* The pixel is shown as the inverse of the original screen pixel
                           (XOR cursor) */
                        (svga->monitor->target_buffer->line[displine])[offset + svga->x_add] ^= 0xffffff;
                        break;
                    case 3:
                        /* The pixel is shown in the cursor foreground color */
                        (svga->monitor->target_buffer->line[displine])[offset + svga->x_add] = fgcol;
                        break;

                    default:
                        break;
                }
            }

            offset++;
        }
        svga->hwcursor_latch.addr++;
    }

    if (svga->hwcursor.cur_xsize == 64)
        svga->hwcursor_latch.addr += 8;

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += pitch;
}

static void
gd54xx_rop(gd54xx_t *gd54xx, uint8_t *res, uint8_t *dst, const uint8_t *src)
{
    switch (gd54xx->blt.rop) {
        case 0x00:
            *res = 0x00;
            break;
        case 0x05:
            *res = *src & *dst;
            break;
        case 0x06:
            *res = *dst;
            break;
        case 0x09:
            *res = *src & ~*dst;
            break;
        case 0x0b:
            *res = ~*dst;
            break;
        case 0x0d:
            *res = *src;
            break;
        case 0x0e:
            *res = 0xff;
            break;
        case 0x50:
            *res = ~*src & *dst;
            break;
        case 0x59:
            *res = *src ^ *dst;
            break;
        case 0x6d:
            *res = *src | *dst;
            break;
        case 0x90:
            *res = ~(*src | *dst);
            break;
        case 0x95:
            *res = ~(*src ^ *dst);
            break;
        case 0xad:
            *res = *src | ~*dst;
            break;
        case 0xd0:
            *res = ~*src;
            break;
        case 0xd6:
            *res = ~*src | *dst;
            break;
        case 0xda:
            *res = ~(*src & *dst);
            break;

        default:
            break;
    }
}

static uint8_t
gd54xx_get_aperture(gd54xx_t *gd54xx, uint32_t addr)
{
    uint32_t ap = addr >> 22;
    return (uint8_t) (ap & gd54xx->aperture_mask);
}

static uint32_t
gd54xx_mem_sys_pos_adj(gd54xx_t *gd54xx, uint8_t ap, uint32_t pos)
{
    uint32_t ret = pos;

    /*
       Apertures 1 and 2 swap the byte lanes (16-bit and 32-bit swap
       respectively). That is a property of the memory window itself, so it
       applies to the blitter's system source data regardless of the color
       expansion granularity - the Windows 3.1x driver feeds dword granularity
       color expands through aperture 2 and byte granularity ones through
       aperture 1.
    */
    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
        switch (ap) {
            case 1:
                ret ^= 1;
                break;
            case 2:
                ret ^= 3;
                break;
        }
    }

    return ret;
}

static uint8_t
gd54xx_mem_sys_dest_read(gd54xx_t *gd54xx, uint8_t ap)
{
    uint32_t adj_pos = gd54xx_mem_sys_pos_adj(gd54xx, ap, gd54xx->blt.msd_buf_pos);
    uint8_t ret = 0xff;

    if (gd54xx->blt.msd_buf_cnt != 0) {
        ret = gd54xx->blt.msd_buf[adj_pos];

        gd54xx->blt.msd_buf_pos++;
        gd54xx->blt.msd_buf_cnt--;

        if (gd54xx->blt.msd_buf_cnt == 0) {
            if (gd54xx->countminusone == 1) {
                gd54xx->blt.msd_buf_pos = 0;
                if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
                    !(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_DWORDGRANULARITY))
                    gd54xx_start_blit(0xff, 8, gd54xx, &gd54xx->svga);
                else
                    gd54xx_start_blit(0xffffffff, 32, gd54xx, &gd54xx->svga);
            } else
                gd54xx_reset_blit(gd54xx); /* End of blit, do no more. */
        }
    }

    return ret;
}

static void
gd54xx_mem_sys_src_write(gd54xx_t *gd54xx, uint8_t val, uint8_t ap)
{
    uint32_t adj_pos = gd54xx_mem_sys_pos_adj(gd54xx, ap, gd54xx->blt.sys_cnt);

    gd54xx->blt.sys_src32 &= ~(0xff << (adj_pos << 3));
    gd54xx->blt.sys_src32 |= (val << (adj_pos << 3));
    gd54xx->blt.sys_cnt = (gd54xx->blt.sys_cnt + 1) & 3;

    if (gd54xx->blt.sys_cnt == 0) {
        if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
            !(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_DWORDGRANULARITY)) {
            for (uint8_t i = 0; i < 32; i += 8)
                gd54xx_start_blit((gd54xx->blt.sys_src32 >> i) & 0xff, 8, gd54xx, &gd54xx->svga);
        } else
            gd54xx_start_blit(gd54xx->blt.sys_src32, 32, gd54xx, &gd54xx->svga);
    }
}

static void
gd54xx_write_modes45(svga_t *svga, uint8_t val, uint32_t addr)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    uint32_t i;
    uint32_t j;

    switch (svga->writemode) {
        case 4:
            if (svga->adv_flags & FLAG_ADDR_BY16) {
                addr &= svga->decode_mask;
                if (addr >= svga->vram_max)
                    return;

                for (i = 0; i < 8; i++) {
                    if (val & svga->seqregs[2] & (0x80 >> i)) {
                        svga->vram[addr + (i << 1)]     = svga->gdcreg[1];
                        svga->vram[addr + (i << 1) + 1] = svga->gdcreg[0x11];
                    }
                }
            } else {
                addr <<= 1;
                addr &= svga->decode_mask;
                if (addr >= svga->vram_max)
                    return;

                for (i = 0; i < 8; i++) {
                    if (val & svga->seqregs[2] & (0x80 >> i))
                        svga->vram[addr + i] = svga->gdcreg[1];
                }
            }
            break;

        case 5:
            if (svga->adv_flags & FLAG_ADDR_BY16) {
                addr &= svga->decode_mask;
                if (addr >= svga->vram_max)
                    return;

                for (i = 0; i < 8; i++) {
                    j = (0x80 >> i);
                    if (svga->seqregs[2] & j) {
                        svga->vram[addr + (i << 1)]     = (val & j) ?
                                                              svga->gdcreg[1] : svga->gdcreg[0];
                        svga->vram[addr + (i << 1) + 1] = (val & j) ?
                                                              svga->gdcreg[0x11] : svga->gdcreg[0x10];
                    }
                }
            } else {
                addr <<= 1;
                addr &= svga->decode_mask;
                if (addr >= svga->vram_max)
                    return;

                for (i = 0; i < 8; i++) {
                    j = (0x80 >> i);
                    if (svga->seqregs[2] & j)
                        svga->vram[addr + i] = (val & j) ? svga->gdcreg[1] : svga->gdcreg[0];
                }
            }
            break;

        default:
            break;
    }

    gd54xx_mark(gd54xx, addr);
    gd54xx_mark(gd54xx, addr + 8);
}

/* SR07 bits 3-1: the bytes of memory a character clock shows, and the VCLKs it takes. */
static int
gd54xx_core_char(const gd54xx_t *gd54xx, int *vclks)
{
    const svga_t *svga = &gd54xx->svga;
    const uint8_t id   = svga->crtc[0x27];
    const int     code = (svga->seqregs[0x07] >> 1) & 7;

    *vclks = 8;
    if (id < CIRRUS_ID_CLGD5422)
        return 8;
    if (id >= CIRRUS_ID_CLGD5436) /* VCLK is the pixel rate */
        return (code == 4) ? 32 : ((code == 2) ? 24 : (((code == 1) || (code == 3)) ? 16 : 8));
    if ((id == CIRRUS_ID_CLGD5434) && (code == 4))
        return 32;
    switch (code & 3) {
        case 1: /* VCLK is the byte rate */
            *vclks = 16;
            return 16;
        case 2:
            *vclks = 24;
            return 24;
        case 3:
            return ((id >= CIRRUS_ID_CLGD5426) && (id != CIRRUS_ID_CLGD5424)) ? 16 : 8;
        default:
            return 8;
    }
}

/* The Hidden DAC register: 0 the palette, 8 8 bits of grey or 3-3-2, 15, 16, 24 and 32 bits,
   -1 the DAC switched off. n: the bytes a character takes, for the 24 and 32 bit pixels. */
static int
gd54xx_core_dac(const gd54xx_t *gd54xx, int n)
{
    const uint8_t id   = gd54xx->svga.crtc[0x27];
    const uint8_t ctrl = gd54xx->ramdac.ctrl;

    if (!(ctrl & 0x80))
        return 0;
    if (!(ctrl & 0x40))
        return 15;
    switch (ctrl & (((id >= CIRRUS_ID_CLGD5426) && (id != CIRRUS_ID_CLGD5424)) ? 0x0f : 0x07)) {
        case 0x00:
            return 15;
        case 0x01:
            return 16;
        case 0x05:
            return (n == 32) ? 32 : 24;
        case 0x06:
        case 0x07:
            return -1;
        case 0x08:
        case 0x09:
            return 8;
        case 0x0f: /* not in the manuals: by what the sequencer sends */
            return (n == 32) ? 32 : ((n == 24) ? 24 : ((n == 16) ? 16 : 0));
        default:
            return 0;
    }
}

/* Does the DAC take two pixels a VCLK? */
static inline int
gd54xx_core_doubled(int n, int dac)
{
    return n >= (16 * ((dac <= 8) ? 1 : ((dac + 1) >> 3)));
}

/* Does the DAC show the 24 bit pixels' bytes one by one? SR07's "clock / 3" sends a byte a VCLK
   (542x manual, SR7), 24 a character, and a DAC left in its palette mode takes each for a pixel.
   It is so on the Imagine 128s with a GD5424 for their VGA, whose BIOS sets VESA mode 10Fh: the
   picture passes through the TVP3025's or RGB526's 8 bit VGA port, which knows the palette only
   (TVP3020 manual, 2.4.2), and the Hidden DAC register is out of the BIOS's reach. */
static inline int
gd54xx_core_bytes(int vclks, int dac)
{
    return (vclks == 24) && (dac >= 0) && (dac <= 8);
}

static inline int
gd54xx_core_svga_mode(const svga_t *svga)
{
    return (svga->gdcreg[0x06] & 0x01) && (svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA);
}

static double
gd54xx_core_clock(svga_t *svga, int sel)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    const uint8_t   id     = svga->crtc[0x27];
    const uint8_t   sr1f   = svga->seqregs[0x1f];
    const int       n      = gd54xx->vclk_n[sel] & 0x7f;
    const int       d      = (gd54xx->vclk_d[sel] >> 1) & ((id >= CIRRUS_ID_CLGD5446) ? 0x7f : 0x1f);
    double          hz;

    if (id == CIRRUS_ID_CLGD5401) {
        /* Four fixed clocks (AVGA1 data sheet, page 63). */
        static const double fixed[4] = { 25057000.0, 28189000.0, 41164000.0, 35795000.0 };

        hz = fixed[sel & 3];
    } else if ((id >= CIRRUS_ID_CLGD5420) && (sr1f & 0x40) && (sr1f & 0x3f))
        hz = (14318181.8 / 8.0) * (double) (sr1f & 0x3f) / ((gd54xx->vclk_d[3] & 0x01) ? 2.0 : 1.0); /* VCLK from MCLK */
    else if (!n || !d)
        hz = sel ? 28322000.0 : 25175000.0;
    else
        hz = 14318181.8 * (double) n / (double) (d * ((gd54xx->vclk_d[sel] & 0x01) ? 2 : 1));

    if (gd54xx_core_svga_mode(svga)) {
        int       vclks;
        const int bytes = gd54xx_core_char(gd54xx, &vclks);

        const int dac   = gd54xx_core_dac(gd54xx, bytes);

        /* Eight pixels a character, or sixteen; or a VCLK each. */
        if (!gd54xx_core_bytes(vclks, dac))
            hz = hz * (gd54xx_core_doubled(bytes, dac) ? 16.0 : 8.0) / (double) vclks;
    }
    return hz;
}

/* CR1A bit 1: a new start address waits for a write to CR0D, its last part. The core takes
   CR0C and CR0D at each vertical sync, so it is given what those lack. */
static void
gd54xx_core_start(gd54xx_t *gd54xx, int last)
{
    const svga_t  *svga = &gd54xx->svga;
    const uint8_t *cr   = svga->crtc;
    const uint8_t  id   = cr[0x27];
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    uint32_t       hi   = (uint32_t) (cr[0x1b] & 0x01) << 16;
    uint32_t       ma;

    if (id >= CIRRUS_ID_CLGD5420)
        hi |= (uint32_t) (cr[0x1b] & 0x04) << 15;
    if ((id >= CIRRUS_ID_CLGD5426) && (id != CIRRUS_ID_CLGD5424))
        hi |= (uint32_t) (cr[0x1b] & 0x08) << 15;
    if (id >= CIRRUS_ID_CLGD5430)
        hi |= (uint32_t) (cr[0x1d] & 0x80) << 12;
    ma = hi | ((uint32_t) cr[0x0c] << 8) | cr[0x0d];

    if (last || !(cr[0x1a] & 0x02))
        gd54xx->start_held = ma;
    c->ext.start_hi  = hi;
    c->ext.start_add = (int) gd54xx->start_held - (int) ma;
}

/* SR12 bit 7: the border's colour is entry 2 of the extended palette, not AR11's. */
static int
gd54xx_core_own_border(const svga_t *svga)
{
    return (svga->seqregs[0x12] & 0x80) && (svga->crtc[0x27] > CIRRUS_ID_CLGD5422);
}

static void
gd54xx_core_timing(svga_t *svga)
{
    gd54xx_t      *gd54xx = (gd54xx_t *) svga->priv;
    vgacore_t     *c      = (vgacore_t *) svga->vgacore;
    const uint8_t *cr     = svga->crtc;
    const uint8_t  id     = cr[0x27];
    const uint8_t  sr7    = svga->seqregs[0x07];
    const uint8_t  cr1a   = cr[0x1a];
    const uint8_t  cr1b   = cr[0x1b];
    const uint8_t  gre    = svga->gdcreg[0x0e];
    const int      gfx    = svga->gdcreg[0x06] & 0x01;
    const int      vmul   = (cr[0x17] & 0x04) ? 2 : 1;
    int            vclks  = 8;
    const int      bytes  = gd54xx_core_char(gd54xx, &vclks);
    int            dac    = gd54xx_core_dac(gd54xx, bytes);

    /* GR0E: the syncs held still; and the DAC switched off. */
    svga->dpms = ((id >= CIRRUS_ID_CLGD5428) && (gre & 0x06) && ((svga->miscout & ((gre & 0x06) << 5)) != 0xc0)) || (dac < 0);
    if (dac < 0)
        dac = 0;

    /* The memory: SR07 bit 0 packed pixels, one after another; CR1B bit 1 more than IBM's 256 KB. */
    if (sr7 & CIRRUS_SR7_BPP_SVGA) {
        c->flags |= VGACORE_PACKED_C4;
        if (!(cr1b & 0x02))
            c->ext.ma_mask = 0xffff;
        if (id >= CIRRUS_ID_CLGD5429)
            c->ext.no_sr = (id >= CIRRUS_ID_CLGD5446) ? 2 : 1;
    } else {
        c->flags &= ~VGACORE_PACKED_C4;
        if (cr1b & 0x02) {
            c->ext.c4_a16 = 1;
            if (id >= CIRRUS_ID_CLGD5436)
                c->ext.ma_mask = 0x3ffff;
        } else
            c->ext.mem_256k = 1;
    }
    c->ext.row_hi = (cr1b & 0x10) << 4;
    if (id == CIRRUS_ID_CLGD5480)
        c->ext.row_hi |= (cr1b & 0x40) << 3;
    gd54xx_core_start(gd54xx, 0);

    /* The 132-column text modes' fonts: one character map, the 8 KB block SR03 bits 2-0 number
       (AVGA1 data sheet page 64, AVGA2 page 36; the 542x manual, appendix D5). */
    if ((id == CIRRUS_ID_CLGD5401) ? (cr[0x00] >= 0x80) : ((cr1b & 0x40) && (id != CIRRUS_ID_CLGD5480)))
        c->ext.font_sel = (svga->seqregs[0x03] & 0x07) + 1;

    /* Blanking. The AVGA2 has neither border nor line compare when interlaced (page 38). Its BIOS
       sets CR02 to CR01's value in its other modes and lets CR16 or CR05 end the blanking in the
       picture's first line or character: taken as the display showing whole. */
    if (id == CIRRUS_ID_CLGD5402) {
        c->ext.spare_disp = 1;
        if (gfx && (cr1a & 0x01))
            c->line_compare = 0x7fff;
    }
    if ((cr1b & 0x20) || ((id == CIRRUS_ID_CLGD5402) && gfx && (cr1a & 0x01))) {
        /* By display enable: there is no border. */
        c->ext.no_border   = 1;
        c->hblank_start    = c->hdispend + c->skew;
        c->hblank_end      = c->skew;
        c->hblank_end_mask = 0x3ff;
        c->vblank_start    = c->vdispend - vmul;
        c->vblank_end      = c->vtotal / vmul - 1;
        c->vblank_end_mask = 0xfff;
    } else if ((cr1b & 0x80) && (id > CIRRUS_ID_CLGD5422)) {
        c->hblank_end |= (cr1a & 0x30) << 2;
        c->hblank_end_mask = 0xff;
        c->vblank_end |= (cr1a & 0xc0) << 2;
        c->vblank_end_mask = 0x3ff;
    }
    c->ext.own_border = gd54xx_core_own_border(svga);
    c->ext.border_rgb = gd54xx->extpallook[2];

    /* The vertical registers count a field. Text only has its syncs interlaced. */
    c->ext.ilace = gfx && (cr1a & 0x01);

    /* The pixels. */
    svga->bpp = 8;
    if (gd54xx_core_svga_mode(svga)) {
        const int wide = (dac <= 8) ? 1 : ((dac + 1) >> 3);

        c->dots = 8;
        /* Cirrus's Windows driver for the 5480 ends the blanking of 1600x1200 interlaced past the line
           (143 of 135 characters, CR1B bits 7 and 5 clear), which would cover the next line's start. */
        c->ext.spare_disp = 1;
        if (gd54xx_core_bytes(vclks, dac)) {
            /* Each character shown as three of eight dots. */
            if (c->hblank_end_mask < 0x3ff) {
                int end = (c->hblank_start & ~c->hblank_end_mask) | (c->hblank_end & c->hblank_end_mask);

                if (end <= c->hblank_start)
                    end += c->hblank_end_mask + 1;
                c->hblank_end = (end >= c->htotal) ? (end - c->htotal) : end;
            }
            c->hblank_end_mask = 0xfff;
            c->htotal *= 3;
            c->hdispend *= 3;
            c->hblank_start *= 3;
            c->hblank_end *= 3;
            c->hsync_start *= 3;
            c->hsync_end *= 3;
            c->skew *= 3;
        } else if (gd54xx_core_doubled(bytes, dac))
            c->ext.hmul = 2;
        /* A pixel a dot, or where the DAC wants more than the sequencer sends in one, a byte. */
        c->ext.pix8    = (!dac || ((bytes >> 3) < wide)) ? 1 : 3;
        c->ext.hicolor = dac;
        if ((dac == 32) && (id < CIRRUS_ID_CLGD5436))
            c->ext.row_mul = 4; /* CR13 counts 16 bytes */
    } else if (gfx && (svga->gdcreg[0x05] & 0x40))
        c->ext.hicolor = dac;
    if (c->ext.hicolor > 8)
        svga->bpp = c->ext.hicolor;
    c->ext.hicolor_rgb = (dac == 8) && !(gd54xx->ramdac.ctrl & 0x01); /* 8 grey, 9 3-3-2 */
    c->ext.hicolor_mix = (dac == 15) && (gd54xx->ramdac.ctrl & 0x10) && (id != CIRRUS_ID_CLGD5480);
    c->ext.hicolor_lut = (dac > 8) && (id == CIRRUS_ID_CLGD5480) && (svga->seqregs[0x12] & 0x40);

    /* CR1C bits 5-3: the line some VCLKs longer or shorter. */
    if (id >= CIRRUS_ID_CLGD5434) {
        static const int8_t adj[8] = { 0, -3, -2, -1, 1, 2, 3, 4 };

        c->ext.line_adj = adj[(cr[0x1c] >> 3) & 7] * c->ext.hmul;
    }

    gd54xx_update_overlay(gd54xx);
}

/* Anything that changes the picture, outside the VGA's registers: what the beam passed is
   drawn as it was. */
static void
gd54xx_core_catch_up(gd54xx_t *gd54xx)
{
    if (gd54xx->core)
        vgacore_catch_up(&gd54xx->svga);
}

/* What the cursor and the video window show is taken over once a frame. */
static void
gd54xx_core_new_frame(gd54xx_t *gd54xx, int frame)
{
    const svga_t *svga = &gd54xx->svga;

    gd54xx->shown.frame = frame;
    gd54xx->shown.size  = (svga->seqregs[0x12] & CIRRUS_CURSOR_SHOW) ?
                          (((svga->crtc[0x27] >= CIRRUS_ID_CLGD5422) && (svga->seqregs[0x12] & CIRRUS_CURSOR_LARGE)) ? 64 : 32) : 0;
    gd54xx->shown.x     = svga->hwcursor.x;
    gd54xx->shown.y     = svga->hwcursor.y;
    gd54xx->shown.addr  = (gd54xx->vram_size - 0x4000) + ((svga->seqregs[0x13] & ((gd54xx->shown.size == 64) ? 0x3c : 0x3f)) << 8);

    gd54xx->shown.ov_ena   = (svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) && svga->overlay.ena;
    gd54xx->shown.ov_addr   = svga->overlay.addr;
    gd54xx->shown.ov_uvaddr = gd54xx->ov_uvaddr;
    gd54xx->shown.ov_pitch  = svga->overlay.pitch;
    /* CR1A bit 1: CR31 to CR39 wait for a write to CR37, their last. */
    if (!(svga->crtc[0x1a] & 0x02) || gd54xx->shown.ov_new) {
        gd54xx->ov_shown     = gd54xx->overlay;
        if (svga->crtc[0x17] & 0x04) { /* the counter moves every second line */
            gd54xx->ov_shown.wvs <<= 1;
            gd54xx->ov_shown.wve = (gd54xx->ov_shown.wve << 1) | 1;
        }
        gd54xx->shown.ov_new = 0;
    }
}

static void
gd54xx_core_cursor(gd54xx_t *gd54xx, int row)
{
    svga_t          *svga  = &gd54xx->svga;
    const vgacore_t *c     = (vgacore_t *) svga->vgacore;
    const int        size  = gd54xx->shown.size;
    const uint32_t   a     = gd54xx->shown.addr + (uint32_t) row * ((size == 64) ? 16 : 4);
    const uint32_t   plane = (size == 64) ? 0x08 : 0x80;
    const int        dpc   = c->dots * c->dot_div;

    for (int x = 0; x < size; x++) {
        const int sh = 7 - (x & 7);
        const int p0 = (svga->vram[(a + (x >> 3)) & gd54xx->vram_mask] >> sh) & 1;
        const int p1 = (svga->vram[(a + plane + (x >> 3)) & gd54xx->vram_mask] >> sh) & 1;

        if (!p0 && !p1)
            continue;
        for (int d = (gd54xx->shown.x + x) * c->dot_div; d < ((gd54xx->shown.x + x + 1) * c->dot_div); d++) {
            uint32_t *o = vgacore_char_cell(svga, d / dpc);

            if (o == NULL)
                return;
            o += d % dpc;
            if (p0)
                *o = p1 ? gd54xx->extpallook[0x0f] : (*o ^ 0xffffff);
            else
                *o = gd54xx->extpallook[0x00];
        }
    }
}

/* What goes over the graphics: the video window, then the cursor. */
static int
gd54xx_core_pointer(svga_t *svga, int line, int draw)
{
    gd54xx_t        *gd54xx = (gd54xx_t *) svga->priv;
    const vgacore_t *c      = (vgacore_t *) svga->vgacore;
    int              video;
    int              cursor;

    if (gd54xx->shown.frame != c->frame)
        gd54xx_core_new_frame(gd54xx, c->frame);

    video  = gd54xx->shown.ov_ena && (line >= gd54xx->ov_shown.wvs) && (line <= gd54xx->ov_shown.wve);
    cursor = (line >= gd54xx->shown.y) && (line < (gd54xx->shown.y + gd54xx->shown.size));
    if (draw && video) {
        uint32_t *o = vgacore_char_cell(svga, 0);

        if (o != NULL) {
            const int dots = c->hdispend * c->dots * c->dot_div;
            const int room = (int) (&c->line_buf[VGACORE_LINE_MAX] - o);
            const int rows = ((line - gd54xx->ov_shown.wvs) * gd54xx->ov_shown.vzoom) >> 8;

            svga->overlay_latch.h_acc = 0;
            svga->overlay_latch.addr  = gd54xx->shown.ov_addr + (uint32_t) rows * (gd54xx->shown.ov_pitch << 1);
            gd54xx_overlay_line(gd54xx, &gd54xx->ov_shown, o, &svga->vram[(vgacore_char_addr(svga, 0) << 2) & svga->vram_mask],
                                (dots < room) ? dots : room,
                                gd54xx->shown.ov_uvaddr + (uint32_t) (rows >> 1) * (gd54xx->shown.ov_pitch << 1));
        }
    }
    if (draw && cursor)
        gd54xx_core_cursor(gd54xx, line - gd54xx->shown.y);
    return video || cursor;
}

static void
gd54xx_core_init(gd54xx_t *gd54xx)
{
    svga_t    *svga = &gd54xx->svga;
    vgacore_t *c;

    vgacore_init(svga, VGACORE_PACKED_C4 | VGACORE_NO_IRQ);
    c                   = (vgacore_t *) svga->vgacore;
    c->clock_hz         = gd54xx_core_clock;
    c->timing_hook      = gd54xx_core_timing;
    c->pointer          = gd54xx_core_pointer;
    c->card             = gd54xx;
    gd54xx->shown.frame = -1;
}

/* Offset registers GR09 and GR0A: what they add to the CPU's address. linear: in the linear
   window, where address bit 15 stays. */
static uint32_t
gd54xx_core_bank(const gd54xx_t *gd54xx, uint32_t a, int linear)
{
    const svga_t  *svga = &gd54xx->svga;
    const uint8_t *gr   = svga->gdcreg;
    const uint8_t  id   = svga->crtc[0x27];
    const int      map  = (gd54xx->pc98.present || (gd54xx->pc98.vendor != PC98_CL_NEC)) ? 1 : ((gr[0x06] >> 2) & 3);
    const int      n    = (gr[0x0b] & CIRRUS_BANKING_DUAL) && (a & 0x8000);
    uint32_t       bank;

    /* The manuals give them for the maps at A0000h: the others have them with packed pixels alone. */
    if (!linear && (map > 1) && !(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA))
        return 0;
    bank = gr[0x09 + n];
    if (id < CIRRUS_ID_CLGD5422)
        bank &= 0x7f;
    bank <<= ((gr[0x0b] & CIRRUS_BANKING_GRANULARITY_16K) && (id >= CIRRUS_ID_CLGD5426) && (id != CIRRUS_ID_CLGD5424)) ? 14 : 12;
    return (n && !linear && map) ? (bank - 0x8000) : bank;
}

/* An address in the VGA window, and in the linear one, as one of the display memory space. */
static inline uint32_t
gd54xx_core_window(const gd54xx_t *gd54xx, uint32_t addr)
{
    const svga_t *svga = &gd54xx->svga;

    if (gd54xx->pc98.present || (gd54xx->pc98.vendor != PC98_CL_NEC))
        addr &= svga->banked_mask;
    else {
        static const uint32_t mask[4] = { 0x1ffff, 0xffff, 0x7fff, 0x7fff };

        addr &= mask[(svga->gdcreg[0x06] >> 2) & 3];
    }
    return addr + gd54xx_core_bank(gd54xx, addr, 0);
}

static inline uint32_t
gd54xx_core_linear(const gd54xx_t *gd54xx, uint32_t addr)
{
    if (gd54xx->linear_mask)
        addr &= gd54xx->linear_mask;
    if (gd54xx->svga.crtc[0x27] <= CIRRUS_ID_CLGD5429)
        addr += gd54xx_core_bank(gd54xx, addr, 1);
    return addr;
}

/* Past the memory: the chips with room for more leave it unanswered. */
static inline int
gd54xx_core_past(const svga_t *svga, uint32_t off)
{
    if (svga->decode_mask == svga->vram_mask)
        return 0;
    return (((svga->seqregs[4] & 0x08) ? off : (off << 2)) & svga->decode_mask) >= svga->vram_max;
}

/* GR0B's extensions that the VGA's data path does not have: 8 bytes an address, 16 bytes, the
   8-byte latches, and write modes 4 and 5. */
static inline int
gd54xx_core_ext(const svga_t *svga)
{
    return (svga->adv_flags & (FLAG_ADDR_BY8 | FLAG_LATCH8 | FLAG_ADDR_BY16)) || (svga->writemode > 3);
}

static void
gd54xx_core_ext_write(gd54xx_t *gd54xx, uint32_t off, uint8_t val)
{
    svga_t        *svga  = &gd54xx->svga;
    const uint8_t *gr    = svga->gdcreg;
    const int      adv   = svga->adv_flags;
    const int      level = ((vgacore_t *) svga->vgacore)->ext.no_sr;
    const int      c4    = svga->seqregs[4] & 0x08;
    /* Undocumented: with both, SR02 counts the other way round in every write mode, as the
       Windows 3.1 drivers for the 5422 and 5424 show. */
    const int      rev = (adv & FLAG_EXT_WRITE) && (adv & FLAG_ADDR_BY8);
    int            wm  = svga->writemode;
    int            fn  = gr[3] & 0x1f;
    uint8_t        on  = level ? 0 : gr[1];
    uint8_t        planes = svga->seqregs[2];
    uint8_t        mask   = gr[8];
    uint32_t       addr;

    if (wm > 3) {
        gd54xx_write_modes45(svga, val, off << ((adv & FLAG_ADDR_BY16) ? 4 : 2));
        return;
    }
    if (adv & FLAG_ADDR_BY8)
        addr = off << 3;
    else {
        planes &= 0x0f;
        if (c4) {
            planes &= 1 << (off & 3);
            addr = vgacore_chain4_addr(svga, off) & ~3;
        } else if (!(svga->seqregs[4] & 0x04)) {
            planes &= 5 << (off & 1);
            addr = (off & ~1) << 2;
        } else
            addr = off << 2;
    }
    if (!(adv & FLAG_LATCH8))
        planes &= rev ? 0xf0 : 0x0f;
    addr &= svga->decode_mask;
    if (!planes || (addr >= svga->vram_max))
        return;
    if (c4 && (level > 1)) {
        fn = 0;
        if (wm > 1)
            wm = 0;
    }
    if ((wm == 0) || (wm == 3))
        val = (val >> (fn & 7)) | (val << (8 - (fn & 7)));
    if (wm == 3)
        mask &= val;

    for (int i = 0; i < 8; i++) {
        const uint8_t l = svga->latch.b[i];
        uint8_t       d;

        if (!(planes & (rev ? (0x80 >> i) : (1 << i))))
            continue;
        if (wm == 1) {
            svga->vram[addr | i] = l;
            continue;
        }
        if (wm == 0)
            d = (on & (1 << i)) ? ((gr[0] & (1 << i)) ? 0xff : 0x00) : val;
        else
            d = (((wm == 2) ? val : gr[0]) & (1 << i)) ? 0xff : 0x00;
        switch (fn >> 3) {
            case 1:
                d &= l;
                break;
            case 2:
                d |= l;
                break;
            case 3:
                d ^= l;
                break;
            default:
                break;
        }
        svga->vram[addr | i] = (d & mask) | (l & ~mask);
    }
    vgacore_mark(svga, addr);
    vgacore_mark(svga, addr | 4);
}

static uint8_t
gd54xx_core_ext_read(gd54xx_t *gd54xx, uint32_t off)
{
    svga_t        *svga  = &gd54xx->svga;
    const uint8_t *gr    = svga->gdcreg;
    const int      adv   = svga->adv_flags;
    const int      count = (adv & FLAG_LATCH8) ? 8 : 4;
    int            plane = gr[4] & ((adv & FLAG_ADDR_BY8) ? 7 : 3);
    uint32_t       addr;
    uint32_t       from;

    if (adv & FLAG_ADDR_BY16)
        addr = off << 4;
    else if (adv & FLAG_ADDR_BY8)
        addr = off << 3;
    else if (svga->seqregs[4] & 0x08) {
        plane = off & 3;
        addr  = vgacore_chain4_addr(svga, off) & ~3;
    } else if (gr[5] & 0x10) {
        plane = (plane & 2) | (off & 1);
        addr  = (off & ~1) << 2;
    } else
        addr = off << 2;
    addr &= svga->decode_mask;
    if (addr >= svga->vram_max) {
        memset(svga->latch.b, 0xff, count);
        return 0xff;
    }
    from = addr & ~(count - 1);
    for (int i = 0; i < count; i++)
        svga->latch.b[i] = svga->vram[from | i];

    if (gr[5] & 0x08) {
        uint8_t diff = 0;

        for (int i = 0; i < count; i++) {
            if (gr[7] & (1 << i))
                diff |= svga->latch.b[i] ^ ((gr[2] & (1 << i)) ? 0xff : 0x00);
        }
        return ~diff;
    }
    return svga->vram[addr | plane];
}

static void
gd54xx_core_wb(gd54xx_t *gd54xx, uint32_t off, uint8_t val)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx_core_ext(svga))
        gd54xx_core_ext_write(gd54xx, off, val);
    else if (!gd54xx_core_past(svga, off))
        vgacore_write_at(svga, off, val);
}

static void
gd54xx_core_ww(gd54xx_t *gd54xx, uint32_t off, uint16_t val)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx_core_ext(svga)) {
        gd54xx_core_ext_write(gd54xx, off, val & 0xff);
        gd54xx_core_ext_write(gd54xx, off + 1, val >> 8);
    } else if (!gd54xx_core_past(svga, off))
        vgacore_writew_at(svga, off, val);
}

static void
gd54xx_core_wl(gd54xx_t *gd54xx, uint32_t off, uint32_t val)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx_core_ext(svga)) {
        for (int i = 0; i < 4; i++)
            gd54xx_core_ext_write(gd54xx, off + i, val >> (i << 3));
    } else if (!gd54xx_core_past(svga, off))
        vgacore_writel_at(svga, off, val);
}

static uint8_t
gd54xx_core_rb(gd54xx_t *gd54xx, uint32_t off)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx_core_ext(svga))
        return gd54xx_core_ext_read(gd54xx, off);
    return gd54xx_core_past(svga, off) ? 0xff : vgacore_read_at(svga, off);
}

static uint16_t
gd54xx_core_rw(gd54xx_t *gd54xx, uint32_t off)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx_core_ext(svga))
        return gd54xx_core_ext_read(gd54xx, off) | (gd54xx_core_ext_read(gd54xx, off + 1) << 8);
    return gd54xx_core_past(svga, off) ? 0xffff : vgacore_readw_at(svga, off);
}

static uint32_t
gd54xx_core_rl(gd54xx_t *gd54xx, uint32_t off)
{
    svga_t *svga = &gd54xx->svga;

    if (gd54xx_core_ext(svga))
        return gd54xx_core_rw(gd54xx, off) | ((uint32_t) gd54xx_core_rw(gd54xx, off + 2) << 16);
    return gd54xx_core_past(svga, off) ? 0xffffffff : vgacore_readl_at(svga, off);
}

/* The VGA window on the core. An access over the middle of it may be to two banks. */
static void
gd54xx_core_win_write(gd54xx_t *gd54xx, uint32_t addr, uint32_t val, int size)
{
    const video_timing_t *timing = video_timing_get(&gd54xx->svga.timing);

    if ((size > 1) && ((addr & 0x7fff) > (0x8000u - size))) {
        for (int i = 0; i < size; i++)
            gd54xx_core_win_write(gd54xx, addr + i, (val >> (i << 3)) & 0xff, 1);
        return;
    }
    addr = gd54xx_core_window(gd54xx, addr);
    if (size == 1) {
        cycles -= timing->write_b;
        gd54xx_core_wb(gd54xx, addr, val);
    } else if (size == 2) {
        cycles -= timing->write_w;
        gd54xx_core_ww(gd54xx, addr, val);
    } else {
        cycles -= timing->write_l;
        gd54xx_core_wl(gd54xx, addr, val);
    }
}

static uint32_t
gd54xx_core_win_read(gd54xx_t *gd54xx, uint32_t addr, int size)
{
    const video_timing_t *timing = video_timing_get(&gd54xx->svga.timing);
    uint32_t               ret    = 0;

    if ((size > 1) && ((addr & 0x7fff) > (0x8000u - size))) {
        for (int i = 0; i < size; i++)
            ret |= gd54xx_core_win_read(gd54xx, addr + i, 1) << (i << 3);
        return ret;
    }
    addr = gd54xx_core_window(gd54xx, addr);
    if (size == 1) {
        cycles -= timing->read_b;
        return gd54xx_core_rb(gd54xx, addr);
    }
    if (size == 2) {
        cycles -= timing->read_w;
        return gd54xx_core_rw(gd54xx, addr);
    }
    cycles -= timing->read_l;
    return gd54xx_core_rl(gd54xx, addr);
}

/* The linear window, on either core. */
static void
gd54xx_lin_write(uint32_t addr, uint8_t val, svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;

    if (!gd54xx->core) {
        svga_write_linear(addr, val, svga);
        return;
    }
    cycles -= video_timing_get(&svga->timing)->write_b;
    gd54xx_core_wb(gd54xx, gd54xx_core_linear(gd54xx, addr), val);
}

static void
gd54xx_lin_writew(uint32_t addr, uint16_t val, svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;

    if (!gd54xx->core) {
        svga_writew_linear(addr, val, svga);
        return;
    }
    cycles -= video_timing_get(&svga->timing)->write_w;
    gd54xx_core_ww(gd54xx, gd54xx_core_linear(gd54xx, addr), val);
}

static void
gd54xx_lin_writel(uint32_t addr, uint32_t val, svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;

    if (!gd54xx->core) {
        svga_writel_linear(addr, val, svga);
        return;
    }
    cycles -= video_timing_get(&svga->timing)->write_l;
    gd54xx_core_wl(gd54xx, gd54xx_core_linear(gd54xx, addr), val);
}

static uint8_t
gd54xx_lin_read(uint32_t addr, svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;

    if (!gd54xx->core)
        return svga_read_linear(addr, svga);
    cycles -= video_timing_get(&svga->timing)->read_b;
    return gd54xx_core_rb(gd54xx, gd54xx_core_linear(gd54xx, addr));
}

static uint16_t
gd54xx_lin_readw(uint32_t addr, svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;

    if (!gd54xx->core)
        return svga_readw_linear(addr, svga);
    cycles -= video_timing_get(&svga->timing)->read_w;
    return gd54xx_core_rw(gd54xx, gd54xx_core_linear(gd54xx, addr));
}

static uint32_t
gd54xx_lin_readl(uint32_t addr, svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;

    if (!gd54xx->core)
        return svga_readl_linear(addr, svga);
    cycles -= video_timing_get(&svga->timing)->read_l;
    return gd54xx_core_rl(gd54xx, gd54xx_core_linear(gd54xx, addr));
}

static void
gd54xx_write(uint32_t addr, uint8_t val, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_mem_sys_src_write(gd54xx, val, 0);
        return;
    }

    xga_write_test(addr, val, svga);

    if (gd54xx->core) {
        gd54xx_core_win_write(gd54xx, addr, val, 1);
        return;
    }

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga_write(addr, val, svga);
        return;
    }

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];

    svga_write_linear(addr, val, svga);
}

static void
gd54xx_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_write(addr, val, svga);
        gd54xx_write(addr + 1, val >> 8, svga);
        return;
    }

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);

    if (gd54xx->core) {
        gd54xx_core_win_write(gd54xx, addr, val, 2);
        return;
    }

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga_writew(addr, val, svga);
        return;
    }

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];

    if (svga->writemode < 4)
        svga_writew_linear(addr, val, svga);
    else {
        svga_write_linear(addr, val, svga);
        svga_write_linear(addr + 1, val >> 8, svga);
    }
}

static void
gd54xx_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_write(addr, val, svga);
        gd54xx_write(addr + 1, val >> 8, svga);
        gd54xx_write(addr + 2, val >> 16, svga);
        gd54xx_write(addr + 3, val >> 24, svga);
        return;
    }

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);
    xga_write_test(addr + 2, val >> 16, svga);
    xga_write_test(addr + 3, val >> 24, svga);

    if (gd54xx->core) {
        gd54xx_core_win_write(gd54xx, addr, val, 4);
        return;
    }

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga_writel(addr, val, svga);
        return;
    }

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];

    if (svga->writemode < 4)
        svga_writel_linear(addr, val, svga);
    else {
        svga_write_linear(addr, val, svga);
        svga_write_linear(addr + 1, val >> 8, svga);
        svga_write_linear(addr + 2, val >> 16, svga);
        svga_write_linear(addr + 3, val >> 24, svga);
    }
}

/* This adds write modes 4 and 5 to SVGA. */
static int
gd54xx_aperture2_enabled(gd54xx_t *gd54xx)
{
    const svga_t *svga = &gd54xx->svga;

    if (svga->crtc[0x27] < CIRRUS_ID_CLGD5436)
        return 0;

    /* Beige: revision B of the 5446 takes the data of every blit from the CPU there, not only of the
       expanding ones, and what comes with no blit waiting for it is dropped. */
    if (gd54xx->rev_b)
        return (gd54xx->blt.status & CIRRUS_BLT_APERTURE2) && !(gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST);

    if (!(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
        return 0;

    if (!(gd54xx->blt.status & CIRRUS_BLT_APERTURE2))
        return 0;

    return 1;
}

/* Beige: the fourth 4 MB aperture is the 5446's and 5480's "video aperture" (the 5436's is
   reserved). Windows 98's 5446 driver puts the video window's pictures there. */
enum {
    VIDEO_AP_NONE = 0,
    VIDEO_AP_PLAIN,  /* the frame buffer, nothing swapped */
    VIDEO_AP_PLANAR, /* 5446 TRM 9.2.7.4: Y, V and U planes become Y0 Y1 V U dwords (figure 9-1) */
    VIDEO_AP_DECIM,  /* 5446 TRM 6.14, 5480 TRM 6.14 and 6.45: one pixel of two, or of four */
    VIDEO_AP_UV420   /* 5480 TRM 9.2.2.4: U to the even bytes, V to the odd ones */
};

static int
gd54xx_video_ap_mode(const gd54xx_t *gd54xx)
{
    const svga_t *svga = &gd54xx->svga;

    if (svga->crtc[0x27] == CIRRUS_ID_CLGD5446) {
        if (!(svga->crtc[0x3f] & 0x10))
            return VIDEO_AP_PLAIN;
        return (svga->crtc[0x3e] & 0x0e) ? VIDEO_AP_DECIM : VIDEO_AP_PLANAR;
    }
    if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
        if (svga->crtc[0x63] & 0x01)
            return VIDEO_AP_UV420;
        return (svga->crtc[0x3f] & 0x10) ? VIDEO_AP_DECIM : VIDEO_AP_PLAIN;
    }
    return VIDEO_AP_NONE;
}

/* Where a byte of the video aperture is in the frame buffer: 0 if it is dropped. */
static int
gd54xx_video_ap_addr(const gd54xx_t *gd54xx, int mode, uint32_t *addr)
{
    const svga_t  *svga = &gd54xx->svga;
    const uint32_t a    = *addr;
    const uint32_t mb   = a & 0x300000;

    if (mode == VIDEO_AP_UV420)
        *addr = ((a & 0x1fffff) << 1) | ((a >> 21) & 1);
    else if (mode == VIDEO_AP_PLANAR) {
        if (!(a & 0x80000))
            *addr = mb | ((a & 0x7fffe) << 1) | (a & 1);
        else
            *addr = mb | ((a & 0x3ffff) << 2) | ((a & 0x40000) ? 3 : 2);
    } else if (mode == VIDEO_AP_DECIM) {
        const int      is5480  = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480);
        const int      quarter = is5480 && (svga->crtc[0x63] & 0x02);
        const uint32_t dw      = a >> (quarter ? 3 : 2); /* which dword, of those any pixel of is kept */
        uint32_t       lane    = a & 3;

        if (quarter && (a & 4))
            return 0;
        /* RGB: the low word of every dword. YUV 4:2:2: which bytes go is not documented; U and the
           first Y of one dword, V and the first Y of the next keep every second pixel and both colours. */
        if (is5480 && (svga->crtc[0x3f] & 0x08) && (dw & 1)) {
            if ((lane != 1) && (lane != 2))
                return 0;
            lane = (lane == 1) ? 1 : 0;
        } else if (lane > 1)
            return 0;
        *addr = (((dw << 1) | lane) & 0x1fffff) | ((svga->crtc[0x3f] & 0x01) << 21);
    }
    return 1;
}

static uint32_t
gd54xx_video_ap_read(gd54xx_t *gd54xx, int mode, uint32_t addr, int size)
{
    svga_t   *svga = &gd54xx->svga;
    uint32_t  ret  = 0;
    const int left = cycles - ((size == 4) ? video_timing_get(&svga->timing)->read_l :
                               ((size == 2) ? video_timing_get(&svga->timing)->read_w : video_timing_get(&svga->timing)->read_b));

    /* Only writes are decimated. */
    if (mode == VIDEO_AP_NONE)
        return 0xffffffff;
    for (int i = 0; i < size; i++) {
        uint32_t a = addr + i;

        if (mode != VIDEO_AP_DECIM)
            gd54xx_video_ap_addr(gd54xx, mode, &a);
        ret |= (uint32_t) gd54xx_lin_read(a, svga) << (i << 3);
    }
    cycles = left;
    return ret;
}

static void
gd54xx_video_ap_write(gd54xx_t *gd54xx, int mode, uint32_t addr, uint32_t val, int size)
{
    svga_t   *svga = &gd54xx->svga;
    const int left = cycles - ((size == 4) ? video_timing_get(&svga->timing)->write_l :
                               ((size == 2) ? video_timing_get(&svga->timing)->write_w : video_timing_get(&svga->timing)->write_b));

    /* Nor are bytes: words and dwords only. */
    if ((mode == VIDEO_AP_NONE) || ((mode == VIDEO_AP_DECIM) && (size == 1)))
        return;
    for (int i = 0; i < size; i++) {
        uint32_t a = addr + i;

        if (gd54xx_video_ap_addr(gd54xx, mode, &a))
            gd54xx_lin_write(a, val >> (i << 3), svga);
    }
    cycles = left;
}

/* With SR17 bits 2 and 6 set the BitBLT registers take 256 bytes of the linear aperture. On the
   543x, the highest 256 bytes of the linear address space (Alpine TRM, SR17 bit 6): 3FFF00h in
   the 4 MB aperture whatever the memory size, not the end of the memory. On the 5446 and 5480,
   the top 256 bytes of the populated memory (5446 TRM 9.4.3.2).
   Beige: memory under 4 MB repeats in the 4 MB aperture, and so do they. Cirrus's own Win9x driver
   (the ComboTV's CIRMM.DRV 1.41) puts them at aperture + 3FFF00h on a 5446 whatever its memory size,
   and with 2 MB polled GR31 at an address that read memory, for ever. */
static int
gd54xx_linear_is_mmio(const gd54xx_t *gd54xx, uint32_t addr)
{
    const svga_t *svga = &gd54xx->svga;

    if (!(svga->seqregs[0x17] & CIRRUS_MMIO_ENABLE) || !(svga->seqregs[0x17] & CIRRUS_MMIO_USE_PCIADDR))
        return 0;
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5446) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5480))
        return (addr & (svga->vram_max - 1)) >= (svga->vram_max - 256);
    return (gd54xx->linear_mask >= 0xff) && (addr >= (gd54xx->linear_mask - 0xff));
}

static uint8_t
gd54xx_readb_linear(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    uint8_t ap = gd54xx_get_aperture(gd54xx, addr);
    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA))
        return gd54xx_lin_read(addr, svga);

    if (gd54xx_linear_is_mmio(gd54xx, addr))
        return gd543x_mmio_read(addr & 0x000000ff, gd54xx);

    /*
       Do mem sys dest reads here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        return gd54xx_mem_sys_dest_read(gd54xx, ap);

    if (ap == 3) {
        const int mode = gd54xx_video_ap_mode(gd54xx);

        if (mode != VIDEO_AP_PLAIN)
            return gd54xx_video_ap_read(gd54xx, mode, addr, 1);
        ap = 0;
    }

    switch (ap) {
        default:
        case 0:
            break;
        case 1:
            /* 0 -> 1, 1 -> 0, 2 -> 3, 3 -> 2 */
            addr ^= 0x00000001;
            break;
        case 2:
            /* 0 -> 3, 1 -> 2, 2 -> 1, 3 -> 0 */
            addr ^= 0x00000003;
            break;
    }

    return gd54xx_lin_read(addr, svga);
}

static uint16_t
gd54xx_readw_linear(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;

    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);
    uint16_t temp;

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA))
        return gd54xx_lin_readw(addr, svga);

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        temp = gd543x_mmio_readw(addr & 0x000000ff, gd54xx);
        return temp;
    }

    /*
       Do mem sys dest reads here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        temp = gd54xx_readb_linear(old_addr, priv);
        temp |= gd54xx_readb_linear(old_addr + 1, priv) << 8;
        return temp;
    }

    if (ap == 3) {
        const int mode = gd54xx_video_ap_mode(gd54xx);

        if (mode != VIDEO_AP_PLAIN)
            return gd54xx_video_ap_read(gd54xx, mode, addr, 2);
        ap = 0;
    }

    switch (ap) {
        default:
        case 0:
            return gd54xx_lin_readw(addr, svga);
        case 2:
            /* 0 -> 3, 1 -> 2, 2 -> 1, 3 -> 0 */
            addr ^= 0x00000002;
            fallthrough;
        case 1:
            return bswap16(gd54xx_lin_readw(addr, svga));
    }
}

static uint32_t
gd54xx_readl_linear(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;

    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);
    uint32_t temp;

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA))
        return gd54xx_lin_readl(addr, svga);

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        temp = gd543x_mmio_readl(addr & 0x000000ff, gd54xx);
        return temp;
    }

    /*
       Do mem sys dest reads here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        temp = gd54xx_readb_linear(old_addr, priv);
        temp |= gd54xx_readb_linear(old_addr + 1, priv) << 8;
        temp |= gd54xx_readb_linear(old_addr + 2, priv) << 16;
        temp |= gd54xx_readb_linear(old_addr + 3, priv) << 24;
        return temp;
    }

    if (ap == 3) {
        const int mode = gd54xx_video_ap_mode(gd54xx);

        if (mode != VIDEO_AP_PLAIN)
            return gd54xx_video_ap_read(gd54xx, mode, addr, 4);
        ap = 0;
    }

    switch (ap) {
        default:
        case 0:
            return gd54xx_lin_readl(addr, svga);
        case 1:
            temp = bswap32(gd54xx_lin_readl(addr, svga));
            temp = ((temp & 0xFFFF0000) >> 16) | ((temp & 0xFFFF) << 16);

            return temp;
        case 2:
            return bswap32(gd54xx_lin_readl(addr, svga));
    }
}

static uint8_t
gd5436_aperture2_readb(UNUSED(uint32_t addr), void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        return gd54xx_mem_sys_dest_read(gd54xx, ap);

    return 0xff;
}

static uint16_t
gd5436_aperture2_readw(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint16_t  ret    = 0xffff;

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd5436_aperture2_readb(addr, priv);
        ret |= gd5436_aperture2_readb(addr + 1, priv) << 8;
        return ret;
    }

    return ret;
}

static uint32_t
gd5436_aperture2_readl(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint32_t  ret    = 0xffffffff;

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd5436_aperture2_readb(addr, priv);
        ret |= gd5436_aperture2_readb(addr + 1, priv) << 8;
        ret |= gd5436_aperture2_readb(addr + 2, priv) << 16;
        ret |= gd5436_aperture2_readb(addr + 3, priv) << 24;
        return ret;
    }

    return ret;
}

static void
gd5436_aperture2_writeb(UNUSED(uint32_t addr), uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        gd54xx_mem_sys_src_write(gd54xx, val, ap);
}

static void
gd5436_aperture2_writew(uint32_t addr, uint16_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd5436_aperture2_writeb(addr, val, gd54xx);
        gd5436_aperture2_writeb(addr + 1, val >> 8, gd54xx);
    }
}

static void
gd5436_aperture2_writel(uint32_t addr, uint32_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd5436_aperture2_writeb(addr, val, gd54xx);
        gd5436_aperture2_writeb(addr + 1, val >> 8, gd54xx);
        gd5436_aperture2_writeb(addr + 2, val >> 16, gd54xx);
        gd5436_aperture2_writeb(addr + 3, val >> 24, gd54xx);
    }
}

static void
gd54xx_writeb_linear(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    uint8_t ap       = gd54xx_get_aperture(gd54xx, addr);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        gd54xx_lin_write(addr, val, svga);
        return;
    }

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        gd543x_mmio_write(addr & 0x000000ff, val, gd54xx);
        return;
    }

    /*
       Do mem sys src writes here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_mem_sys_src_write(gd54xx, val, ap);
        return;
    }

    if (ap == 3) {
        const int mode = gd54xx_video_ap_mode(gd54xx);

        if (mode != VIDEO_AP_PLAIN) {
            gd54xx_video_ap_write(gd54xx, mode, addr, val, 1);
            return;
        }
        ap = 0;
    }

    switch (ap) {
        default:
        case 0:
            break;
        case 1:
            /* 0 -> 1, 1 -> 0, 2 -> 3, 3 -> 2 */
            addr ^= 0x00000001;
            break;
        case 2:
            /* 0 -> 3, 1 -> 2, 2 -> 1, 3 -> 0 */
            addr ^= 0x00000003;
            break;
    }

    gd54xx_lin_write(addr, val, svga);
}

static void
gd54xx_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;
    uint8_t ap         = gd54xx_get_aperture(gd54xx, addr);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        gd54xx_lin_writew(addr, val, svga);
        return;
    }

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        gd543x_mmio_writew(addr & 0x000000ff, val, gd54xx);
        return;
    }

    /*
       Do mem sys src writes here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_writeb_linear(old_addr, val, gd54xx);
        gd54xx_writeb_linear(old_addr + 1, val >> 8, gd54xx);
        return;
    }

    if (ap == 3) {
        const int mode = gd54xx_video_ap_mode(gd54xx);

        if (mode != VIDEO_AP_PLAIN) {
            gd54xx_video_ap_write(gd54xx, mode, addr, val, 2);
            return;
        }
        ap = 0;
    }

    if (svga->writemode < 4) {
        switch (ap) {
            default:
            case 0:
                gd54xx_lin_writew(addr, val, svga);
                return;
            case 2:
                addr ^= 0x00000002;
            case 1:
                gd54xx_lin_writew(addr, bswap16(val), svga);
                return;
        }
    } else {
        int cycles_lcl = cycles - video_timing_get(&svga->timing)->write_w;
        switch (ap) {
            default:
            case 0:
                gd54xx_lin_write(addr, val & 0xff, svga);
                gd54xx_lin_write(addr + 1, val >> 8, svga);
                cycles = cycles_lcl;
                return;
            case 2:
                addr ^= 0x00000002;
                fallthrough;
            case 1:
                gd54xx_lin_write(addr + 1, val & 0xff, svga);
                gd54xx_lin_write(addr, val >> 8, svga);
                cycles = cycles_lcl;
                return;
        }
    }
}

static void
gd54xx_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;
    uint8_t ap         = gd54xx_get_aperture(gd54xx, addr);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        gd54xx_lin_writel(addr, val, svga);
        return;
    }

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        gd543x_mmio_writel(addr & 0x000000ff, val, gd54xx);
        return;
    }

    /*
       Do mem sys src writes here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_writeb_linear(old_addr, val, gd54xx);
        gd54xx_writeb_linear(old_addr + 1, val >> 8, gd54xx);
        gd54xx_writeb_linear(old_addr + 2, val >> 16, gd54xx);
        gd54xx_writeb_linear(old_addr + 3, val >> 24, gd54xx);
        return;
    }

    if (ap == 3) {
        const int mode = gd54xx_video_ap_mode(gd54xx);

        if (mode != VIDEO_AP_PLAIN) {
            gd54xx_video_ap_write(gd54xx, mode, addr, val, 4);
            return;
        }
        ap = 0;
    }

    if (svga->writemode < 4) {
        switch (ap) {
            default:
            case 0:
                gd54xx_lin_writel(addr, val, svga);
                return;
            case 1:
                val = bswap32(val);
                val = ((val & 0xFFFF0000) >> 16) | ((val & 0xFFFF) << 16);
                gd54xx_lin_writel(addr, val, svga);
                return;
            case 2:
                gd54xx_lin_writel(addr, bswap32(val), svga);
                return;
        }
    } else {
        int cycles_lcl = cycles - video_timing_get(&svga->timing)->write_l;
        switch (ap) {
            default:
            case 0:
                gd54xx_lin_write(addr, val & 0xff, svga);
                gd54xx_lin_write(addr + 1, val >> 8, svga);
                gd54xx_lin_write(addr + 2, val >> 16, svga);
                gd54xx_lin_write(addr + 3, val >> 24, svga);
                cycles = cycles_lcl;
                return;
            case 1:
                gd54xx_lin_write(addr + 1, val & 0xff, svga);
                gd54xx_lin_write(addr, val >> 8, svga);
                gd54xx_lin_write(addr + 3, val >> 16, svga);
                gd54xx_lin_write(addr + 2, val >> 24, svga);
                cycles = cycles_lcl;
                return;
            case 2:
                gd54xx_lin_write(addr + 3, val & 0xff, svga);
                gd54xx_lin_write(addr + 2, val >> 8, svga);
                gd54xx_lin_write(addr + 1, val >> 16, svga);
                gd54xx_lin_write(addr, val >> 24, svga);
                cycles = cycles_lcl;
                return;
        }
    }
}

static uint8_t
gd54xx_read(uint32_t addr, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (!gd54xx->core && !(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01))
        return svga_read(addr, svga);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        return gd54xx_mem_sys_dest_read(gd54xx, 0);

    (void) xga_read_test(addr, svga);

    if (gd54xx->core)
        return gd54xx_core_win_read(gd54xx, addr, 1);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
    return svga_read_linear(addr, svga);
}

static uint16_t
gd54xx_readw(uint32_t addr, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;
    uint16_t  ret;

    if (!gd54xx->core && !(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01))
        return svga_readw(addr, svga);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd54xx_read(addr, svga);
        ret |= gd54xx_read(addr + 1, svga) << 8;
        return ret;
    }

    (void) xga_read_test(addr, svga);
    (void) xga_read_test(addr + 1, svga);

    if (gd54xx->core)
        return gd54xx_core_win_read(gd54xx, addr, 2);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
    return svga_readw_linear(addr, svga);
}

static uint32_t
gd54xx_readl(uint32_t addr, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;
    uint32_t  ret;

    if (!gd54xx->core && !(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01))
        return svga_readl(addr, svga);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd54xx_read(addr, svga);
        ret |= gd54xx_read(addr + 1, svga) << 8;
        ret |= gd54xx_read(addr + 2, svga) << 16;
        ret |= gd54xx_read(addr + 3, svga) << 24;
        return ret;
    }

    (void) xga_read_test(addr, svga);
    (void) xga_read_test(addr + 1, svga);
    (void) xga_read_test(addr + 2, svga);
    (void) xga_read_test(addr + 3, svga);

    if (gd54xx->core)
        return gd54xx_core_win_read(gd54xx, addr, 4);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
    return svga_readl_linear(addr, svga);
}

static void
gd54xx_command_list_blit(gd54xx_t *gd54xx, svga_t *svga)
{
    gd54xx->blt.width = gd54xx->blt.cmd_list_dword[0] & 0x1fff;
    gd54xx->blt.height = (gd54xx->blt.cmd_list_dword[0] >> 16) & 0x07ff;

    gd54xx->blt.dst_start_x = gd54xx->blt.cmd_list_dword[1] & 0xffff;
    gd54xx->blt.dst_start_y = (gd54xx->blt.cmd_list_dword[1] >> 16) & 0xffff;

    if (!(gd54xx->blt.cmd_list_dword[0] & (1 << 30)))
        gd54xx->blt.src_addr = gd54xx->blt.cmd_list_dword[2] & 0x3fffff;

    switch ((gd54xx->blt.cmd_list_dword[0] >> 28) & 0x03) {
        case 0x00:
            gd54xx->blt.dst_pitch = gd54xx->blt.cmd_list_dword[3] & 0x1fff;
            gd54xx->blt.src_pitch = (gd54xx->blt.cmd_list_dword[3] >> 16) & 0x1fff;
            break;
        case 0x01:
            gd54xx->blt.mode = gd54xx->blt.cmd_list_dword[3] & 0xff;
            gd543x_recalc_mapping(gd54xx);

            gd54xx->blt.rop = (gd54xx->blt.cmd_list_dword[3] >> 16) & 0xff;
            gd54xx->blt.modeext = (gd54xx->blt.cmd_list_dword[3] >> 24) & 0xff;
            break;

        default:
            break;
    }
}

static void
gd54xx_last_command_params(gd54xx_t *gd54xx, svga_t *svga)
{
    //pclog("WidthLast=%d, HeightLast=%d, CurrentWidth=%d, CurrentHeight=%d, ModeExtLast=%02x, CurrentModeExt=%02x.\n", gd54xx->blt.width_backup, gd54xx->blt.height_backup, gd54xx->blt.width, gd54xx->blt.height, gd54xx->blt.modeext_backup, gd54xx->blt.modeext);
    gd54xx->blt.width = gd54xx->blt.width_backup;
    gd54xx->blt.height = gd54xx->blt.height_backup;

    gd54xx->blt.src_addr = gd54xx->blt.src_addr_last;

    gd54xx->blt.dst_pitch = gd54xx->blt.dst_pitch_backup;
    gd54xx->blt.src_pitch = gd54xx->blt.src_pitch_backup;

    gd54xx->blt.mode = gd54xx->blt.mode_backup;
    gd543x_recalc_mapping(gd54xx);

    gd54xx->blt.rop = gd54xx->blt.rop_backup;
    gd54xx->blt.modeext = gd54xx->blt.modeext_backup;
}

static int
gd543x_do_mmio(svga_t *svga, uint32_t addr)
{
    if (svga->seqregs[0x17] & CIRRUS_MMIO_USE_PCIADDR)
        return 1;
    else
        return ((addr & ~0xff) == 0xb8000);
}

static void
gd543x_mmio_write(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint8_t   old;

    if (gd543x_do_mmio(svga, addr)) {
        switch (addr & 0xff) {
            case 0x00:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xffffff00) | val;
                else
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xff00) | val;
                break;
            case 0x01:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xffff00ff) | (val << 8);
                else
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0x00ff) | (val << 8);
                break;
            case 0x02:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xff00ffff) | (val << 16);
                break;
            case 0x03:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0x00ffffff) | (val << 24);
                break;

            case 0x04:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xffffff00) | val;
                else
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xff00) | val;
                break;
            case 0x05:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xffff00ff) | (val << 8);
                else
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0x00ff) | (val << 8);
                break;
            case 0x06:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xff00ffff) | (val << 16);
                break;
            case 0x07:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0x00ffffff) | (val << 24);
                break;

            case 0x08:
                gd54xx->blt.width = (gd54xx->blt.width & 0xff00) | val;
                break;
            case 0x09:
                gd54xx->blt.width = (gd54xx->blt.width & 0x00ff) | (val << 8);
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.width &= 0x1fff;
                else
                    gd54xx->blt.width &= 0x07ff;

                gd54xx->blt.width_backup = gd54xx->blt.width;
                break;
            case 0x0a:
                gd54xx->blt.height = (gd54xx->blt.height & 0xff00) | val;
                break;
            case 0x0b:
                gd54xx->blt.height = (gd54xx->blt.height & 0x00ff) | (val << 8);
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                    gd54xx->blt.height &= 0x07ff;
                else
                    gd54xx->blt.height &= 0x03ff;

                gd54xx->blt.height_backup = gd54xx->blt.height;
                break;
            case 0x0c:
                gd54xx->blt.dst_pitch = (gd54xx->blt.dst_pitch & 0xff00) | val;
                break;
            case 0x0d:
                gd54xx->blt.dst_pitch = (gd54xx->blt.dst_pitch & 0x00ff) | (val << 8);
                gd54xx->blt.dst_pitch &= 0x1fff;

                gd54xx->blt.dst_pitch_backup = gd54xx->blt.dst_pitch;
                break;
            case 0x0e:
                gd54xx->blt.src_pitch = (gd54xx->blt.src_pitch & 0xff00) | val;
                break;
            case 0x0f:
                gd54xx->blt.src_pitch = (gd54xx->blt.src_pitch & 0x00ff) | (val << 8);
                gd54xx->blt.src_pitch &= 0x1fff;

                gd54xx->blt.src_pitch_backup = gd54xx->blt.src_pitch;
                break;

            case 0x10:
                gd54xx->blt.dst_addr = (gd54xx->blt.dst_addr & 0xffff00) | val;
                break;
            case 0x11:
                gd54xx->blt.dst_addr = (gd54xx->blt.dst_addr & 0xff00ff) | (val << 8);
                break;
            case 0x12:
                gd54xx->blt.dst_addr = (gd54xx->blt.dst_addr & 0x00ffff) | (val << 16);
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.dst_addr &= 0x3fffff;
                else
                    gd54xx->blt.dst_addr &= 0x1fffff;

                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST) {
                        gd54xx->blt.cmd_list = 0x3c0000;
                        gd54xx->blt.cmd_list |= (((val >> 6) & 0x03) << 8);
                    }
                }
                if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5436) &&
                    (gd54xx->blt.status & CIRRUS_BLT_AUTOSTART) &&
                    !(gd54xx->blt.status & CIRRUS_BLT_BUSY)) {
                    if (!(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
                        gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                        //pclog("Normal AutoStart.\n");
                        gd54xx_start_blit(0, 0xffffffff, gd54xx, svga);
                    }
                }
                break;
            case 0x13:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST) {
                        gd54xx->blt.cmd_list |= (val << 10);
                        gd54xx->blt.cmd_list &= 0x3fff00;
                        gd54xx->blt.cmd_list_backup = gd54xx->blt.cmd_list;

                        uint8_t *vram = svga->vram;

                        gd54xx->blt.cmd_list_dword[0] = *(uint32_t *)&vram[gd54xx->blt.cmd_list_backup & gd54xx->vram_mask];
                        gd54xx->blt.cmd_list_dword[1] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 4) & gd54xx->vram_mask];
                        gd54xx->blt.cmd_list_dword[2] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 8) & gd54xx->vram_mask];
                        gd54xx->blt.cmd_list_dword[3] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 12) & gd54xx->vram_mask];
                        gd54xx->blt.blit_list_continue = !(gd54xx->blt.cmd_list_dword[0] & (1 << 31));

                        //pclog("Initial PatternX=%d.\n", gd54xx->blt.pattern_x);
                        gd54xx_command_list_blit(gd54xx, svga);
                        gd54xx_start_blit(0, -1, gd54xx, svga);
                        //pclog("Current PatternX=%d.\n", gd54xx->blt.pattern_x);

                        //pclog("CMDList=%08x, val=%02x, autostart=%02x, dword0=%08x.\n", gd54xx->blt.cmd_list_backup, val, gd54xx->blt.status & CIRRUS_BLT_AUTOSTART, gd54xx->blt.cmd_list_dword[0]);
                        //pclog(".\n");
                    }
                }
                break;

            case 0x14:
                gd54xx->blt.src_addr = (gd54xx->blt.src_addr & 0xffff00) | val;
                break;
            case 0x15:
                gd54xx->blt.src_addr = (gd54xx->blt.src_addr & 0xff00ff) | (val << 8);
                break;
            case 0x16:
                gd54xx->blt.src_addr = (gd54xx->blt.src_addr & 0x00ffff) | (val << 16);
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.src_addr &= 0x3fffff;
                else
                    gd54xx->blt.src_addr &= 0x1fffff;

                gd54xx->blt.src_addr_last = gd54xx->blt.src_addr;
                break;

            case 0x17:
                gd54xx->blt.mask = val;
                break;
            case 0x18:
                gd54xx->blt.mode = val;
                gd543x_recalc_mapping(gd54xx);
                gd54xx->blt.mode_backup = gd54xx->blt.mode;
                break;

            case 0x1a:
                gd54xx->blt.rop = val;
                gd54xx->blt.rop_backup = gd54xx->blt.rop;
                break;

            case 0x1b:
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436) {
                    gd54xx->blt.modeext = val;
                    if (!(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST)) {
                        gd54xx->blt.cmd_list_dword[0] = 0x00000000;
                        gd54xx->blt.cmd_list_dword[1] = 0x00000000;
                        gd54xx->blt.cmd_list_dword[2] = 0x00000000;
                        gd54xx->blt.cmd_list_dword[3] = 0x00000000;
                    }
                    gd54xx->blt.modeext_backup = gd54xx->blt.modeext;
                }
                break;

            case 0x1c:
                gd54xx->blt.trans_col = (gd54xx->blt.trans_col & 0xff00) | val;
                break;
            case 0x1d:
                gd54xx->blt.trans_col = (gd54xx->blt.trans_col & 0x00ff) | (val << 8);
                break;

            case 0x20:
                gd54xx->blt.trans_mask = (gd54xx->blt.trans_mask & 0xff00) | val;
                break;
            case 0x21:
                gd54xx->blt.trans_mask = (gd54xx->blt.trans_mask & 0x00ff) | (val << 8);
                break;

            case 0x28:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.dst_start_x = (gd54xx->blt.dst_start_x & 0xff00) | val;
                break;
            case 0x29:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.dst_start_x = (gd54xx->blt.dst_start_x & 0x00ff) | (val << 8);
                break;

            case 0x2a:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.dst_start_y = (gd54xx->blt.dst_start_y & 0xff00) | val;
                break;
            case 0x2b:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                    gd54xx->blt.dst_start_y = (gd54xx->blt.dst_start_y & 0x00ff) | (val << 8);

                    if ((gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC) &&
                        (gd54xx->blt.status & CIRRUS_BLT_AUTOSTART) &&
                        !(gd54xx->blt.status & CIRRUS_BLT_BUSY)) {
                        //pclog("DEST XY Start dword0=%08x, modeext=%02x.\n", gd54xx->blt.cmd_list_dword[0], gd54xx->blt.modeext);
                        gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                        if (!gd54xx->blt.blit_list_continue)
                            gd54xx_last_command_params(gd54xx, svga);

                        gd54xx_start_blit(0, -1, gd54xx, svga);
                        //pclog(".\n");
                    }
                }
                break;

            case 0x2c:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_x = (gd54xx->blt.src_start_x & 0xff00) | val;
                break;
            case 0x2d:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_x = (gd54xx->blt.src_start_x & 0x00ff) | (val << 8);
                break;

            case 0x2e:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_y = (gd54xx->blt.src_start_y & 0xff00) | val;
                break;
            case 0x2f:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_y = (gd54xx->blt.src_start_y & 0x00ff) | (val << 8);
                break;

            case 0x30:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_x = (gd54xx->blt.clip_start_x & 0xff00) | val;
                break;
            case 0x31:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_x = (gd54xx->blt.clip_start_x & 0x00ff) | (val << 8);
                break;

            case 0x32:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_y = (gd54xx->blt.clip_start_y & 0xff00) | val;
                break;
            case 0x33:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_y = (gd54xx->blt.clip_start_y & 0x00ff) | (val << 8);
                break;

            case 0x34:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_x = (gd54xx->blt.clip_end_x & 0xff00) | val;
                break;
            case 0x35:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_x = (gd54xx->blt.clip_end_x & 0x00ff) | (val << 8);
                break;

            case 0x36:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_y = (gd54xx->blt.clip_end_y & 0xff00) | val;
                break;
            case 0x37:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_y = (gd54xx->blt.clip_end_y & 0x00ff) | (val << 8);
                break;

            case 0x40:
                old                = gd54xx->blt.status;
                if (gd54xx_blt_logging())
                    pclog("CL BLT: GR31 = %02X (was %02X)\n", val, old);
                /* The progress bit is read-only. */
                gd54xx->blt.status = val & ~CIRRUS_BLT_PROGRESS;
                gd543x_recalc_mapping(gd54xx);
                if (!(old & CIRRUS_BLT_RESET) && (gd54xx->blt.status & CIRRUS_BLT_RESET))
                    gd54xx_reset_blit(gd54xx);
                else if (!(old & CIRRUS_BLT_START) && (gd54xx->blt.status & CIRRUS_BLT_START)) {
                    gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                    gd54xx_start_blit(0, 0xffffffff, gd54xx, svga);
                }
                break;

            default:
                break;
        }
    } else if (gd54xx->mmio_vram_overlap)
        gd54xx_write(addr, val, svga);
}

static void
gd543x_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    if (!gd543x_do_mmio(svga, addr) && !gd54xx->blt.ms_is_dest && gd54xx->countminusone &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_mem_sys_src_write(gd54xx, val, 0);
        return;
    }

    gd543x_mmio_write(addr, val, priv);
}

static void
gd543x_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    if (gd543x_do_mmio(svga, addr)) {
        gd543x_mmio_write(addr, val & 0xff, gd54xx);
        gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
    } else if (gd54xx->mmio_vram_overlap) {
        if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
            !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
            gd543x_mmio_write(addr, val & 0xff, gd54xx);
            gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
        } else {
            gd54xx_write(addr, val, svga);
            gd54xx_write(addr + 1, val >> 8, svga);
        }
    }
}

static void
gd543x_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    if (gd543x_do_mmio(svga, addr)) {
        gd543x_mmio_write(addr, val & 0xff, gd54xx);
        gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
        gd543x_mmio_write(addr + 2, val >> 16, gd54xx);
        gd543x_mmio_write(addr + 3, val >> 24, gd54xx);
    } else if (gd54xx->mmio_vram_overlap) {
        if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
            !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
            gd543x_mmio_write(addr, val & 0xff, gd54xx);
            gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
            gd543x_mmio_write(addr + 2, val >> 16, gd54xx);
            gd543x_mmio_write(addr + 3, val >> 24, gd54xx);
        } else {
            gd54xx_write(addr, val, svga);
            gd54xx_write(addr + 1, val >> 8, svga);
            gd54xx_write(addr + 2, val >> 16, svga);
            gd54xx_write(addr + 3, val >> 24, svga);
        }
    }
}

static uint8_t
gd543x_mmio_read(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint8_t   ret    = 0xff;

    if (gd543x_do_mmio(svga, addr)) {
        switch (addr & 0xff) {
            case 0x00:
                ret = gd54xx->blt.bg_col & 0xff;
                break;
            case 0x01:
                ret = (gd54xx->blt.bg_col >> 8) & 0xff;
                break;
            case 0x02:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.bg_col >> 16) & 0xff;
                break;
            case 0x03:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.bg_col >> 24) & 0xff;
                break;

            case 0x04:
                ret = gd54xx->blt.fg_col & 0xff;
                break;
            case 0x05:
                ret = (gd54xx->blt.fg_col >> 8) & 0xff;
                break;
            case 0x06:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.fg_col >> 16) & 0xff;
                break;
            case 0x07:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.fg_col >> 24) & 0xff;
                break;

            case 0x08:
                ret = gd54xx->blt.width & 0xff;
                break;
            case 0x09:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.width >> 8) & 0x1f;
                else
                    ret = (gd54xx->blt.width >> 8) & 0x07;
                break;
            case 0x0a:
                ret = gd54xx->blt.height & 0xff;
                break;
            case 0x0b:
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                    ret = (gd54xx->blt.height >> 8) & 0x07;
                else
                    ret = (gd54xx->blt.height >> 8) & 0x03;
                break;
            case 0x0c:
                ret = gd54xx->blt.dst_pitch & 0xff;
                break;
            case 0x0d:
                ret = (gd54xx->blt.dst_pitch >> 8) & 0x1f;
                break;
            case 0x0e:
                ret = gd54xx->blt.src_pitch & 0xff;
                break;
            case 0x0f:
                ret = (gd54xx->blt.src_pitch >> 8) & 0x1f;
                break;

            case 0x10:
                ret = gd54xx->blt.dst_addr & 0xff;
                break;
            case 0x11:
                ret = (gd54xx->blt.dst_addr >> 8) & 0xff;
                break;
            case 0x12:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.dst_addr >> 16) & 0x3f;
                else
                    ret = (gd54xx->blt.dst_addr >> 16) & 0x1f;

                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret |= (((gd54xx->blt.cmd_list >> 8) & 0x03) << 6);
                break;
            case 0x13:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.cmd_list >> 10) & 0xff;
                break;

            case 0x14:
                ret = gd54xx->blt.src_addr & 0xff;
                break;
            case 0x15:
                ret = (gd54xx->blt.src_addr >> 8) & 0xff;
                break;
            case 0x16:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.src_addr >> 16) & 0x3f;
                else
                    ret = (gd54xx->blt.src_addr >> 16) & 0x1f;
                break;

            case 0x17:
                ret = gd54xx->blt.mask;
                break;
            case 0x18:
                ret = gd54xx->blt.mode;
                break;

            case 0x1a:
                ret = gd54xx->blt.rop;
                break;

            case 0x1b:
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                    ret = gd54xx->blt.modeext;
                break;

            case 0x1c:
                ret = gd54xx->blt.trans_col & 0xff;
                break;
            case 0x1d:
                ret = (gd54xx->blt.trans_col >> 8) & 0xff;
                break;

            case 0x20:
                ret = gd54xx->blt.trans_mask & 0xff;
                break;
            case 0x21:
                ret = (gd54xx->blt.trans_mask >> 8) & 0xff;
                break;

            case 0x28:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.dst_start_x & 0xff;
                break;
            case 0x29:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.dst_start_x >> 8) & 0xff;
                break;

            case 0x2a:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.dst_start_y & 0xff;
                break;
            case 0x2b:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.dst_start_y >> 8) & 0xff;
                break;

            case 0x2c:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.src_start_x & 0xff;
                break;
            case 0x2d:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.src_start_x >> 8) & 0xff;
                break;

            case 0x2e:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.src_start_y & 0xff;
                break;
            case 0x2f:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.src_start_y >> 8) & 0xff;
                break;

            case 0x30:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_start_x & 0xff;
                break;
            case 0x31:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_start_x >> 8) & 0xff;
                break;

            case 0x32:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_start_y & 0xff;
                break;
            case 0x33:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_start_y >> 8) & 0xff;
                break;

            case 0x34:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_end_x & 0xff;
                break;
            case 0x35:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_end_x >> 8) & 0xff;
                break;

            case 0x36:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_end_y & 0xff;
                break;
            case 0x37:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_end_y >> 8) & 0xff;
                break;

            case 0x40:
                ret = gd54xx->blt.status;
                break;

            default:
                break;
        }
    } else if (gd54xx->mmio_vram_overlap)
        ret = gd54xx_read(addr, svga);
    else if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
             !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        ret = gd54xx_mem_sys_dest_read(gd54xx, 0);

    return ret;
}

static uint16_t
gd543x_mmio_readw(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint16_t  ret    = 0xffff;

    if (gd543x_do_mmio(svga, addr))
        ret = gd543x_mmio_read(addr, gd54xx) | (gd543x_mmio_read(addr + 1, gd54xx) << 8);
    else if (gd54xx->mmio_vram_overlap)
        ret = gd54xx_read(addr, svga) | (gd54xx_read(addr + 1, svga) << 8);
    else if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
             !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd543x_mmio_read(addr, priv);
        ret |= gd543x_mmio_read(addr + 1, priv) << 8;
        return ret;
    }

    return ret;
}

static uint32_t
gd543x_mmio_readl(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint32_t  ret    = 0xffffffff;

    if (gd543x_do_mmio(svga, addr))
        ret = gd543x_mmio_read(addr, gd54xx) | (gd543x_mmio_read(addr + 1, gd54xx) << 8) |
              (gd543x_mmio_read(addr + 2, gd54xx) << 16) |
              (gd543x_mmio_read(addr + 3, gd54xx) << 24);
    else if (gd54xx->mmio_vram_overlap)
        ret = gd54xx_read(addr, svga) | (gd54xx_read(addr + 1, svga) << 8) |
              (gd54xx_read(addr + 2, svga) << 16) | (gd54xx_read(addr + 3, svga) << 24);
    else if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
             !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd543x_mmio_read(addr, priv);
        ret |= gd543x_mmio_read(addr + 1, priv) << 8;
        ret |= gd543x_mmio_read(addr + 2, priv) << 16;
        ret |= gd543x_mmio_read(addr + 3, priv) << 24;
        return ret;
    }

    return ret;
}

static void
gd5480_vgablt_write(uint32_t addr, uint8_t val, void *priv)
{
    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        gd543x_mmio_writeb((addr & 0x000000ff) | 0x000b8000, val, priv);
    else if (addr < 0x00000100)
        gd54xx_out(0x03c0 + addr, val, priv);
}

static void
gd5480_vgablt_writew(uint32_t addr, uint16_t val, void *priv)
{
    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        gd543x_mmio_writew((addr & 0x000000ff) | 0x000b8000, val, priv);
    else if (addr < 0x00000100) {
        gd5480_vgablt_write(addr, val & 0xff, priv);
        gd5480_vgablt_write(addr + 1, val >> 8, priv);
    }
}

static void
gd5480_vgablt_writel(uint32_t addr, uint32_t val, void *priv)
{
    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        gd543x_mmio_writel((addr & 0x000000ff) | 0x000b8000, val, priv);
    else if (addr < 0x00000100) {
        gd5480_vgablt_writew(addr, val & 0xffff, priv);
        gd5480_vgablt_writew(addr + 2, val >> 16, priv);
    }
}

static uint8_t
gd5480_vgablt_read(uint32_t addr, void *priv)
{
    uint8_t ret = 0xff;

    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        ret = gd543x_mmio_read((addr & 0x000000ff) | 0x000b8000, priv);
    else if (addr < 0x00000100)
        ret = gd54xx_in(0x03c0 + addr, priv);

    return ret;
}

static uint16_t
gd5480_vgablt_readw(uint32_t addr, void *priv)
{
    uint16_t ret = 0xffff;

    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        ret = gd543x_mmio_readw((addr & 0x000000ff) | 0x000b8000, priv);
    else if (addr < 0x00000100) {
        ret = gd5480_vgablt_read(addr, priv);
        ret |= (gd5480_vgablt_read(addr + 1, priv) << 8);
    }
    return ret;
}

static uint32_t
gd5480_vgablt_readl(uint32_t addr, void *priv)
{
    uint32_t ret = 0xffffffff;

    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        ret = gd543x_mmio_readl((addr & 0x000000ff) | 0x000b8000, priv);
    else if (addr < 0x00000100) {
        ret = gd5480_vgablt_readw(addr, priv);
        ret |= (gd5480_vgablt_readw(addr + 2, priv) << 16);
    }
    return ret;
}

static uint8_t
gd54xx_color_expand(gd54xx_t *gd54xx, int mask, int shift)
{
    uint8_t ret;

    if (gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP)
        ret = gd54xx->blt.fg_col >> (shift << 3);
    else
        ret = mask ? (gd54xx->blt.fg_col >> (shift << 3)) : (gd54xx->blt.bg_col >> (shift << 3));

    return ret;
}

static int
gd54xx_get_pixel_width(gd54xx_t *gd54xx)
{
    int ret = 1;

    switch (gd54xx->blt.mode & CIRRUS_BLTMODE_PIXELWIDTHMASK) {
        case CIRRUS_BLTMODE_PIXELWIDTH8:
            ret = 1;
            break;
        case CIRRUS_BLTMODE_PIXELWIDTH16:
            ret = 2;
            break;
        case CIRRUS_BLTMODE_PIXELWIDTH24:
            ret = 3;
            break;
        case CIRRUS_BLTMODE_PIXELWIDTH32:
            ret = 4;
            break;

        default:
            break;
    }

    return ret;
}

static void
gd54xx_blit(gd54xx_t *gd54xx, uint8_t mask, uint8_t *dst, uint8_t target, int skip)
{
    int is_transp;
    int is_bgonly;

    /*
       skip indicates whether or not it is a pixel to be skipped (used for left skip);
       mask indicates transparency or not (only when transparent comparison is enabled):
           color expand: direct pattern bit; 1 = write, 0 = do not write
                         (the other way around in inverse mode);
       normal 8-bpp or 16-bpp: does not match transparent color = write,
                               matches transparent color = do not write
     */

    /* Make sure to always ignore transparency and skip in case of mem sys dest. */
    is_transp = (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST) ?
                    0 : (gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP);
    is_bgonly = (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST) ?
                    0 : (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_BACKGROUNDONLY);
    skip      = (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST) ? 0 : skip;

    if (is_transp) {
        if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
            mask = !mask;

        /* If mask is 1 and it is not a pixel to be skipped, write it. */
        if (mask && !skip)
            *dst = target;
    } else if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && is_bgonly) {
        /* If mask is 1 or it is not a pixel to be skipped, write it.
           (Skip only background pixels.) */
        if (mask || !skip)
            *dst = target;
    } else {
        /* If if it is not a pixel to be skipped, write it. */
        if (!skip)
            *dst = target;
    }
}

static int
gd54xx_transparent_comp(gd54xx_t *gd54xx, uint32_t xx, uint8_t src)
{
    svga_t *svga = &gd54xx->svga;
    int     ret  = 1;

    if ((gd54xx->blt.pixel_width <= 2) && gd54xx_has_transp(svga, 0)) {
        ret = src ^ ((uint8_t *) &(gd54xx->blt.trans_col))[xx];
        if (gd54xx_has_transp(svga, 1))
            ret &= ~(((uint8_t *) &(gd54xx->blt.trans_mask))[xx]);
        ret = !ret;
    }

    return ret;
}

static void
gd54xx_pattern_copy(gd54xx_t *gd54xx)
{
    uint8_t  target;
    uint8_t  src;
    uint8_t *dst;
    int      pattern_y;
    int      pattern_pitch;
    uint32_t bitmask = 0;
    uint32_t pixel;
    uint32_t srca;
    uint32_t srca2;
    uint32_t dsta;
    svga_t  *svga = &gd54xx->svga;

    pattern_pitch = gd54xx->blt.pixel_width << 3;

    if (gd54xx->blt.pixel_width == 3)
        pattern_pitch = 32;

    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
        pattern_pitch = 1;

    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC) {
        gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
        gd54xx->blt.dst_y_pos = gd54xx->blt.dst_start_y;
        dsta = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
    } else
        dsta = gd54xx->blt.dst_addr & gd54xx->vram_mask;

    /* The vertical offset is in the three low-order bits of the Source Address register. */
    pattern_y = gd54xx->blt.src_addr & 0x07;

    /* Mode             Pattern bytes   Pattern line bytes
       ---------------------------------------------------
       Color Expansion    8              1
       8-bpp             64              8
       16-bpp           128             16
       24-bpp           256             32
       32-bpp           256             32
     */

    /* The boundary has to be equal to the size of the pattern. */
    srca = (gd54xx->blt.src_addr & ~0x07) & gd54xx->vram_mask;

    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC) {
        uint16_t clip_l = gd54xx->blt.clip_start_x * gd54xx->blt.pixel_width;
        uint16_t clip_r = (gd54xx->blt.clip_end_x * gd54xx->blt.pixel_width) + gd54xx->blt.pixel_width - 1;
        uint16_t clip_t = gd54xx->blt.clip_start_y;
        uint16_t clip_b = gd54xx->blt.clip_end_y;
        int xx = 0;
        uint16_t x = 0;
        uint16_t y = 0;

        /* Go to the correct pattern line. */
        srca2 = srca + (pattern_y * pattern_pitch);
        pixel = 0;
        gd54xx->blt.width_xy = gd54xx->blt.width * gd54xx->blt.pixel_width;

        while (y <= gd54xx->blt.height) {
            if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_SOLIDFILL)
                    bitmask = 1;
                else
                    bitmask = svga->vram[srca2 & gd54xx->vram_mask] & (0x80 >> pixel);
            }
            while (xx < gd54xx->blt.pixel_width) {
                if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_CLIP_RECTANGLE) {
                    if (((gd54xx->blt.dst_x_pos + xx) >= clip_l) && ((gd54xx->blt.dst_x_pos + xx) <= clip_r) &&
                        (gd54xx->blt.dst_y_pos >= clip_t) && (gd54xx->blt.dst_y_pos <= clip_b)) {
                        if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                            src = gd54xx_color_expand(gd54xx, bitmask, xx);
                        else {
                            src     = svga->vram[(srca2 + (x % (gd54xx->blt.pixel_width << 3)) + xx) & gd54xx->vram_mask];
                            bitmask = gd54xx_transparent_comp(gd54xx, xx, src);
                        }
                        dst    = &(svga->vram[(dsta + gd54xx->blt.dst_x_pos + xx) & gd54xx->vram_mask]);
                        target = *dst;
                        gd54xx_rop(gd54xx, &target, &target, &src);
                        if (gd54xx->blt.pixel_width == 3)
                            gd54xx_blit(gd54xx, bitmask, dst, target, ((x + xx) < gd54xx->blt.pattern_x));
                        else
                            gd54xx_blit(gd54xx, bitmask, dst, target, (x < gd54xx->blt.pattern_x));
                    }
                } else {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        src = gd54xx_color_expand(gd54xx, bitmask, xx);
                    else {
                        src     = svga->vram[(srca2 + (x % (gd54xx->blt.pixel_width << 3)) + xx) & gd54xx->vram_mask];
                        bitmask = gd54xx_transparent_comp(gd54xx, xx, src);
                    }
                    dst    = &(svga->vram[(dsta + gd54xx->blt.dst_x_pos + xx) & gd54xx->vram_mask]);
                    target = *dst;
                    gd54xx_rop(gd54xx, &target, &target, &src);
                    if (gd54xx->blt.pixel_width == 3)
                        gd54xx_blit(gd54xx, bitmask, dst, target, ((x + xx) < gd54xx->blt.pattern_x));
                    else
                        gd54xx_blit(gd54xx, bitmask, dst, target, (x < gd54xx->blt.pattern_x));
                }
                xx++;
                if (xx == gd54xx->blt.pixel_width) {
                    xx = 0;
                    break;
                }
            }
            pixel = (pixel + 1) & 7;
            gd54xx->blt.dst_x_pos += gd54xx->blt.pixel_width;
            gd54xx_mark(gd54xx, ((dsta + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask));

            x += gd54xx->blt.pixel_width;
            if (x > gd54xx->blt.width_xy) {
                x = 0;

                pattern_y = (pattern_y + 1) & 7;

                /* Go to the correct pattern line. */
                srca2 = srca + (pattern_y * pattern_pitch);
                pixel = 0;

                gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
                gd54xx->blt.dst_y_pos++;
                dsta = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);

                y++;
                if (y > gd54xx->blt.height)
                    break;
            }
        }
    } else {
        for (uint16_t y = 0; y <= gd54xx->blt.height; y++) {
            /* Go to the correct pattern line. */
            srca2 = srca + (pattern_y * pattern_pitch);
            pixel = 0;
            for (uint16_t x = 0; x <= gd54xx->blt.width; x += gd54xx->blt.pixel_width) {
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_SOLIDFILL)
                        bitmask = 1;
                    else
                        bitmask = svga->vram[srca2 & gd54xx->vram_mask] & (0x80 >> pixel);
                }
                for (int xx = 0; xx < gd54xx->blt.pixel_width; xx++) {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        src = gd54xx_color_expand(gd54xx, bitmask, xx);
                    else {
                        src     = svga->vram[(srca2 + (x % (gd54xx->blt.pixel_width << 3)) + xx) & gd54xx->vram_mask];
                        bitmask = gd54xx_transparent_comp(gd54xx, xx, src);
                    }
                    dst    = &(svga->vram[(dsta + x + xx) & gd54xx->vram_mask]);
                    target = *dst;
                    gd54xx_rop(gd54xx, &target, &target, &src);
                    if (gd54xx->blt.pixel_width == 3)
                        gd54xx_blit(gd54xx, bitmask, dst, target, ((x + xx) < gd54xx->blt.pattern_x));
                    else
                        gd54xx_blit(gd54xx, bitmask, dst, target, (x < gd54xx->blt.pattern_x));
                }
                pixel = (pixel + 1) & 7;
                gd54xx_mark(gd54xx, ((dsta + x) & gd54xx->vram_mask));
            }
            pattern_y = (pattern_y + 1) & 7;
            dsta += gd54xx->blt.dst_pitch;
        }
    }
}

static void
gd54xx_reset_blit(gd54xx_t *gd54xx)
{
    gd54xx->countminusone = 0;
    gd54xx->blt.status &= ~(CIRRUS_BLT_START | CIRRUS_BLT_BUSY | CIRRUS_BLT_FIFOUSED);
}

/* Each blit is either 1 byte -> 1 byte (non-color expand blit)
   or 1 byte -> 8/16/24/32 bytes (color expand blit). */
static void
gd54xx_mem_sys_src(gd54xx_t *gd54xx, uint32_t cpu_dat, uint32_t count)
{
    uint8_t *dst = NULL;
    uint8_t  exp;
    uint8_t  target;
    uint16_t clip_l = gd54xx->blt.clip_start_x * gd54xx->blt.pixel_width;
    uint16_t clip_r = (gd54xx->blt.clip_end_x * gd54xx->blt.pixel_width) + gd54xx->blt.pixel_width - 1;
    uint16_t clip_t = gd54xx->blt.clip_start_y;
    uint16_t clip_b = gd54xx->blt.clip_end_y;
    int      mask_shift;
    int      x_width = gd54xx->blt.pixel_width;
    uint32_t byte_pos = 0;
    uint32_t bitmask = 0;
    svga_t  *svga = &gd54xx->svga;

    gd54xx->blt.ms_is_dest = 0;

    if (gd54xx->blt.mode & (CIRRUS_BLTMODE_MEMSYSDEST | CIRRUS_BLTMODE_PATTERNCOPY))
        gd54xx_reset_blit(gd54xx);
    else if (count == 0xffffffff) {
        gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr;
        gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr;
        gd54xx->blt.x_count = gd54xx->blt.xx_count = 0;
        gd54xx->blt.y_count                        = 0;
        gd54xx->countminusone                      = 1;
        gd54xx->blt.sys_src32                      = 0x00000000;
        gd54xx->blt.sys_cnt                        = 0;
        if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
            gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
            gd54xx->blt.dst_y_pos = gd54xx->blt.dst_start_y;

            gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
            gd54xx->blt.width_xy = 0;
            gd54xx->blt.x_max_xy = 0;

            if (gd54xx->blt.dir == -1)
                gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
        }
    } else if (gd54xx->countminusone) {
        if (!(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) ||
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_DWORDGRANULARITY)) {
            if (!gd54xx->blt.xx_count && !gd54xx->blt.x_count)
                byte_pos = (((gd54xx->blt.mask >> 5) & 3) << 3);
            else
                byte_pos = 0;

            mask_shift = 31 - byte_pos;
            if (!(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                cpu_dat >>= byte_pos;
            else
                /*
                   The dword has been assembled from the host byte stream in little
                   endian order, but the color expansion consumes it from the most
                   significant bit downwards, and "the most-significant bit of the
                   first source byte is expanded to the first pixel in the
                   destination" (CL-GD5446 TRM, GR30 bit 7). Swap the bytes so the
                   first byte written by the host is the first one expanded - this
                    also makes the GR2F[6:5] source byte skip select the correct byte.
                */
                cpu_dat = (cpu_dat >> 24) | ((cpu_dat >> 8) & 0x0000ff00) |
                          ((cpu_dat << 8) & 0x00ff0000) | (cpu_dat << 24);
        } else
            mask_shift = 7;

        if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
            while (mask_shift > -1) {
                if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_CLIP_RECTANGLE) {
                    if ((gd54xx->blt.dst_x_pos >= clip_l) && (gd54xx->blt.dst_x_pos <= clip_r) &&
                        (gd54xx->blt.dst_y_pos >= clip_t) && (gd54xx->blt.dst_y_pos <= clip_b)) {
                        if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                            bitmask = (cpu_dat >> mask_shift) & 0x01;
                            exp = gd54xx_color_expand(gd54xx, bitmask, gd54xx->blt.xx_count);
                        } else {
                            exp = cpu_dat & 0xff;
                            bitmask = gd54xx_transparent_comp(gd54xx, gd54xx->blt.xx_count, exp);
                        }
                        dst = &(svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask]);
                        target = *dst;
                        gd54xx_rop(gd54xx, &target, &target, &exp);
                        if ((gd54xx->blt.pixel_width == 3) && (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                            gd54xx_blit(gd54xx, bitmask, dst, target,
                                        ((gd54xx->blt.x_count + gd54xx->blt.xx_count) < gd54xx->blt.pattern_x));
                        else {
                            gd54xx_blit(gd54xx, bitmask, dst, target, (gd54xx->blt.x_count < gd54xx->blt.pattern_x));
                        }
                        gd54xx_mark(gd54xx, ((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask));
                    }
                } else {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                        bitmask = (cpu_dat >> mask_shift) & 0x01;
                        exp = gd54xx_color_expand(gd54xx, bitmask, gd54xx->blt.xx_count);
                    } else {
                        exp = cpu_dat & 0xff;
                        bitmask = gd54xx_transparent_comp(gd54xx, gd54xx->blt.xx_count, exp);
                    }

                    dst = &(svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask]);
                    target = *dst;
                    gd54xx_rop(gd54xx, &target, &target, &exp);
                    if ((gd54xx->blt.pixel_width == 3) && (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                        gd54xx_blit(gd54xx, bitmask, dst, target,
                                    ((gd54xx->blt.x_count + gd54xx->blt.xx_count) < gd54xx->blt.pattern_x));
                    else
                        gd54xx_blit(gd54xx, bitmask, dst, target, (gd54xx->blt.x_count < gd54xx->blt.pattern_x));

                    gd54xx_mark(gd54xx, ((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask));
                }

                gd54xx->blt.dst_x_pos += gd54xx->blt.dir;

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                    gd54xx->blt.xx_count = (gd54xx->blt.xx_count + 1) % gd54xx->blt.pixel_width;

                if (!gd54xx->blt.xx_count) {
                    /* 1 mask bit = 1 blitted pixel */
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        mask_shift--;
                    else {
                        cpu_dat >>= 8;
                        mask_shift -= 8;
                    }

                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + gd54xx->blt.pixel_width) % (gd54xx->blt.width + 1);
                        gd54xx->blt.width_xy++;
                    } else {
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + 1) % ((gd54xx->blt.width + 1) * x_width);
                        gd54xx->blt.x_max_xy++;
                        if (gd54xx->blt.x_max_xy == gd54xx->blt.pixel_width) {
                            gd54xx->blt.width_xy++;
                            gd54xx->blt.x_max_xy = 0;
                        }
                    }

                    if (gd54xx->blt.width_xy > gd54xx->blt.width) {
                        gd54xx->blt.y_count = (gd54xx->blt.y_count + 1) % (gd54xx->blt.height + 1);
                        gd54xx->blt.width_xy = 0;
                        gd54xx->blt.x_max_xy = 0;
                        if (gd54xx->blt.y_count) {
                            gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;

                            if (gd54xx->blt.dir == -1) {
                                gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
                            }
                            gd54xx->blt.dst_y_pos += gd54xx->blt.dir;

                            gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
                        } else
                            gd54xx_reset_blit(gd54xx);

                        break;
                    }
                }
            }
        } else {
            while (mask_shift > -1) {
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    bitmask = (cpu_dat >> mask_shift) & 0x01;
                    exp     = gd54xx_color_expand(gd54xx, bitmask, gd54xx->blt.xx_count);
                } else {
                    exp     = cpu_dat & 0xff;
                    bitmask = gd54xx_transparent_comp(gd54xx, gd54xx->blt.xx_count, exp);
                }

                dst    = &(svga->vram[gd54xx->blt.dst_addr_backup & gd54xx->vram_mask]);
                target = *dst;
                gd54xx_rop(gd54xx, &target, &target, &exp);
                if ((gd54xx->blt.pixel_width == 3) && (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                    gd54xx_blit(gd54xx, bitmask, dst, target,
                                ((gd54xx->blt.x_count + gd54xx->blt.xx_count) < gd54xx->blt.pattern_x));
                else
                    gd54xx_blit(gd54xx, bitmask, dst, target, (gd54xx->blt.x_count < gd54xx->blt.pattern_x));

                gd54xx->blt.dst_addr_backup += gd54xx->blt.dir;

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                    gd54xx->blt.xx_count = (gd54xx->blt.xx_count + 1) % gd54xx->blt.pixel_width;

                gd54xx_mark(gd54xx, (gd54xx->blt.dst_addr_backup & gd54xx->vram_mask));

                if (!gd54xx->blt.xx_count) {
                    /* 1 mask bit = 1 blitted pixel */
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        mask_shift--;
                    else {
                        cpu_dat >>= 8;
                        mask_shift -= 8;
                    }

                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + gd54xx->blt.pixel_width) % (gd54xx->blt.width + 1);
                    else
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + 1) % (gd54xx->blt.width + 1);

                    if (!gd54xx->blt.x_count) {
                        gd54xx->blt.y_count = (gd54xx->blt.y_count + 1) % (gd54xx->blt.height + 1);
                        if (gd54xx->blt.y_count)
                            gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr +
                                                          (gd54xx->blt.dst_pitch * gd54xx->blt.y_count *
                                                           gd54xx->blt.dir);
                        else
                            /* If we're here, the blit is over, reset. */
                            gd54xx_reset_blit(gd54xx);
                        /* Stop blitting and request new data if end of line reached. */
                        break;
                    }
                }
            }
        }
    }
}

static void
gd54xx_normal_blit(uint32_t count, gd54xx_t *gd54xx, svga_t *svga)
{
    uint8_t  src   = 0;
    uint8_t  dst;
    uint16_t width = gd54xx->blt.width;
    uint16_t clip_l = gd54xx->blt.clip_start_x * gd54xx->blt.pixel_width;
    uint16_t clip_r = (gd54xx->blt.clip_end_x * gd54xx->blt.pixel_width) + gd54xx->blt.pixel_width - 1;
    uint16_t clip_t = gd54xx->blt.clip_start_y;
    uint16_t clip_b = gd54xx->blt.clip_end_y;
    uint16_t x_width = 0;
    int      x_max_xy_count = 0;
    int      x_max = 0;
    int      shift = 0;
    uint32_t mask = 0;
    uint32_t src_addr = gd54xx->blt.src_addr;
    uint32_t dst_addr = gd54xx->blt.dst_addr;

    x_max = gd54xx->blt.pixel_width << 3;

    gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr;
    gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr;
    gd54xx->blt.height_internal = gd54xx->blt.height;
    gd54xx->blt.x_count         = 0;
    gd54xx->blt.y_count         = 0;

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
        (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
        gd54xx->blt.src_x_pos = gd54xx->blt.src_start_x * gd54xx->blt.pixel_width;
        gd54xx->blt.src_y_pos = gd54xx->blt.src_start_y;
        gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
        gd54xx->blt.dst_y_pos = gd54xx->blt.dst_start_y;
        gd54xx->blt.src_addr_xy = gd54xx->blt.src_addr + (gd54xx->blt.src_y_pos * gd54xx->blt.src_pitch);
        gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
        //pclog("Normal blit: SRCPitch=%d, DSTPitch=%d, width=%d, height=%d, dx=%d, dxpos=%d, dy=%d, cx=%d, cy=%d, cl=%d, cr=%d, csx=%d, cex=%d, dir=%d.\n", gd54xx->blt.src_pitch, gd54xx->blt.dst_pitch, gd54xx->blt.width, gd54xx->blt.height, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_start_x, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, clip_l, clip_r, gd54xx->blt.clip_start_x, gd54xx->blt.clip_end_x, gd54xx->blt.dir);

        if (gd54xx->blt.dir == -1) {
            gd54xx->blt.src_x_pos += (gd54xx->blt.pixel_width - 1);
            gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
        }

        if (gd54xx->blt.dir == -1)
            gd54xx->blt.x_count = (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) ? x_max : 8;

        while (count--) {
            src  = 0;
            mask = 0;

            if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_CLIP_RECTANGLE) {
                //pclog("XY Clipping Blit: pix=%d, DSTX=%d, DSTY=%d, SRCX=%d, SRCY=%d, cl=%d, cr=%d, xcount=%d, xx=%d, width=%d, height=%d, modeext=%02x.\n", gd54xx->blt.pixel_width, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, clip_l, clip_r, gd54xx->blt.x_count, xx, width, gd54xx->blt.height_internal, gd54xx->blt.modeext);
                if ((gd54xx->blt.dst_x_pos >= clip_l) && (gd54xx->blt.dst_x_pos <= clip_r) &&
                    (gd54xx->blt.dst_y_pos >= clip_t) && (gd54xx->blt.dst_y_pos <= clip_b)) {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                        mask  = svga->vram[src_addr & gd54xx->vram_mask] & (0x80 >> ((gd54xx->blt.x_count) / gd54xx->blt.pixel_width));
                        shift = ((gd54xx->blt.x_count) % gd54xx->blt.pixel_width);
                        src = gd54xx_color_expand(gd54xx, mask, shift);
                    } else {
                        src = svga->vram[(gd54xx->blt.src_addr_xy + gd54xx->blt.src_x_pos) & gd54xx->vram_mask];
                        mask = 1;
                    }

                    dst = svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask];
                    gd54xx_mark(gd54xx, ((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask));
                    gd54xx_rop(gd54xx, &dst, &dst, (const uint8_t *) &src);

                    if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
                        mask = !mask;

                    /* This handles 8bpp and 16bpp non-color-expanding transparent comparisons. */
                    if ((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) &&
                        !(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
                        ((gd54xx->blt.mode & CIRRUS_BLTMODE_PIXELWIDTHMASK) <= CIRRUS_BLTMODE_PIXELWIDTH16) &&
                        (src != ((gd54xx->blt.trans_mask >> (shift << 3)) & 0xff)))
                        mask = 0;

                    if ((((gd54xx->blt.width) - width) >= gd54xx->blt.pattern_x) &&
                        !((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) && !mask))
                        svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask] = dst;
                }
            } else {
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    mask  = svga->vram[src_addr & gd54xx->vram_mask] & (0x80 >> ((gd54xx->blt.x_count) / gd54xx->blt.pixel_width));
                    shift = (gd54xx->blt.x_count % gd54xx->blt.pixel_width);
                    src = gd54xx_color_expand(gd54xx, mask, shift);
                } else {
                    src = svga->vram[(gd54xx->blt.src_addr_xy + gd54xx->blt.src_x_pos) & gd54xx->vram_mask];
                    mask = 1;
                }

                dst = svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask];
                gd54xx_mark(gd54xx, ((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask));
                gd54xx_rop(gd54xx, &dst, &dst, (const uint8_t *) &src);

                if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
                    mask = !mask;

                /* This handles 8bpp and 16bpp non-color-expanding transparent comparisons. */
                if ((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) &&
                    !(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
                    ((gd54xx->blt.mode & CIRRUS_BLTMODE_PIXELWIDTHMASK) <= CIRRUS_BLTMODE_PIXELWIDTH16) &&
                    (src != ((gd54xx->blt.trans_mask >> (shift << 3)) & 0xff)))
                    mask = 0;

                if ((((gd54xx->blt.width) - width) >= gd54xx->blt.pattern_x) &&
                    !((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) && !mask)) {
                    svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask] = dst;
                    //pclog("NoClipNormal: PATX=%d, ROP=%02x, DSTData=%02x, DX=%d, DY=%d, CX=%d, CY=%d, dir=%d, mode=%02x, modeext=%02x, fgcol=%08x, shift=%d.\n", gd54xx->blt.pattern_x, gd54xx->blt.rop, dst, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, gd54xx->blt.dir, gd54xx->blt.mode, gd54xx->blt.modeext, gd54xx->blt.fg_col, shift);
                } else
                    ;//pclog("NoClipNormalNoWrite: PATX=%d, ROP=%02x, DSTData=%02x, DX=%d, DY=%d, CX=%d, CY=%d, dir=%d, mode=%02x, modeext=%02x, fg=%08x, shift=%d.\n", gd54xx->blt.pattern_x, gd54xx->blt.rop, dst, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, gd54xx->blt.dir, gd54xx->blt.mode, gd54xx->blt.modeext, gd54xx->blt.fg_col, shift);
            }

            gd54xx->blt.src_x_pos += gd54xx->blt.dir;
            gd54xx->blt.dst_x_pos += gd54xx->blt.dir;

            x_max_xy_count++;
            if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                if (x_max_xy_count == gd54xx->blt.pixel_width) {
                    x_max_xy_count = 0;
                    x_width++;
                    width--;
                }
                gd54xx->blt.x_count += gd54xx->blt.dir;
                if (gd54xx->blt.dir == -1) {
                    if (gd54xx->blt.x_count == 0) {
                        gd54xx->blt.x_count = x_max;
                        src_addr++;
                    }
                } else {
                    if (gd54xx->blt.x_count == x_max) {
                        gd54xx->blt.x_count = 0;
                        src_addr++;
                    }
                }
            } else {
                if (x_max_xy_count == gd54xx->blt.pixel_width) {
                    x_max_xy_count = 0;
                    x_width++;
                    width--;

                    gd54xx->blt.x_count += gd54xx->blt.dir;
                    if (gd54xx->blt.dir == -1) {
                        if (gd54xx->blt.x_count == 0) {
                            gd54xx->blt.x_count = 8;
                        }
                    } else {
                        if (gd54xx->blt.x_count == 8) {
                            gd54xx->blt.x_count = 0;
                        }
                    }
                }
            }

            if (x_width > gd54xx->blt.width) {
                x_width = 0;
                width = gd54xx->blt.width;
                x_max_xy_count = 0;
                gd54xx->blt.y_count = (gd54xx->blt.y_count + gd54xx->blt.dir) & 7;

                gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
                gd54xx->blt.src_x_pos = gd54xx->blt.src_start_x * gd54xx->blt.pixel_width;

                if (gd54xx->blt.dir == -1) {
                    gd54xx->blt.src_x_pos += (gd54xx->blt.pixel_width - 1);
                    gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
                }

                gd54xx->blt.dst_y_pos += gd54xx->blt.dir;
                gd54xx->blt.src_y_pos += gd54xx->blt.dir;

                gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
                gd54xx->blt.src_addr_xy = gd54xx->blt.src_addr + (gd54xx->blt.src_y_pos * gd54xx->blt.src_pitch);

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    if (gd54xx->blt.dir == -1) {
                        if (gd54xx->blt.x_count != x_max)
                            src_addr++;
                    } else {
                        if (gd54xx->blt.x_count != 0)
                            src_addr++;
                    }
                } else
                    src_addr = gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr_backup +
                                                             (gd54xx->blt.src_pitch * gd54xx->blt.dir);

                src_addr &= gd54xx->vram_mask;
                gd54xx->blt.src_addr_backup &= gd54xx->vram_mask;

                gd54xx->blt.x_count = 0;
                if (gd54xx->blt.dir == -1)
                    gd54xx->blt.x_count = (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) ? x_max : 8;

                gd54xx->blt.height_internal--;
                if (gd54xx->blt.height_internal == 0xffff)
                    break;
            }
        }
    } else {
        while (count) {
            src  = 0;
            mask = 0;

            if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                mask  = svga->vram[src_addr & gd54xx->vram_mask] & (0x80 >> (gd54xx->blt.x_count / gd54xx->blt.pixel_width));
                shift = (gd54xx->blt.x_count % gd54xx->blt.pixel_width);
                src   = gd54xx_color_expand(gd54xx, mask, shift);
            } else {
                src = svga->vram[src_addr & gd54xx->vram_mask];
                src_addr += gd54xx->blt.dir;
                mask = 1;
            }
            count--;

            dst = svga->vram[dst_addr & gd54xx->vram_mask];
            gd54xx_mark(gd54xx, (dst_addr & gd54xx->vram_mask));

            gd54xx_rop(gd54xx, &dst, &dst, (const uint8_t *) &src);

            if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
                mask = !mask;

            /* This handles 8bpp and 16bpp non-color-expanding transparent comparisons. */
            if ((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) &&
                !(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
                ((gd54xx->blt.mode & CIRRUS_BLTMODE_PIXELWIDTHMASK) <= CIRRUS_BLTMODE_PIXELWIDTH16) &&
                (src != ((gd54xx->blt.trans_mask >> (shift << 3)) & 0xff)))
                mask = 0;

            if (((gd54xx->blt.width - width) >= gd54xx->blt.pattern_x) &&
                !((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) && !mask))
                svga->vram[dst_addr & gd54xx->vram_mask] = dst;

            dst_addr += gd54xx->blt.dir;
            gd54xx->blt.x_count++;

            if (gd54xx->blt.x_count == x_max) {
                gd54xx->blt.x_count = 0;
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                    src_addr++;
            }

            width--;
            if (width == 0xffff) {
                width    = gd54xx->blt.width;
                dst_addr = gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr_backup +
                                                         (gd54xx->blt.dst_pitch * gd54xx->blt.dir);
                gd54xx->blt.y_count                    = (gd54xx->blt.y_count + gd54xx->blt.dir) & 7;

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    if (gd54xx->blt.x_count != 0)
                        src_addr++;
                } else
                    src_addr = gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr_backup +
                                                             (gd54xx->blt.src_pitch * gd54xx->blt.dir);

                dst_addr &= gd54xx->vram_mask;
                gd54xx->blt.dst_addr_backup &= gd54xx->vram_mask;
                src_addr &= gd54xx->vram_mask;
                gd54xx->blt.src_addr_backup &= gd54xx->vram_mask;

                gd54xx->blt.x_count = 0;

                gd54xx->blt.height_internal--;
                if (gd54xx->blt.height_internal == 0xffff)
                    break;
            }
        }
    }

    /* The address registers advance with the blit and end up past it. */
    gd54xx->blt.dst_addr = dst_addr;
    gd54xx->blt.src_addr = src_addr;

    /* Count exhausted, stuff still left to blit. */
    gd54xx_reset_blit(gd54xx);

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
        ((gd54xx->blt.modeext & (CIRRUS_BLTMODEEXT_XY_POSITION_SPEC | CIRRUS_BLTMODEEXT_COMMAND_LIST)) == (CIRRUS_BLTMODEEXT_XY_POSITION_SPEC | CIRRUS_BLTMODEEXT_COMMAND_LIST))) {
        if (gd54xx->blt.blit_list_continue) {
            uint8_t *vram = svga->vram;

            gd54xx->blt.cmd_list_backup += 0x10;
            gd54xx->blt.cmd_list_dword[0] = *(uint32_t *)&vram[gd54xx->blt.cmd_list_backup & gd54xx->vram_mask];
            gd54xx->blt.cmd_list_dword[1] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 4) & gd54xx->vram_mask];
            gd54xx->blt.cmd_list_dword[2] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 8) & gd54xx->vram_mask];
            gd54xx->blt.cmd_list_dword[3] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 12) & gd54xx->vram_mask];
            gd54xx->blt.blit_list_continue = !(gd54xx->blt.cmd_list_dword[0] & (1 << 31));

            gd54xx_command_list_blit(gd54xx, svga);
            gd54xx_start_blit(0, -1, gd54xx, svga);
        }
    }
}

static void
gd54xx_mem_sys_dest(uint32_t count, gd54xx_t *gd54xx, svga_t *svga)
{
    gd54xx->blt.ms_is_dest = 1;

    if (gd54xx->blt.mode & CIRRUS_BLTMODE_PATTERNCOPY) {
        fatal("mem sys dest pattern copy not allowed (see 1994 manual)\n");
        gd54xx_reset_blit(gd54xx);
    } else if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
        fatal("mem sys dest color expand not allowed (see 1994 manual)\n");
        gd54xx_reset_blit(gd54xx);
    } else {
        if (count == 0xffffffff) {
            gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr;
            gd54xx->blt.msd_buf_cnt     = 0;
            gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr;
            gd54xx->blt.x_count = gd54xx->blt.xx_count = 0;
            gd54xx->blt.y_count                        = 0;
            gd54xx->countminusone                      = 1;
            count                                      = 32;
        }

        gd54xx->blt.msd_buf_pos = 0;

        while (gd54xx->blt.msd_buf_pos < 32) {
            gd54xx->blt.msd_buf[gd54xx->blt.msd_buf_pos & 0x1f] = svga->vram[gd54xx->blt.src_addr_backup &
                                                                  gd54xx->vram_mask];
            gd54xx->blt.src_addr_backup += gd54xx->blt.dir;
            gd54xx->blt.msd_buf_pos++;

            gd54xx->blt.x_count = (gd54xx->blt.x_count + 1) % (gd54xx->blt.width + 1);

            if (!gd54xx->blt.x_count) {
                gd54xx->blt.y_count = (gd54xx->blt.y_count + 1) % (gd54xx->blt.height + 1);

                if (gd54xx->blt.y_count)
                    gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr +
                                                  (gd54xx->blt.src_pitch * gd54xx->blt.y_count * gd54xx->blt.dir);
                else
                    gd54xx->countminusone = 2; /* Signal end of blit. */
                /* End of line reached, stop and notify regardless of how much we already transferred. */
                break;
            }
        }

        /*
           End of while.

           If the byte count we have blitted are not divisible by 4,
           round them up.
         */
        if (gd54xx->blt.msd_buf_pos & 3)
            gd54xx->blt.msd_buf_cnt = (gd54xx->blt.msd_buf_pos & ~3) + 4;
        else
            gd54xx->blt.msd_buf_cnt = gd54xx->blt.msd_buf_pos;
        gd54xx->blt.msd_buf_pos = 0;
        return;
    }
}

/* Beige: BEIGE_CL_BLT_LOG=1 logs GR31 writes and each BitBLT started. */
static int gd54xx_blt_do_log = -1;

static int
gd54xx_blt_logging(void)
{
    if (gd54xx_blt_do_log < 0) {
        const char *e     = getenv("BEIGE_CL_BLT_LOG");
        gd54xx_blt_do_log = e ? atoi(e) : 0;
    }
    return gd54xx_blt_do_log;
}

static void
gd54xx_start_blit(uint32_t cpu_dat, uint32_t count, gd54xx_t *gd54xx, svga_t *svga)
{
    if ((count == 0xffffffff) && gd54xx_blt_logging())
        pclog("CL BLT: start mode %02X ext %02X rop %02X %dx%d dst %06X/%d src %06X/%d status %02X\n",
              gd54xx->blt.mode, gd54xx->blt.modeext, gd54xx->blt.rop, gd54xx->blt.width + 1, gd54xx->blt.height + 1,
              gd54xx->blt.dst_addr, gd54xx->blt.dst_pitch, gd54xx->blt.src_addr, gd54xx->blt.src_pitch, gd54xx->blt.status);
    if ((gd54xx->blt.mode & CIRRUS_BLTMODE_BACKWARDS) &&
        !(gd54xx->blt.mode & (CIRRUS_BLTMODE_PATTERNCOPY | CIRRUS_BLTMODE_COLOREXPAND)) &&
        !(gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP))
        gd54xx->blt.dir = -1;
    else
        gd54xx->blt.dir = 1;

    gd54xx->blt.pixel_width = gd54xx_get_pixel_width(gd54xx);

    if (gd54xx->blt.mode & (CIRRUS_BLTMODE_PATTERNCOPY | CIRRUS_BLTMODE_COLOREXPAND)) {
        if (gd54xx->blt.pixel_width == 3)
            gd54xx->blt.pattern_x = gd54xx->blt.mask & 0x1f; /* (Mask & 0x1f) bytes. */
        else
            /* (Mask & 0x07) pixels. */
            gd54xx->blt.pattern_x = (gd54xx->blt.mask & 0x07) * gd54xx->blt.pixel_width;
    } else
        gd54xx->blt.pattern_x = 0; /* No skip in normal blit mode. */

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST))
        gd54xx_normal_blit(count, gd54xx, svga);
    else {
        if (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSSRC)
            gd54xx_mem_sys_src(gd54xx, cpu_dat, count);
        else if (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST)
            gd54xx_mem_sys_dest(count, gd54xx, svga);
        else if (gd54xx->blt.mode & CIRRUS_BLTMODE_PATTERNCOPY) {
            gd54xx_pattern_copy(gd54xx);
            gd54xx_reset_blit(gd54xx);
        } else
            gd54xx_normal_blit(count, gd54xx, svga);
    }
}

static uint8_t
cl_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) priv;
    const svga_t   *svga   = &gd54xx->svga;
    uint8_t         ret    = 0x00;

    if ((addr >= 0x30) && (addr <= 0x33) && (!gd54xx->has_bios))
        ret = 0x00;
    else  switch (addr) {
            case 0x00:
                ret = 0x13; /*Cirrus Logic*/
                break;
            case 0x01:
                ret = 0x10;
                break;

            case 0x02:
                ret = svga->crtc[0x27];
                break;
            case 0x03:
                ret = 0x00;
                break;

            case PCI_REG_COMMAND:
                /* Respond to IO and memory accesses */
                ret = gd54xx->pci_regs[PCI_REG_COMMAND];
                break;

            case 0x07:
                ret = 0x02; /*Fast DEVSEL timing*/
                break;

            case 0x08:
                ret = gd54xx->rev; /*Revision ID*/
                break;
            case 0x09:
                ret = 0x00; /*Programming interface*/
                break;

            case 0x0a:
                ret = 0x00; /*Supports VGA interface*/
                break;
            case 0x0b:
                ret = 0x03;
                break;

            case 0x10:
                ret = 0x08; /*Linear frame buffer address*/
                break;
            case 0x11:
                ret = 0x00;
                break;
            case 0x12:
                ret = 0x00;
                break;
            case 0x13:
                ret = gd54xx->lfb_base >> 24;
                if (gd54xx_has_32m(gd54xx))
                    ret &= 0xfe;
                break;

            case 0x14:
                ret = 0x00; /*PCI VGA/BitBLT Register Base Address*/
                break;
            case 0x15:
                ret = gd54xx_has_32m(gd54xx) ? ((gd54xx->vgablt_base >> 8) & 0xf0) : 0x00;
                break;
            case 0x16:
                ret = gd54xx_has_32m(gd54xx) ? ((gd54xx->vgablt_base >> 16) & 0xff) : 0x00;
                break;
            case 0x17:
                ret = gd54xx_has_32m(gd54xx) ? ((gd54xx->vgablt_base >> 24) & 0xff) : 0x00;
                break;

            case 0x2c:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) ? gd54xx->bios_rom.rom[0x7ffc] : gd54xx->pci_regs[addr];
                break;
            case 0x2d:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) ? gd54xx->bios_rom.rom[0x7ffd] : gd54xx->pci_regs[addr];
                break;
            case 0x2e:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) ? gd54xx->bios_rom.rom[0x7ffe] : gd54xx->pci_regs[addr];
                break;
            case 0x2f:
                ret = gd54xx->pci_regs[addr];
                break;

            case 0x30:
                ret = (gd54xx->pci_regs[0x30] & 0x01); /*BIOS ROM address*/
                break;
            case 0x31:
                ret = 0x00;
                break;
            case 0x32:
                ret = gd54xx->pci_regs[0x32];
                break;
            case 0x33:
                ret = gd54xx->pci_regs[0x33];
                break;

            case 0x3c:
                ret = gd54xx->int_line;
                break;
            case 0x3d:
                ret = PCI_INTA;
                break;

            default:
                break;
    }

    return ret;
}

/* Beige: revision B of the 5446 takes its subsystem numbers from the ROM at the reset. */
static void
cl_pci_load_subsystem(gd54xx_t *gd54xx)
{
    if (gd54xx->rev_b && gd54xx->has_bios)
        memcpy(&gd54xx->pci_regs[0x2c], &gd54xx->bios_rom.rom[0x7ffc], 3);
}

static void
cl_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    gd54xx_t     *gd54xx = (gd54xx_t *) priv;
    const svga_t *svga   = &gd54xx->svga;
    uint32_t      byte;

    if ((addr >= 0x30) && (addr <= 0x33) && (!gd54xx->has_bios))
        return;

    switch (addr) {
        case PCI_REG_COMMAND:
            gd54xx->pci_regs[PCI_REG_COMMAND] = val & 0x23;
            mem_mapping_disable(&gd54xx->vgablt_mapping);
            io_removehandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
            if (val & PCI_COMMAND_IO) {
                if (gd54xx->core || !(gd54xx->svga.miscout & 0x01))
                    io_sethandler(0x03a0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
                io_sethandler(0x03c0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
            }
            if ((val & PCI_COMMAND_MEM) && (gd54xx->vgablt_base != 0x00000000) && (gd54xx->vgablt_base < 0xfff00000))
                mem_mapping_set_addr(&gd54xx->vgablt_mapping, gd54xx->vgablt_base, 0x1000);
            if ((gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM) && (gd54xx->pci_regs[0x30] & 0x01)) {
                uint32_t biosaddr = (gd54xx->pci_regs[0x32] << 16) | (gd54xx->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&gd54xx->bios_rom.mapping, biosaddr, 0x8000);
            } else
                mem_mapping_disable(&gd54xx->bios_rom.mapping);

            gd543x_recalc_mapping(gd54xx);
            break;

        case 0x13:
            /*
               5480, like 5446 rev. B, has a 32 MB aperture, with the second set used for
               BitBLT transfers.
             */
            if (gd54xx_has_32m(gd54xx))
                val &= 0xfe;

            gd54xx->lfb_base = val << 24;
            gd543x_recalc_mapping(gd54xx);
            break;

        case 0x15:
        case 0x16:
        case 0x17:
            if (!gd54xx_has_32m(gd54xx))
                return;
            byte = (addr & 3) << 3;
            gd54xx->vgablt_base &= ~(0xff << byte);
            if (addr == 0x15)
                val &= 0xf0;
            gd54xx->vgablt_base |= (val << byte);
            mem_mapping_disable(&gd54xx->vgablt_mapping);
            if ((gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM) &&
                (gd54xx->vgablt_base != 0x00000000) && (gd54xx->vgablt_base < 0xfff00000))
                mem_mapping_set_addr(&gd54xx->vgablt_mapping, gd54xx->vgablt_base, 0x1000);
            break;

        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* Beige: SR17 bit 3 lets a motherboard's BIOS write its own numbers. */
            if (gd54xx->rev_b && (svga->seqregs[0x17] & 0x08))
                gd54xx->pci_regs[addr] = val;
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            gd54xx->pci_regs[addr] = val;
            if ((gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM) && (gd54xx->pci_regs[0x30] & 0x01)) {
                uint32_t vbiosaddr = (gd54xx->pci_regs[0x32] << 16) | (gd54xx->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&gd54xx->bios_rom.mapping, vbiosaddr, 0x8000);
            } else
                mem_mapping_disable(&gd54xx->bios_rom.mapping);
            return;

        case 0x3c:
            gd54xx->int_line = val;
            return;

        default:
            break;
    }
}

static uint8_t
gd5428_mca_read(const uint16_t port, void *priv)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) priv;

    return gd54xx->pos_regs[port & 7];
}

static void
gd5428_mca_write(const uint16_t port, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (port < 0x102)
        return;

    gd54xx->pos_regs[port & 7] = val;
    mem_mapping_disable(&gd54xx->bios_rom.mapping);
    if (gd54xx->pos_regs[2] & 0x01)
        mem_mapping_enable(&gd54xx->bios_rom.mapping);
}

static uint8_t
gd5428_mca_feedb(void *priv)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) priv;

    return gd54xx->pos_regs[2] & 0x01;
}

static void
gd54xx_reset(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    memset(svga->crtc, 0x00, sizeof(svga->crtc));
    memset(svga->seqregs, 0x00, sizeof(svga->seqregs));
    memset(svga->gdcreg, 0x00, sizeof(svga->gdcreg));
    gd54xx->ramdac.state = 0;
    gd54xx->ramdac.ctrl  = 0;
    svga->adv_flags      = 0;
    svga->writemode      = 0;
    svga->hwcursor.ena   = 0;
    svga->overlay.ena    = 0;
    memset(gd54xx->uv_regs, 0x00, sizeof(gd54xx->uv_regs));
    gd54xx->overlay.r1adjust = gd54xx->overlay.r2adjust = gd54xx->overlay.start = gd54xx->overlay.yyvu = 0;
    if (gd54xx->core)
        vgacore_reset(svga);
    else {
        svga->crtc[0] = 63;
        svga->crtc[6] = 255;
    }
    gd54xx->onboard_disabled = 0;
    svga->dispontime  = 1000ULL << 32;
    svga->dispofftime = 1000ULL << 32;
    svga->bpp         = 8;
    saa711x_reset(gd54xx->decoder); /* Beige */

    if (!gd54xx->companion && !gd54xx->pc98.present) {
        io_removehandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        if (gd54xx->core || !(svga->miscout & 0x01))
            io_sethandler(0x03a0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        io_sethandler(0x03c0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
    }

    mem_mapping_disable(&gd54xx->vgablt_mapping);
    if (gd54xx->has_bios && (gd54xx->pci || gd54xx->mca))
        mem_mapping_disable(&gd54xx->bios_rom.mapping);

    memset(gd54xx->pci_regs, 0x00, 256);
    cl_pci_load_subsystem(gd54xx);

    mem_mapping_disable(&gd54xx->mmio_mapping);
    mem_mapping_disable(&gd54xx->linear_mapping);
    mem_mapping_disable(&gd54xx->aperture2_mapping);
    mem_mapping_disable(&gd54xx->vgablt_mapping);

    gd543x_recalc_mapping(gd54xx);
    gd54xx_recalc_banking(gd54xx);

    svga->hwcursor.yoff = svga->hwcursor.xoff = 0;

    if (gd54xx->id >= CIRRUS_ID_CLGD5420) {
        gd54xx->vclk_n[0] = 0x4a;
        gd54xx->vclk_d[0] = 0x2b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x30;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    } else {
        gd54xx->vclk_n[0] = 0x66;
        gd54xx->vclk_d[0] = 0x3b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x2c;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    }

    svga->extra_banks[1] = 0x8000;

    gd54xx->pci_regs[PCI_REG_COMMAND] = 7;

    gd54xx->pci_regs[0x30] = 0x00;
    gd54xx->pci_regs[0x32] = 0x0c;
    gd54xx->pci_regs[0x33] = 0x00;

    svga->crtc[0x27] = gd54xx->id;

    svga->seqregs[6] = 0x0f;
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)
        gd54xx->unlocked = 1;
    else
        gd54xx->unlocked = 0;

    if (gd54xx->pc98.vendor != PC98_CL_NEC)
        pc98_cbus_reset(gd54xx);
    else if (gd54xx->pc98.present)
        pc98_wab_reset(gd54xx);
    if (gd54xx->core)
        svga_recalctimings(svga);
}

/* Beige: a GD542x as the VGA half of another card (the Number Nine Imagine 128,
   whose board pairs a CL-GD5424 with the I128 and a TVP3025 DAC): no BIOS, no
   ports of its own -- the parent decodes 3B0h-3DFh and hands the VGA's on,
   keeping the DAC ports for its own DAC -- and the parent's monitor. */
#define GD54XX_COMPANION     0x8000
#define GD54XX_COMPANION_1MB 0x10000

static void *gd54xx_init(const device_t *info);
void         gd54xx_close(void *priv);
void         gd54xx_speed_changed(void *priv);
void         gd54xx_force_redraw(void *priv);

uint8_t
gd54xx_companion_in(uint16_t addr, void *priv)
{
    return gd54xx_in(addr, priv);
}

void
gd54xx_companion_out(uint16_t addr, uint8_t val, void *priv)
{
    gd54xx_out(addr, val, priv);
}

svga_t *
gd54xx_companion_svga(void *priv)
{
    return &((gd54xx_t *) priv)->svga;
}

static const device_t gd5424_companion_512k_device = {
    .name          = "Cirrus Logic CL-GD5424 (board VGA)",
    .internal_name = "cl_gd5424_companion",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5424 | 0x200 | GD54XX_COMPANION,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

static const device_t gd5424_companion_1m_device = {
    .name          = "Cirrus Logic CL-GD5424 (board VGA)",
    .internal_name = "cl_gd5424_companion",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5424 | 0x200 | GD54XX_COMPANION | GD54XX_COMPANION_1MB,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

void *
gd5424_companion_add(int vram_kb)
{
    return device_add((vram_kb >= 1024) ? &gd5424_companion_1m_device : &gd5424_companion_512k_device);
}

/* Dell System 333s/L: bit 2 of port E0h disables the onboard video. */
static void
gd54xx_dell_e0_write(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    int       disabled = !!(val & 0x04);

    if (disabled == gd54xx->onboard_disabled)
        return;

    gd54xx->onboard_disabled = disabled;

    if (disabled) {
        io_removehandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        mem_mapping_disable(&svga->mapping);
    } else {
        io_sethandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        gd543x_recalc_mapping(gd54xx);
    }
}

static uint8_t
gd54xx_dell_e0_read(UNUSED(uint16_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static void *
gd54xx_init(const device_t *info)
{
    gd54xx_t   *gd54xx = calloc(1, sizeof(gd54xx_t));
    svga_t     *svga   = &gd54xx->svga;
    uint32_t    local  = info->local;
    if (local == CIRRUS_ID_USE_CONFIG_BIOS)
        local = device_get_bios_local(info, device_get_config_bios("bios"));
    int         id     = local & 0xff;
    int         vram;
    const char *romfn  = NULL;
    const char *romfn1 = NULL;
    const char *romfn2 = NULL;

    const uint64_t bios_flags = (info->local == CIRRUS_ID_USE_CONFIG_BIOS) ?
                                device_get_bios_flags(info, device_get_config_bios("bios")) :
                                0x0000000000000000ULL;

    gd54xx->pc98.builtin = !!(local & CIRRUS_PC98_BUILTIN);
    gd54xx->pc98.present = !!(info->flags & DEVICE_CBUS) || gd54xx->pc98.builtin;
    gd54xx->pc98.id      = gd54xx->pc98.builtin ? CIRRUS_PC98_ID_BUILTIN : CIRRUS_PC98_ID_96;
    gd54xx->pc98.vendor  = CIRRUS_PC98_VENDOR(local);
    gd54xx->pc98.wsn     = !!(local & CIRRUS_PC98_WSN);
    gd54xx->pci   = !!(info->flags & DEVICE_PCI);
    gd54xx->vlb   = !!(info->flags & DEVICE_VLB);
    gd54xx->mca   = !!(info->flags & DEVICE_MCA);
    gd54xx->bit32 = gd54xx->pci || gd54xx->vlb;

    gd54xx->rev      = 0;
    gd54xx->has_bios = 1;

    gd54xx->id = id;
    gd54xx->companion = !!(local & GD54XX_COMPANION);

    /* The PC-98 onboard GD5430 places its aperture through FAAh/FABh. */
    if (gd54xx->vlb && !gd54xx->pc98.present &&
        ((gd54xx->id == CIRRUS_ID_CLGD5430) ||
         (gd54xx->id == CIRRUS_ID_CLGD5434) ||
         (gd54xx->id == CIRRUS_ID_CLGD5434_4) ||
         (gd54xx->id == CIRRUS_ID_CLGD5440)))
        gd54xx->vlb_lfb_base = device_get_config_int("lfb_base") << 20;

    switch (id) {
        case CIRRUS_ID_CLGD5401:
        if (local & 0x100)
                romfn = BIOS_GD5401_ONBOARD_PATH;
            else
				romfn = BIOS_GD5401_PATH;
			break;

        case CIRRUS_ID_CLGD5402:
            if (local & 0x200)
                romfn = NULL;
            else if (local & 0x100)
                romfn = BIOS_GD5402_ONBOARD_PATH;
            else
                romfn = BIOS_GD5402_PATH;
            break;

        case CIRRUS_ID_CLGD5420:
            if (local & 0x200)
                romfn = NULL;
            else
                romfn = BIOS_GD5420_PATH;
            break;

        case CIRRUS_ID_CLGD5422:
            if (local & 0x100) {
                romfn1 = BIOS_GD5422_BOCA_ISA_PATH_1;
                romfn2 = BIOS_GD5422_BOCA_ISA_PATH_2;
            }
            else
            romfn = BIOS_GD5422_PATH;
            break;

        case CIRRUS_ID_CLGD5424:
            if ((local & 0x200) && (machines[machine].init == machine_at_advantage40xxd_init))
                romfn = "roms/machines/advantage40xxd/AST101.09A";
            else if (local & 0x200)
                romfn = NULL;
            else
                romfn = BIOS_GD5422_PATH;
            break;

        case CIRRUS_ID_CLGD5426:
            if (local & 0x200)
                romfn = NULL;
            else {
                if (local & 0x100)
                    romfn = BIOS_GD5426_DIAMOND_A1_ISA_PATH;
                else {
                    if (gd54xx->vlb)
                        romfn = BIOS_GD5428_PATH;
                    else if (gd54xx->mca)
                        romfn = BIOS_GD5426_MCA_PATH;
                    else
                        romfn = BIOS_GD5428_ISA_PATH;
                }
            }
            break;

        case CIRRUS_ID_CLGD5428:
            if (local & 0x200) {
                if (machines[machine].init == machine_at_acera1g_init)
                    romfn = BIOS_GD5428_ONBOARD_ACER_PATH;
                else
                    romfn            = NULL;
                gd54xx->has_bios = 0;
            } else if (local & 0x100)
                romfn = BIOS_GD5428_DIAMOND_B1_VLB_PATH;
            else {
                if (gd54xx->vlb)
                    romfn = BIOS_GD5428_PATH;
                else if (gd54xx->mca)
                    romfn = (local & 0x400) ? BIOS_GD5428_MCA_US_PATH : BIOS_GD5428_MCA_JP_PATH;
                else
                    romfn = BIOS_GD5428_ISA_PATH;
            }
            break;

        case CIRRUS_ID_CLGD5429:
            romfn = BIOS_GD5429_PATH;
            break;

        case CIRRUS_ID_CLGD5432:
        case CIRRUS_ID_CLGD5434_4:
            if (local & 0x200) {
                romfn            = NULL;
                gd54xx->has_bios = 0;
            }
            break;

        case CIRRUS_ID_CLGD5434:
            if (local & 0x200) {
                romfn            = NULL;
                gd54xx->has_bios = 0;
            } else if (gd54xx->vlb) {
                romfn = BIOS_GD5434_ORCHID_VLB_PATH;
            } else {
                if (local & 0x100)
                    romfn = BIOS_GD5434_DIAMOND_A3_ISA_PATH;
                else
                    romfn = BIOS_GD5434_PATH;
            }
            break;

        case CIRRUS_ID_CLGD5436:
            if ((local & 0x200) &&
                (machines[machine].init != machine_at_sb486pv_init)) {
                romfn            = NULL;
                gd54xx->has_bios = 0;
            } else
                romfn = BIOS_GD5436_PATH;
            break;

        case CIRRUS_ID_CLGD5430:
            if (local & 0x400) {
                /* CL-GD 5440 */
                gd54xx->rev = 0x47;
                if (local & 0x200) {
                    romfn            = NULL;
                    gd54xx->has_bios = 0;
                } else
                    romfn = BIOS_GD5440_PATH;
            } else {
                /* CL-GD 5430 */
                if (local & 0x200) {
                    romfn            = NULL;
                    gd54xx->has_bios = 0;
                } else if (gd54xx->pci)
                    romfn = BIOS_GD5430_PATH;
                else if ((gd54xx->vlb) && (local & 0x100))
                    romfn = BIOS_GD5430_ORCHID_VLB_PATH;
                else
                    romfn = BIOS_GD5430_DIAMOND_A8_VLB_PATH;
            }
            break;

        case CIRRUS_ID_CLGD5446:
            if (local & 0x100)
                romfn = BIOS_GD5446_STB_PATH;
            else
                romfn = BIOS_GD5446_PATH;
            /* Beige: a card that reports revision 45h claims 32 MB: that is revision B. */
            gd54xx->rev_b = gd54xx->pci && device_get_config_int("revision");
            if (gd54xx->rev_b)
                gd54xx->rev = 0x45;
            break;

        case CIRRUS_ID_CLGD5480:
            romfn = BIOS_GD5480_PATH;
            break;

        default:
            break;
    }

    if (info->flags & DEVICE_MCA) {
        if ((id == CIRRUS_ID_CLGD5428) && (local & 0x400))
            vram              = 1024;
        else
            vram = device_get_config_int("memory");

        video_clamp_vram(bios_flags, &vram);

        gd54xx->vram_size = vram << 10;
    } else {
        if (local & GD54XX_COMPANION) {
            /* Beige: the VGA half of a two-chip board; its memory from the parent. */
            vram = (local & GD54XX_COMPANION_1MB) ? 1024 : 512;
            gd54xx->vram_size = vram << 10;
        } else if (id <= CIRRUS_ID_CLGD5428) {
            if ((id == CIRRUS_ID_CLGD5428) && (local & 0x200) && (local & 0x1000))
                vram = 1024;
            else if ((id == CIRRUS_ID_CLGD5426) && (local & 0x200) && (local & 0x1000))
                vram = 1024;
            else if ((id == CIRRUS_ID_CLGD5420) && (local & 0x200))
                vram = 512;
            else if (id == CIRRUS_ID_CLGD5401)
                vram = 256;
            else
                vram = device_get_config_int("memory");

            video_clamp_vram(bios_flags, &vram);

            gd54xx->vram_size = vram << 10;
        } else {
            if ((id == CIRRUS_ID_CLGD5436) && (local & 0x200) && (local & 0x1000))
                vram = 1;
            else if (CIRRUS_PC98_VRAM_MB(local))
                vram = CIRRUS_PC98_VRAM_MB(local);
            else
                vram              = device_get_config_int("memory");

            video_clamp_vram(bios_flags, &vram);

            gd54xx->vram_size = vram << 20;
        }
    }
    gd54xx->vram_mask = gd54xx->vram_size - 1;

    if (romfn)
        rom_init(&gd54xx->bios_rom, romfn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    else if (romfn1 && romfn2)
        rom_init_interleaved(&gd54xx->bios_rom, BIOS_GD5422_BOCA_ISA_PATH_1, BIOS_GD5422_BOCA_ISA_PATH_2, 0xc0000,
                             0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    if ((info->flags & DEVICE_ISA) || (info->flags & DEVICE_ISA16) || (info->flags & DEVICE_CBUS))
        video_inform_card(&gd54xx->svga.timing, &timing_gd54xx_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else if (info->flags & DEVICE_PCI)
        video_inform_card(&gd54xx->svga.timing, &timing_gd54xx_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else
        video_inform_card(&gd54xx->svga.timing, &timing_gd54xx_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    gd54xx->core = !vgacore_legacy_forced();
    if (gd54xx->core) {
        svga_init(info, &gd54xx->svga, gd54xx, gd54xx->vram_size,
                  NULL, gd54xx_in, gd54xx_out, NULL, NULL);
        gd54xx_core_init(gd54xx);
    } else if (id >= CIRRUS_ID_CLGD5426) {
        svga_init(info, &gd54xx->svga, gd54xx, gd54xx->vram_size,
                  gd54xx_recalctimings, gd54xx_in, gd54xx_out,
                  gd54xx_hwcursor_draw, gd54xx_overlay_draw);
    } else {
        svga_init(info, &gd54xx->svga, gd54xx, gd54xx->vram_size,
                  gd54xx_recalctimings, gd54xx_in, gd54xx_out,
                  gd54xx_hwcursor_draw, NULL);
    }
    svga->vblank_start = gd54xx_vblank_start;
    svga->ven_write    = gd54xx_write_modes45;
    if ((vram == 1) || (vram >= 256 && vram <= 1024))
        svga->decode_mask = gd54xx->vram_mask;

    svga->read = gd54xx_read;
    svga->readw = gd54xx_readw;
    svga->write = gd54xx_write;
    svga->writew = gd54xx_writew;
    if (gd54xx->bit32) {
        svga->readl = gd54xx_readl;
        svga->writel = gd54xx_writel;
        mem_mapping_set_handler(&svga->mapping, gd54xx_read, gd54xx_readw, gd54xx_readl,
                                gd54xx_write, gd54xx_writew, gd54xx_writel);
        mem_mapping_add(&gd54xx->mmio_mapping, 0, 0,
                        gd543x_mmio_read, gd543x_mmio_readw, gd543x_mmio_readl,
                        gd543x_mmio_writeb, gd543x_mmio_writew, gd543x_mmio_writel,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->linear_mapping, 0, 0,
                        gd54xx_readb_linear, gd54xx_readw_linear, gd54xx_readl_linear,
                        gd54xx_writeb_linear, gd54xx_writew_linear, gd54xx_writel_linear,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->aperture2_mapping, 0, 0,
                        gd5436_aperture2_readb, gd5436_aperture2_readw, gd5436_aperture2_readl,
                        gd5436_aperture2_writeb, gd5436_aperture2_writew, gd5436_aperture2_writel,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->vgablt_mapping, 0, 0,
                        gd5480_vgablt_read, gd5480_vgablt_readw, gd5480_vgablt_readl,
                        gd5480_vgablt_write, gd5480_vgablt_writew, gd5480_vgablt_writel,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    } else {
        svga->readl = NULL;
        svga->writel = NULL;
        mem_mapping_set_handler(&svga->mapping, gd54xx_read, gd54xx_readw, NULL,
                                gd54xx_write, gd54xx_writew, NULL);
        mem_mapping_add(&gd54xx->mmio_mapping, 0, 0,
                        gd543x_mmio_read, gd543x_mmio_readw, NULL,
                        gd543x_mmio_writeb, gd543x_mmio_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->linear_mapping, 0, 0,
                        gd54xx_readb_linear, gd54xx_readw_linear, NULL,
                        gd54xx_writeb_linear, gd54xx_writew_linear, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->aperture2_mapping, 0, 0,
                        gd5436_aperture2_readb, gd5436_aperture2_readw, NULL,
                        gd5436_aperture2_writeb, gd5436_aperture2_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->vgablt_mapping, 0, 0,
                        gd5480_vgablt_read, gd5480_vgablt_readw, NULL,
                        gd5480_vgablt_write, gd5480_vgablt_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    }
    /* Beige: a companion's ports are decoded by its parent (gd54xx_companion_in/out). */
    if (!(local & GD54XX_COMPANION) && !gd54xx->pc98.present)
        io_sethandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);

    if ((id == CIRRUS_ID_CLGD5420) && (local & 0x200) && (machines[machine].init == machine_at_dells333sl_init))
        io_sethandler(0x00e0, 0x0001, gd54xx_dell_e0_read, NULL, NULL, gd54xx_dell_e0_write, NULL, NULL, gd54xx);

    if (gd54xx->pci && (id >= CIRRUS_ID_CLGD5430)) {
        if (local & 0x200)
            pci_add_card(PCI_ADD_VIDEO, cl_pci_read, cl_pci_write, gd54xx, &gd54xx->pci_slot);
        else
            pci_add_card(PCI_ADD_NORMAL, cl_pci_read, cl_pci_write, gd54xx, &gd54xx->pci_slot);
        mem_mapping_disable(&gd54xx->bios_rom.mapping);
        cl_pci_load_subsystem(gd54xx);
    }

    if (!gd54xx->pc98.present && ((id <= CIRRUS_ID_CLGD5429) || (!gd54xx->pci && !gd54xx->vlb)))
        mem_mapping_set_base_ignore(&gd54xx->linear_mapping, 0xff000000);

    mem_mapping_disable(&gd54xx->mmio_mapping);
    mem_mapping_disable(&gd54xx->linear_mapping);
    mem_mapping_disable(&gd54xx->aperture2_mapping);
    mem_mapping_disable(&gd54xx->vgablt_mapping);

    svga->hwcursor.yoff = svga->hwcursor.xoff = 0;

    if (id >= CIRRUS_ID_CLGD5420) {
        gd54xx->vclk_n[0] = 0x4a;
        gd54xx->vclk_d[0] = 0x2b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x30;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    } else {
        gd54xx->vclk_n[0] = 0x66;
        gd54xx->vclk_d[0] = 0x3b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x2c;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    }

    svga->extra_banks[1] = 0x8000;

    gd54xx->pci_regs[PCI_REG_COMMAND] = 7;

    gd54xx->pci_regs[0x30] = 0x00;
    gd54xx->pci_regs[0x32] = 0x0c;
    gd54xx->pci_regs[0x33] = 0x00;

    svga->crtc[0x27] = id;

    svga->seqregs[6] = 0x0f;

    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)
        gd54xx->unlocked = 1;

    if (gd54xx->mca) {
        gd54xx->pos_regs[0] = svga->crtc[0x27] == CIRRUS_ID_CLGD5426 ? 0x82 : ((local & 0x400) ? 0x7b : 0x7a);
        gd54xx->pos_regs[1] = svga->crtc[0x27] == CIRRUS_ID_CLGD5426 ? 0x81 : 0x91;
        mem_mapping_disable(&gd54xx->bios_rom.mapping);
        mca_add(gd5428_mca_read, gd5428_mca_write, gd5428_mca_feedb, NULL, gd54xx);
        io_sethandler(0x46e8, 0x0001, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
    }

    if (gd54xx_is_5434(svga)) {
        gd54xx->i2c = i2c_gpio_init("ddc_cl54xx");
        gd54xx->ddc = ddc_init(i2c_gpio_get_bus(gd54xx->i2c));
    }

    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446)
        gd54xx->crtcreg_mask = 0x7f;
    else
        gd54xx->crtcreg_mask = 0x3f;

    /* Beige: the V-Port input of the 5446 and 5480 (the 5480 data book's
       CR50-CR5E are the 5446's capture registers); none by default. The
       decoder a capture driver programs sits on the DDC/I2C pins. */
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5446) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)) {
        gd54xx->vin = vinput_init();
        if (gd54xx->vin) {
            timer_add(&gd54xx->vin_timer, gd54xx_vport_timer, gd54xx, 0);
            timer_on_auto(&gd54xx->vin_timer, vinput_field_period(gd54xx->vin));
        }
        if (gd54xx->i2c) {
            const int dec = device_get_config_int("vin_decoder");

            gd54xx->decoder = saa711x_init_config(i2c_gpio_get_bus(gd54xx->i2c));
            saa711x_set_source(gd54xx->decoder, gd54xx->vin);
            /* A VPX decoder makes it a Cirrus TVTap board (the Prolink
               PixelView ComboTV): its CL-PX0002 controller at 8Eh too. */
            if ((dec == SAA711X_VPX3220A) || (dec == SAA711X_VPX3225D)) {
                const char *id = getenv("BEIGE_PX0002_ID");

                gd54xx->tvboard = px0002_init(i2c_gpio_get_bus(gd54xx->i2c), id ? (uint8_t) strtoul(id, NULL, 0) : 0x00);
                /* TVTDRV.DRV counts the board in only with these too: a
                   PCF8574 at 4Eh (audio switching) and a tuner its
                   PXTUNER.DLL finds at C0h-C6h (a Philips FI12xx at C2h,
                   by the input standard). The tuner does not change the
                   picture: the video input is the source option's. */
                gd54xx->tvport = pcf8574_init(i2c_gpio_get_bus(gd54xx->i2c), 0x27);
                gd54xx->tuner  = tvtuner_init(i2c_gpio_get_bus(gd54xx->i2c), 0x61,
                                              (gd54xx->vin && vinput_is_pal(gd54xx->vin)) ? TUNER_PHILIPS_FI1216MK2 : TUNER_PHILIPS_FI1236);
            }
        }
    }

    gd54xx->overlay.colorkeycompare = 0xff;
    /* Beige: CR31/CR32 reset to 0, which is no zoom (256); their handlers
       run only on a change, so a driver writing 0 kept a zoom of 0: the
       video window repeated its first pixel and line (TVTap's 1:1 window) */
    gd54xx->overlay.hzoom = 256;
    gd54xx->overlay.vzoom = 256;

    svga->local = gd54xx;

    if (gd54xx->core) {
        svga_recalctimings(svga);
        gd543x_recalc_mapping(gd54xx);
    }

    return gd54xx;
}

static int
gd5401_available(void)
{
    return rom_present(BIOS_GD5401_PATH);
}

static int
gd5402_available(void)
{
    return rom_present(BIOS_GD5402_PATH);
}

static int
gd5420_available(void)
{
    return rom_present(BIOS_GD5420_PATH);
}

static int
gd5424_available(void)
{
    return rom_present(BIOS_GD5422_PATH);
}

/* NEC PC-9801-96 / PC-9801B3-E02, CL-GD5428 with 1 MB VRAM. */
static uint16_t
pc98_wab_vga_port(uint16_t port)
{
    if (port >= 0x0c50 && port <= 0x0c5f)
        return 0x03c0 + (port - 0x0c50);
    /* Built-in GD54xx (BX4, Xe10 family): VGA ports at CA0h-CAFh. */
    if (port >= 0x0ca0 && port <= 0x0caf)
        return 0x03c0 + (port - 0x0ca0);
    if (port == 0x0b54 || port == 0x0b55 || port == 0x0ba4 || port == 0x0ba5)
        return 0x03b4 + (port & 1);
    if (port == 0x0d54 || port == 0x0d55 || port == 0x0da4 || port == 0x0da5)
        return 0x03d4 + (port & 1);
    return (port == 0x0b5a || port == 0x0baa) ? 0x03ba : 0x03da;
}

static void
pc98_wab_select_output(gd54xx_t *gd54xx, int selected)
{
    video_set_override(selected);
    svga_set_override(&gd54xx->svga, !selected);
    video_force_resize_set_monitor(1, gd54xx->svga.monitor);
}

static uint8_t
pc98_wab_in(uint16_t port, void *priv)
{
    gd54xx_t *gd54xx = priv;

    switch (port) {
        case 0x0902:
        case 0xff82:
            return gd54xx->pc98.video_enable;
        case 0x0fa2:
        case 0x0faa:
            return gd54xx->pc98.index;
        case 0x0fa3:
        case 0x0fab:
            switch (gd54xx->pc98.index) {
                case 0:
                    return gd54xx->pc98.id;
                case 1:
                    return gd54xx->pc98.window;
                case 2:
                    return gd54xx->pc98.linear;
                case 3:
                    return gd54xx->pc98.relay | gd54xx->pc98.video_enable;
                case 4:
                    return gd54xx->pc98.dip_switches;
                default:
                    return 0xff;
            }
        default:
            return gd54xx_in(pc98_wab_vga_port(port), gd54xx);
    }
}

static void
pc98_wab_out(uint16_t port, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = priv;

    switch (port) {
        case 0x0902:
        case 0xff82:
            gd54xx->pc98.video_enable = val & 1;
            gd54xx->pc98.relay = (gd54xx->pc98.relay & ~2) | ((val & 1) << 1);
            pc98_wab_select_output(gd54xx, val & 1);
            break;
        case 0x0fa2:
        case 0x0faa:
            gd54xx->pc98.index = val;
            break;
        case 0x0fa3:
        case 0x0fab:
            switch (gd54xx->pc98.index) {
                case 1:
                    gd54xx->pc98.window = pc98_wab_window_base(val) ? val : 0;
                    gd543x_recalc_mapping(gd54xx);
                    break;
                case 2:
                    gd54xx->pc98.linear = val;
                    gd543x_recalc_mapping(gd54xx);
                    break;
                case 3:
                    gd54xx->pc98.relay = val & ~1;
                    pc98_wab_select_output(gd54xx, !!(val & 2));
                    break;
                default:
                    break;
            }
            break;
        default:
            gd54xx_out(pc98_wab_vga_port(port), val, gd54xx);
            break;
    }
}

static void
pc98_wab_reset(gd54xx_t *gd54xx)
{
    static const uint8_t windows[] = { 0xa0, 0x80, 0xe0, 0xc0 };

    gd54xx->pc98.index        = 0;
    gd54xx->pc98.window       = windows[gd54xx->pc98.dip_switches];
    gd54xx->pc98.linear       = 0;
    gd54xx->pc98.relay        = 0;
    gd54xx->pc98.video_enable = 0;
    gd54xx->svga.miscout      = 0;
    gd54xx_reset_blit(gd54xx);
    gd543x_recalc_mapping(gd54xx);
    pc98_wab_select_output(gd54xx, 0);
}

static void *
pc98_wab_init(const device_t *info)
{
    gd54xx_t *gd54xx = gd54xx_init(info);

    gd54xx->pc98.dip_switches = device_get_config_int("vram_addr") & 3;

    /* The board relocates VGA I/O; SVGA must not install the PC mono ports. */
    gd54xx->svga.priv_parent = gd54xx;
    io_sethandler(0x0c50, 16, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0b54, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0b5a, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0d54, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0d5a, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0902, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0fa2, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0faa, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    pc98_wab_reset(gd54xx);
    return gd54xx;
}

/* GD5430 built into a PC-98 motherboard (PC-9801BX4 and PC-9821Xe10). The ITF
   drives it on the built-in ports: VGA at CA0h-CAFh, CRTC at BA4h/DA4h and the
   board registers at FA2h/FAAh. Its PC VGA ports are never decoded. NEC's
   PC-9801BX4 specification gives it as a local bus connection. */
static void *
pc98_gd5430_onboard_init(const device_t *info)
{
    gd54xx_t *gd54xx = gd54xx_init(info);

    gd54xx->svga.priv_parent = gd54xx;
    io_sethandler(0x0ca0, 16, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0ba4, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0baa, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0da4, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0daa, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0xff82, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0fa2, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0faa, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    pc98_wab_reset(gd54xx);
    return gd54xx;
}

/* Third-party C-bus window accelerators with a Cirrus Logic GD54xx: the
   MELCO WAB-S and WSN-A2F/A4F and the I-O DATA GA-98NB series. No board
   documentation was available; this follows NP2kai's cirrus_vga.c.

   The chip's VGA ports are at 40E0h-4FE0h (3C0h-3CFh, one per 100h),
   54E0h/55E0h/5AE0h (3D4h/3D5h/3DAh) and 58E0h/59E0h (3B4h/3B5h), plus a
   board offset: 0 on the WAB-S and GA-98NB, 2 on the WSN. Next to them are
   the board's registers, at the same offset:

     40E1h  control: bit 0 shows the board's output. On the GA-98NB bit 1
            enables memory reads; while it is clear the windows read FFh.
     42E1h  WSN: bits 4-3 = 11b open the F00000h window.
     46E8h  (no offset) bit 3 enables the board's memory.
     51E1h/51E3h (no offset), 59E1h, 5BE1h  WSN identification.
     51E0h, 57E1h, 5BE1h  WSN: sound part controls, see snd_pc98_wsn.c.
            57E1h sets the sound ID on A460h, 5BE1h enables the PCM.

   Windows 95's SYSDETMG.DLL and the board's WAB.VXD identify MELCO boards
   from a signature: the low nibble of 59E1h (after 80h to 56E1h) in bits
   11-8, the GD54xx (CR27) in bits 7-6, bit 3 of 5BE1h with the chip in
   bits 1-0, whether A460h follows 57E1h (40h, 70h, 50h give 30h, 00h, 20h
   in bits 5-4) in bit 5, else whether a mono CRTC answers in bit 4, and
   51E1h = C2h in bit 3. The WSN-A2F is 0CAAh and the A4F 0CABh; a board
   no signature matches falls through to the GA-98NB probe, which accepts
   any GD5434 whose 40E1h reads back.

   Memory, while 46E8h bit 3 and the chip's MISC bit 1 are set:

     E0000h-E7FFFh, also at FE0000h: 32 KB banked window. With dual banking
         (GR0B bit 0) GR09 serves the lower 16 KB and GR0A the upper 16 KB.
         With a single bank the GA-98NB's upper 16 KB reach the BitBLT
         registers instead, at the offset within the 4 KB page (NP2kai
         marks this as a guess, for KOEI games); writes to them are
         ignored during a BitBLT. Off while the 98 graphics is in 16- or
         256-colour mode, when E0000h is its fourth plane.
     F00000h-F0FFFFh: 64 KB banked window, opened by 42E1h or by SR07 bits
         7-4 (the chip's linear address, here a 64 KB window at that
         megabyte). Off in 256-colour mode.
     F10000h-F1FFFFh: the chip's VGA ports at F10000h + port and the BitBLT
         registers at F18000h. Off in 256-colour mode. */
static uint16_t
pc98_cbus_vga_port(const gd54xx_t *gd54xx, uint16_t port)
{
    const uint16_t p = port - gd54xx->pc98.io_ofs;

    if ((p & 0xf0ff) == 0x40e0)
        return 0x03c0 | ((p >> 8) & 0x0f);
    switch (p) {
        case 0x54e0:
            return 0x03d4;
        case 0x55e0:
            return 0x03d5;
        case 0x5ae0:
            return 0x03da;
        case 0x58e0:
            return 0x03b4;
        case 0x59e0:
            return 0x03b5;
        default:
            return 0x0000;
    }
}

static void
pc98_cbus_select_output(gd54xx_t *gd54xx, int selected)
{
    if (selected == (gd54xx->pc98.relay & 1))
        return;
    gd54xx->pc98.relay = selected;
    pc98_wab_select_output(gd54xx, selected);
}

static void
pc98_cbus_snd_update(gd54xx_t *gd54xx)
{
    if (gd54xx->pc98.snd)
        pc98_wsn_snd_set_ctrl(gd54xx->pc98.snd, gd54xx->pc98.fm_ctrl,
                              gd54xx->pc98.snd_id, gd54xx->pc98.pcm_ctrl);
}

static uint8_t
pc98_cbus_in(uint16_t port, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t ofs    = gd54xx->pc98.io_ofs;
    uint16_t       vga;

    if (port == (0x40e1 + ofs))
        return gd54xx->pc98.ctrl;
    if (port == 0x46e8)
        return gd54xx->pc98.setup;
    if (gd54xx->pc98.wsn) {
        if (port == 0x51e1)
            return 0xff;
        if (port == 0x51e3)
            return gd54xx->pc98.check;
        if (port == (0x59e1 + ofs))
            return 0x0c;
        if (port == (0x51e0 + ofs))
            return gd54xx->pc98.fm_ctrl;
        if (port == (0x56e1 + ofs))
            return gd54xx->pc98.mode;
        if (port == (0x57e1 + ofs))
            return gd54xx->pc98.snd_id;
        if (port == (0x5be1 + ofs))
            return (gd54xx->pc98.vram_id & 0x08) | (gd54xx->pc98.pcm_ctrl & ~0x08);
        if (port == (0x42e1 + ofs))
            return gd54xx->pc98.wnd;
    }
    vga = pc98_cbus_vga_port(gd54xx, port);
    return vga ? gd54xx_in(vga, gd54xx) : 0xff;
}

static void
pc98_cbus_out(uint16_t port, uint8_t val, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t ofs    = gd54xx->pc98.io_ofs;
    uint16_t       vga;

    if (port == (0x40e1 + ofs)) {
        gd54xx->pc98.ctrl = val;
        pc98_cbus_select_output(gd54xx, val & 1);
        return;
    }
    if (port == 0x46e8) {
        gd54xx->pc98.setup = val;
        gd543x_recalc_mapping(gd54xx);
        return;
    }
    if (gd54xx->pc98.wsn) {
        if ((port == 0x51e1) || (port == 0x51e3)) {
            gd54xx->pc98.check = val;
            return;
        }
        if (port == (0x51e0 + ofs)) {
            gd54xx->pc98.fm_ctrl = val;
            pc98_cbus_snd_update(gd54xx);
            return;
        }
        if (port == (0x56e1 + ofs)) {
            gd54xx->pc98.mode = val;
            return;
        }
        if (port == (0x57e1 + ofs)) {
            gd54xx->pc98.snd_id = val;
            pc98_cbus_snd_update(gd54xx);
            return;
        }
        if (port == (0x5be1 + ofs)) {
            gd54xx->pc98.pcm_ctrl = val & ~0x08;
            pc98_cbus_snd_update(gd54xx);
            return;
        }
        if (port == (0x59e1 + ofs))
            return;
        if (port == (0x42e1 + ofs)) {
            gd54xx->pc98.wnd = val;
            gd543x_recalc_mapping(gd54xx);
            return;
        }
    }
    vga = pc98_cbus_vga_port(gd54xx, port);
    if (vga)
        gd54xx_out(vga, val, gd54xx);
}

/* A 16-bit cycle at one of the chip's ports reaches the chip as a word
   access, index and data together: the WSN's Windows 95 driver programs the
   sequencer, graphics controller and CRTC with OUT DX,AX to 44E2h, 4EE2h and
   54E2h. The data registers are 100h further up, so splitting the word into
   two byte cycles would lose the data. */
static uint16_t
pc98_cbus_inw(uint16_t port, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t vga    = pc98_cbus_vga_port(gd54xx, port);

    return gd54xx_in(vga, gd54xx) | (gd54xx_in(vga + 1, gd54xx) << 8);
}

static void
pc98_cbus_outw(uint16_t port, uint16_t val, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t vga    = pc98_cbus_vga_port(gd54xx, port);

    gd54xx_out(vga, val & 0xff, gd54xx);
    gd54xx_out(vga + 1, val >> 8, gd54xx);
}

static int
pc98_cbus_readable(const gd54xx_t *gd54xx)
{
    return (gd54xx->pc98.vendor != PC98_CL_IODATA) || (gd54xx->pc98.ctrl & 0x02);
}

/* The BitBLT registers as NP2kai decodes them: 00h-FFh, FFh above. */
static uint8_t
pc98_cbus_blt_read(gd54xx_t *gd54xx, uint32_t reg)
{
    return (reg > 0xff) ? 0xff : gd543x_mmio_read(0xb8000 | reg, gd54xx);
}

static void
pc98_cbus_blt_write(gd54xx_t *gd54xx, uint32_t reg, uint8_t val)
{
    if (reg <= 0xff)
        gd543x_mmio_write(0xb8000 | reg, val, gd54xx);
}

/* The GA-98NB's single-bank upper 16 KB of the E0000h window. */
static int
pc98_cbus_window_is_blt(const gd54xx_t *gd54xx, uint32_t addr)
{
    return (gd54xx->pc98.vendor == PC98_CL_IODATA) && (addr & 0x4000) &&
           !(gd54xx->svga.gdcreg[0x0b] & CIRRUS_BANKING_DUAL);
}

/* The 32 KB window as an offset into the chip's 64 KB banked window. */
static uint32_t
pc98_cbus_window_addr(const gd54xx_t *gd54xx, uint32_t addr)
{
    uint32_t off = addr & 0x7fff;

    if (gd54xx->svga.gdcreg[0x0b] & CIRRUS_BANKING_DUAL)
        off = (off & 0x3fff) | ((off & 0x4000) << 1);
    return off;
}

static uint8_t
pc98_cbus_window_readb(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = priv;

    if (!pc98_cbus_readable(gd54xx))
        return 0xff;
    if (pc98_cbus_window_is_blt(gd54xx, addr))
        return pc98_cbus_blt_read(gd54xx, addr & 0x0fff);
    return gd54xx_read(pc98_cbus_window_addr(gd54xx, addr), &gd54xx->svga);
}

static uint16_t
pc98_cbus_window_readw(uint32_t addr, void *priv)
{
    return pc98_cbus_window_readb(addr, priv) | (pc98_cbus_window_readb(addr + 1, priv) << 8);
}

static void
pc98_cbus_window_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = priv;

    if (pc98_cbus_window_is_blt(gd54xx, addr)) {
        if (!(gd54xx->blt.status & CIRRUS_BLT_BUSY))
            pc98_cbus_blt_write(gd54xx, addr & 0x0fff, val);
        return;
    }
    gd54xx_write(pc98_cbus_window_addr(gd54xx, addr), val, &gd54xx->svga);
}

static void
pc98_cbus_window_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc98_cbus_window_writeb(addr, val & 0xff, priv);
    pc98_cbus_window_writeb(addr + 1, val >> 8, priv);
}

static uint8_t
pc98_cbus_window3_readb(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = priv;

    if (!pc98_cbus_readable(gd54xx))
        return 0xff;
    return gd54xx_read(addr & 0xffff, &gd54xx->svga);
}

static uint16_t
pc98_cbus_window3_readw(uint32_t addr, void *priv)
{
    return pc98_cbus_window3_readb(addr, priv) | (pc98_cbus_window3_readb(addr + 1, priv) << 8);
}

static void
pc98_cbus_window3_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = priv;

    gd54xx_write(addr & 0xffff, val, &gd54xx->svga);
}

static void
pc98_cbus_window3_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc98_cbus_window3_writeb(addr, val & 0xff, priv);
    pc98_cbus_window3_writeb(addr + 1, val >> 8, priv);
}

static uint8_t
pc98_cbus_mmio_readb(uint32_t addr, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint32_t off    = addr & 0xffff;

    if (off < 0x8000)
        return ((off >= 0x03b0) && (off <= 0x03df)) ? gd54xx_in(off, gd54xx) : 0xff;
    return pc98_cbus_blt_read(gd54xx, off - 0x8000);
}

static uint16_t
pc98_cbus_mmio_readw(uint32_t addr, void *priv)
{
    return pc98_cbus_mmio_readb(addr, priv) | (pc98_cbus_mmio_readb(addr + 1, priv) << 8);
}

static void
pc98_cbus_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint32_t off    = addr & 0xffff;

    if (off < 0x8000) {
        if ((off >= 0x03b0) && (off <= 0x03df))
            gd54xx_out(off, val, gd54xx);
        return;
    }
    pc98_cbus_blt_write(gd54xx, off - 0x8000, val);
}

static void
pc98_cbus_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc98_cbus_mmio_writeb(addr, val & 0xff, priv);
    pc98_cbus_mmio_writeb(addr + 1, val >> 8, priv);
}

static void
pc98_cbus_recalc_mapping(gd54xx_t *gd54xx)
{
    svga_t   *svga = &gd54xx->svga;
    const int gfx  = pc98_gfx_mode();
    const int on   = gd54xx->pc98.maps_added && (gd54xx->pc98.setup & 0x08) && (svga->miscout & 0x02);
    uint32_t  base = 0;

    svga->banked_mask = 0xffff;
    mem_mapping_disable(&svga->mapping);
    mem_mapping_disable(&gd54xx->linear_mapping);
    mem_mapping_disable(&gd54xx->mmio_mapping);
    mem_mapping_disable(&gd54xx->aperture2_mapping);
    if (!gd54xx->pc98.maps_added)
        return;

    if (on && !(gfx & (PC98_GFX_16COLOR | PC98_GFX_256COLOR))) {
        mem_mapping_set_addr(&gd54xx->pc98.ext_window, 0x0e0000, 0x8000);
        mem_mapping_set_addr(&gd54xx->pc98.ext_window_mirror, 0xfe0000, 0x8000);
    } else {
        mem_mapping_disable(&gd54xx->pc98.ext_window);
        mem_mapping_disable(&gd54xx->pc98.ext_window_mirror);
    }

    if (on && !(gfx & PC98_GFX_256COLOR)) {
        if ((gd54xx->pc98.wnd & 0x18) == 0x18)
            base = 0xf00000;
        else if (svga->seqregs[0x07] & 0xf0)
            base = (uint32_t) (svga->seqregs[0x07] & 0xf0 & ~((svga->gdcreg[0x0b] >> 1) & 0x10)) << 16;
        mem_mapping_set_addr(&gd54xx->pc98.ext_mmio, 0xf10000, 0x10000);
    } else
        mem_mapping_disable(&gd54xx->pc98.ext_mmio);

    if (base)
        mem_mapping_set_addr(&gd54xx->pc98.ext_window3, base, 0x10000);
    else
        mem_mapping_disable(&gd54xx->pc98.ext_window3);
}

static void
pc98_cbus_gfx_mode_changed(void *priv)
{
    gd543x_recalc_mapping((gd54xx_t *) priv);
}

/* Register values at reset, as NP2kai sets them. The WSN's 40E1h reads 7Bh
   but its output stays off until the driver writes the register. */
static void
pc98_cbus_reset(gd54xx_t *gd54xx)
{
    if (gd54xx->pc98.vendor == PC98_CL_IODATA) {
        gd54xx->pc98.ctrl  = 0xc2;
        gd54xx->pc98.wnd   = 0x18;
        gd54xx->pc98.setup = 0x10;
    } else {
        gd54xx->pc98.ctrl  = 0x7b;
        gd54xx->pc98.wnd   = 0x00;
        gd54xx->pc98.setup = 0x18;
    }
    gd54xx->pc98.check   = 0xc2;
    /* Sound: ID off A460h, codec on (5BE1h bits 2-1 = 11b, as NP2kai's
       F7h has them), FM interrupt unmasked. */
    gd54xx->pc98.fm_ctrl  = 0x00;
    gd54xx->pc98.mode     = 0x00;
    gd54xx->pc98.snd_id   = 0x00;
    gd54xx->pc98.pcm_ctrl = 0xf7;
    pc98_cbus_snd_update(gd54xx);
    gd54xx->pc98.vram_id = (gd54xx->vram_size == (2 << 20)) ? 0xff : 0xf7;
    gd54xx->svga.miscout = 0;
    gd54xx_reset_blit(gd54xx);
    gd543x_recalc_mapping(gd54xx);
    gd54xx->pc98.relay = 1;
    pc98_cbus_select_output(gd54xx, 0);
}

static void *
pc98_cbus_init(const device_t *info)
{
    static const uint16_t vga_ports[] = { 0x54e0, 0x55e0, 0x5ae0, 0x58e0, 0x59e0 };
    gd54xx_t             *gd54xx      = gd54xx_init(info);
    uint16_t              ofs;

    gd54xx->pc98.io_ofs = gd54xx->pc98.wsn ? 2 : 0;
    ofs                 = gd54xx->pc98.io_ofs;

    /* The board relocates VGA I/O; SVGA must not install the PC ports. */
    gd54xx->svga.priv_parent = gd54xx;
    for (uint16_t i = 0; i < 16; i++)
        io_sethandler(0x40e0 + ofs + (i << 8), 1, pc98_cbus_in, pc98_cbus_inw, NULL, pc98_cbus_out, pc98_cbus_outw, NULL, gd54xx);
    for (size_t i = 0; i < (sizeof(vga_ports) / sizeof(vga_ports[0])); i++)
        io_sethandler(vga_ports[i] + ofs, 1, pc98_cbus_in, pc98_cbus_inw, NULL, pc98_cbus_out, pc98_cbus_outw, NULL, gd54xx);
    io_sethandler(0x40e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
    io_sethandler(0x46e8, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
    if (gd54xx->pc98.wsn) {
        io_sethandler(0x51e1, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x51e3, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x56e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x57e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x59e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x51e0 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x5be1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x42e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
    }

    mem_mapping_add(&gd54xx->pc98.ext_window, 0, 0,
                    pc98_cbus_window_readb, pc98_cbus_window_readw, NULL,
                    pc98_cbus_window_writeb, pc98_cbus_window_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_add(&gd54xx->pc98.ext_window_mirror, 0, 0,
                    pc98_cbus_window_readb, pc98_cbus_window_readw, NULL,
                    pc98_cbus_window_writeb, pc98_cbus_window_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_add(&gd54xx->pc98.ext_window3, 0, 0,
                    pc98_cbus_window3_readb, pc98_cbus_window3_readw, NULL,
                    pc98_cbus_window3_writeb, pc98_cbus_window3_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_add(&gd54xx->pc98.ext_mmio, 0, 0,
                    pc98_cbus_mmio_readb, pc98_cbus_mmio_readw, NULL,
                    pc98_cbus_mmio_writeb, pc98_cbus_mmio_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_disable(&gd54xx->pc98.ext_window);
    mem_mapping_disable(&gd54xx->pc98.ext_window_mirror);
    mem_mapping_disable(&gd54xx->pc98.ext_window3);
    mem_mapping_disable(&gd54xx->pc98.ext_mmio);
    gd54xx->pc98.maps_added = 1;

    pc98_gfx_mode_listen(pc98_cbus_gfx_mode_changed, gd54xx);
    if (gd54xx->pc98.wsn)
        gd54xx->pc98.snd = device_add(&pc98_wsn_sound_device);
    pc98_cbus_reset(gd54xx);
    return gd54xx;
}

static void
pc98_cbus_close(void *priv)
{
    pc98_gfx_mode_listen(NULL, NULL);
    gd54xx_close(priv);
}

static int
gd5428_available(void)
{
    return rom_present(BIOS_GD5428_PATH);
}

static int
gd5428_isa_available(void)
{
    return rom_present(BIOS_GD5428_ISA_PATH);
}

static int
gd5426_mca_available(void)
{
    return rom_present(BIOS_GD5426_MCA_PATH);
}

static int
gd5428_mca_jp_available(void)
{
    return rom_present(BIOS_GD5428_MCA_JP_PATH);
}

static int
gd5428_mca_us_available(void)
{
    return rom_present(BIOS_GD5428_MCA_US_PATH);
}

static int
gd5429_available(void)
{
    return rom_present(BIOS_GD5429_PATH);
}

static int
gd5430_available(void)
{
    return rom_present(BIOS_GD5430_PATH);
}

static int
gd5434_available(void)
{
    return rom_present(BIOS_GD5434_PATH);
}

static int
gd5434_orchid_vlb_available(void)
{
    return rom_present(BIOS_GD5434_ORCHID_VLB_PATH);
}

static int
gd5436_available(void)
{
    return rom_present(BIOS_GD5436_PATH);
}

static int
gd5440_available(void)
{
    return rom_present(BIOS_GD5440_PATH);
}

static int
gd5480_available(void)
{
    return rom_present(BIOS_GD5480_PATH);
}

void
gd54xx_close(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (gd54xx->vin) {
        timer_disable(&gd54xx->vin_timer);
        vinput_close(gd54xx->vin);
    }
    saa711x_close(gd54xx->decoder);
    px0002_close(gd54xx->tvboard);
    pcf8574_close(gd54xx->tvport);
    tvtuner_close(gd54xx->tuner);

    if (gd54xx->core)
        vgacore_close(&gd54xx->svga);
    svga_close(&gd54xx->svga);

    if (gd54xx->i2c) {
        ddc_close(gd54xx->ddc);
        i2c_gpio_close(gd54xx->i2c);
    }

    free(gd54xx);
}

void
gd54xx_speed_changed(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    svga_recalctimings(&gd54xx->svga);
}

void
gd54xx_force_redraw(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (gd54xx->core)
        vgacore_invalidate(&gd54xx->svga);
    gd54xx->svga.fullchange = gd54xx->svga.monitor->mon_changeframecount;
}

// clang-format off
static const device_config_t gd5402_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd542x_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd542x_1mb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1024,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd542x_2mb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5422_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5422_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "BOCA Research BRI4610",
                .internal_name = "cl_gd5422_boca_isa",
                .bios_type     = BIOS_INTERLEAVED,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5422 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5422_BOCA_ISA_PATH_1, BIOS_GD5422_BOCA_ISA_PATH_2, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5422_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5422,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5422_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5426_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5426_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar Pro Rev. A1",
                .internal_name = "cl_gd5426_diamond_a1_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5426 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5426_DIAMOND_A1_ISA_PATH, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5426_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5426,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5428_ISA_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5428_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5428_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar Pro Rev. B1",
                .internal_name = "cl_gd5428_diamond_b1_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5428 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5428_DIAMOND_B1_VLB_PATH, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5428_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5428,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5428_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd543x_2mb_config[] = {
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
};

static const device_config_t gd543x_4mb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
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
};

static const device_config_t gd5430_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5430_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar Pro SE Rev. A8",
                .internal_name = "cl_gd5430_vlb_diamond",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5430,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5430_DIAMOND_A8_VLB_PATH, "" }
            },
            {
                .name          = "Orchid KELVIN EZ",
                .internal_name = "cl_gd5430_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5430 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5430_ORCHID_VLB_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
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
    {
        .name           = "lfb_base",
        .description    = "Linear framebuffer base",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "32 MB", .value = 32 },
            { .description = "64 MB", .value = 64 },
            { .description = "2048 MB", .value = 2048 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5430_onboard_vlb_config[] = {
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
    {
        .name           = "lfb_base",
        .description    = "Linear framebuffer base",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "32 MB", .value = 32 },
            { .description = "64 MB", .value = 64 },
            { .description = "2048 MB", .value = 2048 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5434_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5434_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar 64 Rev. A3",
                .internal_name = "cl_gd5434_diamond_a3_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5434 | 0x100,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { BIOS_GD5434_DIAMOND_A3_ISA_PATH, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5434_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5434,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5434_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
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
};

static const device_config_t gd5434_vlb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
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
    {
        .name           = "lfb_base",
        .description    = "Linear framebuffer base",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "32 MB", .value = 32 },
            { .description = "64 MB", .value = 64 },
            { .description = "2048 MB", .value = 2048 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5446_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5446_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Generic",
                .internal_name = "cl_gd5446_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5446,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5446_PATH, "" }
            },
            {
                .name          = "STB Nitro 64V",
                .internal_name = "cl_gd5446_stb_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5446 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5446_STB_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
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
    { /* Beige */
        .name           = "revision",
        .description    = "Chip revision",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "A",         .value = 0 },
            { .description = "B (PC 97)", .value = 1 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    VINPUT_CONFIG, /* Beige: the V-Port's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5480_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    VINPUT_CONFIG, /* Beige: the V-Port's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t gd5401_isa_device = {
    .name          = "Cirrus Logic GD5401 (ISA)",
    .internal_name = "cl_gd5401_isa",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5401,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5401_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA1",
    .config        = NULL
};

const device_t gd5401_onboard_device = {
    .name          = "Cirrus Logic GD5401 (ISA) (On-Board)",
    .internal_name = "cl_gd5402_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5401 | 0x100,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA1",
    .config        = NULL
};

const device_t gd5402_isa_device = {
    .name          = "Cirrus Logic GD5402 (ISA)",
    .internal_name = "cl_gd5402_isa",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5402,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5402_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA2",
    .config        = gd5402_config
};

const device_t gd5402_onboard_device = {
    .name          = "Cirrus Logic GD5402 (ISA) (On-Board)",
    .internal_name = "cl_gd5402_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5402 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA2",
    .config        = gd5402_config
};

const device_t gd5402_onboard_commodore_device = {
    .name          = "Cirrus Logic GD5402 (ISA) (On-Board) (Commodore)",
    .internal_name = "cl_gd5402_onboard_commodore",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5402 | 0x100,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "Commodore",
    .alias         = "ACUMOS AVGA2",
    .config        = gd5402_config
};

const device_t gd5420_isa_device = {
    .name          = "Cirrus Logic GD5420 (ISA)",
    .internal_name = "cl_gd5420_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5420,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5420_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config,
};

const device_t gd5420_onboard_device = {
    .name          = "Cirrus Logic GD5420 (ISA) (On-Board)",
    .internal_name = "cl_gd5420_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5420 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL,
};

const device_t gd5422_isa_device = {
    .name          = "Cirrus Logic GD5422 (ISA)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5422_migrated_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5422_isa_config,
};

const device_t gd5424_vlb_device = {
    .name          = "Cirrus Logic GD5424 (VLB)",
    .internal_name = "cl_gd5424_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5424,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5424_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config,
};

const device_t gd5424_onboard_device = {
    .name          = "Cirrus Logic GD5424 (VLB) (On-Board)",
    .internal_name = "cl_gd5424_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5424 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config,
};

const device_t gd5426_isa_device = {
    .name          = "Cirrus Logic GD5426 (ISA)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5426_migrated_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5426_isa_config
};

const device_t gd5426_vlb_device = {
    .name          = "Cirrus Logic GD5426 (VLB)",
    .internal_name = "cl_gd5426_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5426,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_2mb_config
};

const device_t gd5426_mca_device = {
    .name          = "Cirrus Logic GD5426 (MCA)",
    .internal_name = "replymcasvga",
    .flags         = DEVICE_MCA,
    .local         = CIRRUS_ID_CLGD5426,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5426_mca_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "Reply Video Adapter",
    .config        = gd542x_1mb_config
};

const device_t gd5426_onboard_isa_device = {
    .name          = "Cirrus Logic GD5426 (ISA) (On-Board)",
    .internal_name = "cl_gd5426_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5426 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_isa_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config
};

const device_t gd5426_onboard_device = {
    .name          = "Cirrus Logic GD5426 (VLB) (On-Board)",
    .internal_name = "cl_gd5426_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5426 | 0x200 | 0x1000,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t gd5428_isa_device = {
    .name          = "Cirrus Logic GD5428 (ISA)",
    .internal_name = "cl_gd5428_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5428,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_isa_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_2mb_config
};

const device_t pc98_wab_b3_device = {
    .name          = "NEC Window Accelerator Board B3 (PC-9801-96)",
    .internal_name = "pc98_wab_b3",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5428 | 0x200 | 0x1000,
    .init          = pc98_wab_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

static const device_config_t pc98_gd5430_onboard_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 1,
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        }
    },
    { .name = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pc98_melco_wab_s_device = {
    .name          = "MELCO WAB-S",
    .internal_name = "pc98_melco_wab_s",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5426 | 0x200 | 0x1000 | CIRRUS_PC98_MELCO,
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_melco_wsn_a2f_device = {
    .name          = "MELCO WSN-A2F",
    .internal_name = "pc98_melco_wsn_a2f",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_MELCO | CIRRUS_PC98_WSN | CIRRUS_PC98_VRAM(2),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_melco_wsn_a4f_device = {
    .name          = "MELCO WSN-A4F",
    .internal_name = "pc98_melco_wsn_a4f",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_MELCO | CIRRUS_PC98_WSN | CIRRUS_PC98_VRAM(4),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_iodata_ga98nb1_device = {
    .name          = "I-O DATA GA-98NBI/C",
    .internal_name = "pc98_iodata_ga98nb1",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_IODATA | CIRRUS_PC98_VRAM(1),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_iodata_ga98nb2_device = {
    .name          = "I-O DATA GA-98NBII",
    .internal_name = "pc98_iodata_ga98nb2",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_IODATA | CIRRUS_PC98_VRAM(2),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_iodata_ga98nb4_device = {
    .name          = "I-O DATA GA-98NBIV",
    .internal_name = "pc98_iodata_ga98nb4",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_IODATA | CIRRUS_PC98_VRAM(4),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_gd5430_onboard_device = {
    /* Also on the Xe10. The name is the configuration section, so keep it. */
    .name          = "NEC PC-9801BX4 onboard Cirrus Logic GD5430",
    .internal_name = "pc98_gd5430_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5430 | 0x200 | CIRRUS_PC98_BUILTIN,
    .init          = pc98_gd5430_onboard_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = pc98_gd5430_onboard_config
};

const device_t gd5428_vlb_device = {
    .name          = "Cirrus Logic GD5428 (VLB)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5428_migrated_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5428_vlb_config
};

const device_t gd5428_mca_jp_device = {
    .name          = "Cirrus Logic GD5428 (MCA) (Japanese)",
    .internal_name = "japanesesvga",
    .flags         = DEVICE_MCA,
    .local         = CIRRUS_ID_CLGD5428,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_mca_jp_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_1mb_config
};

const device_t gd5428_mca_us_device = {
    .name          = "Cirrus Logic GD5428 (MCA) (US/EMEA)",
    .internal_name = "ibm1mbsvga",
    .flags         = DEVICE_MCA,
    .local         = CIRRUS_ID_CLGD5428 | 0x400,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_mca_us_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "IBM 1MB Short SVGA",
    .config        = NULL
};

const device_t gd5428_onboard_device = {
    .name          = "Cirrus Logic GD5428 (ISA) (On-Board)",
    .internal_name = "cl_gd5428_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_isa_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config
};

const device_t gd5428_vlb_onboard_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board)",
    .internal_name = "cl_gd5428_vlb_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_2mb_config
};

const device_t gd5428_onboard_vlb_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board) (1MB)",
    .internal_name = "cl_gd5428_onboard_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    /* Not really a machine but let's reuse it. */
    .machine       = "1MB",
    .config        = gd542x_config
};

const device_t gd5428_vlb_onboard_pb450_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board) (PB450)",
    .internal_name = "cl_gd5428_vlb_onboard_pb450",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "PB450",
    .config        = gd542x_1mb_config
};

const device_t gd5428_vlb_onboard_tandy_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board) (Tandy)",
    .internal_name = "cl_gd5428_vlb_onboard_tandy",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200 | 0x1000,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "Tandy",
    .config        = NULL
};

const device_t gd5429_isa_device = {
    .name          = "Cirrus Logic GD5429 (ISA)",
    .internal_name = "cl_gd5429_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5429,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5429_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5429_vlb_device = {
    .name          = "Cirrus Logic GD5429 (VLB)",
    .internal_name = "cl_gd5429_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5429,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5429_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5430_vlb_device = {
    .name          = "Cirrus Logic GD5430 (VLB)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Orchid variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5430_migrated_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5430_vlb_config
};

const device_t gd5430_onboard_vlb_device = {
    .name          = "Cirrus Logic GD5430 (VLB) (On-Board)",
    .internal_name = "cl_gd5430_onboard_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5430 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5430_onboard_vlb_config
};

const device_t gd5430_pci_device = {
    .name          = "Cirrus Logic GD5430 (PCI)",
    .internal_name = "cl_gd5430_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5430,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5430_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5430_onboard_pci_device = {
    .name          = "Cirrus Logic GD5430 (PCI) (On-Board)",
    .internal_name = "cl_gd5430_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5430 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5434_isa_device = {
    .name          = "Cirrus Logic GD5434 (ISA)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5434_migrated_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5434_isa_config
};

const device_t gd5434_onboard_pci_device = {
    .name          = "Cirrus Logic GD5434-4 (PCI) (On-Board)",
    .internal_name = "cl_gd5434_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5434 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5434_vlb_device = {
    .name          = "Cirrus Logic GD5434 (VLB) (Orchid KELVIN 64)",
    .internal_name = "cl_gd5434_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5434,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5434_orchid_vlb_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5434_vlb_config
};

const device_t gd5434_pci_device = {
    .name          = "Cirrus Logic GD5434 (PCI)",
    .internal_name = "cl_gd5434_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5434,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5434_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_4mb_config
};

const device_t gd5436_onboard_pci_device = {
    .name          = "Cirrus Logic GD5436 (PCI) (On-Board)",
    .internal_name = "cl_gd5436_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5436 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5436_onboard_pci_ics_device = {
    .name          = "Cirrus Logic GD5436 (PCI) (On-Board) (ICS)",
    .internal_name = "cl_gd5436_onboard_pci_ics",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5436 | 0x200 | 0x1000,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "ICS",
    .config        = NULL
};

const device_t gd5436_pci_device = {
    .name          = "Cirrus Logic GD5436 (PCI)",
    .internal_name = "cl_gd5436_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5436,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5436_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_4mb_config
};

const device_t gd5440_onboard_pci_device = {
    .name          = "Cirrus Logic GD5440 (PCI) (On-Board)",
    .internal_name = "cl_gd5440_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5440 | 0x600,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5440_pci_device = {
    .name          = "Cirrus Logic GD5440 (PCI)",
    .internal_name = "cl_gd5440_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5440 | 0x400,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5440_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5446_pci_device = {
    .name          = "Cirrus Logic GD5446 (PCI)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5446_migrated_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5446_pci_config
};

const device_t gd5480_pci_device = {
    .name          = "Cirrus Logic GD5480 (PCI)",
    .internal_name = "cl_gd5480_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5480,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5480_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5480_config
};
