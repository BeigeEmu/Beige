/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Matrox MGA graphics card emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *
 *          Copyright 2008-2020 Sarah Walker.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <math.h>
#include <stdatomic.h>
#include <beige/beige.h>
#include <beige/io.h>
#include "cpu.h"
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/dma.h>
#include <beige/plat.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_xga.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_mga_gpu.h>
#include <beige/vid_mga_g200_3d.h> /* Beige: the G200's 3D pixels and triangle setup */
#include <beige/vid_tv.h>
#include <beige/vid_mga_rrg.h> /* Beige: VIN port, CODEC interface, Rainbow Runner G */
#include <beige/vid_svga_render.h>

#define ROM_MILLENNIUM        "roms/video/matrox/matrox2064wr2.BIN"
#define ROM_MILLENNIUM_II     "roms/video/matrox/matrox2164wpc.BIN"
#define ROM_MILLENNIUM_II_AGP "roms/video/matrox/865-4.bin"
#define ROM_MYSTIQUE          "roms/video/matrox/MYSTIQUE.VBI"
#define ROM_MYSTIQUE_220      "roms/video/matrox/Myst220_66-99mhz.vbi"
#define ROM_G100              "roms/video/matrox/productiva8mbsdr.BIN"
/* Beige: MGA-Atlas / MGA-Athena boards (Matrox VC-004 VGA BIOS). */
#define ROM_ULTIMA_VLB        "roms/video/matrox/mga-ultima_vlb_athena_v3.4e.bin"
#define ROM_ULTIMA_PLUS_PCI   "roms/video/matrox/mga-ultima-plus_pci_0d10_v3.4b.bin"
#define ROM_ULTIMA_PCI        "roms/video/matrox/mga-ultima_pci_0518_v3.1b.bin"
/* Beige: the MGA-G200 AGP VGA BIOS V1.7 (12/23/98), the on-board one of the MiTAC 6110Zu,
   taken out of its system BIOS (r804.bin's LHA module MITAC1_7.bin). */
#define ROM_G200_AGP          "roms/video/matrox/mga-g200_agp_v1.7_mitac6110zu.bin"

#define FIFO_SIZE        65536
#define FIFO_MASK        (FIFO_SIZE - 1)
#define FIFO_ENTRY_SIZE  (UINT32_C(1) << 31)
#define FIFO_THRESHOLD   0xe000

#define WAKE_DELAY       (100 * TIMER_USEC) /* 100us */

#define FIFO_ENTRIES     (mystique->fifo_write_idx - mystique->fifo_read_idx)
#define FIFO_FULL        ((mystique->fifo_write_idx - mystique->fifo_read_idx) >= (FIFO_SIZE - 1))
#define FIFO_EMPTY       mystique_fifo_empty(mystique)

#define FIFO_TYPE        0xff000000
#define FIFO_ADDR        0x00ffffff

#define DMA_POLL_TIME_US 100 /*100us*/
#define DMA_MAX_WORDS    (20 * 14) /*280 quad words per 100us poll*/

/*These registers are also mirrored into 0x1dxx, with the mirrored versions starting
  the blitter*/
#define REG_DWGCTL       0x1c00
#define REG_MACCESS      0x1c04
#define REG_MCTLWTST     0x1c08
#define REG_ZORG         0x1c0c
#define REG_PAT0         0x1c10
#define REG_PAT1         0x1c14
#define REG_PLNWT        0x1c1c
#define REG_BCOL         0x1c20
#define REG_FCOL         0x1c24
#define REG_SRC0         0x1c30
#define REG_SRC1         0x1c34
#define REG_SRC2         0x1c38
#define REG_SRC3         0x1c3c
#define REG_XYSTRT       0x1c40
#define REG_XYEND        0x1c44
#define REG_SHIFT        0x1c50
#define REG_DMAPAD       0x1c54
#define REG_SGN          0x1c58
#define REG_LEN          0x1c5c
#define REG_AR0          0x1c60
#define REG_AR1          0x1c64
#define REG_AR2          0x1c68
#define REG_AR3          0x1c6c
#define REG_AR4          0x1c70
#define REG_AR5          0x1c74
#define REG_AR6          0x1c78
#define REG_CXBNDRY      0x1c80
#define REG_FXBNDRY      0x1c84
#define REG_YDSTLEN      0x1c88
#define REG_PITCH        0x1c8c
#define REG_YDST         0x1c90
#define REG_YDSTORG      0x1c94
#define REG_YTOP         0x1c98
#define REG_YBOT         0x1c9c
#define REG_CXLEFT       0x1ca0
#define REG_CXRIGHT      0x1ca4
#define REG_FXLEFT       0x1ca8
#define REG_FXRIGHT      0x1cac
#define REG_XDST         0x1cb0
#define REG_DR0          0x1cc0
#define REG_DR2          0x1cc8
#define REG_DR3          0x1ccc
#define REG_DR4          0x1cd0
#define REG_DR6          0x1cd8
#define REG_DR7          0x1cdc
#define REG_DR8          0x1ce0
#define REG_DR10         0x1ce8
#define REG_DR11         0x1cec
#define REG_DR12         0x1cf0
#define REG_DR14         0x1cf8
#define REG_DR15         0x1cfc

#define REG_DR0_Z32LSB      0x2c50
#define REG_DR0_Z32MSB      0x2c54
#define REG_DR2_Z32LSB      0x2c60
#define REG_DR2_Z32MSB      0x2c64
#define REG_DR3_Z32LSB      0x2c68
#define REG_DR3_Z32MSB      0x2c6c
#define REG_TEXFILTER       0x2c58

#define REG_FIFOSTATUS   0x1e10
#define REG_STATUS       0x1e14
#define REG_ICLEAR       0x1e18
#define REG_IEN          0x1e1c
#define REG_VCOUNT       0x1e20
#define REG_DMAMAP       0x1e30
#define REG_RST          0x1e40
#define REG_OPMODE       0x1e54
#define REG_PRIMADDRESS  0x1e58
#define REG_PRIMEND      0x1e5c
#define REG_DWG_INDIR_WT 0x1e80

#define REG_ATTR_IDX     0x1fc0
#define REG_ATTR_DATA    0x1fc1
#define REG_INSTS0       0x1fc2
#define REG_MISC         0x1fc2
#define REG_SEQ_IDX      0x1fc4
#define REG_SEQ_DATA     0x1fc5
#define REG_MISCREAD     0x1fcc
#define REG_GCTL_IDX     0x1fce
#define REG_GCTL_DATA    0x1fcf
#define REG_CRTC_IDX     0x1fd4
#define REG_CRTC_DATA    0x1fd5
#define REG_INSTS1       0x1fda
#define REG_CRTCEXT_IDX  0x1fde
#define REG_CRTCEXT_DATA 0x1fdf
#define REG_CACHEFLUSH   0x1fff

/*Mystique only*/
#define REG_TEXTRANSHIGH 0x2c38 /* Beige: G200, as the five below */
#define REG_TEXCTL2      0x2c3c
#define REG_TEXBORDERCOL 0x2c5c
#define REG_SPECRSTART   0x2c80 /* ... to SPECBYINC, 2CA0h */
#define REG_TEXORG1      0x2ca4 /* ... to TEXORG4, 2CB0h */

#define REG_TMR0       0x2c00
#define REG_TMR1       0x2c04
#define REG_TMR2       0x2c08
#define REG_TMR3       0x2c0c
#define REG_TMR4       0x2c10
#define REG_TMR5       0x2c14
#define REG_TMR6       0x2c18
#define REG_TMR7       0x2c1c
#define REG_TMR8       0x2c20
#define REG_TEXORG     0x2c24
#define REG_TEXWIDTH   0x2c28
#define REG_TEXHEIGHT  0x2c2c
#define REG_TEXCTL     0x2c30
#define REG_TEXTRANS   0x2c34
#define REG_SECADDRESS 0x2c40
#define REG_SECEND     0x2c44
#define REG_SOFTRAP    0x2c48
/* Beige: MGA-G200 only */
#define REG_DWGSYNC      0x2c4c
#define REG_SRCORG       0x2cb4
#define REG_DSTORG       0x2cb8
#define REG_SETUPADDRESS 0x2cd0
#define REG_SETUPEND     0x2cd4
#define REG_WIADDR       0x1dc0
#define REG_WFLAG        0x1dc4
#define REG_WGETMSB      0x1dc8
#define REG_WVRTXSZ      0x1dcc
#define REG_MEMRDBK      0x1e44
#define REG_TEST0        0x1e48
#define REG_AGP_PLL      0x1e4c
#define REG_PRIMPTR      0x1e50
#define REG_WIADDRNB     0x1e60
#define REG_WFLAGNB      0x1e64
#define REG_WIMEMADDR    0x1e68
#define REG_WCODEADDR    0x1e6c
#define REG_WMISC        0x1e70
#define REG_WBUSY        0x1e74 /* Beige: no known name */
#define REG_WIMEMDATA    0x2000
#define REG_BESA1ORG     0x3d00
#define REG_BESA1CORG    0x3d10
#define REG_BESCTL       0x3d20
#define REG_BESPITCH     0x3d24
#define REG_BESHCOORD    0x3d28
#define REG_BESVCOORD    0x3d2c
#define REG_BESHISCAL    0x3d30
#define REG_BESVISCAL    0x3d34
#define REG_BESHSRCST    0x3d38
#define REG_BESHSRCEND   0x3d3c
#define REG_BESV1WGHT    0x3d48
#define REG_BESV2WGHT    0x3d4c
#define REG_BESHSRCLST   0x3d50
#define REG_BESV1SRCLST  0x3d54
#define REG_BESV2SRCLST  0x3d58
#define REG_BESGLOBCTL   0x3dc0
#define REG_BESSTATUS    0x3dc4

#define BESCTL_BESEN     (1 << 0)
#define BESCTL_BESHFEN   (1 << 10)
#define BESCTL_BESVFEN   (1 << 11)
#define BESCTL_BESHFIXC  (1 << 12)
#define BESCTL_BESCUPS   (1 << 16)
#define BESCTL_BES420PL  (1 << 17)
#define BESCTL_BESHMIR   (1 << 19)
#define BESCTL_BESBWEN   (1 << 20)
#define BESCTL_BESBLANK  (1 << 21)
#define BESCTL_BESFSEL_SHIFT 25

#define BESGLOBCTL_BESHZOOM  (1 << 0)
#define BESGLOBCTL_BESCORDER (1 << 3)

#define PRIMPTR_PRIMPTREN0 (1 << 0)
#define PRIMPTR_PRIMPTREN1 (1 << 1)

#define REG_ALPHASTART 0x2c70
#define REG_ALPHACTRL  0x2c7c
#define REG_ALPHAXINC  0x2c74
#define REG_ALPHAYINC  0x2c78
#define REG_FOGSTART   0x1cc4
#define REG_FOGXINC    0x1cd4
#define REG_FOGYINC    0x1ce4
#define REG_FOGCOL     0x1cf4

/*Mystique only*/
#define REG_PALWTADD                  0x3c00
#define REG_PALDATA                   0x3c01
#define REG_PIXRDMSK                  0x3c02
#define REG_PALRDADD                  0x3c03
#define REG_X_DATAREG                 0x3c0a
#define REG_CURPOSX                   0x3c0c
#define REG_CURPOSY                   0x3c0e

#define REG_STATUS_VSYNCSTS           (1 << 3)

#define CRTCX_R0_STARTADD_MASK        (0xf << 0)
#define CRTCX_R0_OFFSET_MASK          (3 << 4)

#define CRTCX_R1_HTOTAL8              (1 << 0)
#define CRTCX_R1_HBLKSTRT8            (1 << 1)
#define CRTCX_R1_HBLKEND6             (1 << 6)

#define CRTCX_R2_VTOTAL10             (1 << 0)
#define CRTCX_R2_VTOTAL11             (1 << 1)
#define CRTCX_R2_VDISPEND10           (1 << 2)
#define CRTCX_R2_VBLKSTR10            (1 << 3)
#define CRTCX_R2_VBLKSTR11            (1 << 4)
#define CRTCX_R2_VSYNCSTR10           (1 << 5)
#define CRTCX_R2_VSYNCSTR11           (1 << 6)
#define CRTCX_R2_LINECOMP10           (1 << 7)

#define CRTCX_R3_MGAMODE              (1 << 7)

#define XREG_XCURADDL                 0x04
#define XREG_XCURADDH                 0x05
#define XREG_XCURCTRL                 0x06

#define XREG_XCURCOL0R                0x08
#define XREG_XCURCOL0G                0x09
#define XREG_XCURCOL0B                0x0a

#define XREG_XCURCOL1R                0x0c
#define XREG_XCURCOL1G                0x0d
#define XREG_XCURCOL1B                0x0e

#define XREG_XCURCOL2R                0x10
#define XREG_XCURCOL2G                0x11
#define XREG_XCURCOL2B                0x12

#define XREG_XVREFCTRL                0x18
#define XREG_XMULCTRL                 0x19
#define XREG_XPIXCLKCTRL              0x1a
#define XREG_XGENCTRL                 0x1d
#define XREG_XMISCCTRL                0x1e

#define XREG_XGENIOCTRL               0x2a
#define XREG_XGENIODATA               0x2b

#define XREG_XSYSPLLM                 0x2c
#define XREG_XSYSPLLN                 0x2d
#define XREG_XSYSPLLP                 0x2e
#define XREG_XSYSPLLSTAT              0x2f

#define XREG_XZOOMCTRL                0x38

#define XREG_XSENSETEST               0x3a

#define XREG_XCRCREML                 0x3c
#define XREG_XCRCREMH                 0x3d
#define XREG_XCRCBITSEL               0x3e

#define XREG_XCOLKEYMSKL              0x40
#define XREG_XCOLKEYMSKH              0x41
#define XREG_XCOLKEYL                 0x42
#define XREG_XCOLKEYH                 0x43

#define XREG_XPIXPLLCM                0x4c
#define XREG_XPIXPLLCN                0x4d
#define XREG_XPIXPLLCP                0x4e
#define XREG_XPIXPLLSTAT              0x4f

/* Beige: MGA-G200 DAC registers */
#define XREG_XPIXPLLAM                0x44
#define XREG_XPIXPLLAN                0x45
#define XREG_XPIXPLLAP                0x46
#define XREG_XPIXPLLBM                0x48
#define XREG_XPIXPLLBN                0x49
#define XREG_XPIXPLLBP                0x4a
#define XREG_XKEYOPMODE               0x51
#define XREG_XCOLMSK0RED              0x52
#define XREG_XCOLKEY0RED              0x55
#define XREG_XCURCOL3RED              0x60
#define XREG_XCURCOL15BLUE            0x86

#define XKEYOPMODE_COLKEYEN0          (1 << 0)

#define XMISCCTRL_VGA8DAC             (1 << 3)
#define XMISCCTRL_RAMCS               (1 << 4)

#define XMULCTRL_DEPTH_MASK           (7 << 0)
#define XMULCTRL_DEPTH_8              (0 << 0)
#define XMULCTRL_DEPTH_15             (1 << 0)
#define XMULCTRL_DEPTH_16             (2 << 0)
#define XMULCTRL_DEPTH_24             (3 << 0)
#define XMULCTRL_DEPTH_32_OVERLAYED   (4 << 0)
#define XMULCTRL_DEPTH_2G8V16         (5 << 0)
#define XMULCTRL_DEPTH_G16V16         (6 << 0)
#define XMULCTRL_DEPTH_32             (7 << 0)

#define XSYSPLLSTAT_SYSLOCK           (1 << 6)

#define XPIXPLLSTAT_SYSLOCK           (1 << 6)

#define XCURCTRL_CURMODE_MASK         (3 << 0)
#define XCURCTRL_CURMODE_G200_MASK    (7 << 0) /* Beige: the G200's curmode is 3 bits */
#define XCURCTRL_CURMODE_16COL        (4 << 0)
#define XCURCTRL_CURMODE_3COL         (1 << 0)
#define XCURCTRL_CURMODE_XGA          (2 << 0)
#define XCURCTRL_CURMODE_XWIN         (3 << 0)

#define DWGCTRL_OPCODE_MASK           (0xf << 0)
#define DWGCTRL_OPCODE_LINE_OPEN      (0x0 << 0)
#define DWGCTRL_OPCODE_AUTOLINE_OPEN  (0x1 << 0)
#define DWGCTRL_OPCODE_LINE_CLOSE     (0x2 << 0)
#define DWGCTRL_OPCODE_AUTOLINE_CLOSE (0x3 << 0)
#define DWGCTRL_OPCODE_TRAP           (0x4 << 0)
#define DWGCTRL_OPCODE_TEXTURE_TRAP   (0x6 << 0)
#define DWGCTRL_OPCODE_ILOAD_HIGH     (0x7 << 0)
#define DWGCTRL_OPCODE_BITBLT         (0x8 << 0)
#define DWGCTRL_OPCODE_ILOAD          (0x9 << 0)
#define DWGCTRL_OPCODE_IDUMP          (0xa << 0)
#define DWGCTRL_OPCODE_FBITBLT        (0xc << 0)
#define DWGCTRL_OPCODE_ILOAD_SCALE    (0xd << 0)
#define DWGCTRL_OPCODE_ILOAD_HIGHV    (0xe << 0)
#define DWGCTRL_OPCODE_ILOAD_FILTER   (0xf << 0)
#define DWGCTRL_ATYPE_MASK            (7 << 4)
#define DWGCTRL_ATYPE_RPL             (0 << 4)
#define DWGCTRL_ATYPE_RSTR            (1 << 4)
#define DWGCTRL_ATYPE_ZI              (3 << 4)
#define DWGCTRL_ATYPE_BLK             (4 << 4)
#define DWGCTRL_ATYPE_I               (7 << 4)
#define DWGCTRL_LINEAR                (1 << 7)
#define DWGCTRL_ZMODE_MASK            (7 << 8)
#define DWGCTRL_ZMODE_NOZCMP          (0 << 8)
#define DWGCTRL_ZMODE_ZE              (2 << 8)
#define DWGCTRL_ZMODE_ZNE             (3 << 8)
#define DWGCTRL_ZMODE_ZLT             (4 << 8)
#define DWGCTRL_ZMODE_ZLTE            (5 << 8)
#define DWGCTRL_ZMODE_ZGT             (6 << 8)
#define DWGCTRL_ZMODE_ZGTE            (7 << 8)
#define DWGCTRL_SOLID                 (1 << 11)
#define DWGCTRL_ARZERO                (1 << 12)
#define DWGCTRL_SGNZERO               (1 << 13)
#define DWGCTRL_SHTZERO               (1 << 14)
#define DWGCTRL_BOP_MASK              (0xf << 16)
#define DWGCTRL_TRANS_SHIFT           (20)
#define DWGCTRL_TRANS_MASK            (0xf << DWGCTRL_TRANS_SHIFT)
#define DWGCTRL_BLTMOD_MASK           (0xf << 25)
#define DWGCTRL_BLTMOD_BMONOLEF       (0x0 << 25)
#define DWGCTRL_BLTMOD_BPLAN          (0x1 << 25)
#define DWGCTRL_BLTMOD_BFCOL          (0x2 << 25)
#define DWGCTRL_BLTMOD_BU32BGR        (0x3 << 25)
#define DWGCTRL_BLTMOD_BMONOWF        (0x4 << 25)
#define DWGCTRL_BLTMOD_BU32RGB        (0x7 << 25)
#define DWGCTRL_BLTMOD_BU24BGR        (0xb << 25) /* Beige */
#define DWGCTRL_BLTMOD_BUYUV          (0xe << 25)
#define DWGCTRL_BLTMOD_BU24RGB        (0xf << 25)
#define DWGCTRL_PATTERN               (1 << 29)
#define DWGCTRL_TRANSC                (1 << 30)
#define DWGCTRL_CLIPDIS               (UINT32_C(1) << 31) /* G200: clipping disabled */
#define BOP(x)                        ((x) << 16)

#define MACCESS_PWIDTH_MASK           (3 << 0)
#define MACCESS_PWIDTH_8              (0 << 0)
#define MACCESS_PWIDTH_16             (1 << 0)
#define MACCESS_PWIDTH_32             (2 << 0)
#define MACCESS_PWIDTH_24             (3 << 0)
#define MACCESS_ZWIDTH                (1 << 3)
#define MACCESS_FOGEN                 (1 << 26)
#define MACCESS_TLUTLOAD              (1 << 29)
#define MACCESS_NODITHER              (1 << 30)
#define MACCESS_DIT555                (UINT32_C(1) << 31)

#define PITCH_MASK                    0xfe0
#define PITCH_YLIN                    (1 << 15)

#define SGN_SDYDXL                    (1 << 0)
#define SGN_SCANLEFT                  (1 << 0)
#define SGN_SDXL                      (1 << 1)
#define SGN_SDY                       (1 << 2)
#define SGN_SDXR                      (1 << 5)

#define DMA_ADDR_MASK                 0xfffffffc
#define DMA_MODE_MASK                 3

#define DMA_MODE_REG                  0
#define DMA_MODE_BLIT                 1
#define DMA_MODE_VECTOR               2
#define DMA_MODE_VERTEX               3 /* Beige: G200, vertices for the WARP engine */

#define STATUS_SOFTRAPEN              (1 << 0)
#define STATUS_VSYNCPEN               (1 << 4)
#define STATUS_VLINEPEN               (1 << 5)
#define STATUS_DWGENGSTS              (1 << 16)
#define STATUS_ENDPRDMASTS            (1 << 17)
#define STATUS_SWFLAG_MASK            (0xfu << 28) /* Beige: G200, R/W */

#define ICLEAR_SOFTRAPICLR            (1 << 0)
#define ICLEAR_VLINEICLR              (1 << 5)

#define IEN_SOFTRAPEN                 (1 << 0)

#define TEXCTL_TEXFORMAT_MASK         (7 << 0)
#define TEXCTL_TEXFORMAT_TW4          (0 << 0)
#define TEXCTL_TEXFORMAT_TW8          (1 << 0)
#define TEXCTL_TEXFORMAT_TW15         (2 << 0)
#define TEXCTL_TEXFORMAT_TW16         (3 << 0)
#define TEXCTL_TEXFORMAT_TW12         (4 << 0)
#define TEXCTL_TEXFORMAT_TW32         (6 << 0)   /* G200: A:R:G:B 8:8:8:8 */
#define TEXCTL_TEXFORMAT_TW422        (0xa << 0) /* G200: YCbCr 4:2:2, bytes Y0 Cb Y1 Cr (VYUY) */
#define TEXCTL_PALSEL_MASK            (0xf << 4)
#define TEXCTL_TPITCH_SHIFT           (16)
#define TEXCTL_TPITCH_MASK            (7 << TEXCTL_TPITCH_SHIFT)
#define TEXCTL_TPITCHLIN              (1 << 8)
#define TEXCTL_TPITCHEXT_MASK         (0x7ff << 9)
#define TEXCTL_NPCEN                  (1 << 21)
#define TEXCTL_AZEROEXTEND            (1 << 23)
#define TEXCTL_DECALCKEY              (1 << 24)
#define TEXCTL_TAKEY                  (1 << 25)
#define TEXCTL_TAMASK                 (1 << 26)
#define TEXCTL_CLAMPV                 (1 << 27)
#define TEXCTL_CLAMPU                 (1 << 28)
#define TEXCTL_TMODULATE              (1 << 29)
#define TEXCTL_STRANS                 (1 << 30)
#define TEXCTL_ITRANS                 (UINT32_C(1) << 31)

#define TEXHEIGHT_TH_MASK             (0x3f << 0)
#define TEXHEIGHT_THMASK_SHIFT        (18)
#define TEXHEIGHT_THMASK_MASK         (0x7ff << TEXHEIGHT_THMASK_SHIFT)

#define TEXWIDTH_TW_MASK              (0x3f << 0)
#define TEXWIDTH_TWMASK_SHIFT         (18)
#define TEXWIDTH_TWMASK_MASK          (0x7ff << TEXWIDTH_TWMASK_SHIFT)

#define TEXTRANS_TCKEY_MASK           (0xffff)
#define TEXTRANS_TKMASK_SHIFT         (16)
#define TEXTRANS_TKMASK_MASK          (0xffff << TEXTRANS_TKMASK_SHIFT)

#define DITHER_565                    0
#define DITHER_NONE_565               1
#define DITHER_555                    2
#define DITHER_NONE_555               3

/*PCI configuration registers*/
#define OPTION_INTERLEAVE (1 << 12)

/* Beige: device_t.local is the chip, with MGA_ONBOARD for a chip whose BIOS is the
   system BIOS's. */
#define MGA_TYPE_MASK 0xff
#define MGA_ONBOARD   0x100
#define MGA_TVP3020   0x200 /* Beige: an MGA-Athena board with a TI TVP3020 RAMDAC */

/* Beige: the MGA-Atlas and MGA-Athena come first, so the type comparisons below
   (type >= MGA_1064SG...) treat them as the earliest chips, as the 2064W path does. */
enum {
    MGA_ATLAS,  /*Ultima (Beige)*/
    MGA_ATHENA, /*Ultima, Ultima Plus, Impression (Beige)*/
    MGA_2064W,  /*Millennium*/
    MGA_1064SG, /*Mystique*/
    MGA_1164SG, /*Mystique 220*/
    MGA_2164W, /*Millennium II*/
    MGA_G100,  /*Productiva G100*/
    MGA_G200,  /*MGA-G200 (Beige)*/
};

enum {
    FIFO_INVALID          = (0x00 << 24),
    FIFO_WRITE_CTRL_BYTE  = (0x01 << 24),
    FIFO_WRITE_CTRL_LONG  = (0x02 << 24),
    FIFO_WRITE_ILOAD_LONG = (0x03 << 24),
    FIFO_WRITE_ATHENA_LONG = (0x04 << 24) /* Beige: a drawing register write, or ILOAD data (MGA-Athena) */
};

enum {
    MGA_DMA_STATE_IDLE = 0,
    MGA_DMA_STATE_PRI,
    MGA_DMA_STATE_SEC
};

typedef struct {
    uint32_t addr_type;
    uint32_t val;
} fifo_entry_t;

#define G200_HELPERS   3  /* threads that help draw the G200's triangles */
#define G200_BANDS     8  /* parts of a picture they share; a power of 2 */
#define G200_TRIANGLES 32 /* drawn at once */

typedef struct mystique_t {
    svga_t svga;

    rom_t bios_rom;

    int type, is_agp, has_rom;

    float pll_ref_clock;

    mem_mapping_t lfb_mapping, ctrl_mapping,
        iload_mapping;

    uint8_t int_line, xcurctrl,
        xsyspllm, xsysplln, xsyspllp,
        xgenioctrl, xgeniodata,
        xmulctrl, xgenctrl,
        xmiscctrl, xpixclkctrl,
        xvrefctrl, dmamod,
        dmadatasiz, dirdatasiz,
        xcolkeymskl, xcolkeymskh,
        xcolkeyl, xcolkeyh,
        xcrcbitsel;

    uint8_t pci_slot, irq_state, pad, pad0;

    uint8_t pci_regs[256], crtcext_regs[8],
        xreg_regs[256], dmamap[16];

    uint16_t ien; /* Beige: 9 bits on the G200 (wien, wcien) */

    int vram_size, crtcext_idx, xreg_idx, xzoomctrl;

    atomic_int busy, blitter_submit_refcount,
        blitter_submit_dma_refcount, blitter_complete_refcount,
        endprdmasts_pending, softrap_pending,
        fifo_read_idx, fifo_write_idx;

    uint32_t vram_mask, vram_mask_w, vram_mask_l,
        lfb_base, ctrl_base, iload_base,
        ma_latch_old, maccess, mctlwtst, maccess_running,
        softrap_pending_val;

    atomic_uint status;
    atomic_bool softrap_status_read;

    /* Beige: how far the list reader has come, for mystique_dma_poll(). */
    atomic_uint dma_progress;
    uint32_t    dma_poll_progress;
    uint32_t    dma_polls;
    uint64_t    dma_poll_tsc;

    uint64_t blitter_time, status_time;

    pc_timer_t softrap_pending_timer, wake_timer;

    fifo_entry_t fifo[FIFO_SIZE];

    thread_t *fifo_thread;

    event_t *wake_fifo_thread, *fifo_not_full_event;

    struct {
        int m, n, p, s;
    } xpixpll[3];

    struct {
        uint8_t funcnt : 7, stylelen,
            dmamod;

        int16_t fxleft, fxright,
            xdst;

        uint16_t cxleft, cxright,
            length;

        int xoff, yoff, selline, ydst,
            length_cur, iload_rem_count, idump_end_of_line, words,
            ta_key, ta_mask, lastpix_r, lastpix_g,
            lastpix_b, highv_line, beta, dither, err, k1, k2,
            filter_have_prev;

        bool pattern[8][16];

        uint32_t dwgctrl, dwgctrl_running, bcol, fcol,
            pitch, plnwt, ybot, ydstorg,
            ytop, texorg, texwidth, texheight,
            texctl, textrans, zorg, ydst_lin,
            src_addr, z_base, iload_rem_data, highv_data,
            fogcol, fogxinc : 24, fogyinc : 24, fogstart : 24,
            alphactrl, alphaxinc : 24, alphayinc : 24, alphastart : 24,
            texfilter;

        /* Beige: G200. spec: red, green and blue, each its start, x and y increments */
        uint32_t texorg_map[4], texctl2, textranshigh, texbordercol, spec[9];

        uint32_t src[4], ar[7],
            dr[16], tmr[9];

        uint64_t extended_dr[4];

        struct {
            int sdydxl, scanleft, sdxl, sdy,
                sdxr;
        } sgn;
    } dwgreg;

    struct {
        uint8_t r, g, b;
    } lut[256];

    struct {
        uint16_t pos_x, pos_y,
            addr;
        uint32_t col[3];
    } cursor;

    struct {
        atomic_int pri_state, sec_state, iload_state, state;

        atomic_uint primaddress, primend, secaddress, secend,
            pri_header, sec_header,
            iload_header;

        atomic_uint words_expected;

        mutex_t *lock;
    } dma;

    uint8_t thread_run;

    void *i2c, *i2c_ddc, *ddc;

    mga_vin_t *vin; /* Beige: the G100/G200 video-in port and CODEC interface */

    /* Beige: MGA-G200 state. */
    struct {
        uint32_t dstorg, srcorg, dwgsync, primptr,
            memrdbk, test0, agp_pll, option2;

        /* The DSTORG/SRCORG offsets (in pixels, or bits for a monochrome source) folded
           into the drawing registers while a primitive runs; see mystique_g200_org_apply(). */
        int      org_applied;
        int32_t  dst_off, src_off, z_off;
        /* DWGCTL clipdis: the clipping registers as written, put back when the
           primitive ends */
        int      clip_saved;
        uint16_t save_cxleft, save_cxright;
        uint32_t save_ytop, save_ybot;

        /* The WARP setup engine: its program is kept but not run, as g200_3d_triangle() does
           what every known one does (vid_mga_g200_3d.c); it is never busy. */
        uint32_t wiaddr, wflag, wgetmsb, wvrtxsz,
            wmisc, wimemaddr, wimem_dw,
            setupaddress, setupend;
        uint32_t wimem[256][2];
        uint32_t wr[64];
        int      warp_on;          /* a program has been started */
        int      warp_short;       /* one of the short programs, by the registers it is given */
        int      warp_new_list;    /* SECEND written: a vertex list begins */
        int      warp_dwords;      /* in warp_vertex[]: the triangle or line being collected */
        int      warp_strip;       /* antialiased lines: vertices still to come in this strip */
        int      warp_joined;      /* the line starts where the one before it ended */
        uint32_t warp_vertex[3 * 64];
        int        unlocked; /* lists end as soon as the host has drawn them */
        atomic_int draw_ns; /* what the chip still has to draw of the list, in its own time */
        atomic_uint draw_pos; /* PRIMADDRESS at what it draws: mystique_g200_primaddress() */

        /* Threads that help draw triangles, each some bands of rows (mystique_g200_draw()). */
        struct {
            int                     helpers;    /* threads; -1: not started yet */
            thread_t               *thread[G200_HELPERS];
            event_t                *wake[G200_HELPERS];
            atomic_int              asleep[G200_HELPERS];
            g200_3d_t              *draw3d[G200_HELPERS];
            atomic_int              quit;
            atomic_uint             next;       /* the job's number << 8, and the next band of it to draw */
            atomic_int              done;       /* bands drawn */
            atomic_llong            pixels;
            const g200_3d_vertex_t *vertex;
            int                     triangles, row0, rows;
        } pool;
        g200_3d_t *draw3d;

        uint8_t  xkeyopmode, xcolmsk0[3], xcolkey0[3];
        uint32_t curcol[16];

        /* Backend scaler (BES). */
        struct {
            uint32_t org[4], corg[4], ctl, globctl,
                pitch, hcoord, vcoord, hiscal,
                viscal, hsrcst, hsrcend, hsrclst,
                v1wght, v2wght, v1srclst, v2srclst;
        } bes;
        void (*render)(struct svga_t *svga); /* the primary renderer the BES wraps */
        uint32_t line_addr;                  /* first byte of the line being displayed */
    } g200;

    /* Beige: MGA-Atlas / MGA-Athena state (host interface, VGA auxiliary registers). */
    struct {
        uint32_t config, opmode, crtc_ctrl, test, rst,
            vrampage, rev, dwgctl, isa_base;
        uint32_t dst[2];
        uint8_t  isa, ramdac, ien, status,
            aux_idx, vss, pos102, mapsel;
        uint8_t  aux[16];
    } athena;

    /* Beige: the 3D trapezoids' GPU lane (gpu_raster), NULL when off */
    mga_gpu_t      *gpu;
    void           *gpu_snap;
    mga_gpu_span_t *gpu_spans;

    /* Beige: on the new VGA core (vid_mga_core.c); the frame the pointers were last latched in, and
       the TVP3026 register its index points at */
    int     core, core_frame;
    uint8_t core_tvp_idx;
} mystique_t;

static inline int
mystique_fifo_empty(const mystique_t *mystique)
{
    return mystique->fifo_read_idx == mystique->fifo_write_idx;
}

static const uint8_t trans_masks[16][16] = {
  // clang-format off
    {
        1, 1, 1, 1,
        1, 1, 1, 1,
        1, 1, 1, 1,
        1, 1, 1, 1
    },
    {
        1, 0, 1, 0,
        0, 1, 0, 1,
        1, 0, 1, 0,
        0, 1, 0, 1
    },
    {
        0, 1, 0, 1,
        1, 0, 1, 0,
        0, 1, 0, 1,
        1, 0, 1, 0
    },
    {
        1, 0, 1, 0,
        0, 0, 0, 0,
        1, 0, 1, 0,
        0, 0, 0, 0
    },
    {
        0, 1, 0, 1,
        0, 0, 0, 0,
        0, 1, 0, 1,
        0, 0, 0, 0
    },
    {
        0, 0, 0, 0,
        1, 0, 1, 0,
        0, 0, 0, 0,
        1, 0, 1, 0
    },
    {
        0, 0, 0, 0,
        0, 1, 0, 1,
        0, 0, 0, 0,
        0, 1, 0, 1
    },
    {
        1, 0, 0, 0,
        0, 0, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 0
    },
    {
        0, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 1
    },
    {
        0, 0, 0, 1,
        0, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 0, 0
    },
    {
        0, 0, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 0,
        1, 0, 0, 0
    },
    {
        0, 0, 0, 0,
        1, 0, 0, 0,
        0, 0, 0, 0,
        0, 0, 1, 0
    },
    {
        0, 1, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 1,
        0, 0, 0, 0
    },
    {
        0, 0, 0, 0,
        0, 0, 0, 1,
        0, 0, 0, 0,
        0, 1, 0, 0
    },
    {
        0, 0, 1, 0,
        0, 0, 0, 0,
        1, 0, 0, 0,
        0, 0, 0, 0
    },
    {
        0, 0, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 0
    }
  // clang-format on
};

static int8_t dither5[256][2][2];
static int8_t dither6[256][2][2];
static double bayer_mat[4][4] =
{
    { 0.0, 8. / 16., 2. / 16., 10. / 16.},
    { 12. / 16., 4. / 16., 14. / 16., 6. / 16.},
    { 3. / 16., 11. / 16., 1. / 16., 9. / 16.},
    { 15. / 16., 7. / 16., 13. / 16., 5. / 16.},
};

static video_timings_t timing_matrox_millennium     = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 10, .read_w = 10, .read_l = 10 };
static video_timings_t timing_matrox_mystique       = { .type = VIDEO_PCI, .write_b = 4, .write_w = 4, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 10 };
static video_timings_t timing_matrox_mystique_agp   = { .type = VIDEO_AGP, .write_b = 4, .write_w = 4, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 10 };
static video_timings_t timing_matrox_athena_vlb     = { .type = VIDEO_BUS, .write_b = 4, .write_w = 4, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 10 }; /* Beige */

static void mystique_start_blit(mystique_t *mystique);
static void mystique_update_irqs(mystique_t *mystique);

static void wake_fifo_thread(mystique_t *mystique);
static void mystique_dma_poll(mystique_t *mystique);
static void mystique_g200_pool_close(mystique_t *mystique);
static void wait_fifo_idle(mystique_t *mystique);
static void mystique_queue(mystique_t *mystique, uint32_t addr, uint32_t val, uint32_t type);

static uint8_t  mystique_readb_linear(uint32_t addr, void *priv);
static uint16_t mystique_readw_linear(uint32_t addr, void *priv);
static uint32_t mystique_readl_linear(uint32_t addr, void *priv);
static void     mystique_writeb_linear(uint32_t addr, uint8_t val, void *priv);
static void     mystique_writew_linear(uint32_t addr, uint16_t val, void *priv);
static void     mystique_writel_linear(uint32_t addr, uint32_t val, void *priv);

static void mystique_recalc_mapping(mystique_t *mystique);
static int  mystique_line_compare(svga_t *svga);

static uint8_t  mystique_iload_read_b(uint32_t addr, void *priv);
static uint32_t mystique_iload_read_l(uint32_t addr, void *priv);
static void     mystique_iload_write_b(uint32_t addr, uint8_t val, void *priv);
static void     mystique_iload_write_l(uint32_t addr, uint32_t val, void *priv);

static uint32_t blit_idump_read(mystique_t *mystique);

static void     mystique_core_out(mystique_t *mystique, uint16_t addr, uint8_t val);
static uint8_t  mystique_core_in(mystique_t *mystique, uint16_t addr);
static void     mystique_core_reg_out(mystique_t *mystique, uint16_t addr, uint8_t val);
static uint8_t  mystique_core_reg_in(mystique_t *mystique, uint16_t addr);
static void     mystique_core_tvp_out(mystique_t *mystique, uint16_t addr, int rs2, int rs3, uint8_t val);
static int      mystique_core_zoom(const mystique_t *mystique);

static void mystique_g200_render(svga_t *svga);
static int  mystique_g200_bes_latch(mystique_t *mystique);
static void     blit_iload_write(mystique_t *mystique, uint32_t data, int size);

/* The bits CRTCEXT6 and 7 have. The G200's BIOS writes A0h to CRTCEXT7 and refuses
   every VESA mode if that reads back (C000:5248). */
static uint8_t
mystique_crtcext_mask(int idx)
{
    return (idx == 7) ? 0x01 : ((idx == 6) ? 0x77 : 0xff);
}

/* Beige: OPTION<12> doubles the CRTC's start address and offset (interleaved memory) on
   the Millennium/Mystique/G100 path; on the G200 that bit is part of memconfig. */
static int
mystique_interleave(const mystique_t *mystique)
{
    return (mystique->type != MGA_G200) && (mystique->pci_regs[0x41] & (OPTION_INTERLEAVE >> 8));
}

/* Beige: the G200's start address in MGA mode (21 bits: CRTCEXT0<6,3:0>, CRTCC, CRTCD), in
   the 4-byte units of svga->memaddr_latch. Its unit is 8 bytes, 24 bytes at 24 bpp
   (8, 4, 8 and 2 pixels at 8, 16, 24 and 32 bpp). */
static uint32_t
mystique_g200_startadd(const mystique_t *mystique)
{
    const svga_t *svga     = &mystique->svga;
    uint32_t      startadd = ((mystique->crtcext_regs[0] & CRTCX_R0_STARTADD_MASK) << 16) |
                             ((mystique->crtcext_regs[0] & 0x40) << 14) |
                             (svga->crtc[0xc] << 8) | svga->crtc[0xd];

    return startadd * (((mystique->xmulctrl & XMULCTRL_DEPTH_MASK) == XMULCTRL_DEPTH_24) ? 6 : 2);
}

void
mystique_out(uint16_t addr, uint8_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;
    uint8_t     old;

    if (mystique->core) {
        mystique_core_out(mystique, addr, val);
        return;
    }

    if ((((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && addr < 0x3de) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c8:
            mystique->xreg_idx = val;
            fallthrough;
        case 0x3c6:
        case 0x3c7:
        case 0x3c9:
            if (mystique->type == MGA_2064W || mystique->type == MGA_2164W) {
                tvp3026_ramdac_out(addr, 0, 0, val, svga->ramdac, svga);
                return;
            }
            break;

        case 0x3cf:
            if ((svga->gdcaddr & 15) == 6 && svga->gdcreg[6] != val) {
                svga->gdcreg[svga->gdcaddr & 15] = val;
                mystique_recalc_mapping(mystique);
                return;
            }
            break;

        case 0x3D4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3D5:
            if (((svga->crtcreg & 0x3f) < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if (((svga->crtcreg & 0x3f) == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                              = svga->crtc[svga->crtcreg & 0x3f];
            svga->crtc[svga->crtcreg & 0x3f] = val;
            if (old != val) {
                if ((svga->crtcreg & 0x3f) < 0xE || (svga->crtcreg & 0x3f) > 0x10) {
                    if (((svga->crtcreg & 0x3f) == 0xc) || ((svga->crtcreg & 0x3f) == 0xd)) {
                        svga->fullchange = 3;
                        /* Beige: in MGA mode the G200 takes a new start address when
                           CRTCEXT0 is written, after CRTCC/CRTCD. */
                        if ((mystique->type == MGA_G200) && (mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE))
                            break;
                        svga->memaddr_latch      = (((mystique->crtcext_regs[0] & CRTCX_R0_STARTADD_MASK) << 16) |
                                                     (svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
                if (svga->crtcreg == 0x11) {
                    if (!(val & 0x10))
                        mystique->status &= ~STATUS_VSYNCPEN;
                    mystique_update_irqs(mystique);
                }
            }
            break;

        case 0x3de:
            mystique->crtcext_idx = val;
            break;
        case 0x3df:
            if (mystique->crtcext_idx == 1)
                svga->dpms = !!(val & 0x30);
            old = mystique->crtcext_regs[mystique->crtcext_idx & 7];
            if (mystique->crtcext_idx < ((mystique->type == MGA_G200) ? 8 : 6))
                mystique->crtcext_regs[mystique->crtcext_idx] = val & mystique_crtcext_mask(mystique->crtcext_idx);

            if ((mystique->type >= MGA_1064SG) && (mystique->crtcext_idx == 0) &&
                (mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE)) {
                svga->rowoffset     = svga->crtc[0x13] |
                                      ((mystique->crtcext_regs[0] & CRTCX_R0_OFFSET_MASK) << 4);

                if (!(mystique->type >= MGA_2164W))
                    svga->rowoffset <<= 1;

                if (mystique->type == MGA_G200) {
                    /* Beige: the G200's offset counts 16 bytes. */
                    svga->rowoffset <<= 1;
                    svga->memaddr_latch = mystique_g200_startadd(mystique);
                } else {
                    svga->memaddr_latch      = (((mystique->crtcext_regs[0] & CRTCX_R0_STARTADD_MASK) << 16) |
                                                 (svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                    if (mystique_interleave(mystique)) {
                        svga->rowoffset <<= 1;
                        svga->memaddr_latch <<= 1;
                    }

                    if (!(mystique->type >= MGA_2164W))
                        svga->memaddr_latch <<= 1;
                }

                if (svga->memaddr_latch != mystique->ma_latch_old) {
                    if (svga->interlace && svga->oddeven)
                        svga->memaddr_backup = (svga->memaddr_backup - (mystique->ma_latch_old << 2)) +
                                       (svga->memaddr_latch << 2) + (svga->rowoffset << 1);
                    else
                        svga->memaddr_backup = (svga->memaddr_backup - (mystique->ma_latch_old << 2)) +
                                       (svga->memaddr_latch << 2);
                    mystique->ma_latch_old = svga->memaddr_latch;
                }
            }

            if (mystique->crtcext_idx == 4) {
                if (svga->gdcreg[6] & 0xc) {
                    /*64k banks*/
                    if (mystique->type >= MGA_2164W) {
                        svga->read_bank  = val << 16;
                        svga->write_bank = val << 16;
                    } else {
                        svga->read_bank  = (val & 0x7f) << 16;
                        svga->write_bank = (val & 0x7f) << 16;
                    }
                } else {
                    /*128k banks*/
                    if (mystique->type >= MGA_2164W) {
                        svga->read_bank  = (val & 0xfe) << 16;
                        svga->write_bank = (val & 0xfe) << 16;
                    } else {
                        svga->read_bank  = (val & 0x7e) << 16;
                        svga->write_bank = (val & 0x7e) << 16;
                    }
                }
            }
            if (!((mystique->type >= MGA_1064SG) && (mystique->crtcext_idx == 0) &&
                (mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE)))
                svga_recalctimings(svga);

            break;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

uint8_t
mystique_in(uint16_t addr, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;
    uint8_t     temp     = 0xff;

    if (mystique->core)
        return mystique_core_in(mystique, addr);

    if ((((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && addr < 0x3de) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c1:
            if (svga->attraddr >= 0x15)
                temp = 0;
            else
                temp = svga->attrregs[svga->attraddr];
            break;

        case 0x3c7:
            /* 3C7h reads the VGA's DAC state (0 after a write index, 3 after a read one), not the TVP3026's
               address, which its window at 3C00h still gives. Inferred from the boards' BIOSes, whose save
               state call (INT 10h, 1C01h) takes bit 0 of 3C7h for the mode. */
            temp = svga->dac_status;
            break;
        case 0x3c6:
        case 0x3c8:
        case 0x3c9:
            if (mystique->type == MGA_2064W || mystique->type == MGA_2164W)
                temp = tvp3026_ramdac_in(addr, 0, 0, svga->ramdac, svga);
            else
                temp = svga_in(addr, svga);
            break;

        case 0x3D4:
            temp = svga->crtcreg;
            break;
        case 0x3D5:
            if ((svga->crtcreg >= 0x19 && svga->crtcreg <= 0x21) || svga->crtcreg == 0x23 || svga->crtcreg == 0x25 || svga->crtcreg >= 0x27)
                temp = 0;
            else
                temp = svga->crtc[svga->crtcreg & 0x3f];
            break;

        case 0x3de:
            temp = mystique->crtcext_idx;
            break;

        case 0x3df:
            if (mystique->crtcext_idx < ((mystique->type == MGA_G200) ? 8 : 6))
                temp = mystique->crtcext_regs[mystique->crtcext_idx];
            break;

        default:
            temp = svga_in(addr, svga);
            break;
    }

    return temp;
}

/* Beige: a drawing mode or DMA mode the guest asked for that is not emulated
   (or not legal): logged, the first few times, and ignored -- it used to
   mystique_unsupported(), ending the emulator on a guest's register value. */
static void
mystique_unsupported(const char *fmt, ...)
{
    static int count = 0;
    char       buf[256];
    va_list    ap;

    if (count >= 32)
        return;
    count++;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    pclog("MGA: not emulated: %s", buf);
}

static int
mystique_line_compare(svga_t *svga)
{
    mystique_t *mystique = (mystique_t *) svga->priv;

    mystique->status |= STATUS_VLINEPEN;
    mystique_update_irqs(mystique);

    return 0;
}

static void
mystique_vblank_start(svga_t *svga)
{
    mystique_t *mystique = (mystique_t *) svga->priv;

    if (mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE) {
        svga->memaddr_latch      = ((mystique->crtcext_regs[0] & CRTCX_R0_STARTADD_MASK) << 16) | (svga->crtc[0xc] << 8) | svga->crtc[0xd];
        if (mystique->pci_regs[0x41] & (OPTION_INTERLEAVE >> 8))
            svga->memaddr_latch <<= 1;
    }
}

static void
mystique_vsync_callback(svga_t *svga)
{
    mystique_t *mystique = (mystique_t *) svga->priv;

    /* Beige: the GPU lane's trapezoids in VRAM before the next frame shows */
    if (mystique->gpu)
        mga_gpu_sync_all(mystique->gpu);

    if (svga->crtc[0x11] & 0x10) {
        mystique->status |= STATUS_VSYNCPEN;
        mystique_update_irqs(mystique);
    }
}

static float
mystique_getclock(int clock, void *priv)
{
    const mystique_t *mystique = (mystique_t *) priv;

    if (clock == 0)
        return 25175000.0f;
    if (clock == 1)
        return 28322000.0f;

    int m  = mystique->xpixpll[2].m;
    int n  = mystique->xpixpll[2].n;
    int pl = mystique->xpixpll[2].p;

    float fvco = mystique->pll_ref_clock * ((float) n + 1.0f) / ((float) m + 1.0f);
    float fo   = fvco / ((float) pl + 1.0);

    return fo;
}

void
mystique_recalctimings(svga_t *svga)
{
    mystique_t *mystique = (mystique_t *) svga->priv;
    int         clk_sel  = (svga->miscout >> 2) & 3;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock(clk_sel & 3, svga->clock_gen);

    svga->htotal = (int) (uint32_t) svga->crtc[0];
    if (mystique->crtcext_regs[1] & CRTCX_R1_HTOTAL8)
        svga->htotal += 0x100;
    svga->htotal += 5;

    uint32_t hblankstart = (((mystique->crtcext_regs[1] & 0x02) >> 1) << 8) + svga->crtc[2]; /* Beige: hblkstr<8> is CRTCEXT1 bit 1 */
    svga->hblankstart    = (int) hblankstart;

    if (mystique->crtcext_regs[2] & CRTCX_R2_VTOTAL10)
        svga->vtotal += 0x400;
    if (mystique->crtcext_regs[2] & CRTCX_R2_VTOTAL11)
        svga->vtotal += 0x800;
    if (mystique->crtcext_regs[2] & CRTCX_R2_VDISPEND10)
        svga->dispend += 0x400;
    if (mystique->crtcext_regs[2] & CRTCX_R2_VBLKSTR10)
        svga->vblankstart += 0x400;
    if (mystique->crtcext_regs[2] & CRTCX_R2_VBLKSTR11)
        svga->vblankstart += 0x800;
    if (mystique->crtcext_regs[2] & CRTCX_R2_VSYNCSTR10)
        svga->vsyncstart += 0x400;
    if (mystique->crtcext_regs[2] & CRTCX_R2_VSYNCSTR11)
        svga->vsyncstart += 0x800;
    if (mystique->crtcext_regs[2] & CRTCX_R2_LINECOMP10)
        svga->split += 0x400;

    if (mystique->type == MGA_2064W || mystique->type == MGA_2164W) {
        tvp3026_recalctimings(svga->ramdac, svga);
        svga->interlace |= !!(mystique->crtcext_regs[0] & 0x80);
    } else
        svga->interlace = !!(mystique->crtcext_regs[0] & 0x80);

    if (mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE) {
        svga->lowres        = 0;
        svga->char_width    = 8;
        svga->hdisp         = (int) (((uint32_t) (svga->crtc[1] + 1)) << 3);
        /* In character clocks, like htotal. In pixels, it exceeds htotal and horizontal
           blanking takes no time, so the guest never sees display enable toggle on a line. */
        svga->hdisp_time    = svga->crtc[1] + 1;
        svga->rowoffset     = svga->crtc[0x13] | ((mystique->crtcext_regs[0] & CRTCX_R0_OFFSET_MASK) << 4);

        svga->dots_per_clock  = 8;
        svga->hblank_end_val  = (int) (((uint32_t) svga->crtc[3] & 0x1f) | ((((uint32_t) svga->crtc[5] & 0x80) >> 7) << 5) |
                                      ((((uint32_t) mystique->crtcext_regs[1] & 0x40) >> 6) << 6));
        svga->hblank_end_mask = 0x0000007f;

        if (mystique->type != MGA_2164W && mystique->type != MGA_2064W)
            svga->lut_map = !!(mystique->xmiscctrl & XMISCCTRL_RAMCS);

        if (mystique->type >= MGA_1064SG)
            svga->memaddr_latch = ((mystique->crtcext_regs[0] & CRTCX_R0_STARTADD_MASK) << 16) | (svga->crtc[0xc] << 8) | svga->crtc[0xd];

        if (mystique_interleave(mystique)) {
            svga->rowoffset <<= 1;
            if (mystique->type >= MGA_1064SG)
                svga->memaddr_latch <<= 1;
        }

        if (mystique->type == MGA_G200) {
            /* Beige: the G200's offset counts 16 bytes, its start address 8 (24 at 24 bpp). */
            svga->rowoffset <<= 1;
            svga->memaddr_latch = mystique_g200_startadd(mystique);
        }

        if (mystique->type >= MGA_1064SG) {
            /*Mystique and later, unlike most SVGA cards, allows display start to take
              effect mid-screen*/
            if (!(mystique->type >= MGA_2164W))
                svga->memaddr_latch <<= 1;
            /* Only change memaddr_backup so the new display start will take effect on the next
               horizontal retrace. */
            if (svga->memaddr_latch != mystique->ma_latch_old) {
                if (svga->interlace && svga->oddeven)
                    svga->memaddr_backup = (svga->memaddr_backup - (mystique->ma_latch_old << 2)) +
                                   (svga->memaddr_latch << 2) + (svga->rowoffset << 1);
                else
                    svga->memaddr_backup = (svga->memaddr_backup - (mystique->ma_latch_old << 2)) +
                                   (svga->memaddr_latch << 2);
                mystique->ma_latch_old = svga->memaddr_latch;
            }

            if (!(mystique->type >= MGA_2164W))
                svga->rowoffset <<= 1;
            if (mystique->type != MGA_2164W) {
                switch (mystique->xmulctrl & XMULCTRL_DEPTH_MASK) {
                    case XMULCTRL_DEPTH_8:
                    case XMULCTRL_DEPTH_2G8V16:
                        svga->render = svga_render_8bpp_highres;
                        svga->bpp    = 8;
                        break;
                    case XMULCTRL_DEPTH_15:
                    case XMULCTRL_DEPTH_G16V16:
                        svga->render = svga_render_15bpp_highres;
                        svga->bpp    = 15;
                        break;
                    case XMULCTRL_DEPTH_16:
                        svga->render = svga_render_16bpp_highres;
                        svga->bpp    = 16;
                        break;
                    case XMULCTRL_DEPTH_24:
                        svga->render = svga_render_24bpp_highres;
                        svga->bpp    = 24;
                        break;
                    case XMULCTRL_DEPTH_32:
                    case XMULCTRL_DEPTH_32_OVERLAYED:
                        svga->render = svga_render_32bpp_highres;
                        svga->bpp    = 32;
                        break;

                    default:
                        break;
                }
            } else {
                switch (svga->bpp) {
                    case 4:
                        svga->render = svga_render_4bpp_highres;
                        break;
                    case 8:
                        svga->render = svga_render_8bpp_highres;
                        break;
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
                }
            }
        } else {
            switch (svga->bpp) {
                case 4:
                    svga->render = svga_render_4bpp_highres;
                    break;
                case 8:
                    svga->render = svga_render_8bpp_highres;
                    break;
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
            }
        }
        svga->packed_chain4 = 1;
        svga->line_compare = mystique_line_compare;
        if (mystique->type < MGA_1064SG)
            svga->vblank_start = mystique_vblank_start;
    } else {
        svga->packed_chain4 = 0;
        svga->line_compare  = NULL;
        svga->lut_map       = 0;
        if (mystique->type >= MGA_1064SG)
            svga->bpp = 8;
        else
            svga->vblank_start  = NULL;
    }

    svga->fb_only       = svga->packed_chain4;

    /* svga->fast is only recomputed on graphics controller writes (svga_out),
       but the extended mode switch above changes packed_chain4 and fb_only,
       which it depends on. If the VBIOS sets up the graphics controller before
       enabling the MGA mode, the flag stays stale and every banked dword write
       takes the slow byte-by-byte path. */
    svga->fast = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                 ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) &&
                 !(svga->adv_flags & FLAG_ADDR_BY8);

    svga->disable_blink = (svga->bpp > 4);

    /* Beige: with the G200's backend scaler on, the primary renderer is wrapped so the
       window's colour key can read the line's graphics data. */
    if ((mystique->type == MGA_G200) && mystique_g200_bes_latch(mystique) && (svga->render != mystique_g200_render)) {
        mystique->g200.render = svga->render;
        svga->render          = mystique_g200_render;
    }

    video_force_resize_set_monitor(1, svga->monitor);
#if 0
    pclog("PackedChain4=%d, chain4=%x, fast=%x, bit6 attrreg10=%02x, bits 5-6 gdcreg5=%02x, extmode=%02x.\n", svga->packed_chain4, svga->chain4, svga->fast, svga->attrregs[0x10] & 0x40, svga->gdcreg[5] & 0x60, mystique->pci_regs[0x41] & 1, mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE);
#endif
}

static void
mystique_recalc_mapping(mystique_t *mystique)
{
    svga_t *svga = &mystique->svga;
    xga_t  *xga  = (xga_t *) svga->xga;

    io_removehandler(0x03a0, 0x0040, mystique_in, NULL, NULL, mystique_out, NULL, NULL, mystique);
    if ((mystique->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO) && (mystique->pci_regs[0x41] & 1)) {
        if (!(svga->miscout & 0x01) || mystique->core) /* the core decodes 3Bxh itself */
            io_sethandler(0x03a0, 0x0020, mystique_in, NULL, NULL, mystique_out, NULL, NULL, mystique);
        io_sethandler(0x03c0, 0x0020, mystique_in, NULL, NULL, mystique_out, NULL, NULL, mystique);
    }

    if (!(mystique->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&mystique->ctrl_mapping);
        mem_mapping_disable(&mystique->lfb_mapping);
        mem_mapping_disable(&mystique->iload_mapping);
        return;
    }

    if (mystique->ctrl_base)
        mem_mapping_set_addr(&mystique->ctrl_mapping, mystique->ctrl_base, 0x4000);
    else
        mem_mapping_disable(&mystique->ctrl_mapping);

    if (mystique->lfb_base)
        mem_mapping_set_addr(&mystique->lfb_mapping, mystique->lfb_base, (mystique->type >= MGA_2164W) ? 0x1000000 : 0x800000);
    else
        mem_mapping_disable(&mystique->lfb_mapping);

    if (mystique->iload_base)
        mem_mapping_set_addr(&mystique->iload_mapping, mystique->iload_base, 0x800000);
    else
        mem_mapping_disable(&mystique->iload_mapping);

    if (mystique->pci_regs[0x41] & 1) {
        switch (svga->gdcreg[6] & 0x0C) {
            case 0x0: /*128k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x4: /*64k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                if (xga_active && (svga->xga != NULL)) {
                    xga->on = 0;
                    if (mystique->core)
                        vgacore_restore_mapping(svga);
                    else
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
        /* Beige: the page register has all 8 bits from the 2164W on (16 MB, CRTCEXT4). */
        uint8_t page_mask = (mystique->type >= MGA_2164W) ? 0xff : 0x7f;
        if (svga->gdcreg[6] & 0xc) {
            /*64k banks*/
            svga->read_bank  = (mystique->crtcext_regs[4] & page_mask) << 16;
            svga->write_bank = (mystique->crtcext_regs[4] & page_mask) << 16;
        } else {
            /*128k banks*/
            svga->read_bank  = (mystique->crtcext_regs[4] & page_mask & 0xfe) << 16;
            svga->write_bank = (mystique->crtcext_regs[4] & page_mask & 0xfe) << 16;
        }
    } else
        mem_mapping_disable(&svga->mapping);
}

static void
mystique_update_irqs(mystique_t *mystique)
{
    const svga_t *svga = &mystique->svga;
    int           irq  = 0;

    if ((mystique->status & mystique->ien) & STATUS_SOFTRAPEN)
        irq = 1;
    if ((mystique->status & mystique->ien) & STATUS_VLINEPEN)
        irq = 1;
    if ((mystique->status & STATUS_VSYNCPEN) && (svga->crtc[0x11] & 0x30) == 0x10)
        irq = 1;
    if (mga_vin_irq(mystique->vin)) /* Beige: VSTATUS & VIEN */
        irq = 1;

    if (irq)
        pci_set_irq(mystique->pci_slot, PCI_INTA, &mystique->irq_state);
    else
        pci_clear_irq(mystique->pci_slot, PCI_INTA, &mystique->irq_state);
}

/* Beige: how far the G200 has come with the primary list, for the guest. The host reads a list
   faster than the chip draws it, and a soft trap waits for the chip's time
   (mystique_softrap_pending_timer()), so until then the position is that of what is being drawn.
   Driver 5.55 keeps its lists in a ring with a trap at the end, whose interrupt goes back to the
   start: told that the trap had been read, while the interrupt was still to come, it filled the
   ring once more over lists not yet run, and then waited for ever for one of them (Turok's
   Direct3D). The position never goes back: what the guest was told is kept in draw_pos. */
static uint32_t
mystique_g200_primaddress(mystique_t *mystique)
{
    const uint32_t pos = atomic_load(&mystique->dma.primaddress); /* before softrap_pending */

    if (mystique->softrap_pending || (atomic_load(&mystique->g200.draw_ns) > 0))
        return atomic_load(&mystique->g200.draw_pos);
    atomic_store(&mystique->g200.draw_pos, pos);
    return pos;
}

#define READ8(addr, var)                \
    switch ((addr) &3) {                \
        case 0:                         \
            ret = (var) &0xff;          \
            break;                      \
        case 1:                         \
            ret = ((var) >> 8) & 0xff;  \
            break;                      \
        case 2:                         \
            ret = ((var) >> 16) & 0xff; \
            break;                      \
        case 3:                         \
            ret = ((var) >> 24) & 0xff; \
            break;                      \
    }

#define WRITE8(addr, var, val)                        \
    switch ((addr) &3) {                              \
        case 0:                                       \
            var = (var & 0xffffff00) | (val);         \
            break;                                    \
        case 1:                                       \
            var = (var & 0xffff00ff) | ((val) << 8);  \
            break;                                    \
        case 2:                                       \
            var = (var & 0xff00ffff) | ((val) << 16); \
            break;                                    \
        case 3:                                       \
            var = (var & 0x00ffffff) | ((val) << 24); \
            break;                                    \
    }

/* Beige: the MGA-G200's DAC registers beyond the G100's: pixel PLL sets A and B, the
   keying of the backend scaler's window 0, and the 16-colour cursor's colours 3 to 15.
   Returns 1 when reg is one of them. */
static int
mystique_g200_read_xreg(const mystique_t *mystique, int reg, uint8_t *ret)
{
    switch (reg) {
        case XREG_XPIXPLLAM:
        case XREG_XPIXPLLBM:
            *ret = mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].m;
            return 1;
        case XREG_XPIXPLLAN:
        case XREG_XPIXPLLBN:
            *ret = mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].n;
            return 1;
        case XREG_XPIXPLLAP:
        case XREG_XPIXPLLBP:
            *ret = mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].p | (mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].s << 3);
            return 1;

        case XREG_XKEYOPMODE:
            *ret = mystique->g200.xkeyopmode;
            return 1;
        case XREG_XCOLMSK0RED:
        case XREG_XCOLMSK0RED + 1:
        case XREG_XCOLMSK0RED + 2:
            *ret = mystique->g200.xcolmsk0[reg - XREG_XCOLMSK0RED];
            return 1;
        case XREG_XCOLKEY0RED:
        case XREG_XCOLKEY0RED + 1:
        case XREG_XCOLKEY0RED + 2:
            *ret = mystique->g200.xcolkey0[reg - XREG_XCOLKEY0RED];
            return 1;

        default:
            if ((reg >= XREG_XCURCOL3RED) && (reg <= XREG_XCURCOL15BLUE)) {
                *ret = (mystique->g200.curcol[3 + (reg - XREG_XCURCOL3RED) / 3] >> (((reg - XREG_XCURCOL3RED) % 3) * 8)) & 0xff;
                return 1;
            }
            break;
    }

    return 0;
}

static int
mystique_g200_write_xreg(mystique_t *mystique, int reg, uint8_t val)
{
    switch (reg) {
        case XREG_XPIXPLLAM:
        case XREG_XPIXPLLBM:
            mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].m = val;
            return 1;
        case XREG_XPIXPLLAN:
        case XREG_XPIXPLLBN:
            mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].n = val;
            return 1;
        case XREG_XPIXPLLAP:
        case XREG_XPIXPLLBP:
            mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].p = val & 7;
            mystique->xpixpll[(reg - XREG_XPIXPLLAM) >> 2].s = (val >> 3) & 3;
            return 1;

        case XREG_XKEYOPMODE:
            mystique->g200.xkeyopmode = val & XKEYOPMODE_COLKEYEN0;
            return 1;
        case XREG_XCOLMSK0RED:
        case XREG_XCOLMSK0RED + 1:
        case XREG_XCOLMSK0RED + 2:
            mystique->g200.xcolmsk0[reg - XREG_XCOLMSK0RED] = val;
            return 1;
        case XREG_XCOLKEY0RED:
        case XREG_XCOLKEY0RED + 1:
        case XREG_XCOLKEY0RED + 2:
            mystique->g200.xcolkey0[reg - XREG_XCOLKEY0RED] = val;
            return 1;

        default:
            if ((reg >= XREG_XCURCOL3RED) && (reg <= XREG_XCURCOL15BLUE)) {
                int      shift = ((reg - XREG_XCURCOL3RED) % 3) * 8;
                uint32_t *col  = &mystique->g200.curcol[3 + (reg - XREG_XCURCOL3RED) / 3];

                *col = (*col & ~(0xffu << shift)) | ((uint32_t) val << shift);
                return 1;
            }
            break;
    }

    return 0;
}

static uint8_t
mystique_read_xreg(mystique_t *mystique, int reg)
{
    uint8_t ret = 0xff;

    if ((mystique->type == MGA_G200) && mystique_g200_read_xreg(mystique, reg, &ret))
        return ret;

    switch (reg) {
        case XREG_XCURADDL:
            ret = mystique->cursor.addr & 0xff;
            break;
        case XREG_XCURADDH:
            ret = mystique->cursor.addr >> 8;
            break;
        case XREG_XCURCTRL:
            ret = mystique->xcurctrl;
            break;

        case XREG_XCURCOL0R:
        case XREG_XCURCOL0G:
        case XREG_XCURCOL0B:
            READ8(reg, mystique->cursor.col[0]);
            break;
        case XREG_XCURCOL1R:
        case XREG_XCURCOL1G:
        case XREG_XCURCOL1B:
            READ8(reg, mystique->cursor.col[1]);
            break;
        case XREG_XCURCOL2R:
        case XREG_XCURCOL2G:
        case XREG_XCURCOL2B:
            READ8(reg, mystique->cursor.col[2]);
            break;

        case XREG_XMULCTRL:
            ret = mystique->xmulctrl;
            break;

        case XREG_XMISCCTRL:
            ret = mystique->xmiscctrl;
            break;

        case XREG_XGENCTRL:
            ret = mystique->xgenctrl;
            break;

        case XREG_XVREFCTRL:
            ret = mystique->xvrefctrl;
            break;

        case XREG_XGENIOCTRL:
            ret = mystique->xgenioctrl;
            break;
        case XREG_XGENIODATA:
            ret = mystique->xgeniodata & 0xf0;
            if (i2c_gpio_get_scl(mystique->i2c_ddc))
                ret |= 0x08;
            if (i2c_gpio_get_scl(mystique->i2c))
                ret |= 0x04;
            if (i2c_gpio_get_sda(mystique->i2c_ddc))
                ret |= 0x02;
            if (i2c_gpio_get_sda(mystique->i2c))
                ret |= 0x01;
            if (mga_vin_has_misc_bus(mystique->vin)) /* Beige: an add-on's I2C on MISC<1:0> */
                ret = (ret & ~0x30) | mga_vin_misc_get(mystique->vin);
            break;

        case XREG_XSYSPLLM:
            ret = mystique->xsyspllm;
            break;
        case XREG_XSYSPLLN:
            ret = mystique->xsysplln;
            break;
        case XREG_XSYSPLLP:
            ret = mystique->xsyspllp;
            break;

        case XREG_XZOOMCTRL:
            ret = mystique->xzoomctrl;
            break;

        case XREG_XSENSETEST:
            ret = 0;
            if (mystique->svga.vgapal[0].b < 0x80)
                ret |= 1;
            if (mystique->svga.vgapal[0].g < 0x80)
                ret |= 2;
            if (mystique->svga.vgapal[0].r < 0x80)
                ret |= 4;
            break;

        case XREG_XCRCREML: /*CRC not implemented*/
            ret = 0;
            break;
        case XREG_XCRCREMH:
            ret = 0;
            break;
        case XREG_XCRCBITSEL:
            ret = mystique->xcrcbitsel;
            break;

        case XREG_XCOLKEYMSKL:
            ret = mystique->xcolkeymskl;
            break;
        case XREG_XCOLKEYMSKH:
            ret = mystique->xcolkeymskh;
            break;
        case XREG_XCOLKEYL:
            ret = mystique->xcolkeyl;
            break;
        case XREG_XCOLKEYH:
            ret = mystique->xcolkeyh;
            break;

        case XREG_XPIXCLKCTRL:
            ret = mystique->xpixclkctrl;
            break;

        case XREG_XSYSPLLSTAT:
            ret = XSYSPLLSTAT_SYSLOCK;
            break;

        case XREG_XPIXPLLSTAT:
            ret = XPIXPLLSTAT_SYSLOCK;
            break;

        case XREG_XPIXPLLCM:
            ret = mystique->xpixpll[2].m;
            break;
        case XREG_XPIXPLLCN:
            ret = mystique->xpixpll[2].n;
            break;
        case XREG_XPIXPLLCP:
            ret = mystique->xpixpll[2].p | (mystique->xpixpll[2].s << 3);
            break;

        case 0x00:
        case 0x20:
        case 0x3f:
            ret = 0xff;
            break;

        default:
            if (reg >= 0x50)
                ret = 0xff;
            break;
    }

    return ret;
}

static void
mystique_write_xreg(mystique_t *mystique, int reg, uint8_t val)
{
    svga_t *svga = &mystique->svga;
    /* Beige: on the new core, the registers that change the picture take effect at the beam */
    int     core = mystique->core && ((reg == XREG_XMULCTRL) || (reg == XREG_XMISCCTRL) || (reg == XREG_XZOOMCTRL) || (reg == XREG_XGENCTRL) ||
                                      (reg == XREG_XPIXPLLCM) || (reg == XREG_XPIXPLLCN) || (reg == XREG_XPIXPLLCP));

    if ((mystique->type == MGA_G200) && mystique_g200_write_xreg(mystique, reg, val))
        return;
    if (core)
        vgacore_catch_up(svga);

    switch (reg) {
        case XREG_XCURADDL:
            mystique->cursor.addr = (mystique->cursor.addr & 0x1f00) | val;
            svga->hwcursor.addr   = mystique->cursor.addr << 10;
            break;
        case XREG_XCURADDH:
            mystique->cursor.addr = (mystique->cursor.addr & 0x00ff) | ((val & 0x1f) << 8);
            svga->hwcursor.addr   = mystique->cursor.addr << 10;
            break;

        case XREG_XCURCTRL:
            mystique->xcurctrl = val;
            if (mystique->type == MGA_G200) {
                /* Beige: curmode is 3 bits on the G200; 5 to 7 are reserved. */
                mystique->xcurctrl &= XCURCTRL_CURMODE_G200_MASK;
                svga->hwcursor.ena = (mystique->xcurctrl >= 1) && (mystique->xcurctrl <= 4);
            } else
                svga->hwcursor.ena = (val & 3) ? 1 : 0;
            break;

        case XREG_XCURCOL0R:
        case XREG_XCURCOL0G:
        case XREG_XCURCOL0B:
            WRITE8(reg, mystique->cursor.col[0], val);
            break;
        case XREG_XCURCOL1R:
        case XREG_XCURCOL1G:
        case XREG_XCURCOL1B:
            WRITE8(reg, mystique->cursor.col[1], val);
            break;
        case XREG_XCURCOL2R:
        case XREG_XCURCOL2G:
        case XREG_XCURCOL2B:
            WRITE8(reg, mystique->cursor.col[2], val);
            break;

        case XREG_XMULCTRL:
            if (!core && (mystique->xmulctrl != val)) { /* the new core does it below */
                mystique->xmulctrl = val;
                svga->fullchange   = svga->monitor->mon_changeframecount;
                svga_recalctimings(svga);
            } else
                mystique->xmulctrl = val;
            break;

        case XREG_XMISCCTRL:
            mystique->xmiscctrl = val;
            if (mystique->core)
                vgacore_set_ramdac_type(svga, (val & XMISCCTRL_VGA8DAC) ? RAMDAC_8BIT : RAMDAC_6BIT);
            else
                svga_set_ramdac_type(svga, (val & XMISCCTRL_VGA8DAC) ? RAMDAC_8BIT : RAMDAC_6BIT);
            if (mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE)
                svga->lut_map       = !!(mystique->xmiscctrl & XMISCCTRL_RAMCS);
            break;

        case XREG_XGENCTRL:
            mystique->xgenctrl = val;
            break;

        case XREG_XVREFCTRL:
            mystique->xvrefctrl = val;
            break;

        case XREG_XGENIOCTRL:
            mystique->xgenioctrl = val;
            i2c_gpio_set(mystique->i2c_ddc, !(mystique->xgenioctrl & 0x08) || (mystique->xgeniodata & 0x08), !(mystique->xgenioctrl & 0x02) || (mystique->xgeniodata & 0x02));
            i2c_gpio_set(mystique->i2c, !(mystique->xgenioctrl & 0x04) || (mystique->xgeniodata & 0x04), !(mystique->xgenioctrl & 0x01) || (mystique->xgeniodata & 0x01));
            mga_vin_misc_set(mystique->vin, mystique->xgenioctrl, mystique->xgeniodata); /* Beige */
            break;
        case XREG_XGENIODATA:
            mystique->xgeniodata = val;
            mga_vin_misc_set(mystique->vin, mystique->xgenioctrl, mystique->xgeniodata); /* Beige */
            break;

        case XREG_XSYSPLLM:
            mystique->xsyspllm = val;
            break;
        case XREG_XSYSPLLN:
            mystique->xsysplln = val;
            break;
        case XREG_XSYSPLLP:
            mystique->xsyspllp = val;
            break;

        case XREG_XZOOMCTRL:
            mystique->xzoomctrl = val & 3;
            break;

        case XREG_XSENSETEST:
            break;

        case XREG_XCRCREML: /*CRC not implemented*/
            break;
        case XREG_XCRCREMH:
            break;
        case XREG_XCRCBITSEL:
            mystique->xcrcbitsel = val & 0x1f;
            break;

        case XREG_XCOLKEYMSKL:
            mystique->xcolkeymskl = val;
            break;
        case XREG_XCOLKEYMSKH:
            mystique->xcolkeymskh = val;
            break;
        case XREG_XCOLKEYL:
            mystique->xcolkeyl = val;
            break;
        case XREG_XCOLKEYH:
            mystique->xcolkeyh = val;
            break;

        case XREG_XSYSPLLSTAT:
            break;

        case XREG_XPIXPLLSTAT:
            break;

        case XREG_XPIXCLKCTRL:
            mystique->xpixclkctrl = val;
            break;

        case XREG_XPIXPLLCM:
            mystique->xpixpll[2].m = val;
            break;
        case XREG_XPIXPLLCN:
            mystique->xpixpll[2].n = val;
            break;
        case XREG_XPIXPLLCP:
            mystique->xpixpll[2].p = val & 7;
            mystique->xpixpll[2].s = (val >> 3) & 3;
            break;

        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x07:
        case 0x0b:
        case 0x0f:
        case 0x13:
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
        case 0x1b:
        case 0x1c:
        case 0x20:
        case 0x39:
        case 0x3b:
        case 0x3f:
        case 0x47:
        case 0x4b:
            break;

        default:
            break;
    }
    if (core)
        svga_recalctimings(svga);
}

/* Beige: MGA-G200 registers. */

/* The drawing engine's G200 registers that bypass the 2D register set: the WARP setup
   engine's (1DC0h-1DFFh, which would otherwise be taken for the drawing registers'
   1D00h "go" mirror) and its 64 registers WR0-WR63 (2D00h-2DFFh). */
static int
mystique_g200_warp_reg(const mystique_t *mystique, uint32_t addr)
{
    addr &= 0x3fff;
    return (mystique->type == MGA_G200) && (((addr & 0x3fc0) == 0x1dc0) || ((addr & 0x3f00) == 0x2d00));
}

/* Whether a write to a drawing register (as queued, or as DMA'd) starts the drawing engine. */
static int
mystique_starts_blit(const mystique_t *mystique, uint32_t addr)
{
    return ((addr & 0x300) == 0x100) && !mystique_g200_warp_reg(mystique, addr);
}

/* The status qword PRIMPTR points at: PRIMADDRESS, then DWGSYNC. */
static void
mystique_g200_primptr_write(mystique_t *mystique, uint32_t enable)
{
    uint32_t status[2];

    if (!(mystique->g200.primptr & enable))
        return;

    status[0] = mystique->dma.primaddress;
    status[1] = mystique->g200.dwgsync;
    dma_bm_write(mystique->g200.primptr & ~7, (uint8_t *) status, 8, 4);
}

/* DSTORG and SRCORG: byte offsets of the destination and the
   source surfaces, qword-aligned, added to every address the drawing engine makes. The
   engine here works in pixels from YDSTORG, so while a primitive runs both are folded into
   its address registers (YDST and the Y clipping limits keep their difference; the source
   addresses AR0/AR3 for a blit or an IDUMP; ZORG takes the destination's offset back, as Z
   is addressed from ZORG alone), and taken out again when it ends. */
static void
mystique_g200_org_apply(mystique_t *mystique)
{
    int     bpp;
    uint32_t op;
    uint32_t bltmod;

    if ((mystique->type != MGA_G200) || mystique->g200.org_applied)
        return;

    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
        case MACCESS_PWIDTH_16:
            bpp = 2;
            break;
        case MACCESS_PWIDTH_32:
            bpp = 4;
            break;
        case MACCESS_PWIDTH_24:
            bpp = 3;
            break;
        default:
            bpp = 1;
            break;
    }

    op     = mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK;
    bltmod = mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK;

    mystique->g200.dst_off = (int32_t) ((mystique->g200.dstorg & ~7) / bpp);
    mystique->g200.z_off   = mystique->g200.dst_off * ((mystique->maccess_running & MACCESS_ZWIDTH) ? 4 : 2);
    mystique->g200.src_off = 0;
    if ((op == DWGCTRL_OPCODE_BITBLT) || (op == DWGCTRL_OPCODE_FBITBLT) || (op == DWGCTRL_OPCODE_IDUMP)) {
        if ((op == DWGCTRL_OPCODE_BITBLT) && ((bltmod == DWGCTRL_BLTMOD_BMONOLEF) || (bltmod == DWGCTRL_BLTMOD_BMONOWF)))
            mystique->g200.src_off = (int32_t) ((mystique->g200.srcorg & ~7) << 3);
        else
            mystique->g200.src_off = (int32_t) ((mystique->g200.srcorg & ~7) / bpp);
    }

    mystique->dwgreg.ydst_lin += mystique->g200.dst_off;
    mystique->dwgreg.ytop += mystique->g200.dst_off;
    mystique->dwgreg.ybot += mystique->g200.dst_off;
    mystique->dwgreg.zorg -= mystique->g200.z_off;
    mystique->dwgreg.ar[0] += mystique->g200.src_off;
    mystique->dwgreg.ar[3] += mystique->g200.src_off;
    mystique->g200.org_applied = 1;

    /* clipdis (DWGCTL bit 31): no clipping, whatever CXBNDRY,
       YTOP and YBOT hold (Matrox's 5.55 driver leaves them as its last clipped
       primitive set them and draws every solid fill with clipdis) */
    mystique->g200.clip_saved = 0;
    if (mystique->dwgreg.dwgctrl_running & DWGCTRL_CLIPDIS) {
        mystique->g200.clip_saved   = 1;
        mystique->g200.save_cxleft  = mystique->dwgreg.cxleft;
        mystique->g200.save_cxright = mystique->dwgreg.cxright;
        mystique->g200.save_ytop    = mystique->dwgreg.ytop;
        mystique->g200.save_ybot    = mystique->dwgreg.ybot;
        mystique->dwgreg.cxleft     = 0;
        mystique->dwgreg.cxright    = 0xffff;
        mystique->dwgreg.ytop       = 0;
        mystique->dwgreg.ybot       = 0xffffffff;
    }
}

static void
mystique_g200_org_undo(mystique_t *mystique)
{
    if (!mystique->g200.org_applied)
        return;

    if (mystique->g200.clip_saved) {
        mystique->dwgreg.cxleft   = mystique->g200.save_cxleft;
        mystique->dwgreg.cxright  = mystique->g200.save_cxright;
        mystique->dwgreg.ytop     = mystique->g200.save_ytop;
        mystique->dwgreg.ybot     = mystique->g200.save_ybot;
        mystique->g200.clip_saved = 0;
    }
    mystique->dwgreg.ydst_lin -= mystique->g200.dst_off;
    mystique->dwgreg.ytop -= mystique->g200.dst_off;
    mystique->dwgreg.ybot -= mystique->g200.dst_off;
    mystique->dwgreg.zorg += mystique->g200.z_off;
    mystique->dwgreg.ar[0] -= mystique->g200.src_off;
    mystique->dwgreg.ar[3] -= mystique->g200.src_off;
    mystique->g200.org_applied = 0;
}

/* Beige: BEIGE_MGA_WARP_LOG=<file> writes down what a guest gives the G200's WARP engine:
   the drawing registers as they are written, each start of a program and the vertices sent
   to it. Every different program is saved beside it as <file>.<n>.bin (2 KB from its start,
   the instruction memory's size). BEIGE_MGA_WARP_LOG_MAX is the most lines to write
   (default 400000). Off, it costs one test per register write. */
static FILE *mystique_warp_log_f    = NULL;
static int   mystique_warp_log_on   = -1;
static int   mystique_warp_log_left = 0;

static int
mystique_warp_log_enabled(void)
{
    if (mystique_warp_log_on < 0) {
        const char *name = getenv("BEIGE_MGA_WARP_LOG");
        const char *max  = getenv("BEIGE_MGA_WARP_LOG_MAX");

        mystique_warp_log_left = max ? atoi(max) : 400000;
        if (name && *name)
            mystique_warp_log_f = fopen(name, "w");
        mystique_warp_log_on = (mystique_warp_log_f != NULL);
    }
    return mystique_warp_log_on && (mystique_warp_log_left > 0);
}

static void
mystique_warp_log(const char *fmt, ...)
{
    va_list ap;

    if (!mystique_warp_log_enabled())
        return;
    va_start(ap, fmt);
    vfprintf(mystique_warp_log_f, fmt, ap);
    va_end(ap);
    if ((--mystique_warp_log_left == 0) || !(mystique_warp_log_left & 0xff))
        fflush(mystique_warp_log_f);
}

/* WIADDR written: which program starts, by its contents. */
static void
mystique_warp_log_start(mystique_t *mystique)
{
    static uint32_t seen[256];
    static int      seen_count = 0;
    static const char *const mode[4] = { "suspend", "resume", "jump", "start" };
    uint32_t        code[512];
    uint32_t        hash = 2166136261u;
    int             n;

    if (!mystique_warp_log_enabled())
        return;
    if (!(mystique->g200.wiaddr & 2)) {
        mystique_warp_log("WARP %s\n", mode[mystique->g200.wiaddr & 3]);
        return;
    }

    if (mystique->g200.wmisc & 1) /* wucodecache: fetched from system memory */
        dma_bm_read(mystique->g200.wiaddr & ~7, (uint8_t *) code, sizeof(code), 4);
    else
        for (int i = 0; i < 512; i++)
            code[i] = mystique->g200.wimem[((mystique->g200.wiaddr >> 3) + (i >> 1)) & 0xff][i & 1];
    /* The shortest known program has 712 bytes; what follows a program may change. */
    for (int i = 0; i < (712 / 4); i++)
        hash = (hash ^ code[i]) * 16777619u;

    for (n = 0; n < seen_count; n++) {
        if (seen[n] == hash)
            break;
    }
    if ((n == seen_count) && (seen_count < 256)) {
        char  name[1024];
        FILE *f;

        seen[seen_count++] = hash;
        snprintf(name, sizeof(name), "%s.%d.bin", getenv("BEIGE_MGA_WARP_LOG"), n);
        f = fopen(name, "wb");
        if (f) {
            fwrite(code, 1, sizeof(code), f);
            fclose(f);
        }
    }
    mystique_warp_log("WARP %s program %d (hash %08X) wiaddr %08X wmisc %X wvrtxsz %X wflag %08X wgetmsb %X\n",
                      mode[mystique->g200.wiaddr & 3], n, hash, mystique->g200.wiaddr, mystique->g200.wmisc,
                      mystique->g200.wvrtxsz, mystique->g200.wflag, mystique->g200.wgetmsb);
}

/* Vertex data from start to end (bytes) in system memory, a vertex a line. */
static void
mystique_warp_log_vertices(mystique_t *mystique, const char *channel, uint32_t start, uint32_t end)
{
    int size = (mystique->g200.wvrtxsz & 0x3f) + 1;

    if (!mystique_warp_log_enabled())
        return;
    start &= DMA_ADDR_MASK;
    end &= DMA_ADDR_MASK;
    mystique_warp_log("VERTICES %s %08X-%08X, %u dwords, %d a vertex\n", channel, start, end,
                      (end - start) >> 2, size);
    for (uint32_t a = start; (a < end) && ((a - start) < 0x10000);) {
        char line[64 * 9 + 8];
        int  len = 0;

        for (int i = 0; (i < size) && (a < end); i++, a += 4) {
            uint32_t val;

            dma_bm_read(a, (uint8_t *) &val, 4, 4);
            len += snprintf(&line[len], sizeof(line) - len, " %08X", val);
        }
        mystique_warp_log("V%s\n", line);
    }
}

/* A dword of vertex data the CPU writes through the pseudo-DMA window: a line when a vertex is whole. */
static void
mystique_warp_log_window(mystique_t *mystique, uint32_t val)
{
    static uint32_t vertex[64];
    static int      count = 0;
    int             size  = (mystique->g200.wvrtxsz & 0x3f) + 1;
    char            line[64 * 9 + 8];
    int             len = 0;

    if (!mystique_warp_log_enabled())
        return;
    vertex[count++] = val;
    if (count < size)
        return;
    for (int i = 0; i < count; i++)
        len += snprintf(&line[len], sizeof(line) - len, " %08X", vertex[i]);
    mystique_warp_log("VERTEX window%s\n", line);
    count = 0;
}

/* A setup list: each entry points at one vertex of WVRTXSZ + 1 dwords. */
static void
mystique_warp_log_setup(mystique_t *mystique)
{
    uint32_t start = mystique->g200.setupaddress & DMA_ADDR_MASK;
    uint32_t end   = mystique->g200.setupend & DMA_ADDR_MASK;
    uint32_t bytes = ((mystique->g200.wvrtxsz & 0x3f) + 1) << 2;

    if (!mystique_warp_log_enabled())
        return;
    mystique_warp_log("SETUP LIST %08X-%08X, mode %u\n", start, end, mystique->g200.setupaddress & 3);
    for (uint32_t a = start; (a < end) && ((a - start) < 0x4000); a += 4) {
        uint32_t ptr;

        dma_bm_read(a, (uint8_t *) &ptr, 4, 4);
        mystique_warp_log_vertices(mystique, "setup", ptr, (ptr & DMA_ADDR_MASK) + bytes);
    }
}

/* Textures in system memory */
static void
mystique_g200_tex_read(uint32_t addr, uint8_t *data, uint32_t len)
{
    static atomic_flag lock = ATOMIC_FLAG_INIT; /* several threads draw */

    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire))
        thread_pause();
    dma_bm_read(addr, data, len, 4);
    atomic_flag_clear_explicit(&lock, memory_order_release);
}

static void mystique_g200_warp_vertices(mystique_t *mystique, const uint32_t *data, int count);

/* The next vertex starts a triangle or a line. */
static void
mystique_g200_warp_reset(mystique_t *mystique)
{
    mystique->g200.warp_dwords = 0;
    mystique->g200.warp_strip  = 0;
    mystique->g200.warp_joined = 0;
}

/* WIADDR written. */
static void
mystique_g200_warp_start(mystique_t *mystique)
{
    if (mystique->g200.wiaddr & 2) { /* jump or start, not suspend or resume */
        mystique->g200.warp_on = 1;
        mystique_g200_warp_reset(mystique);
    }
}

/* A setup list: each entry points at one vertex of WVRTXSZ + 1 dwords, three to a triangle. */
static void
mystique_g200_warp_setup_list(mystique_t *mystique)
{
    const uint32_t start = mystique->g200.setupaddress & DMA_ADDR_MASK;
    const uint32_t end   = mystique->g200.setupend & DMA_ADDR_MASK;
    const int      size  = (mystique->g200.wvrtxsz & 0x3f) + 1;

    if (mystique->g200.setupaddress & 3) {
        mystique_unsupported("G200 setup list mode %u\n", mystique->g200.setupaddress & 3);
        return;
    }
    mystique_g200_warp_reset(mystique);
    g200_3d_flush(mystique->g200.draw3d);
    for (uint32_t a = start; (a < end) && ((a - start) < 0x40000);) {
        uint32_t ptr[96];
        uint32_t vertex[96 * 64];
        uint32_t n = MIN((end - a + 3) >> 2, 96);

        dma_bm_read(a, (uint8_t *) ptr, n * 4, 4);
        for (uint32_t i = 0; i < n; i++)
            dma_bm_read(ptr[i] & DMA_ADDR_MASK, (uint8_t *) &vertex[i * size], size * 4, 4);
        mystique_g200_warp_vertices(mystique, vertex, n * size);
        a += n * 4;
    }
}

/* The drawing registers the G200 adds, reached through the BFIFO (or DMA). Returns 1 when
   addr is one of them. */
static int
mystique_g200_accel_write_b(mystique_t *mystique, uint32_t addr, uint8_t val)
{
    if (mystique->type != MGA_G200)
        return 0;

    addr &= 0x3fff;
    if ((addr & 0x3f00) == 0x2d00) {
        const int reg = (addr >> 2) & 0x3f;

        WRITE8(addr, mystique->g200.wr[reg], val);
        /* The two families of programs take the texture's size and the rest in different
           registers (mystique_g200_warp_state()). */
        if ((reg == 26) || (reg == 27))
            mystique->g200.warp_short = 1;
        else if ((reg == 34) || (reg == 60))
            mystique->g200.warp_short = 0;
        return 1;
    }

    switch (addr & ~3) {
        case REG_WIADDR:
            WRITE8(addr, mystique->g200.wiaddr, val);
            if ((addr & 3) == 3) {
                mystique_warp_log_start(mystique);
                mystique_g200_warp_start(mystique);
            }
            return 1;
        case REG_WFLAG:
            WRITE8(addr, mystique->g200.wflag, val);
            return 1;
        case REG_WGETMSB:
            WRITE8(addr, mystique->g200.wgetmsb, val);
            return 1;
        case REG_WVRTXSZ:
            WRITE8(addr, mystique->g200.wvrtxsz, val);
            return 1;
        case 0x1dd0: /* WDBR */
            return 1;

        case REG_DSTORG:
            WRITE8(addr, mystique->g200.dstorg, val);
            return 1;
        case REG_SRCORG:
            WRITE8(addr, mystique->g200.srcorg, val);
            return 1;

        case REG_DWGSYNC:
            /* Taken when everything sent before it is drawn: here, now (the engine draws a
               primitive when it starts it). */
            WRITE8(addr, mystique->g200.dwgsync, val & (((addr & 3) == 0) ? 0xfc : 0xff));
            if ((addr & 3) == 3)
                mystique_g200_primptr_write(mystique, PRIMPTR_PRIMPTREN1);
            return 1;

        case REG_SETUPADDRESS:
            WRITE8(addr, mystique->g200.setupaddress, val);
            return 1;
        case REG_SETUPEND:
            WRITE8(addr, mystique->g200.setupend, val);
            if ((addr & 3) == 3) {
                /* The setup channel feeds vertices to the WARP engine. The list is read at
                   once, so the channel is empty and the primary DMA goes on. */
                mystique_warp_log_setup(mystique);
                mystique_g200_warp_setup_list(mystique);
                mystique->g200.setupaddress = (mystique->g200.setupend & ~3) | (mystique->g200.setupaddress & 3);
                mystique_g200_primptr_write(mystique, PRIMPTR_PRIMPTREN0);
            }
            return 1;

        default:
            break;
    }

    return 0;
}

static void mystique_g200_bes_update(mystique_t *mystique);

/* The G200's direct-access registers (not through the BFIFO). Returns 1 when handled. */
static int
mystique_g200_ctrl_write_b(mystique_t *mystique, uint32_t addr, uint8_t val)
{
    addr &= 0x3fff;

    if ((addr >= REG_WIMEMDATA) && (addr < (REG_WIMEMDATA + 0x80))) {
        /* WARP instruction memory: 256 qwords, loaded two dwords at a time from
           WIMEMADDR, which moves on after every second dword. */
        uint32_t *dw = &mystique->g200.wimem[mystique->g200.wimemaddr & 0xff][mystique->g200.wimem_dw & 1];

        WRITE8(addr, *dw, val);
        if ((addr & 3) == 3) {
            if (mystique->g200.wimem_dw & 1)
                mystique->g200.wimemaddr = (mystique->g200.wimemaddr + 1) & 0xff;
            mystique->g200.wimem_dw ^= 1;
        }
        return 1;
    }

    if ((addr >= REG_BESA1ORG) && (addr < 0x3e00)) {
        uint32_t *reg = NULL;

        switch (addr & ~3) {
            case REG_BESA1ORG:
            case REG_BESA1ORG + 4:
            case REG_BESA1ORG + 8:
            case REG_BESA1ORG + 12:
                reg = &mystique->g200.bes.org[(addr >> 2) & 3];
                break;
            case REG_BESA1CORG:
            case REG_BESA1CORG + 4:
            case REG_BESA1CORG + 8:
            case REG_BESA1CORG + 12:
                reg = &mystique->g200.bes.corg[(addr >> 2) & 3];
                break;
            case REG_BESCTL:
                reg = &mystique->g200.bes.ctl;
                break;
            case REG_BESPITCH:
                reg = &mystique->g200.bes.pitch;
                break;
            case REG_BESHCOORD:
                reg = &mystique->g200.bes.hcoord;
                break;
            case REG_BESVCOORD:
                reg = &mystique->g200.bes.vcoord;
                break;
            case REG_BESHISCAL:
                reg = &mystique->g200.bes.hiscal;
                break;
            case REG_BESVISCAL:
                reg = &mystique->g200.bes.viscal;
                break;
            case REG_BESHSRCST:
                reg = &mystique->g200.bes.hsrcst;
                break;
            case REG_BESHSRCEND:
                reg = &mystique->g200.bes.hsrcend;
                break;
            case REG_BESV1WGHT:
                reg = &mystique->g200.bes.v1wght;
                break;
            case REG_BESV2WGHT:
                reg = &mystique->g200.bes.v2wght;
                break;
            case REG_BESHSRCLST:
                reg = &mystique->g200.bes.hsrclst;
                break;
            case REG_BESV1SRCLST:
                reg = &mystique->g200.bes.v1srclst;
                break;
            case REG_BESV2SRCLST:
                reg = &mystique->g200.bes.v2srclst;
                break;
            case REG_BESGLOBCTL:
                reg = &mystique->g200.bes.globctl;
                break;
            default:
                break;
        }
        if (reg != NULL) {
            WRITE8(addr, *reg, val);
            /* The scaler's registers are double-buffered to the line in besvcnt; they
               are taken at the next frame here. */
            mystique_g200_bes_update(mystique);
        }
        return 1;
    }

    switch (addr) {
        case REG_STATUS + 3:
            /* swflag: free for software. */
            mystique->status = (mystique->status & ~STATUS_SWFLAG_MASK) | ((uint32_t) (val & 0xf0) << 24);
            return 1;
        case REG_STATUS:
        case REG_STATUS + 1:
        case REG_STATUS + 2:
            return 1;

        case REG_IEN:
            mystique->ien = (mystique->ien & 0x100) | (val & 0xe5);
            mystique_update_irqs(mystique);
            return 1;
        case REG_IEN + 1:
            mystique->ien = (mystique->ien & 0xff) | ((val & 1) << 8);
            mystique_update_irqs(mystique);
            return 1;

        case REG_MEMRDBK:
        case REG_MEMRDBK + 1:
        case REG_MEMRDBK + 2:
        case REG_MEMRDBK + 3:
            WRITE8(addr, mystique->g200.memrdbk, val);
            return 1;
        case REG_TEST0:
        case REG_TEST0 + 1:
        case REG_TEST0 + 2:
        case REG_TEST0 + 3:
            WRITE8(addr, mystique->g200.test0, val);
            return 1;
        case REG_AGP_PLL:
            mystique->g200.agp_pll = val & 1;
            return 1;
        case REG_AGP_PLL + 1:
        case REG_AGP_PLL + 2:
        case REG_AGP_PLL + 3:
            return 1;
        case REG_PRIMPTR:
        case REG_PRIMPTR + 1:
        case REG_PRIMPTR + 2:
        case REG_PRIMPTR + 3:
            WRITE8(addr, mystique->g200.primptr, val);
            mystique->g200.primptr &= ~4;
            return 1;

        case REG_WIADDRNB:
        case REG_WIADDRNB + 1:
        case REG_WIADDRNB + 2:
        case REG_WIADDRNB + 3:
            WRITE8(addr, mystique->g200.wiaddr, val);
            if ((addr & 3) == 3) {
                mystique_warp_log_start(mystique);
                mystique_g200_warp_start(mystique);
            }
            return 1;
        case REG_WFLAGNB:
        case REG_WFLAGNB + 1:
        case REG_WFLAGNB + 2:
        case REG_WFLAGNB + 3:
            WRITE8(addr, mystique->g200.wflag, val);
            return 1;
        case REG_WIMEMADDR:
            mystique->g200.wimemaddr = val;
            mystique->g200.wimem_dw  = 0;
            return 1;
        case REG_WIMEMADDR + 1:
        case REG_WIMEMADDR + 2:
        case REG_WIMEMADDR + 3:
        case REG_WCODEADDR:
        case REG_WCODEADDR + 1:
        case REG_WCODEADDR + 2:
        case REG_WCODEADDR + 3:
            return 1;
        case REG_WMISC:
            /* wcacheflush (bit 3) reads 0. */
            mystique->g200.wmisc = val & 0x03;
            return 1;
        case REG_WMISC + 1:
        case REG_WMISC + 2:
        case REG_WMISC + 3:
            return 1;

        default:
            break;
    }

    return 0;
}

static int
mystique_g200_ctrl_read_b(mystique_t *mystique, uint32_t addr, uint8_t *out)
{
    uint8_t ret = 0;

    addr &= 0x3fff;

    if ((addr >= REG_WIMEMDATA) && (addr < (REG_WIMEMDATA + 0x80))) {
        READ8(addr, mystique->g200.wimem[mystique->g200.wimemaddr & 0xff][(addr >> 2) & 1]);
        *out = ret;
        return 1;
    }

    switch (addr) {
        case REG_IEN:
            ret = mystique->ien & 0xe5;
            break;
        case REG_IEN + 1:
            ret = mystique->ien >> 8;
            break;

        case REG_MEMRDBK:
        case REG_MEMRDBK + 1:
        case REG_MEMRDBK + 2:
        case REG_MEMRDBK + 3:
            READ8(addr, mystique->g200.memrdbk);
            break;
        case REG_TEST0:
        case REG_TEST0 + 1:
        case REG_TEST0 + 2:
        case REG_TEST0 + 3:
            READ8(addr, mystique->g200.test0);
            break;
        case REG_AGP_PLL:
        case REG_AGP_PLL + 1:
        case REG_AGP_PLL + 2:
        case REG_AGP_PLL + 3:
            READ8(addr, mystique->g200.agp_pll);
            break;
        case REG_PRIMPTR:
        case REG_PRIMPTR + 1:
        case REG_PRIMPTR + 2:
        case REG_PRIMPTR + 3:
            READ8(addr, mystique->g200.primptr);
            break;

        case REG_WIADDRNB:
        case REG_WIADDRNB + 1:
        case REG_WIADDRNB + 2:
        case REG_WIADDRNB + 3:
            READ8(addr, mystique->g200.wiaddr & ~7);
            break;
        case REG_WFLAGNB:
        case REG_WFLAGNB + 1:
        case REG_WFLAGNB + 2:
        case REG_WFLAGNB + 3:
            READ8(addr, mystique->g200.wflag);
            break;
        case REG_WCODEADDR:
        case REG_WCODEADDR + 1:
        case REG_WCODEADDR + 2:
        case REG_WCODEADDR + 3:
            /* Set by a microcode cache miss, which never happens here. */
            ret = 0;
            break;
        case REG_WMISC:
        case REG_WMISC + 1:
        case REG_WMISC + 2:
        case REG_WMISC + 3:
            READ8(addr, mystique->g200.wmisc);
            break;

        case REG_SECEND:
        case REG_SECEND + 1:
        case REG_SECEND + 2:
        case REG_SECEND + 3:
            READ8(addr, mystique->dma.secend);
            break;
        case REG_SOFTRAP:
        case REG_SOFTRAP + 1:
        case REG_SOFTRAP + 2:
        case REG_SOFTRAP + 3:
            READ8(addr, mystique->softrap_pending_val);
            break;
        case REG_DWGSYNC:
        case REG_DWGSYNC + 1:
        case REG_DWGSYNC + 2:
        case REG_DWGSYNC + 3:
            READ8(addr, mystique->g200.dwgsync);
            break;
        case REG_SETUPADDRESS:
        case REG_SETUPADDRESS + 1:
        case REG_SETUPADDRESS + 2:
        case REG_SETUPADDRESS + 3:
            READ8(addr, mystique->g200.setupaddress);
            break;
        case REG_SETUPEND:
        case REG_SETUPEND + 1:
        case REG_SETUPEND + 2:
        case REG_SETUPEND + 3:
            READ8(addr, mystique->g200.setupend);
            break;

        case REG_CURPOSX:
        case REG_CURPOSX + 1:
            READ8(addr, mystique->cursor.pos_x);
            break;
        case REG_CURPOSY:
        case REG_CURPOSY + 1:
            READ8(addr & 1, mystique->cursor.pos_y);
            break;

        /* Not in the register table. The Windows 9x driver 4.33 waits here, before it draws in
           2D after 3D, until bits 1 and 3 are clear, so they say that something is busy: here
           nothing is. As FFh the driver waited for ever. */
        case REG_WBUSY:
        case REG_WBUSY + 1:
        case REG_WBUSY + 2:
        case REG_WBUSY + 3:
            ret = 0;
            break;

        case REG_BESCTL:
        case REG_BESCTL + 1:
        case REG_BESCTL + 2:
        case REG_BESCTL + 3:
            READ8(addr, mystique->g200.bes.ctl);
            break;
        case REG_BESGLOBCTL:
        case REG_BESGLOBCTL + 1:
        case REG_BESGLOBCTL + 2:
        case REG_BESGLOBCTL + 3:
            READ8(addr, mystique->g200.bes.globctl);
            break;
        case REG_BESSTATUS:
            /* The buffer on display: the one besfsel selects (no video-in port to flip it). */
            ret = (mystique->g200.bes.ctl >> BESCTL_BESFSEL_SHIFT) & 3;
            break;
        case REG_BESSTATUS + 1:
        case REG_BESSTATUS + 2:
        case REG_BESSTATUS + 3:
            ret = 0;
            break;

        default:
            if ((addr >= REG_BESA1ORG) && (addr < 0x3e00))
                break;
            return 0;
    }

    *out = ret;
    return 1;
}

/* Backend scaler: one YCbCr 4:2:2 (YUYV) or 4:2:0 (two planes) window,
   scaled and converted to RGB in the DAC, over the graphics where the window's colour key
   (XKEYOPMODE, XCOLKEY0, XCOLMSK0, compared on the graphics' palette index, before the
   LUT) or its rectangle alone says so. Drawn after the graphics line, through the SVGA
   core's overlay; the line's graphics data are read for the key from where the primary
   renderer started (mystique_g200_render()). */
static void
mystique_g200_render(svga_t *svga)
{
    mystique_t *mystique = (mystique_t *) svga->priv;

    mystique->g200.line_addr = svga->memaddr;
    mystique->g200.render(svga);
}

/* Sets the SVGA core's overlay window from the scaler's registers; returns whether it is on. */
static int
mystique_g200_bes_latch(mystique_t *mystique)
{
    svga_t  *svga  = &mystique->svga;
    int      left  = (mystique->g200.bes.hcoord >> 16) & 0x7ff;
    int      right = mystique->g200.bes.hcoord & 0x7ff;
    int      top   = (mystique->g200.bes.vcoord >> 16) & 0x7ff;
    int      bot   = mystique->g200.bes.vcoord & 0x7ff;
    int      ena   = (mystique->g200.bes.ctl & BESCTL_BESEN) && (mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE) &&
                     !svga->interlace && (right >= left) && (bot >= top);

    svga->overlay.ena       = ena;
    svga->overlay.x         = left;
    svga->overlay.y         = top;
    svga->overlay.xoff      = 0;
    svga->overlay.yoff      = 0;
    svga->overlay.cur_xsize = right - left + 1;
    svga->overlay.cur_ysize = bot - top + 1;

    return ena;
}

static void
mystique_g200_bes_update(mystique_t *mystique)
{
    int was = mystique->svga.overlay.ena;

    if (mystique_g200_bes_latch(mystique) != was)
        svga_recalctimings(&mystique->svga);
}

static inline uint32_t
mystique_g200_yuv_rgb(int y, int cb, int cr)
{
    int c = y - 16;
    int d = cb - 128;
    int e = cr - 128;
    int r = (298 * c + 409 * e + 128) >> 8;
    int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
    int b = (298 * c + 516 * d + 128) >> 8;

    r = (r < 0) ? 0 : ((r > 255) ? 255 : r);
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    b = (b < 0) ? 0 : ((b > 255) ? 255 : b);

    return (r << 16) | (g << 8) | b;
}

/* Whether the graphics pixel x of the line on display holds the window's colour key: the
   pixel's three LUT addresses, masked, against XCOLKEY0. */
static int
mystique_g200_bes_keyed(const mystique_t *mystique, int x)
{
    const svga_t *svga = &mystique->svga;
    uint32_t      addr = mystique->g200.line_addr;
    uint32_t      v;
    int           lut[3];

    if (mystique->core) /* the scaler counts the dots shown */
        x /= mystique_core_zoom(mystique);

    switch (mystique->xmulctrl & XMULCTRL_DEPTH_MASK) {
        case XMULCTRL_DEPTH_8:
        case XMULCTRL_DEPTH_2G8V16:
            lut[0] = lut[1] = lut[2] = svga->vram[(addr + x) & svga->vram_display_mask];
            break;
        case XMULCTRL_DEPTH_15:
        case XMULCTRL_DEPTH_G16V16:
            v      = *(uint16_t *) &svga->vram[(addr + (x << 1)) & svga->vram_display_mask];
            lut[0] = ((v >> 8) & 0x80) | ((v >> 10) & 0x1f);
            lut[1] = ((v >> 8) & 0x80) | ((v >> 5) & 0x1f);
            lut[2] = ((v >> 8) & 0x80) | (v & 0x1f);
            break;
        case XMULCTRL_DEPTH_16:
            v      = *(uint16_t *) &svga->vram[(addr + (x << 1)) & svga->vram_display_mask];
            lut[0] = v >> 11;
            lut[1] = (v >> 5) & 0x3f;
            lut[2] = v & 0x1f;
            break;
        case XMULCTRL_DEPTH_24:
            lut[2] = svga->vram[(addr + x * 3) & svga->vram_display_mask];
            lut[1] = svga->vram[(addr + x * 3 + 1) & svga->vram_display_mask];
            lut[0] = svga->vram[(addr + x * 3 + 2) & svga->vram_display_mask];
            break;
        default:
            v      = *(uint32_t *) &svga->vram[(addr + (x << 2)) & svga->vram_display_mask];
            lut[0] = (v >> 16) & 0xff;
            lut[1] = (v >> 8) & 0xff;
            lut[2] = v & 0xff;
            break;
    }

    for (int i = 0; i < 3; i++) {
        if ((lut[i] & mystique->g200.xcolmsk0[i]) != (mystique->g200.xcolkey0[i] & mystique->g200.xcolmsk0[i]))
            return 0;
    }
    return 1;
}

/* One destination line of the window: wy its line in the window, p[x] the pixel x0 + x of
   the display line for x below xsize (both cores). */
static void
mystique_g200_bes_row(mystique_t *mystique, int wy, int x0, int xsize, uint32_t *p)
{
    svga_t         *svga     = &mystique->svga;
    const uint32_t  ctl      = mystique->g200.bes.ctl;
    const int       field    = (ctl >> BESCTL_BESFSEL_SHIFT) & 3;
    const int       planar   = !!(ctl & BESCTL_BES420PL);
    const int       hzoom    = (mystique->g200.bes.globctl & BESGLOBCTL_BESHZOOM) ? 1 : 0;
    const uint32_t  pitch    = mystique->g200.bes.pitch & 0xfff;
    const uint32_t  viscal   = (mystique->g200.bes.viscal >> 2) & 0x7ffff;
    const uint32_t  hiscal   = (mystique->g200.bes.hiscal >> 2) & 0x7ffff;
    const uint32_t  hsrcst   = (mystique->g200.bes.hsrcst >> 2) & 0xffffff;
    const uint32_t  hsrcend  = (mystique->g200.bes.hsrcend >> 2) & 0xffffff;
    const int       hsrclst  = (mystique->g200.bes.hsrclst >> 16) & 0x3ff;
    const uint32_t  wght     = (field & 1) ? mystique->g200.bes.v2wght : mystique->g200.bes.v1wght;
    const int       vsrclst  = ((field & 1) ? mystique->g200.bes.v2srclst : mystique->g200.bes.v1srclst) & 0x3ff;
    const int       keying   = mystique->g200.xkeyopmode & XKEYOPMODE_COLKEYEN0;
    const uint32_t  mask     = svga->vram_mask;
    const uint8_t  *vram     = svga->vram;
    int64_t         vpos;
    int             line;
    int             line2;
    int             vfrac;
    int             xlast;
    uint32_t        luma0;
    uint32_t        luma1;
    uint32_t        chroma0;
    uint32_t        chroma1;

    /* Source line: the field's starting weight (0.14, with a sign at bit 16) plus a step of
       the inverse scale (5.14) per destination line, up to the field's last line. */
    vpos = (int64_t) ((wght >> 2) & 0x3fff);
    if (wght & (1 << 16))
        vpos = -vpos;
    vpos += (int64_t) wy * viscal;
    if (vpos < 0)
        vpos = 0;
    line  = (int) (vpos >> 14);
    vfrac = (ctl & BESCTL_BESVFEN) ? (int) (vpos & 0x3fff) : 0;
    if (line > vsrclst)
        line = vsrclst;
    line2 = (line < vsrclst) ? (line + 1) : line;

    if (planar) {
        luma0   = mystique->g200.bes.org[field] + line * pitch;
        luma1   = mystique->g200.bes.org[field] + line2 * pitch;
        chroma0 = mystique->g200.bes.corg[field] + (line >> 1) * pitch;
        chroma1 = mystique->g200.bes.corg[field] + (line2 >> 1) * pitch;
    } else {
        luma0   = mystique->g200.bes.org[field] + line * pitch * 2;
        luma1   = mystique->g200.bes.org[field] + line2 * pitch * 2;
        chroma0 = luma0;
        chroma1 = luma1;
    }

    xlast = (int) (hsrcend >> 14);
    if (xlast > hsrclst)
        xlast = hsrclst;

    for (int x = 0; x < xsize; x++) {
        uint32_t hpos = hsrcst + (uint32_t) (x >> hzoom) * hiscal;
        int      sx   = (int) (hpos >> 14);
        int      sx2;
        int      hfrac;
        int      y;
        int      y2;
        int      cb;
        int      cr;

        if (keying && !mystique_g200_bes_keyed(mystique, x0 + x))
            continue;

        if (ctl & BESCTL_BESBLANK) {
            p[x] = 0;
            continue;
        }

        if (sx > xlast)
            sx = xlast;
        sx2   = (sx < xlast) ? (sx + 1) : sx;
        hfrac = (ctl & BESCTL_BESHFEN) ? ((ctl & BESCTL_BESHFIXC) ? 0x2000 : (int) (hpos & 0x3fff)) : 0;
        if (ctl & BESCTL_BESHMIR) {
            /* The origin is the line's last byte: the line is read backwards. */
            sx  = hsrclst - sx;
            sx2 = hsrclst - sx2;
        }

        if (planar) {
            uint32_t base  = (ctl & BESCTL_BESHMIR) ? (uint32_t) (-(hsrclst + 1) + 1) : 0;
            int      order = (mystique->g200.bes.globctl & BESGLOBCTL_BESCORDER) ? 1 : 0;

            y  = vram[(luma0 + base + sx) & mask];
            y2 = vram[(luma0 + base + sx2) & mask];
            y  = y + (((y2 - y) * hfrac) >> 14);
            if (vfrac) {
                int ya  = vram[(luma1 + base + sx) & mask];
                int ya2 = vram[(luma1 + base + sx2) & mask];

                ya = ya + (((ya2 - ya) * hfrac) >> 14);
                y  = y + (((ya - y) * vfrac) >> 14);
            }
            cb = vram[(chroma0 + base + (sx & ~1) + order) & mask];
            cr = vram[(chroma0 + base + (sx & ~1) + (order ^ 1)) & mask];
            if ((ctl & BESCTL_BESCUPS) && (sx & 1) && ((sx | 1) < xlast)) {
                cb = (cb + vram[(chroma0 + base + (sx & ~1) + 2 + order) & mask] + 1) >> 1;
                cr = (cr + vram[(chroma0 + base + (sx & ~1) + 2 + (order ^ 1)) & mask] + 1) >> 1;
            }
            (void) chroma1;
        } else {
            uint32_t base = (ctl & BESCTL_BESHMIR) ? (uint32_t) (-((hsrclst + 1) * 2) + 1) : 0;

            y  = vram[(luma0 + base + (sx << 1)) & mask];
            y2 = vram[(luma0 + base + (sx2 << 1)) & mask];
            y  = y + (((y2 - y) * hfrac) >> 14);
            if (vfrac) {
                int ya  = vram[(luma1 + base + (sx << 1)) & mask];
                int ya2 = vram[(luma1 + base + (sx2 << 1)) & mask];

                ya = ya + (((ya2 - ya) * hfrac) >> 14);
                y  = y + (((ya - y) * vfrac) >> 14);
            }
            cb = vram[(luma0 + base + ((sx & ~1) << 1) + 1) & mask];
            cr = vram[(luma0 + base + ((sx & ~1) << 1) + 3) & mask];
            if ((ctl & BESCTL_BESCUPS) && (sx & 1) && ((sx | 1) < xlast)) {
                cb = (cb + vram[(luma0 + base + ((sx & ~1) << 1) + 5) & mask] + 1) >> 1;
                cr = (cr + vram[(luma0 + base + ((sx & ~1) << 1) + 7) & mask] + 1) >> 1;
            }
        }

        if (ctl & BESCTL_BESBWEN)
            cb = cr = 128;

        p[x] = mystique_g200_yuv_rgb(y, cb, cr);
    }
}

static void
mystique_g200_overlay_draw(svga_t *svga, int displine)
{
    mystique_t *mystique = (mystique_t *) svga->priv;

    if ((displine < 0) || (svga->monitor->target_buffer == NULL) || (svga->monitor->target_buffer->line[displine] == NULL))
        return;
    mystique_g200_bes_row(mystique, svga->overlay_latch.cur_ysize - svga->overlay_on, svga->overlay_latch.x,
                          svga->overlay_latch.cur_xsize,
                          &svga->monitor->target_buffer->line[displine][svga->x_add + svga->overlay_latch.x]);
}

/* Beige: VCOUNT, the line the beam is on. */
static uint32_t
mystique_vcount(mystique_t *mystique)
{
    int vc = mystique->svga.vc;

    if (mystique->core)
        vgacore_beam(&mystique->svga, NULL, &vc);
    return (uint32_t) vc;
}

/* Beige: the VGA registers in the control aperture, on either core. */
static uint8_t
mystique_mmio_in(mystique_t *mystique, uint16_t addr)
{
    if (mystique->core)
        return mystique_core_reg_in(mystique, addr);
    return (addr < 0x3ce) ? svga_in(addr, &mystique->svga) : mystique_in(addr, mystique);
}

static void
mystique_mmio_out(mystique_t *mystique, uint16_t addr, uint8_t val)
{
    if (mystique->core)
        mystique_core_reg_out(mystique, addr, val);
    else if (addr < 0x3ce)
        svga_out(addr, val, &mystique->svga);
    else
        mystique_out(addr, val, mystique);
}

static uint8_t
mystique_ctrl_read_b(uint32_t addr, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;
    uint8_t     ret      = 0xff;
    int         fifocount;
    uint8_t     addr_0x0f = 0;
    uint16_t    addr_0x03 = 0;
    int         rs2 = 0;
    int         rs3 = 0;

    /* Beige: the G100/G200 video-in port and CODEC interface */
    if (mystique->vin && ((addr & 0x3fff) >= 0x3e00) && ((addr & 0x3fff) < 0x3e60))
        return mga_vin_read(mystique->vin, addr);

    if ((mystique->type == MGA_G200) && mystique_g200_ctrl_read_b(mystique, addr, &ret))
        return ret;

    if ((mystique->type == MGA_2064W || mystique->type == MGA_2164W) && (addr & 0x3e00) == 0x3c00) {
        /*RAMDAC*/
        addr_0x0f = addr & 0x0f;

        if ((addr_0x0f & 3) == 0)
            addr_0x03 = 0x3c8;
        else if ((addr_0x0f & 3) == 1)
            addr_0x03 = 0x3c9;
        else if ((addr_0x0f & 3) == 2)
            addr_0x03 = 0x3c6;
        else if ((addr_0x0f & 3) == 3)
            addr_0x03 = 0x3c7;

        if ((addr_0x0f >= 0x04) && (addr_0x0f <= 0x07)) {
            rs2 = 1;
            rs3 = 0;
        } else if ((addr_0x0f >= 0x08) && (addr_0x0f <= 0x0b)) {
            rs2 = 0;
            rs3 = 1;
        } else if ((addr_0x0f >= 0x0c) && (addr_0x0f <= 0x0f)) {
            rs2 = 1;
            rs3 = 1;
        }

        ret = tvp3026_ramdac_in(addr_0x03, rs2, rs3, svga->ramdac, svga);
    } else
        switch (addr & 0x3fff) {
            case REG_FIFOSTATUS:
                fifocount = FIFO_SIZE - FIFO_ENTRIES;
                if (fifocount > (mystique->type <= MGA_1064SG ? 32 : 64))
                    fifocount = (mystique->type <= MGA_1064SG ? 32 : 64);
                ret = fifocount;
                break;
            case REG_FIFOSTATUS + 1:
                if (FIFO_EMPTY)
                    ret |= 2;
                else if (FIFO_ENTRIES >= (mystique->type <= MGA_1064SG ? 32 : 64))
                    ret |= 1;
                break;
            case REG_FIFOSTATUS + 2:
            case REG_FIFOSTATUS + 3:
                ret = 0;
                break;

            case REG_STATUS:
                ret = mystique->status & 0xff;
                if (mystique->core ? vgacore_vretrace(svga) : (svga->cgastat & 8))
                    ret |= REG_STATUS_VSYNCSTS;
                if (ret & 1)
                    mystique->softrap_status_read = 1;
                if (mystique->softrap_status_read == 0 && !(ret & 1)) {
                    mystique->softrap_status_read = 1;
                    ret |= 1;
                }
                break;
            case REG_STATUS + 1:
                ret = (mystique->status >> 8) & 0xff;
                break;
            case REG_STATUS + 2:
                mystique_dma_poll(mystique);
                ret = (mystique->status >> 16) & 0xff;
                if (mystique->busy || ((mystique->blitter_submit_refcount + mystique->blitter_submit_dma_refcount) != mystique->blitter_complete_refcount) || !FIFO_EMPTY
                || mystique->dma.state != MGA_DMA_STATE_IDLE || mystique->softrap_pending || mystique->endprdmasts_pending)
                    ret |= (STATUS_DWGENGSTS >> 16);
                break;
            case REG_STATUS + 3:
                ret = (mystique->status >> 24) & 0xff;
                break;

            case REG_IEN:
                ret = mystique->ien & 0x65;
                break;
            case REG_IEN + 1:
            case REG_IEN + 2:
            case REG_IEN + 3:
                ret = 0;
                break;

            case REG_OPMODE:
                ret = mystique->dmamod << 2;
                break;
            case REG_OPMODE + 1:
                ret = mystique->dmadatasiz;
                break;
            case REG_OPMODE + 2:
                ret = mystique->dirdatasiz;
                break;
            case REG_OPMODE + 3:
                ret = 0;
                break;

            case REG_PRIMADDRESS:
                mystique_dma_poll(mystique);
                fallthrough;
            case REG_PRIMADDRESS + 1:
            case REG_PRIMADDRESS + 2:
            case REG_PRIMADDRESS + 3:
                if (mystique->type == MGA_G200) {
                    READ8(addr, mystique_g200_primaddress(mystique));
                } else {
                    READ8(addr, mystique->dma.primaddress);
                }
                break;
            case REG_PRIMEND:
            case REG_PRIMEND + 1:
            case REG_PRIMEND + 2:
            case REG_PRIMEND + 3:
                READ8(addr, mystique->dma.primend);
                break;

            case REG_SECADDRESS:
            case REG_SECADDRESS + 1:
            case REG_SECADDRESS + 2:
            case REG_SECADDRESS + 3:
                READ8(addr, mystique->dma.secaddress);
                break;

            case REG_VCOUNT:
            case REG_VCOUNT + 1:
            case REG_VCOUNT + 2:
            case REG_VCOUNT + 3:
                READ8(addr, mystique_vcount(mystique));
                break;

            case REG_ATTR_IDX:
                ret = mystique_mmio_in(mystique, 0x3c0);
                break;
            case REG_ATTR_DATA:
                ret = mystique_mmio_in(mystique, 0x3c1);
                break;

            case REG_INSTS0:
                ret = mystique_mmio_in(mystique, 0x3c2);
                break;

            case REG_SEQ_IDX:
                ret = mystique_mmio_in(mystique, 0x3c4);
                break;
            case REG_SEQ_DATA:
                ret = mystique_mmio_in(mystique, 0x3c5);
                break;

            case REG_MISCREAD:
                ret = svga_in(0x3cc, svga);
                break;

            case REG_GCTL_IDX:
                ret = mystique_mmio_in(mystique, 0x3ce);
                break;
            case REG_GCTL_DATA:
                ret = mystique_mmio_in(mystique, 0x3cf);
                break;

            case REG_CRTC_IDX:
                ret = mystique_mmio_in(mystique, 0x3d4);
                break;
            case REG_CRTC_DATA:
                ret = mystique_mmio_in(mystique, 0x3d5);
                break;

            case REG_INSTS1:
                ret = mystique_mmio_in(mystique, 0x3da);
                break;

            case REG_CRTCEXT_IDX:
                ret = mystique_mmio_in(mystique, 0x3de);
                break;
            case REG_CRTCEXT_DATA:
                ret = mystique_mmio_in(mystique, 0x3df);
                break;

            case REG_PALWTADD:
                ret = mystique_mmio_in(mystique, 0x3c8);
                break;
            case REG_PALDATA:
                ret = mystique_mmio_in(mystique, 0x3c9);
                break;
            case REG_PIXRDMSK:
                ret = mystique_mmio_in(mystique, 0x3c6);
                break;
            case REG_PALRDADD:
                ret = mystique_mmio_in(mystique, 0x3c7);
                break;

            case REG_X_DATAREG:
                ret = mystique_read_xreg(mystique, mystique->xreg_idx);
                break;

            case 0x1c40:
            case 0x1c41:
            case 0x1c42:
            case 0x1c43:
            case 0x1d44:
            case 0x1d45:
            case 0x1d46:
            case 0x1d47:
            case 0x1e50:
            case 0x1e51:
            case 0x1e52:
            case 0x1e53:
                break;

            case REG_ICLEAR:
            case REG_ICLEAR + 1:
            case REG_ICLEAR + 2:
            case REG_ICLEAR + 3:
                /* Write-only, reads as 0 on a real MGA-2164W. msi95.dll reads it and
                   writes the value back with bit 2 cleared: reading FFh made that
                   write clear the vertical line and soft trap pending bits. */
                ret = 0x00;
                break;

            case 0x2c30:
            case 0x2c31:
            case 0x2c32:
            case 0x2c33:
            case 0x3e08:
                break;

            case 0x3c08:
            case 0x3c09:
            case 0x3c0b:
                break;

            default:
                if ((addr & 0x3fff) >= 0x2c00 && (addr & 0x3fff) < 0x2c40)
                    break;
                if ((addr & 0x3fff) >= 0x3e00)
                    break;
                break;
        }

    return ret;
}

/* YDST as a signed number: ydst<21:0>, a line in units the pitch gives, not a
   16-bit one. Matrox's NT 3.5x/4.0 MGA.DLL writes the line of its off-screen
   brush cache for a 32-pixel pitch (A000h and up at 1280x1024 on 2 MB); taken
   as 16 bits it was negative (upstream PR 10114, there for its Impression). */
static int32_t
mga_ydst(const mystique_t *mystique)
{
    return (int32_t) ((uint32_t) mystique->dwgreg.ydst << 10) >> 10;
}

static void
mystique_accel_ctrl_write_b(uint32_t addr, uint8_t val, void *priv)
{
    mystique_t *mystique   = (mystique_t *) priv;
    int         start_blit = 0;

    if (mystique_g200_accel_write_b(mystique, addr, val))
        return;

    if ((addr & 0x300) == 0x100) {
        addr &= ~0x100;
        start_blit = 1;
    }

    /* Beige: the G200's texture and specular registers */
    if (mystique->type == MGA_G200) {
        const uint32_t reg = addr & 0x3ffc;
        uint32_t      *var = NULL;

        if (reg == REG_TEXTRANSHIGH)
            var = &mystique->dwgreg.textranshigh;
        else if (reg == REG_TEXCTL2)
            var = &mystique->dwgreg.texctl2;
        else if (reg == REG_TEXBORDERCOL)
            var = &mystique->dwgreg.texbordercol;
        else if ((reg >= REG_TEXORG1) && (reg < (REG_TEXORG1 + 16)))
            var = &mystique->dwgreg.texorg_map[(reg - REG_TEXORG1) >> 2];
        else if ((reg >= REG_SPECRSTART) && (reg < REG_TEXORG1))
            var = &mystique->dwgreg.spec[(reg - REG_SPECRSTART) >> 2];
        if (var)
            WRITE8(addr, *var, val);
    }

    switch (addr & 0x3fff) {
        case REG_MACCESS:
        case REG_MACCESS + 1:
        case REG_MACCESS + 2:
        case REG_MACCESS + 3:
            WRITE8(addr, mystique->maccess, val);
            mystique->dwgreg.dither = mystique->maccess >> 30;
            if (mystique->type < MGA_2164W)
                mystique->maccess &= ~MACCESS_ZWIDTH;
            else
                mystique->dwgreg.z_base = mystique->dwgreg.ydstorg * ((mystique->maccess & MACCESS_ZWIDTH) ? 4 : 2) + mystique->dwgreg.zorg;
            break;

        case REG_MCTLWTST:
        case REG_MCTLWTST + 1:
        case REG_MCTLWTST + 2:
        case REG_MCTLWTST + 3:
            WRITE8(addr, mystique->mctlwtst, val);
            break;

        case REG_PAT0:
        case REG_PAT0 + 1:
        case REG_PAT0 + 2:
        case REG_PAT0 + 3:
        case REG_PAT1:
        case REG_PAT1 + 1:
        case REG_PAT1 + 2:
        case REG_PAT1 + 3:
            for (uint8_t x = 0; x < 8; x++)
                mystique->dwgreg.pattern[addr & 7][x] = mystique->dwgreg.pattern[addr & 7][x + 8] = val & (1 << (7 - x));
            break;

        case REG_XYSTRT:
        case REG_XYSTRT + 1:
            WRITE8(addr & 1, mystique->dwgreg.ar[5], val);
            if (mystique->dwgreg.ar[5] & 0x8000)
                mystique->dwgreg.ar[5] |= 0xffff8000;
            else
                mystique->dwgreg.ar[5] &= ~0xffff8000;
            WRITE8(addr & 1, mystique->dwgreg.xdst, val);
            break;
        case REG_XYSTRT + 2:
        case REG_XYSTRT + 3:
            WRITE8(addr & 1, mystique->dwgreg.ar[6], val);
            if (mystique->dwgreg.ar[6] & 0x8000)
                mystique->dwgreg.ar[6] |= 0xffff8000;
            else
                mystique->dwgreg.ar[6] &= ~0xffff8000;
            WRITE8(addr & 1, mystique->dwgreg.ydst, val);
            mystique->dwgreg.ydst     = (int16_t) mystique->dwgreg.ydst;
            mystique->dwgreg.ydst_lin = (mga_ydst(mystique) * (int32_t) (mystique->dwgreg.pitch & PITCH_MASK)) + mystique->dwgreg.ydstorg;
            break;

        case REG_XYEND:
        case REG_XYEND + 1:
            WRITE8(addr & 1, mystique->dwgreg.ar[0], val);
            if (mystique->dwgreg.ar[0] & 0x8000)
                mystique->dwgreg.ar[0] |= 0xffff8000;
            else
                mystique->dwgreg.ar[0] &= ~0xffff8000;
            break;
        case REG_XYEND + 2:
        case REG_XYEND + 3:
            WRITE8(addr & 1, mystique->dwgreg.ar[2], val);
            if (mystique->dwgreg.ar[2] & 0x8000)
                mystique->dwgreg.ar[2] |= 0xffff8000;
            else
                mystique->dwgreg.ar[2] &= ~0xffff8000;
            break;

        case REG_SGN:
            mystique->dwgreg.sgn.sdydxl   = val & SGN_SDYDXL;
            mystique->dwgreg.sgn.scanleft = val & SGN_SCANLEFT;
            mystique->dwgreg.sgn.sdxl     = val & SGN_SDXL;
            mystique->dwgreg.sgn.sdy      = val & SGN_SDY;
            mystique->dwgreg.sgn.sdxr     = val & SGN_SDXR;
            break;
        case REG_SGN + 1:
        case REG_SGN + 2:
        case REG_SGN + 3:
            break;

        case REG_LEN:
        case REG_LEN + 1:
            WRITE8(addr, mystique->dwgreg.length, val);
            break;
        case REG_LEN + 2:
            break;
        case REG_LEN + 3:
            mystique->dwgreg.beta = val >> 4;
            if (!mystique->dwgreg.beta)
                mystique->dwgreg.beta = 16;
            break;

        case REG_CXBNDRY:
        case REG_CXBNDRY + 1:
            WRITE8(addr, mystique->dwgreg.cxleft, val);
            break;
        case REG_CXBNDRY + 2:
        case REG_CXBNDRY + 3:
            WRITE8(addr & 1, mystique->dwgreg.cxright, val);
            break;
        case REG_FXBNDRY:
        case REG_FXBNDRY + 1:
            WRITE8(addr, mystique->dwgreg.fxleft, val);
            break;
        case REG_FXBNDRY + 2:
        case REG_FXBNDRY + 3:
            WRITE8(addr & 1, mystique->dwgreg.fxright, val);
            break;

        case REG_YDSTLEN:
        case REG_YDSTLEN + 1:
            WRITE8(addr, mystique->dwgreg.length, val);
#if 0
            pclog("Write YDSTLEN+%i %i\n", addr&1, mystique->dwgreg.length);
#endif
            break;
        case REG_YDSTLEN + 2:
            mystique->dwgreg.ydst = (mystique->dwgreg.ydst & ~0xff) | val;
            if (mystique->dwgreg.pitch & PITCH_YLIN)
                mystique->dwgreg.ydst_lin = (mystique->dwgreg.ydst << 5) + mystique->dwgreg.ydstorg;
            else {
                mystique->dwgreg.ydst_lin = (mga_ydst(mystique) * (int32_t) (mystique->dwgreg.pitch & PITCH_MASK)) + mystique->dwgreg.ydstorg;
                mystique->dwgreg.selline  = val & 7;
            }
            break;
        case REG_YDSTLEN + 3:
            mystique->dwgreg.ydst = (mystique->dwgreg.ydst & 0xff) | (((int32_t) (int8_t) val) << 8);
            if (mystique->dwgreg.pitch & PITCH_YLIN)
                mystique->dwgreg.ydst_lin = (mystique->dwgreg.ydst << 5) + mystique->dwgreg.ydstorg;
            else
                mystique->dwgreg.ydst_lin = (mga_ydst(mystique) * (int32_t) (mystique->dwgreg.pitch & PITCH_MASK)) + mystique->dwgreg.ydstorg;
            break;

        case REG_XDST:
        case REG_XDST + 1:
            WRITE8(addr & 1, mystique->dwgreg.xdst, val);
            break;
        case REG_XDST + 2:
        case REG_XDST + 3:
            break;

        case REG_YDSTORG:
        case REG_YDSTORG + 1:
        case REG_YDSTORG + 2:
        case REG_YDSTORG + 3:
            WRITE8(addr, mystique->dwgreg.ydstorg, val);
            mystique->dwgreg.z_base = mystique->dwgreg.ydstorg * ((mystique->maccess & MACCESS_ZWIDTH) ? 4 : 2) + mystique->dwgreg.zorg;
            break;
        case REG_YTOP:
        case REG_YTOP + 1:
        case REG_YTOP + 2:
        case REG_YTOP + 3:
            WRITE8(addr, mystique->dwgreg.ytop, val);
            break;
        case REG_YBOT:
        case REG_YBOT + 1:
        case REG_YBOT + 2:
        case REG_YBOT + 3:
            WRITE8(addr, mystique->dwgreg.ybot, val);
            break;

        case REG_CXLEFT:
        case REG_CXLEFT + 1:
            WRITE8(addr, mystique->dwgreg.cxleft, val);
            break;
        case REG_CXLEFT + 2:
        case REG_CXLEFT + 3:
            break;
        case REG_CXRIGHT:
        case REG_CXRIGHT + 1:
            WRITE8(addr, mystique->dwgreg.cxright, val);
            break;
        case REG_CXRIGHT + 2:
        case REG_CXRIGHT + 3:
            break;

        case REG_FXLEFT:
        case REG_FXLEFT + 1:
            WRITE8(addr, mystique->dwgreg.fxleft, val);
            break;
        case REG_FXLEFT + 2:
        case REG_FXLEFT + 3:
            break;
        case REG_FXRIGHT:
        case REG_FXRIGHT + 1:
            WRITE8(addr, mystique->dwgreg.fxright, val);
            break;
        case REG_FXRIGHT + 2:
        case REG_FXRIGHT + 3:
            break;

        case REG_SECADDRESS:
        case REG_SECADDRESS + 1:
        case REG_SECADDRESS + 2:
        case REG_SECADDRESS + 3:
            WRITE8(addr, mystique->dma.secaddress, val);
            mystique->dma.sec_state = 0;
            break;

        case REG_TMR0:
        case REG_TMR0 + 1:
        case REG_TMR0 + 2:
        case REG_TMR0 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[0], val);
            break;
        case REG_TMR1:
        case REG_TMR1 + 1:
        case REG_TMR1 + 2:
        case REG_TMR1 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[1], val);
            break;
        case REG_TMR2:
        case REG_TMR2 + 1:
        case REG_TMR2 + 2:
        case REG_TMR2 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[2], val);
            break;
        case REG_TMR3:
        case REG_TMR3 + 1:
        case REG_TMR3 + 2:
        case REG_TMR3 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[3], val);
            break;
        case REG_TMR4:
        case REG_TMR4 + 1:
        case REG_TMR4 + 2:
        case REG_TMR4 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[4], val);
            break;
        case REG_TMR5:
        case REG_TMR5 + 1:
        case REG_TMR5 + 2:
        case REG_TMR5 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[5], val);
            break;
        case REG_TMR6:
        case REG_TMR6 + 1:
        case REG_TMR6 + 2:
        case REG_TMR6 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[6], val);
            break;
        case REG_TMR7:
        case REG_TMR7 + 1:
        case REG_TMR7 + 2:
        case REG_TMR7 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[7], val);
            break;
        case REG_TMR8:
        case REG_TMR8 + 1:
        case REG_TMR8 + 2:
        case REG_TMR8 + 3:
            WRITE8(addr, mystique->dwgreg.tmr[8], val);
            break;

        case REG_TEXORG:
        case REG_TEXORG + 1:
        case REG_TEXORG + 2:
        case REG_TEXORG + 3:
            WRITE8(addr, mystique->dwgreg.texorg, val);
            break;
        case REG_TEXWIDTH:
        case REG_TEXWIDTH + 1:
        case REG_TEXWIDTH + 2:
        case REG_TEXWIDTH + 3:
            WRITE8(addr, mystique->dwgreg.texwidth, val);
            break;
        case REG_TEXHEIGHT:
        case REG_TEXHEIGHT + 1:
        case REG_TEXHEIGHT + 2:
        case REG_TEXHEIGHT + 3:
            WRITE8(addr, mystique->dwgreg.texheight, val);
            break;
        case REG_TEXCTL:
        case REG_TEXCTL + 1:
        case REG_TEXCTL + 2:
        case REG_TEXCTL + 3:
            WRITE8(addr, mystique->dwgreg.texctl, val);
            mystique->dwgreg.ta_key  = (mystique->dwgreg.texctl & TEXCTL_TAKEY) ? 1 : 0;
            mystique->dwgreg.ta_mask = (mystique->dwgreg.texctl & TEXCTL_TAMASK) ? 1 : 0;
            break;
        case REG_TEXTRANS:
        case REG_TEXTRANS + 1:
        case REG_TEXTRANS + 2:
        case REG_TEXTRANS + 3:
            WRITE8(addr, mystique->dwgreg.textrans, val);
            break;

        case 0x1c18:
        case 0x1c19:
        case 0x1c1a:
        case 0x1c1b:
        case 0x1c28:
        case 0x1c29:
        case 0x1c2a:
        case 0x1c2b:
        case 0x1c2c:
        case 0x1c2d:
        case 0x1c2e:
        case 0x1c2f:
        case 0x1cc4:
        case 0x1cc5:
        case 0x1cc6:
        case 0x1cc7:
        case 0x1cd4:
        case 0x1cd5:
        case 0x1cd6:
        case 0x1cd7:
        case 0x1ce4:
        case 0x1ce5:
        case 0x1ce6:
        case 0x1ce7:
        case 0x1cf4:
        case 0x1cf5:
        case 0x1cf6:
        case 0x1cf7:
            break;

        case REG_OPMODE:
            mystique->dwgreg.dmamod   = (val >> 2) & 3;
            mystique->dma.iload_state = 0;
            break;

        default:
            if ((addr & 0x3fff) >= 0x2c4c && (addr & 0x3fff) <= 0x2cff)
                break;
            break;
    }

    if (start_blit)
        mystique_start_blit(mystique);
}

static void
mystique_ctrl_write_b(uint32_t addr, uint8_t val, void *priv)
{
    mystique_t *mystique  = (mystique_t *) priv;
    svga_t     *svga      = &mystique->svga;
    uint8_t     addr_0x0f = 0;
    uint16_t    addr_0x03 = 0;
    int         rs2 = 0;
    int         rs3 = 0;

    /* Beige: the G100/G200 video-in port and CODEC interface */
    if (mystique->vin && ((addr & 0x3fff) >= 0x3e00) && ((addr & 0x3fff) < 0x3e60)) {
        mga_vin_write(mystique->vin, addr, val);
        return;
    }

    if ((mystique->type == MGA_2064W || mystique->type == MGA_2164W) && (addr & 0x3e00) == 0x3c00) {
        /*RAMDAC*/
        addr_0x0f = addr & 0x0f;

        if ((addr & 3) == 0)
            addr_0x03 = 0x3c8;
        else if ((addr & 3) == 1)
            addr_0x03 = 0x3c9;
        else if ((addr & 3) == 2)
            addr_0x03 = 0x3c6;
        else if ((addr & 3) == 3)
            addr_0x03 = 0x3c7;

        if ((addr_0x0f >= 0x04) && (addr_0x0f <= 0x07)) {
            rs2 = 1;
            rs3 = 0;
        } else if ((addr_0x0f >= 0x08) && (addr_0x0f <= 0x0b)) {
            rs2 = 0;
            rs3 = 1;
        } else if ((addr_0x0f >= 0x0c) && (addr_0x0f <= 0x0f)) {
            rs2 = 1;
            rs3 = 1;
        }

        if (mystique->core)
            mystique_core_tvp_out(mystique, addr_0x03, rs2, rs3, val);
        else
            tvp3026_ramdac_out(addr_0x03, rs2, rs3, val, svga->ramdac, svga);
        return;
    }

    if ((addr & 0x3fff) < 0x1c00) {
        mystique_iload_write_b(addr, val, priv);
        return;
    }
    if ((addr & 0x3e00) == 0x1c00 || (addr & 0x3e00) == 0x2c00) {
        if (mystique_starts_blit(mystique, addr))
            mystique->blitter_submit_refcount++;
        mystique_queue(mystique, addr & 0x3fff, val, FIFO_WRITE_CTRL_BYTE);
        return;
    }

    if ((mystique->type == MGA_G200) && mystique_g200_ctrl_write_b(mystique, addr, val))
        return;

    switch (addr & 0x3fff) {
        case REG_ICLEAR:
            if (val & ICLEAR_SOFTRAPICLR) {
                //pclog("softrapiclr\n");
                mystique->status &= ~STATUS_SOFTRAPEN;
                mystique_update_irqs(mystique);
            }
            if (val & ICLEAR_VLINEICLR) {
                mystique->status &= ~STATUS_VLINEPEN;
                mystique_update_irqs(mystique);
            }
            break;
        case REG_ICLEAR + 1:
        case REG_ICLEAR + 2:
        case REG_ICLEAR + 3:
            break;

        case REG_IEN:
            mystique->ien = val & 0x65;
            break;
        case REG_IEN + 1:
        case REG_IEN + 2:
        case REG_IEN + 3:
            break;

        case REG_OPMODE:
            thread_wait_mutex(mystique->dma.lock);
            mystique->dma.state = MGA_DMA_STATE_IDLE; /* Interrupt DMA. */
            thread_release_mutex(mystique->dma.lock);
            mystique->dmamod = (val >> 2) & 3;
            mystique_queue(mystique, addr & 0x3fff, val, FIFO_WRITE_CTRL_BYTE);
            break;
        case REG_OPMODE + 1:
            mystique->dmadatasiz = val & 3;
            break;
        case REG_OPMODE + 2:
            mystique->dirdatasiz = val & 3;
            break;
        case REG_OPMODE + 3:
            break;

        case REG_PRIMADDRESS:
        case REG_PRIMADDRESS + 1:
        case REG_PRIMADDRESS + 2:
        case REG_PRIMADDRESS + 3:
            thread_wait_mutex(mystique->dma.lock);
            WRITE8(addr, mystique->dma.primaddress, val);
            mystique->dma.pri_state = 0;
            if (mystique->dma.state == MGA_DMA_STATE_IDLE && !(mystique->softrap_pending || mystique->endprdmasts_pending || !mystique->softrap_status_read)) {
                mystique->dma.words_expected = 0;
            }
            mystique->dma.state = MGA_DMA_STATE_IDLE;
            atomic_store(&mystique->g200.draw_pos, atomic_load(&mystique->dma.primaddress));
            thread_release_mutex(mystique->dma.lock);
            break;

        case REG_DMAMAP:
        case REG_DMAMAP + 0x1:
        case REG_DMAMAP + 0x2:
        case REG_DMAMAP + 0x3:
        case REG_DMAMAP + 0x4:
        case REG_DMAMAP + 0x5:
        case REG_DMAMAP + 0x6:
        case REG_DMAMAP + 0x7:
        case REG_DMAMAP + 0x8:
        case REG_DMAMAP + 0x9:
        case REG_DMAMAP + 0xa:
        case REG_DMAMAP + 0xb:
        case REG_DMAMAP + 0xc:
        case REG_DMAMAP + 0xd:
        case REG_DMAMAP + 0xe:
        case REG_DMAMAP + 0xf:
            mystique->dmamap[addr & 0xf] = val;
            break;

        case REG_RST:
        case REG_RST + 1:
        case REG_RST + 2:
        case REG_RST + 3:
            wait_fifo_idle(mystique);
            mystique_g200_org_undo(mystique);
            mystique->busy                        = 0;
            mystique->blitter_submit_refcount     = 0;
            mystique->blitter_submit_dma_refcount = 0;
            mystique->blitter_complete_refcount   = 0;
            mystique->dwgreg.iload_rem_count      = 0;
            mystique->status                      = STATUS_ENDPRDMASTS;
            thread_wait_mutex(mystique->dma.lock);
            mystique->dma.pri_state               = 0;
            mystique->dma.sec_state               = 0;
            mystique->dma.state                   = MGA_DMA_STATE_IDLE;
            mystique->dma.words_expected          = 0;
            thread_release_mutex(mystique->dma.lock);
            break;

        case REG_ATTR_IDX:
            mystique_mmio_out(mystique, 0x3c0, val);
            break;
        case REG_ATTR_DATA:
            mystique_mmio_out(mystique, 0x3c1, val);
            break;

        case REG_MISC:
            mystique_mmio_out(mystique, 0x3c2, val);
            break;

        case REG_SEQ_IDX:
            mystique_mmio_out(mystique, 0x3c4, val);
            break;
        case REG_SEQ_DATA:
            mystique_mmio_out(mystique, 0x3c5, val);
            break;

        case REG_GCTL_IDX:
            mystique_mmio_out(mystique, 0x3ce, val);
            break;
        case REG_GCTL_DATA:
            mystique_mmio_out(mystique, 0x3cf, val);
            break;

        case REG_CRTC_IDX:
            mystique_mmio_out(mystique, 0x3d4, val);
            break;
        case REG_CRTC_DATA:
            mystique_mmio_out(mystique, 0x3d5, val);
            break;

        case REG_CRTCEXT_IDX:
            mystique_mmio_out(mystique, 0x3de, val);
            break;
        case REG_CRTCEXT_DATA:
            mystique_mmio_out(mystique, 0x3df, val);
            break;

        case REG_CACHEFLUSH:
            break;

        case REG_PALWTADD:
            mystique_mmio_out(mystique, 0x3c8, val);
            mystique->xreg_idx = val;
            break;
        case REG_PALDATA:
            mystique_mmio_out(mystique, 0x3c9, val);
            break;
        case REG_PIXRDMSK:
            mystique_mmio_out(mystique, 0x3c6, val);
            break;
        case REG_PALRDADD:
            mystique_mmio_out(mystique, 0x3c7, val);
            break;

        case REG_X_DATAREG:
            mystique_write_xreg(mystique, mystique->xreg_idx, val);
            break;

        case REG_CURPOSX:
        case REG_CURPOSX + 1:
            WRITE8(addr, mystique->cursor.pos_x, val);
            svga->hwcursor.x = mystique->cursor.pos_x - 64;
            break;
        case REG_CURPOSY:
        case REG_CURPOSY + 1:
            WRITE8(addr & 1, mystique->cursor.pos_y, val);
            svga->hwcursor.y = mystique->cursor.pos_y - 64;
            break;

        case 0x1e50:
        case 0x1e51:
        case 0x1e52:
        case 0x1e53:
        case 0x3c0b:
        case 0x3e02:
        case 0x3e08:
            break;

        default:
            if ((addr & 0x3fff) >= 0x2c4c && (addr & 0x3fff) <= 0x2cff)
                break;
            if ((addr & 0x3fff) >= 0x3e00)
                break;
            break;
    }
}

static uint32_t
mystique_ctrl_read_l(uint32_t addr, void *priv)
{
    uint32_t ret;

    if ((addr & 0x3fff) < 0x1c00)
        return mystique_iload_read_l(addr, priv);

    /* Beige: in one go, as the list's reader moves it meanwhile. */
    if ((((mystique_t *) priv)->type == MGA_G200) && ((addr & 0x3fff) == REG_PRIMADDRESS)) {
        mystique_dma_poll((mystique_t *) priv);
        return mystique_g200_primaddress((mystique_t *) priv);
    }

    ret = mystique_ctrl_read_b(addr, priv);
    ret |= mystique_ctrl_read_b(addr + 1, priv) << 8;
    ret |= mystique_ctrl_read_b(addr + 2, priv) << 16;
    ret |= mystique_ctrl_read_b(addr + 3, priv) << 24;

    return ret;
}

static void
mystique_accel_ctrl_write_l(uint32_t addr, uint32_t val, void *priv)
{
    mystique_t *mystique   = (mystique_t *) priv;
    int         start_blit = 0;

    /* Beige: BEIGE_MGA_TRACE_REGS=<n> logs the next n drawing register writes. */
    {
        static int trace = -1;

        if (trace < 0) {
            const char *e = getenv("BEIGE_MGA_TRACE_REGS");

            trace = e ? atoi(e) : 0;
        }
        if (trace > 0) {
            trace--;
            pclog("MGA reg: %04X = %08X%s\n", addr & 0x3fff, val, mystique->busy ? " (busy)" : "");
        }
    }

    if (mystique->type == MGA_G200)
        mystique_warp_log("R %04X %08X\n", addr & 0x3fff, val);

    if (mystique_g200_warp_reg(mystique, addr)) {
        for (int i = 0; i < 4; i++)
            mystique_g200_accel_write_b(mystique, addr + i, (val >> (i << 3)) & 0xff);
        return;
    }

    if ((addr & 0x300) == 0x100) {
        addr &= ~0x100;
        start_blit = 1;
    }

    switch (addr & 0x3ffc) {
        case REG_DWGCTL:
            mystique->dwgreg.dwgctrl = val;

            if (val & DWGCTRL_SOLID) {
                for (uint8_t y = 0; y < 8; y++) {
                    for (uint8_t x = 0; x < 16; x++)
                        mystique->dwgreg.pattern[y][x] = 1;
                }
                mystique->dwgreg.src[0] = 0xffffffff;
                mystique->dwgreg.src[1] = 0xffffffff;
                mystique->dwgreg.src[2] = 0xffffffff;
                mystique->dwgreg.src[3] = 0xffffffff;
            }
            if (val & DWGCTRL_ARZERO) {
                mystique->dwgreg.ar[0] = 0;
                mystique->dwgreg.ar[1] = 0;
                mystique->dwgreg.ar[2] = 0;
                mystique->dwgreg.ar[4] = 0;
                mystique->dwgreg.ar[5] = 0;
                mystique->dwgreg.ar[6] = 0;
            }
            if (val & DWGCTRL_SGNZERO) {
                mystique->dwgreg.sgn.sdydxl   = 0;
                mystique->dwgreg.sgn.scanleft = 0;
                mystique->dwgreg.sgn.sdxl     = 0;
                mystique->dwgreg.sgn.sdy      = 0;
                mystique->dwgreg.sgn.sdxr     = 0;
            }
            if (val & DWGCTRL_SHTZERO) {
                mystique->dwgreg.funcnt   = 0;
                mystique->dwgreg.stylelen = 0;
                mystique->dwgreg.xoff     = 0;
                mystique->dwgreg.yoff     = 0;
            }
            break;

        case REG_ZORG:
            mystique->dwgreg.zorg   = val;
            mystique->dwgreg.z_base = mystique->dwgreg.ydstorg * ((mystique->maccess & MACCESS_ZWIDTH) ? 4 : 2) + mystique->dwgreg.zorg;
            break;

        case REG_PLNWT:
            mystique->dwgreg.plnwt = val;
            break;

        case REG_SHIFT:
            mystique->dwgreg.funcnt   = val & 0x7f;
            mystique->dwgreg.xoff     = val & 7;
            mystique->dwgreg.yoff     = (val >> 4) & 7;
            mystique->dwgreg.stylelen = (val >> 16) & 0x7f;
            break;

        case REG_PITCH:
            mystique->dwgreg.pitch = val & 0xffff;
            if (mystique->dwgreg.pitch & PITCH_YLIN)
                mystique->dwgreg.ydst_lin = (mystique->dwgreg.ydst << 5) + mystique->dwgreg.ydstorg;
            else
                mystique->dwgreg.ydst_lin = (mga_ydst(mystique) * (int32_t) (mystique->dwgreg.pitch & PITCH_MASK)) + mystique->dwgreg.ydstorg;
            break;

        case REG_YDST:
            mystique->dwgreg.ydst = val & 0x3fffff;
            if (mystique->dwgreg.pitch & PITCH_YLIN) {
                mystique->dwgreg.ydst_lin = (mystique->dwgreg.ydst << 5) + mystique->dwgreg.ydstorg;
                mystique->dwgreg.selline  = val >> 29;
            } else {
                mystique->dwgreg.ydst_lin = (mga_ydst(mystique) * (int32_t) (mystique->dwgreg.pitch & PITCH_MASK)) + mystique->dwgreg.ydstorg;
                mystique->dwgreg.selline  = val & 7;
            }
            break;
        case REG_BCOL:
            mystique->dwgreg.bcol = val;
            break;
        case REG_FCOL:
            mystique->dwgreg.fcol = val;
            break;

        case REG_SRC0:
            {
                mystique->dwgreg.src[0] = val;
                for (uint8_t y = 0; y < 2; y++) {
                    for (uint8_t x = 0; x < 16; x++) {
                        mystique->dwgreg.pattern[y][x] = val & (1 << (x + (y * 16)));
                    }
                }
#if 0
                pclog("SRC0 = 0x%08X\n", val);
#endif
                if (mystique->busy && (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) == DWGCTRL_OPCODE_ILOAD)
                    blit_iload_write(mystique, mystique->dwgreg.src[0], 32);
            }
            break;
        case REG_SRC1:
            {
                mystique->dwgreg.src[1] = val;
                for (uint8_t y = 2; y < 4; y++) {
                    for (uint8_t x = 0; x < 16; x++) {
                        mystique->dwgreg.pattern[y][x] = val & (1 << (x + ((y - 2) * 16)));
                    }
                }
#if 0
                pclog("SRC1 = 0x%08X\n", val);
#endif
                if (mystique->busy && (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) == DWGCTRL_OPCODE_ILOAD)
                    blit_iload_write(mystique, mystique->dwgreg.src[1], 32);
            }
            break;
        case REG_SRC2:
            {
                mystique->dwgreg.src[2] = val;
                for (uint8_t y = 4; y < 6; y++) {
                    for (uint8_t x = 0; x < 16; x++) {
                        mystique->dwgreg.pattern[y][x] = val & (1 << (x + ((y - 4) * 16)));
                    }
                }
#if 0
                pclog("SRC2 = 0x%08X\n", val);
#endif
                if (mystique->busy && (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) == DWGCTRL_OPCODE_ILOAD)
                    blit_iload_write(mystique, mystique->dwgreg.src[2], 32);
                break;
            }
        case REG_SRC3:
            {
                mystique->dwgreg.src[3] = val;
                for (uint8_t y = 6; y < 8; y++) {
                    for (uint8_t x = 0; x < 16; x++) {
                        mystique->dwgreg.pattern[y][x] = val & (1 << (x + ((y - 6) * 16)));
                    }
                }
#if 0
                pclog("SRC3 = 0x%08X\n", val);
#endif
                if (mystique->busy && (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) == DWGCTRL_OPCODE_ILOAD)
                    blit_iload_write(mystique, mystique->dwgreg.src[3], 32);
                break;
            }

        case REG_DMAPAD:
            if (mystique->busy && (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) == DWGCTRL_OPCODE_ILOAD)
                blit_iload_write(mystique, val, 32);
            break;

        case REG_AR0:
            mystique->dwgreg.ar[0] = val;
            break;
        case REG_AR1:
            mystique->dwgreg.ar[1] = val;
            break;
        case REG_AR2:
            mystique->dwgreg.ar[2] = val;
            break;
        case REG_AR3:
            mystique->dwgreg.ar[3] = val;
            break;
        case REG_AR4:
            mystique->dwgreg.ar[4] = val;
            break;
        case REG_AR5:
            mystique->dwgreg.ar[5] = val;
            break;
        case REG_AR6:
            mystique->dwgreg.ar[6] = val;
            break;

        case REG_DR0_Z32LSB:
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFFFFF) | val;
            mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
            break;

        case REG_DR0_Z32MSB:
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & 0xFFFFFFFF) | ((val & 0xFFFFull) << 32ull);
            mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
            break;

        case REG_DR2_Z32LSB:
            mystique->dwgreg.extended_dr[2] = (mystique->dwgreg.extended_dr[2] & ~0xFFFFFFFF) | val;
            mystique->dwgreg.dr[2] = (mystique->dwgreg.extended_dr[2] >> 16) & 0xFFFFFFFF;
            break;

        case REG_DR2_Z32MSB:
            mystique->dwgreg.extended_dr[2] = (mystique->dwgreg.extended_dr[2] & 0xFFFFFFFF) | ((val & 0xFFFFull) << 32ull);
            mystique->dwgreg.dr[2] = (mystique->dwgreg.extended_dr[2] >> 16) & 0xFFFFFFFF;
            break;

        case REG_DR3_Z32LSB:
            mystique->dwgreg.extended_dr[3] = (mystique->dwgreg.extended_dr[3] & ~0xFFFFFFFF) | val;
            mystique->dwgreg.dr[3] = (mystique->dwgreg.extended_dr[3] >> 16) & 0xFFFFFFFF;
            break;

        case REG_DR3_Z32MSB:
            mystique->dwgreg.extended_dr[3] = (mystique->dwgreg.extended_dr[3] & 0xFFFFFFFF) | ((val & 0xFFFFull) << 32ull);
            mystique->dwgreg.dr[3] = (mystique->dwgreg.extended_dr[3] >> 16) & 0xFFFFFFFF;
            break;

        case REG_DR0:
            mystique->dwgreg.dr[0] = val;
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)val << 16ull);
            break;
        case REG_DR2:
            mystique->dwgreg.dr[2] = val;
            mystique->dwgreg.extended_dr[2] = (mystique->dwgreg.extended_dr[2] & ~0xFFFFull) | ((uint64_t)val << 16ull);
            break;
        case REG_DR3:
            mystique->dwgreg.dr[3] = val;
            mystique->dwgreg.extended_dr[3] = (mystique->dwgreg.extended_dr[3] & ~0xFFFFull) | ((uint64_t)val << 16ull);
            break;
        case REG_DR4:
            mystique->dwgreg.dr[4] = val;
            break;
        case REG_DR6:
            mystique->dwgreg.dr[6] = val;
            break;
        case REG_DR7:
            mystique->dwgreg.dr[7] = val;
            break;
        case REG_DR8:
            mystique->dwgreg.dr[8] = val;
            break;
        case REG_DR10:
            mystique->dwgreg.dr[10] = val;
            break;
        case REG_DR11:
            mystique->dwgreg.dr[11] = val;
            break;
        case REG_DR12:
            mystique->dwgreg.dr[12] = val;
            break;
        case REG_DR14:
            mystique->dwgreg.dr[14] = val;
            break;
        case REG_DR15:
            mystique->dwgreg.dr[15] = val;
            break;

        case REG_SECEND:
            mystique->dma.secend = val;
            if (mystique->dma.state != MGA_DMA_STATE_SEC && (mystique->dma.secaddress & DMA_ADDR_MASK) != (mystique->dma.secend & DMA_ADDR_MASK))
                mystique->dma.state = MGA_DMA_STATE_SEC;
            mystique->g200.warp_new_list = 1;
            if (mystique->type == MGA_G200)
                mystique_g200_primptr_write(mystique, PRIMPTR_PRIMPTREN0);
            break;

        case REG_SOFTRAP:
            if (mystique->type == MGA_G200)
                mystique_g200_primptr_write(mystique, PRIMPTR_PRIMPTREN0);
            mystique->dma.state           = MGA_DMA_STATE_IDLE;
            mystique->dma.pri_state       = 0;
            mystique->dma.words_expected  = 0;
            mystique->endprdmasts_pending = 1;
            mystique->softrap_pending_val = val;
            mystique->softrap_pending     += 1;
            break;

        case REG_ALPHACTRL:
            mystique->dwgreg.alphactrl = val;
            break;

        case REG_ALPHASTART:
            mystique->dwgreg.alphastart = val;
            break;

        case REG_ALPHAXINC:
            mystique->dwgreg.alphaxinc = val;
            break;

        case REG_ALPHAYINC:
            mystique->dwgreg.alphayinc = val;
            break;

        case REG_FOGCOL:
            mystique->dwgreg.fogcol = val;
            break;

        case REG_FOGSTART:
            mystique->dwgreg.fogstart = val;
            break;

        case REG_FOGXINC:
            mystique->dwgreg.fogxinc = val;
            break;

        case REG_FOGYINC:
            mystique->dwgreg.fogyinc = val;
            break;

        case REG_TEXFILTER:
            mystique->dwgreg.texfilter = val;
            break;

        default:
            mystique_accel_ctrl_write_b(addr, val & 0xff, priv);
            mystique_accel_ctrl_write_b(addr + 1, (val >> 8) & 0xff, priv);
            mystique_accel_ctrl_write_b(addr + 2, (val >> 16) & 0xff, priv);
            mystique_accel_ctrl_write_b(addr + 3, (val >> 24) & 0xff, priv);
            break;
    }

    if (start_blit)
        mystique_start_blit(mystique);
}

static void
mystique_ctrl_write_l(uint32_t addr, uint32_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    uint32_t    reg_addr;

    if ((addr & 0x3fff) < 0x1c00) {
        mystique_iload_write_l(addr, val, priv);
        return;
    }

    if ((addr & 0x3e00) == 0x1c00 || (addr & 0x3e00) == 0x2c00) {
        if (mystique_starts_blit(mystique, addr))
            mystique->blitter_submit_refcount++;
        mystique_queue(mystique, addr & 0x3fff, val, FIFO_WRITE_CTRL_LONG);
        return;
    }

    switch (addr & 0x3ffc) {
        case REG_PRIMEND:
            thread_wait_mutex(mystique->dma.lock);
            mystique->dma.primend = val;
            if (mystique->type == MGA_G200)
                mystique_warp_log("PRIMARY %08X-%08X, state %d, softrap %d/%d, end %d, words %d\n", mystique->dma.primaddress, val,
                                  (int) mystique->dma.state, (int) mystique->softrap_pending, (int) mystique->softrap_status_read,
                                  (int) mystique->endprdmasts_pending, (int) mystique->dma.words_expected);
            //pclog("PRIMADDRESS = 0x%08X, PRIMEND = 0x%08X\n", mystique->dma.primaddress, mystique->dma.primend);
            /* Beige: on the G200, bit 0 set keeps the channel stopped while a soft trap waits for
               its interrupt routine, which sets the next PRIMADDRESS. Driver 5.55 adds to its
               next list meanwhile; restarted, the channel read on after the trap, through memory
               that is no list. */
            if ((mystique->type == MGA_G200) && (val & 1) && (mystique->dma.state == MGA_DMA_STATE_IDLE)
                && (mystique->softrap_pending || (mystique->status & STATUS_SOFTRAPEN))) {
                thread_release_mutex(mystique->dma.lock);
                break;
            }
            if (mystique->dma.state == MGA_DMA_STATE_IDLE && (mystique->dma.primaddress & DMA_ADDR_MASK) != (mystique->dma.primend & DMA_ADDR_MASK)) {
                mystique->endprdmasts_pending = 0;
                mystique->status &= ~STATUS_ENDPRDMASTS;

                atomic_store(&mystique->g200.draw_pos, atomic_load(&mystique->dma.primaddress));
                mystique->dma.state     = MGA_DMA_STATE_PRI;
                mystique->dma_poll_progress = mystique->dma_progress;
                mystique->dma_poll_tsc      = tsc;
                mystique->dma_polls         = 0;
                //mystique->dma.pri_state = 0;
                wake_fifo_thread(mystique);
            } else if (((mystique->dma.state == MGA_DMA_STATE_PRI) || ((mystique->dma.state == MGA_DMA_STATE_IDLE) && !(mystique->status & STATUS_ENDPRDMASTS)))
                       && ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK))) {
                /* Beige: the channel is empty once PRIMADDRESS equals PRIMEND, and ENDPRDMASTS
                   is set whenever it is. Matrox's Win98 driver
                   5.55 starts a list at start-up, then stops it by writing PRIMEND = PRIMADDRESS
                   and waits for ENDPRDMASTS. On the chip the list has run by then; here the FIFO
                   thread runs it later (wake timer, host scheduling), and when it had not yet, the
                   list stayed pending, was dropped by the next PRIMADDRESS write with no end
                   status, and the driver waited for ever (busy or single-core host). It writes
                   PRIMADDRESS too, which has already stopped the channel then. */
                mystique->dma.state           = MGA_DMA_STATE_IDLE;
                mystique->dma.pri_state       = 0;
                mystique->dma.words_expected  = 0;
                mystique->endprdmasts_pending = 1;
            }
            /* HACK: For DirectX 9.0b Direct3D testing on Windows 98 SE.

                The 4.12.013 drivers give an out-of-bounds busmastering range when dxdiag enumerates Direct3D, with exactly 16384 bytes of difference.
                Don't attempt busmastering in such cases. This isn't ideal, but there are no more crashes faced in this case. */
            if ((mystique->dma.primend & DMA_ADDR_MASK) < (mystique->dma.primaddress & DMA_ADDR_MASK) && ((mystique->dma.primaddress & DMA_ADDR_MASK) - (mystique->dma.primend & DMA_ADDR_MASK)) == 0x4000)
            {
                mystique->dma.primaddress = mystique->dma.primend;
                mystique->endprdmasts_pending = 1;
                mystique->dma.state = MGA_DMA_STATE_IDLE;
            }
            thread_release_mutex(mystique->dma.lock);
            break;

        case REG_DWG_INDIR_WT:
        case REG_DWG_INDIR_WT + 0x04:
        case REG_DWG_INDIR_WT + 0x08:
        case REG_DWG_INDIR_WT + 0x0c:
        case REG_DWG_INDIR_WT + 0x10:
        case REG_DWG_INDIR_WT + 0x14:
        case REG_DWG_INDIR_WT + 0x18:
        case REG_DWG_INDIR_WT + 0x1c:
        case REG_DWG_INDIR_WT + 0x20:
        case REG_DWG_INDIR_WT + 0x24:
        case REG_DWG_INDIR_WT + 0x28:
        case REG_DWG_INDIR_WT + 0x2c:
        case REG_DWG_INDIR_WT + 0x30:
        case REG_DWG_INDIR_WT + 0x34:
        case REG_DWG_INDIR_WT + 0x38:
        case REG_DWG_INDIR_WT + 0x3c:
            reg_addr = (mystique->dmamap[(addr >> 2) & 0xf] & 0x7f) << 2;
            if (mystique->dmamap[(addr >> 2) & 0xf] & 0x80)
                reg_addr += 0x2c00;
            else
                reg_addr += 0x1c00;

            if (mystique_starts_blit(mystique, reg_addr))
                mystique->blitter_submit_refcount++;

            mystique_queue(mystique, reg_addr, val, FIFO_WRITE_CTRL_LONG);
            break;

        default:
            mystique_ctrl_write_b(addr, val & 0xff, priv);
            mystique_ctrl_write_b(addr + 1, (val >> 8) & 0xff, priv);
            mystique_ctrl_write_b(addr + 2, (val >> 16) & 0xff, priv);
            mystique_ctrl_write_b(addr + 3, (val >> 24) & 0xff, priv);
            break;
    }
}

static uint8_t
mystique_iload_read_b(UNUSED(uint32_t addr), void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    wait_fifo_idle(mystique);

    if (!mystique->busy)
        return 0xff;

    return blit_idump_read(mystique);
}

static uint32_t
mystique_iload_read_l(UNUSED(uint32_t addr), void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    wait_fifo_idle(mystique);

    if (!mystique->busy)
        return 0xffffffff;

    mystique->dwgreg.words++;
    return blit_idump_read(mystique);
}

static void
mystique_iload_write_b(UNUSED(uint32_t addr), UNUSED(uint8_t val), UNUSED(void *priv))
{
    //
}

static void
mystique_iload_write_l(UNUSED(uint32_t addr), uint32_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    mystique_queue(mystique, 0, val, FIFO_WRITE_ILOAD_LONG);
}

static void
mystique_accel_iload_write_l(UNUSED(uint32_t addr), uint32_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    switch (mystique->dwgreg.dmamod) {
        case DMA_MODE_REG:
            if (mystique->dma.iload_state == 0) {
                mystique->dma.iload_header = val;
                mystique->dma.iload_state  = 1;
            } else {
                uint32_t reg_addr = (mystique->dma.iload_header & 0x7f) << 2;
                if (mystique->dma.iload_header & 0x80)
                    reg_addr += 0x2c00;
                else
                    reg_addr += 0x1c00;

                if (mystique_starts_blit(mystique, reg_addr))
                    mystique->blitter_submit_dma_refcount++;
                mystique_accel_ctrl_write_l(reg_addr, val, mystique);

                mystique->dma.iload_header >>= 8;
                mystique->dma.iload_state = (mystique->dma.iload_state == 4) ? 0 : (mystique->dma.iload_state + 1);
            }
            break;

        case DMA_MODE_BLIT:
            if (mystique->busy)
                blit_iload_write(mystique, val, 32);
            break;

        case DMA_MODE_VERTEX: /* Beige: vertices for the WARP engine */
            if (mystique->type == MGA_G200) {
                mystique_warp_log_window(mystique, val);
                mystique_g200_warp_vertices(mystique, &val, 1);
            }
            break;

        default:
#if 0
            pclog("ILOAD write DMAMOD %i\n", mystique->dwgreg.dmamod); */
#endif
            break;
    }
}

/*
 * The drawing engine FIFO holds 32 entries (64 on later chips), so on the
 * chip the host is never far ahead of the engine when it next touches the
 * frame buffer, and drivers rely on that: the Millennium Windows 9x driver
 * composes each icon with the CPU in an off-screen scratch area and queues
 * a blit of it to the screen, then composes the next icon without waiting
 * for that blit. Beige queues far more entries, so let the CPU's own frame
 * buffer accesses wait for the queued commands. A host transfer in progress
 * (ILOAD) waits for the CPU, so it is not waited for.
 */
static void
mystique_cpu_vram_sync(svga_t *svga)
{
    mystique_t *mystique = (mystique_t *) svga->priv;

    if (!FIFO_EMPTY)
        wait_fifo_idle(mystique);
}

static uint8_t
mystique_readb_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_b;

    mystique_cpu_vram_sync(svga);

    if (!svga->fast) {
        if (svga->chain2_read) {
            addr &= ~1;
            addr <<= 2;
        }
    }

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xff;
    if (((const mystique_t *) svga->priv)->gpu) /* Beige: the GPU lane's bytes first */
        mga_gpu_access(((const mystique_t *) svga->priv)->gpu, addr & svga->vram_mask, 0);

    return svga->vram[addr & svga->vram_mask];
}

static uint16_t
mystique_readw_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_w;

    mystique_cpu_vram_sync(svga);

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xffff;
    if (((const mystique_t *) svga->priv)->gpu) /* Beige: the GPU lane's bytes first */
        mga_gpu_access(((const mystique_t *) svga->priv)->gpu, addr & svga->vram_mask, 0);

    return *(uint16_t *) &svga->vram[addr & svga->vram_mask];
}

static uint32_t
mystique_readl_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_l;

    mystique_cpu_vram_sync(svga);

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xffffffff;
    if (((const mystique_t *) svga->priv)->gpu) /* Beige: the GPU lane's bytes first */
        mga_gpu_access(((const mystique_t *) svga->priv)->gpu, addr & svga->vram_mask, 0);

    return *(uint32_t *) &svga->vram[addr & svga->vram_mask];
}

static void
mystique_writeb_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->write_b;

    mystique_cpu_vram_sync(svga);

    if (!svga->fast) {
        if (svga->chain2_write) {
            addr &= ~1;
            addr <<= 2;
        }
    }

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    if (((const mystique_t *) svga->priv)->gpu) /* Beige: the GPU lane's bytes first */
        mga_gpu_access(((const mystique_t *) svga->priv)->gpu, addr & svga->vram_mask, 1);
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
    svga->vram[addr]              = val;
    if (svga->vgacore)
        vgacore_mark(svga, addr);
}

static void
mystique_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->write_w;

    mystique_cpu_vram_sync(svga);

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    if (((const mystique_t *) svga->priv)->gpu) /* Beige: the GPU lane's bytes first */
        mga_gpu_access(((const mystique_t *) svga->priv)->gpu, addr & svga->vram_mask, 1);
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint16_t *) &svga->vram[addr] = val;
    if (svga->vgacore)
        vgacore_mark(svga, addr);
}

static void
mystique_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->write_l;

    mystique_cpu_vram_sync(svga);

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    if (((const mystique_t *) svga->priv)->gpu) /* Beige: the GPU lane's bytes first */
        mga_gpu_access(((const mystique_t *) svga->priv)->gpu, addr & svga->vram_mask, 1);
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint32_t *) &svga->vram[addr] = val;
    if (svga->vgacore)
        vgacore_mark(svga, addr);
}

/* The VGA window. In Power Graphic mode it is a plain view of the frame
   buffer: the graphics controller's bit mask, set/reset and write modes
   only work on it in VGA mode. The old core alone: the new one has ext.direct. */
static uint8_t
mystique_readb(uint32_t addr, void *priv)
{
    svga_t           *svga     = (svga_t *) priv;
    const mystique_t *mystique = (mystique_t *) svga->priv;

    if (!(mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE))
        return svga_read(addr, svga);

    addr = svga_decode_addr(svga, addr, 0);
    if (addr == 0xffffffff)
        return 0xff;

    return mystique_readb_linear(addr, svga);
}

static uint16_t
mystique_readw(uint32_t addr, void *priv)
{
    svga_t           *svga     = (svga_t *) priv;
    const mystique_t *mystique = (mystique_t *) svga->priv;

    if (!(mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE))
        return svga_readw(addr, svga);

    addr = svga_decode_addr(svga, addr, 0);
    if (addr == 0xffffffff)
        return 0xffff;

    return mystique_readw_linear(addr, svga);
}

static uint32_t
mystique_readl(uint32_t addr, void *priv)
{
    svga_t           *svga     = (svga_t *) priv;
    const mystique_t *mystique = (mystique_t *) svga->priv;

    if (!(mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE))
        return svga_readl(addr, svga);

    addr = svga_decode_addr(svga, addr, 0);
    if (addr == 0xffffffff)
        return 0xffffffff;

    return mystique_readl_linear(addr, svga);
}

static void
mystique_writeb(uint32_t addr, uint8_t val, void *priv)
{
    svga_t           *svga     = (svga_t *) priv;
    const mystique_t *mystique = (mystique_t *) svga->priv;

    if (!(mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE)) {
        svga_write(addr, val, svga);
        return;
    }

    addr = svga_decode_addr(svga, addr, 1);
    if (addr != 0xffffffff)
        mystique_writeb_linear(addr, val, svga);
}

static void
mystique_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_t           *svga     = (svga_t *) priv;
    const mystique_t *mystique = (mystique_t *) svga->priv;

    if (!(mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE)) {
        svga_writew(addr, val, svga);
        return;
    }

    addr = svga_decode_addr(svga, addr, 1);
    if (addr != 0xffffffff)
        mystique_writew_linear(addr, val, svga);
}

static void
mystique_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_t           *svga     = (svga_t *) priv;
    const mystique_t *mystique = (mystique_t *) svga->priv;

    if (!(mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE)) {
        svga_writel(addr, val, svga);
        return;
    }

    addr = svga_decode_addr(svga, addr, 1);
    if (addr != 0xffffffff)
        mystique_writel_linear(addr, val, svga);
}

static void
run_dma(mystique_t *mystique)
{
    int words_transferred = 0;

    thread_wait_mutex(mystique->dma.lock);

    if (mystique->softrap_pending || mystique->endprdmasts_pending || !mystique->softrap_status_read)
    {
        thread_release_mutex(mystique->dma.lock);
        return;
    }

    if (mystique->dma.state == MGA_DMA_STATE_IDLE) {
        if (!(mystique->status & STATUS_ENDPRDMASTS))
        {
            /* Force this to appear. */
            mystique->endprdmasts_pending = 1;
        }
        thread_release_mutex(mystique->dma.lock);
        return;
    }

    while (words_transferred < DMA_MAX_WORDS && mystique->dma.state != MGA_DMA_STATE_IDLE) {
        mystique->dma_progress++;
        switch (atomic_load(&mystique->dma.state)) {
            case MGA_DMA_STATE_PRI:
                switch (mystique->dma.primaddress & DMA_MODE_MASK) {
                    case DMA_MODE_REG:
                        if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                            mystique->endprdmasts_pending = 1;
                            mystique->dma.state           = MGA_DMA_STATE_IDLE;
                            break;
                        }
                        if (mystique->dma.pri_state == 0 && !mystique->dma.words_expected) {
                            dma_bm_read(mystique->dma.primaddress & DMA_ADDR_MASK, (uint8_t *) &mystique->dma.pri_header, 4, 4);
                            //pclog("DMA header: 0x%08X\n", mystique->dma.pri_header);
                            mystique->dma.primaddress += 4;
                            mystique->dma.words_expected = 4;
                            words_transferred++;
                        }

                        if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                            mystique->endprdmasts_pending = 1;
                            mystique->dma.state           = MGA_DMA_STATE_IDLE;
                            break;
                        }

                        uint32_t reg_addr_done;
                        {
                            uint32_t val;
                            uint32_t reg_addr;

                            dma_bm_read(mystique->dma.primaddress & DMA_ADDR_MASK, (uint8_t *) &val, 4, 4);
                            words_transferred++;

                            reg_addr = (mystique->dma.pri_header & 0x7f) << 2;
                            if (mystique->dma.pri_header & 0x80)
                                reg_addr += 0x2c00;
                            else
                                reg_addr += 0x1c00;

                            if (mystique_starts_blit(mystique, reg_addr))
                                mystique->blitter_submit_dma_refcount++;

                            //pclog("DMA value: 0x%08X to reg 0x%04X\n", val, reg_addr);
                            mystique_accel_ctrl_write_l(reg_addr, val, mystique);
                            if (reg_addr == REG_SOFTRAP) {
                                mystique->dma.primaddress += 4;
                                break;
                            }
                            reg_addr_done = reg_addr;
                        }

                        if (mystique->dma.words_expected)
                            mystique->dma.words_expected--;
                        mystique->dma.primaddress += 4;

                        mystique->dma.pri_header >>= 8;
                        mystique->dma.pri_state = (mystique->dma.pri_state + 1) & 3;

                        /* Beige: after a setup list, as after a secondary one, the dword that
                           follows is a new block's four register indexes: Matrox's OpenGL
                           driver writes SETUPADDRESS and SETUPEND first in a block and sends
                           nothing for its other two. */
                        if ((mystique->type == MGA_G200) && (reg_addr_done == REG_SETUPEND)) {
                            mystique->dma.pri_state      = 0;
                            mystique->dma.words_expected = 0;
                        }

                        if (mystique->dma.state == MGA_DMA_STATE_SEC) {
                            mystique->dma.sec_state = 0;
                        }
                        else if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                            mystique->endprdmasts_pending = 1;
                            mystique->dma.state           = MGA_DMA_STATE_IDLE;
                        }
                        break;

                    case DMA_MODE_VERTEX:
                        if (mystique->type == MGA_G200) {
                            /* Beige: vertices for the WARP setup engine (no driver seen
                               sends them this way). */
                            uint32_t data[24];
                            uint32_t addr = mystique->dma.primaddress & DMA_ADDR_MASK;
                            uint32_t left = (mystique->dma.primend & DMA_ADDR_MASK) - addr;

                            if (left > sizeof(data)) /* more than PRIMEND before PRIMADDRESS, too */
                                left = ((mystique->dma.primend & DMA_ADDR_MASK) > addr) ? sizeof(data) : 0;
                            if (left) {
                                dma_bm_read(addr, (uint8_t *) data, left, 4);
                                mystique_g200_warp_vertices(mystique, data, left >> 2);
                                mystique->dma.primaddress += left;
                                words_transferred += left >> 2;
                            } else {
                                mystique->dma.primaddress     = (mystique->dma.primend & DMA_ADDR_MASK) | DMA_MODE_VERTEX;
                                mystique->endprdmasts_pending = 1;
                                mystique->dma.state           = MGA_DMA_STATE_IDLE;
                            }
                            break;
                        }
                        fallthrough;
                    default:
                        mystique_unsupported("MGA_DMA_STATE_PRI: mode %i\n", mystique->dma.primaddress & DMA_MODE_MASK);
                        mystique->endprdmasts_pending = 1;
                        mystique->dma.state           = MGA_DMA_STATE_IDLE;
                        break;
                }
                break;

            case MGA_DMA_STATE_SEC:
                switch (mystique->dma.secaddress & DMA_MODE_MASK) {
                    case DMA_MODE_REG:
                        if ((mystique->dma.secaddress & DMA_ADDR_MASK) >= (mystique->dma.secend & DMA_ADDR_MASK)) {
                            if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                                mystique->endprdmasts_pending = 1;
                                mystique->dma.state           = MGA_DMA_STATE_IDLE;
                                mystique->dma.pri_state       = 0;
                                mystique->dma.words_expected  = 0;
                            } else {
                                mystique->dma.state = MGA_DMA_STATE_PRI;
                                mystique->dma.words_expected = 0;
                                mystique->dma.pri_state = 0;
                            }
                        }
                        if (mystique->dma.sec_state == 0) {
                            dma_bm_read(mystique->dma.secaddress & DMA_ADDR_MASK, (uint8_t *) &mystique->dma.sec_header, 4, 4);
                            mystique->dma.secaddress += 4;
                            //pclog("DMA header (secondary): 0x%08X\n", mystique->dma.sec_header);
                            words_transferred++;
                        }

                        if ((mystique->dma.secaddress & DMA_ADDR_MASK) >= (mystique->dma.secend & DMA_ADDR_MASK)) {
                            if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                                mystique->endprdmasts_pending = 1;
                                mystique->dma.state           = MGA_DMA_STATE_IDLE;
                                mystique->dma.pri_state       = 0;
                                mystique->dma.words_expected  = 0;
                            } else {
                                mystique->dma.state = MGA_DMA_STATE_PRI;
                                mystique->dma.words_expected = 0;
                                mystique->dma.pri_state = 0;
                            }
                        }

                        uint32_t val;
                        uint32_t reg_addr;

                        dma_bm_read(mystique->dma.secaddress & DMA_ADDR_MASK, (uint8_t *) &val, 4, 4);
                        mystique->dma.secaddress += 4;

                        reg_addr = (mystique->dma.sec_header & 0x7f) << 2;
                        if (mystique->dma.sec_header & 0x80)
                            reg_addr += 0x2c00;
                        else
                            reg_addr += 0x1c00;

                        if (mystique_starts_blit(mystique, reg_addr))
                            mystique->blitter_submit_dma_refcount++;

                        mystique_accel_ctrl_write_l(reg_addr, val, mystique);
                        //pclog("DMA value (secondary): 0x%08X\n", val);
                        mystique->dma.sec_header >>= 8;
                        mystique->dma.sec_state = (mystique->dma.sec_state + 1) & 3;

                        words_transferred++;
                        if ((mystique->dma.secaddress & DMA_ADDR_MASK) >= (mystique->dma.secend & DMA_ADDR_MASK)) {
                            if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                                mystique->endprdmasts_pending = 1;
                                mystique->dma.state           = MGA_DMA_STATE_IDLE;
                                mystique->dma.pri_state       = 0;
                                mystique->dma.words_expected  = 0;
                            } else {
                                mystique->dma.state = MGA_DMA_STATE_PRI;
                                mystique->dma.words_expected = 0;
                                mystique->dma.pri_state = 0;
                            }
                        }
                        break;

                    case DMA_MODE_BLIT:
                        {
                            uint32_t val;
                            if ((mystique->dma.secaddress & DMA_ADDR_MASK) >= (mystique->dma.secend & DMA_ADDR_MASK)) {
                                if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                                    mystique->endprdmasts_pending = 1;
                                    mystique->dma.state           = MGA_DMA_STATE_IDLE;
                                    mystique->dma.words_expected = 0;
                                    mystique->dma.pri_state = 0;
                                } else {
                                    mystique->dma.state = MGA_DMA_STATE_PRI;
                                    mystique->dma.words_expected = 0;
                                    mystique->dma.pri_state = 0;
                                }
                            }

                            dma_bm_read(mystique->dma.secaddress & DMA_ADDR_MASK, (uint8_t *) &val, 4, 4);
                            mystique->dma.secaddress += 4;

                            if (mystique->busy)
                                blit_iload_write(mystique, val, 32);

                            words_transferred++;
                            if ((mystique->dma.secaddress & DMA_ADDR_MASK) >= (mystique->dma.secend & DMA_ADDR_MASK)) {
                                if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                                    mystique->endprdmasts_pending = 1;
                                    mystique->dma.state           = MGA_DMA_STATE_IDLE;
                                    mystique->dma.words_expected = 0;
                                    mystique->dma.pri_state = 0;
                                } else {
                                    mystique->dma.state = MGA_DMA_STATE_PRI;
                                    mystique->dma.words_expected = 0;
                                    mystique->dma.pri_state = 0;
                                }
                            }
                        }
                        break;

                    case DMA_MODE_VERTEX:
                        /* Beige: on the G200, vertices for the WARP setup engine, some at
                           a time; on the earlier chips the mode is reserved and cannot
                           supply a secondary payload (upstream PR 9124): the list is
                           skipped to its end. Then the primary channel goes on. */
                        if (mystique->type == MGA_G200) {
                            uint32_t       data[24 * 32];
                            const uint32_t addr = mystique->dma.secaddress & DMA_ADDR_MASK;
                            const uint32_t end  = mystique->dma.secend & DMA_ADDR_MASK;

                            if (mystique->g200.warp_new_list) {
                                mystique->g200.warp_new_list = 0;
                                mystique_g200_warp_reset(mystique);
                                g200_3d_flush(mystique->g200.draw3d);
                                mystique_warp_log_vertices(mystique, "secondary", addr, end);
                            }
                            if (addr < end) {
                                const uint32_t len = MIN(end - addr, (uint32_t) sizeof(data));

                                dma_bm_read(addr, (uint8_t *) data, len, 4);
                                mystique_g200_warp_vertices(mystique, data, len >> 2);
                                mystique->dma.secaddress += len;
                                words_transferred += len >> 2;
                                if ((addr + len) < end)
                                    break;
                            }
                        }
                        mystique->dma.secaddress = (mystique->dma.secend & DMA_ADDR_MASK) | (mystique->dma.secaddress & DMA_MODE_MASK);
                        if ((mystique->dma.primaddress & DMA_ADDR_MASK) == (mystique->dma.primend & DMA_ADDR_MASK)) {
                            mystique->endprdmasts_pending = 1;
                            mystique->dma.state           = MGA_DMA_STATE_IDLE;
                        } else
                            mystique->dma.state = MGA_DMA_STATE_PRI;
                        mystique->dma.words_expected = 0;
                        mystique->dma.pri_state      = 0;
                        break;

                    default:
                        mystique_unsupported("MGA_DMA_STATE_SEC: mode %i\n", mystique->dma.secaddress & DMA_MODE_MASK);
                        mystique->endprdmasts_pending = 1;
                        mystique->dma.state           = MGA_DMA_STATE_IDLE;
                        break;
                }
                break;

            default:
                break;
        }
    }

    thread_release_mutex(mystique->dma.lock);
}

static void mga_athena_fifo_write_l(mystique_t *mystique, uint32_t addr, uint32_t val); /* Beige */

static void
mach64_fifo_thread(void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    while (mystique->thread_run) {
        thread_set_event(mystique->fifo_not_full_event);
        thread_wait_event(mystique->wake_fifo_thread, -1);
        thread_reset_event(mystique->wake_fifo_thread);

        while (!FIFO_EMPTY || mystique->dma.state != MGA_DMA_STATE_IDLE) {
            int words_transferred = 0;

            while (!FIFO_EMPTY && words_transferred < 100) {
                fifo_entry_t *fifo = &mystique->fifo[mystique->fifo_read_idx & FIFO_MASK];

                switch (fifo->addr_type & FIFO_TYPE) {
                    case FIFO_WRITE_CTRL_BYTE:
                        mystique_accel_ctrl_write_b(fifo->addr_type & FIFO_ADDR, fifo->val, mystique);
                        break;
                    case FIFO_WRITE_CTRL_LONG:
                        mystique_accel_ctrl_write_l(fifo->addr_type & FIFO_ADDR, fifo->val, mystique);
                        break;
                    case FIFO_WRITE_ILOAD_LONG:
                        mystique_accel_iload_write_l(fifo->addr_type & FIFO_ADDR, fifo->val, mystique);
                        break;
                    case FIFO_WRITE_ATHENA_LONG: /* Beige */
                        mga_athena_fifo_write_l(mystique, fifo->addr_type & FIFO_ADDR, fifo->val);
                        break;

                    default:
                        break;
                }

                fifo->addr_type = FIFO_INVALID;
                mystique->fifo_read_idx++;

                if (FIFO_ENTRIES > FIFO_THRESHOLD)
                    thread_set_event(mystique->fifo_not_full_event);

                words_transferred++;
            }

            /*Only run DMA once the FIFO is empty. Required by
              Screamer 2 / Rally which will incorrectly clip an ILOAD
              if DMA runs ahead*/
            if (!words_transferred)
                run_dma(mystique);
        }

        /* Beige: the FIFO is idle, so the batch goes to the GPU */
        if (mystique->gpu)
            mga_gpu_submit(mystique->gpu);
    }
}

static void
wake_fifo_thread(mystique_t *mystique)
{
    if (!timer_is_enabled(&mystique->wake_timer)) {
        /* Don't wake FIFO thread immediately - if we do that it will probably
           process one word and go back to sleep, requiring it to be woken on
           almost every write. Instead, wait a short while so that the CPU
           emulation writes more data so we have more batched-up work. */
        timer_set_delay_u64(&mystique->wake_timer, WAKE_DELAY);
    }
}

/* Beige: the guest reads how far the lists have come. The chip reads them at once; here a
   host thread does, which the host may start late: by a good part of a millisecond, and with
   fast forward that is many milliseconds of the guest's time. The drivers count their reads
   and give up: Matrox's 5.55 tries bus mastering with a list of five dwords as Windows starts,
   and went without it, and so without OpenGL, when they had not been read in time. So when the
   reader has not moved for a millisecond of the guest's time, wait until it has. A read
   over the bus takes some quarter of a microsecond, which the emulated CPU is not charged
   for, so 2000 reads count as the same (the driver makes 10000, in a tenth of a millisecond
   on a 600 MHz Pentium III here). */
static void
mystique_dma_poll(mystique_t *mystique)
{
    /* The read crosses the bus, some quarter of a microsecond. Not charged, Matrox's OpenGL read
       STATUS 180 million times a second while it waited for a list, and the host was busy
       with little else. */
    if (mystique->type == MGA_G200)
        cycles -= (int) (TIMER_USEC >> 34);

    if (mystique->dma.state == MGA_DMA_STATE_IDLE)
        return;
    if (mystique->dma_progress != mystique->dma_poll_progress) {
        mystique->dma_poll_progress = mystique->dma_progress;
        mystique->dma_poll_tsc      = tsc;
        mystique->dma_polls         = 0;
        return;
    }
    if ((++mystique->dma_polls < 2000) && ((tsc - mystique->dma_poll_tsc) < ((TIMER_USEC * 1000) >> 32)))
        return;

    for (int i = 0; i < 50; i++) { /* about 50 ms of the host's at most */
        /* The lists rest until the timer has reported a soft trap or an end. */
        if ((mystique->dma.state == MGA_DMA_STATE_IDLE) || (mystique->dma_progress != mystique->dma_poll_progress)
            || mystique->softrap_pending || mystique->endprdmasts_pending || !mystique->softrap_status_read)
            break;
        thread_reset_event(mystique->fifo_not_full_event);
        thread_set_event(mystique->wake_fifo_thread);
        thread_wait_event(mystique->fifo_not_full_event, 1);
    }
    mystique->dma_poll_progress = mystique->dma_progress;
    mystique->dma_poll_tsc      = tsc;
    mystique->dma_polls         = 0;
}

static void
wake_fifo_thread_now(mystique_t *mystique)
{
    thread_set_event(mystique->wake_fifo_thread);
}

static void
mystique_wake_timer(void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    thread_set_event(mystique->wake_fifo_thread); /*Wake up FIFO thread if moving from idle*/
}

static void
wait_fifo_idle(mystique_t *mystique)
{
    while (!FIFO_EMPTY) {
        wake_fifo_thread_now(mystique);
        thread_wait_event(mystique->fifo_not_full_event, 1);
    }
}

/*IRQ code (PCI & PIC) is not currently thread safe. SOFTRAP IRQ requests must
  therefore be submitted from the main emulation thread, in this case via a timer
  callback. End-of-DMA status is also deferred here to prevent races between
  SOFTRAP IRQs and code reading the status register. Croc will get into an IRQ
  loop and triple fault if the ENDPRDMASTS flag is seen before the IRQ is taken*/
static void
mystique_softrap_pending_timer(void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    timer_advance_u64(&mystique->softrap_pending_timer, TIMER_USEC * 100);

    /* The G200's triangles take the time they took the chip: without it a guest drew at
       several times the rate of a card, and the host could not keep up. The guest hears
       of the end of a list, or of a soft trap, when they would have been drawn. The time the
       host's thread took for the list counts (draw_ns goes below 0 meanwhile). */
    if (mystique->type == MGA_G200) {
        if (mystique->endprdmasts_pending || mystique->softrap_pending) {
            if (atomic_fetch_sub(&mystique->g200.draw_ns, 100000) > 100000)
                return;
            atomic_store(&mystique->g200.draw_ns, 0);
        } else if (mystique->dma.state == MGA_DMA_STATE_IDLE)
            atomic_store(&mystique->g200.draw_ns, 0);
        else if (atomic_load(&mystique->g200.draw_ns) > -100000000)
            atomic_fetch_sub(&mystique->g200.draw_ns, 100000);
    }

    if (mystique->endprdmasts_pending) {
        mystique->endprdmasts_pending = 0;
        mystique->status |= STATUS_ENDPRDMASTS;
    }
    if (mystique->softrap_pending) {
        mystique->dma.secaddress = mystique->softrap_pending_val;
        mystique->status |= STATUS_SOFTRAPEN;
        mystique->softrap_status_read = 0;
        //pclog("softrapen\n");
        mystique_update_irqs(mystique);
        mystique->softrap_pending--;
    }

}

static void
mystique_queue(mystique_t *mystique, uint32_t addr, uint32_t val, uint32_t type)
{
    fifo_entry_t *fifo = &mystique->fifo[mystique->fifo_write_idx & FIFO_MASK];

    if (FIFO_FULL) {
        thread_reset_event(mystique->fifo_not_full_event);
        if (FIFO_FULL)
            thread_wait_event(mystique->fifo_not_full_event, -1); /* Wait for room in ringbuffer */
    }

    fifo->val       = val;
    fifo->addr_type = (addr & FIFO_ADDR) | type;

    mystique->fifo_write_idx++;

    if (FIFO_ENTRIES > FIFO_THRESHOLD || FIFO_ENTRIES < 8)
        wake_fifo_thread(mystique);
}

static uint32_t
bitop(uint32_t src, uint32_t dst, uint32_t dwgctrl)
{
    switch (dwgctrl & DWGCTRL_BOP_MASK) {
        case BOP(0x0):
            return 0;
        case BOP(0x1):
            return ~(dst | src);
        case BOP(0x2):
            return dst & ~src;
        case BOP(0x3):
            return ~src;
        case BOP(0x4):
            return ~dst & src;
        case BOP(0x5):
            return ~dst;
        case BOP(0x6):
            return dst ^ src;
        case BOP(0x7):
            return ~(dst & src);
        case BOP(0x8):
            return dst & src;
        case BOP(0x9):
            return ~(dst ^ src);
        case BOP(0xa):
            return dst;
        case BOP(0xb):
            return dst | ~src;
        case BOP(0xc):
            return src;
        case BOP(0xd):
            return ~dst | src;
        case BOP(0xe):
            return dst | src;
        case BOP(0xf):
            return ~0;

        default:
            break;
    }

    return 0;
}

static uint16_t
dither(mystique_t *mystique, int r, int g, int b, int x, int y)
{
    switch (mystique->dwgreg.dither) {
        case DITHER_NONE_555:
            return (b >> 3) | ((g >> 3) << 5) | ((r >> 3) << 10);

        case DITHER_NONE_565:
            return (b >> 3) | ((g >> 2) << 5) | ((r >> 3) << 11);

        case DITHER_555:
            return dither5[b][y][x] | (dither5[g][y][x] << 5) | (dither5[r][y][x] << 10);

        case DITHER_565:
        default:
            return dither5[b][y][x] | (dither6[g][y][x] << 5) | (dither5[r][y][x] << 11);
    }
}

static uint32_t
blit_idump_idump(mystique_t *mystique)
{
    svga_t  *svga  = &mystique->svga;
    uint64_t val64 = 0;
    uint32_t val   = 0;
    int      count = 0;

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BU32BGR: /* Beige: as ILOAD BU32BGR stores it back (the Matrox
                                                24-bit drivers save what is under a window so) */
                case DWGCTRL_BLTMOD_BU32RGB:
                case DWGCTRL_BLTMOD_BFCOL:
                    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                        case MACCESS_PWIDTH_8:
                            while (count < 32) {
                                val |= (svga->vram[mystique->dwgreg.src_addr & mystique->vram_mask] << count);

                                if (mystique->dwgreg.src_addr == mystique->dwgreg.ar[0]) {
                                    mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                    mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                    mystique->dwgreg.src_addr = mystique->dwgreg.ar[3];
                                } else
                                    mystique->dwgreg.src_addr++;

                                if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                                    mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                                    mystique->dwgreg.length_cur--;
                                    if (!mystique->dwgreg.length_cur) {
                                        mystique->busy = 0;
                                        mystique->blitter_complete_refcount++;
                                        break;
                                    }
                                    break;
                                } else
                                    mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;

                                count += 8;
                            }
                            break;

                        case MACCESS_PWIDTH_16:
                            while (count < 32) {
                                val |= (((uint16_t *) svga->vram)[mystique->dwgreg.src_addr & mystique->vram_mask_w] << count);

                                if (mystique->dwgreg.src_addr == mystique->dwgreg.ar[0]) {
                                    mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                    mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                    mystique->dwgreg.src_addr = mystique->dwgreg.ar[3];
                                } else
                                    mystique->dwgreg.src_addr++;

                                if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                                    mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                                    mystique->dwgreg.length_cur--;
                                    if (!mystique->dwgreg.length_cur) {
                                        mystique->busy = 0;
                                        mystique->blitter_complete_refcount++;
                                        break;
                                    }
                                    break;
                                } else
                                    mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;

                                count += 16;
                            }
                            break;

                        case MACCESS_PWIDTH_24:
                            if (mystique->dwgreg.idump_end_of_line) {
                                mystique->dwgreg.idump_end_of_line = 0;
                                val                                = mystique->dwgreg.iload_rem_data;
                                mystique->dwgreg.iload_rem_count   = 0;
                                mystique->dwgreg.iload_rem_data    = 0;
                                if (!mystique->dwgreg.length_cur) {
                                    mystique->busy = 0;
                                    mystique->blitter_complete_refcount++;
                                }
                                break;
                            }

                            count += mystique->dwgreg.iload_rem_count;
                            val64 = mystique->dwgreg.iload_rem_data;

                            while ((count < 32) && !mystique->dwgreg.idump_end_of_line) {
                                val64 |= (uint64_t) ((*(uint32_t *) &svga->vram[(mystique->dwgreg.src_addr * 3) & mystique->vram_mask]) & 0xffffff) << count;

                                if (mystique->dwgreg.src_addr == mystique->dwgreg.ar[0]) {
                                    mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                    mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                    mystique->dwgreg.src_addr = mystique->dwgreg.ar[3];
                                } else
                                    mystique->dwgreg.src_addr++;

                                if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                                    mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                                    mystique->dwgreg.length_cur--;
                                    if (!mystique->dwgreg.length_cur) {
                                        if (count > 8)
                                            mystique->dwgreg.idump_end_of_line = 1;
                                        else {
                                            count          = 32;
                                            mystique->busy = 0;
                                            mystique->blitter_complete_refcount++;
                                        }
                                        break;
                                    }
                                    if (!(mystique->dwgreg.dwgctrl_running & DWGCTRL_LINEAR)) {
                                        if (count > 8)
                                            mystique->dwgreg.idump_end_of_line = 1;
                                        else {
                                            count = 32;
                                            break;
                                        }
                                    }
                                } else
                                    mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;

                                count += 24;
                            }
                            if (count > 32)
                                mystique->dwgreg.iload_rem_count = count - 32;
                            else
                                mystique->dwgreg.iload_rem_count = 0;
                            mystique->dwgreg.iload_rem_data = (uint32_t) (val64 >> 32);
                            val                             = val64 & 0xffffffff;
                            break;

                        case MACCESS_PWIDTH_32:
                            val = (((uint32_t *) svga->vram)[mystique->dwgreg.src_addr & mystique->vram_mask_l] << count);

                            if (mystique->dwgreg.src_addr == mystique->dwgreg.ar[0]) {
                                mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                mystique->dwgreg.src_addr = mystique->dwgreg.ar[3];
                            } else
                                mystique->dwgreg.src_addr++;

                            if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                                mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                                mystique->dwgreg.length_cur--;
                                if (!mystique->dwgreg.length_cur) {
                                    mystique->busy = 0;
                                    mystique->blitter_complete_refcount++;
                                    break;
                                }
                                break;
                            } else
                                mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                            break;

                        default:
                            mystique_unsupported("IDUMP DWGCTRL_BLTMOD_BU32RGB %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->maccess_running);
                    }
                    break;

                default:
                    mystique_unsupported("IDUMP DWGCTRL_ATYPE_RPL %08x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK, mystique->dwgreg.dwgctrl_running);
                    break;
            }
            break;

        default:
            mystique_unsupported("Unknown IDUMP atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }

    return val;
}

static uint32_t
blit_idump_read(mystique_t *mystique)
{
    uint32_t ret = 0xffffffff;

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) {
        case DWGCTRL_OPCODE_IDUMP:
            ret = blit_idump_idump(mystique);
            break;

        default:
            /* pclog("blit_idump_read: bad opcode %08x\n", mystique->dwgreg.dwgctrl_running); */
            break;
    }

    if (!mystique->busy)
        mystique_g200_org_undo(mystique);

    return ret;
}

/* Drawing writes only change the bits set in the plane write mask. */
#define MGA_PLNWT(new_val, cur_val) (((new_val) & mystique->dwgreg.plnwt) | ((cur_val) & ~mystique->dwgreg.plnwt))

static void
blit_fbitblt(mystique_t *mystique)
{
    svga_t  *svga = &mystique->svga;
    uint32_t src_addr;
    int      x_dir   = mystique->dwgreg.sgn.scanleft ? -1 : 1;
    int16_t  x_start = mystique->dwgreg.sgn.scanleft ? mystique->dwgreg.fxright : mystique->dwgreg.fxleft;
    int16_t  x_end   = mystique->dwgreg.sgn.scanleft ? mystique->dwgreg.fxleft : mystique->dwgreg.fxright;

    for (uint16_t y = 0; y < mystique->dwgreg.length; y++) {
        int16_t x = x_start;
        src_addr  = mystique->dwgreg.ar[3];
        while (1) {
            if (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                uint32_t src;
                uint32_t old_dst;

                switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                    case MACCESS_PWIDTH_8:
                        src = svga->vram[src_addr & mystique->vram_mask];

                        svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(src, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                        break;

                    case MACCESS_PWIDTH_16:
                        src = ((uint16_t *) svga->vram)[src_addr & mystique->vram_mask_w];

                        ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(src, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                        break;

                    case MACCESS_PWIDTH_24:
                        src     = *(uint32_t *) &svga->vram[(src_addr * 3) & mystique->vram_mask];
                        old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask];

                        *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((src & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                        svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                        break;

                    case MACCESS_PWIDTH_32:
                        src = ((uint32_t *) svga->vram)[src_addr & mystique->vram_mask_l];

                        ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(src, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                        break;

                    default:
                        mystique_unsupported("BITBLT RPL BFCOL PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                }
            }

            if (src_addr == mystique->dwgreg.ar[0] || x == x_end)
                break;
            src_addr += x_dir;
            x += x_dir;
        }

        /* The destination can reach its boundary before the source reaches AR0. */
        mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
        mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];

        if (mystique->dwgreg.sgn.sdy)
            mystique->dwgreg.ydst_lin -= (mystique->dwgreg.pitch & PITCH_MASK);
        else
            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
    }

    mystique->blitter_complete_refcount++;
}

static uint8_t
dither_24_to_8(int r, int g, int b)
{
    return ((b >> 6) & 3) | (((g >> 5) & 7) << 2) | (((r >> 5) & 7) << 5);
}

#define CLAMP(x)                      \
    do {                              \
        if ((x) & ~0xff)              \
            x = ((x) < 0) ? 0 : 0xff; \
    } while (0)

/* Write one ILOAD pixel at (xdst, ydst_lin) on a 24 bpp surface: three bytes
   at pixel offset * 3, applying the raster operation and the plane mask. */
static void
blit_iload_write_24bpp(mystique_t *mystique, uint32_t src)
{
    svga_t  *svga    = &mystique->svga;
    uint32_t addr    = ((uint32_t) mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3;
    uint32_t old_dst = 0;
    uint32_t dst;

    for (unsigned int i = 0; i < 3; i++)
        old_dst |= (uint32_t) svga->vram[(addr + i) & mystique->vram_mask] << (i * 8);

    dst = MGA_PLNWT(bitop(src & 0xffffff, old_dst, mystique->dwgreg.dwgctrl_running), old_dst);
    for (unsigned int i = 0; i < 3; i++) {
        uint32_t byte_addr = (addr + i) & mystique->vram_mask;
        svga->vram[byte_addr] = dst >> (i * 8);
        svga->changedvram[byte_addr >> 12] = svga->monitor->mon_changeframecount;
    }
}

static void
blit_iload_iload(mystique_t *mystique, uint32_t data, int size)
{
    svga_t              *svga = &mystique->svga;
    uint32_t             src;
    uint32_t             dst;
    uint32_t             dst2;
    uint64_t             data64;
    int                  min_size = 8;
    uint32_t             bltckey = mystique->dwgreg.fcol;
    uint32_t             bltcmsk = mystique->dwgreg.bcol;
    const int            transc    = mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC;
    const int            trans_sel = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    uint8_t const *const trans     = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
    uint32_t             data_mask = 1;
    /* YUV stuff */
    int                  y0;
    int                  y1;
    int                  u;
    int                  v;
    int                  dR;
    int                  dG;
    int                  dB;
    int                  r0;
    int                  g0;
    int                  b0;
    int                  r1;
    int                  g1;
    int                  b1;
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
        case DWGCTRL_BLTMOD_BUYUV:
            y0 = (298 * ((int) (data & 0xff) - 16)) >> 8;
            u  = ((data >> 8) & 0xff) - 0x80;
            y1 = (298 * ((int) ((data >> 16) & 0xff) - 16)) >> 8;
            v  = ((data >> 24) & 0xff) - 0x80;

            dR = (409 * v) >> 8;
            dG = (100 * u + 208 * v) >> 8;
            dB = (516 * u) >> 8;

            r0 = y0 + dR;
            CLAMP(r0);
            g0 = y0 - dG;
            CLAMP(g0);
            b0 = y0 + dB;
            CLAMP(b0);
            r1 = y1 + dR;
            CLAMP(r1);
            g1 = y1 - dG;
            CLAMP(g1);
            b1 = y1 + dB;
            CLAMP(b1);

            data64 = b0 | (g0 << 8) | (r0 << 16);
            data64 |= ((uint64_t) b1 << 32) | ((uint64_t) g1 << 40) | ((uint64_t) r1 << 48);
            size = 64;

            break;
    }
    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
        case MACCESS_PWIDTH_8:
            bltckey &= 0xff;
            bltcmsk &= 0xff;
            break;
        case MACCESS_PWIDTH_16:
            bltckey &= 0xffff;
            bltcmsk &= 0xffff;
            break;
    }

    mystique->dwgreg.words++;
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
            if (mystique->maccess_running & MACCESS_TLUTLOAD) {
                while ((mystique->dwgreg.length_cur > 0) && (size >= 16)) {
                    uint16_t src = data & 0xffff;

                    mystique->lut[mystique->dwgreg.ydst & 0xff].r = (src >> 11) << 3;
                    mystique->lut[mystique->dwgreg.ydst & 0xff].g = ((src >> 5) & 0x3f) << 2;
                    mystique->lut[mystique->dwgreg.ydst & 0xff].b = (src & 0x1f) << 3;
                    mystique->dwgreg.ydst++;
                    mystique->dwgreg.length_cur--;
                    data >>= 16;
                    size -= 16;
                }

                if (!mystique->dwgreg.length_cur) {
                    mystique->busy = 0;
                    mystique->blitter_complete_refcount++;
                }
                break;
            }
        case DWGCTRL_ATYPE_RSTR:
        case DWGCTRL_ATYPE_BLK:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BFCOL:
                    size += mystique->dwgreg.iload_rem_count;
                    data64 = mystique->dwgreg.iload_rem_data | ((uint64_t) data << mystique->dwgreg.iload_rem_count);

                    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                        case MACCESS_PWIDTH_8:
                            min_size = 8;
                            break;
                        case MACCESS_PWIDTH_16:
                            min_size = 16;
                            break;
                        case MACCESS_PWIDTH_24:
                            min_size = 24;
                            break;
                        case MACCESS_PWIDTH_32:
                            min_size = 32;
                            break;

                        default:
                            break;
                    }

                    while (size >= min_size) {
                        int draw = (!transc || (data & bltcmsk) != bltckey) && trans[mystique->dwgreg.xdst & 3];

                        switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                            case MACCESS_PWIDTH_8:
                                if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && draw) {
                                    dst = svga->vram[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask];

                                    dst                                                                                                  = bitop(data & 0xff, dst, mystique->dwgreg.dwgctrl_running);
                                    svga->vram[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                }

                                data >>= 8;
                                size -= 8;
                                break;

                            case MACCESS_PWIDTH_16:
                                if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && draw) {
                                    dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w];

                                    dst                                                                                                    = bitop(data & 0xffff, dst, mystique->dwgreg.dwgctrl_running);
                                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                }

                                data >>= 16;
                                size -= 16;
                                break;

                            case MACCESS_PWIDTH_24:
                                if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                                    uint32_t old_dst = AS_U32(svga->vram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask]);

                                    dst                                                                                                          = bitop(data64, old_dst, mystique->dwgreg.dwgctrl_running);
                                    AS_U32(svga->vram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask]) = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), AS_U32(svga->vram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask]));
                                    svga->changedvram[(((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask) >> 12]   = svga->monitor->mon_changeframecount;
                                }

                                data64 >>= 24;
                                size -= 24;
                                break;

                            case MACCESS_PWIDTH_32:
                                if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && draw) {
                                    dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];

                                    dst                                                                                                    = bitop(data, dst, mystique->dwgreg.dwgctrl_running);
                                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                }

                                size = 0;
                                break;

                            default:
                                mystique_unsupported("ILOAD RSTR/RPL BFCOL pwidth %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
                        }

                        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                            mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
                            mystique->dwgreg.length_cur--;
                            if (!mystique->dwgreg.length_cur) {
                                mystique->busy = 0;
                                mystique->blitter_complete_refcount++;
                                break;
                            }
                            data64 = 0;
                            size   = 0;
                            break;
                        } else
                            mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                    }
                    mystique->dwgreg.iload_rem_count = size;
                    mystique->dwgreg.iload_rem_data  = data64;
                    break;

                case DWGCTRL_BLTMOD_BMONOWF:
                    data      = (data >> 24) | ((data & 0x00ff0000) >> 8) | ((data & 0x0000ff00) << 8) | (data << 24);
                    data_mask = (UINT32_C(1) << 31);
                case DWGCTRL_BLTMOD_BMONOLEF:
                    while (size) {
                        if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && ((data & data_mask) || !(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC)) && trans[mystique->dwgreg.xdst & 3]) {
                            uint32_t old_dst;

                            src = (data & data_mask) ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                case MACCESS_PWIDTH_8:
                                    dst = svga->vram[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask];

                                    dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                    svga->vram[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                    break;

                                case MACCESS_PWIDTH_16:
                                    dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w];

                                    dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                    break;

                                case MACCESS_PWIDTH_24:
                                    old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask];

                                    dst = bitop(src, old_dst, mystique->dwgreg.dwgctrl_running);

                                    *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask]);
                                    svga->changedvram[(((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                    break;

                                case MACCESS_PWIDTH_32:
                                    dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];

                                    dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                    break;

                                default:
                                    mystique_unsupported("ILOAD RSTR/RPL BMONOWF pwidth %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
                            }
                        }

                        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                            mystique->dwgreg.length_cur--;
                            if (!mystique->dwgreg.length_cur) {
                                mystique->busy = 0;
                                mystique->blitter_complete_refcount++;
                                break;
                            }
                            if (!(mystique->dwgreg.dwgctrl_running & DWGCTRL_LINEAR))
                                break;
                        } else
                            mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                        if (data_mask == 1)
                            data >>= 1;
                        else
                            data <<= 1;
                        size--;
                    }
                    break;

                case DWGCTRL_BLTMOD_BU24BGR: /* Beige: packed 24-bit, blue in the first byte (the
                                                MGA-Athena's BUCOL ILOAD with hcprs, as the Matrox
                                                24-bit drivers load their icons) */
                case DWGCTRL_BLTMOD_BU24RGB:
                    size += mystique->dwgreg.iload_rem_count;
                    data64 = mystique->dwgreg.iload_rem_data | ((uint64_t) data << mystique->dwgreg.iload_rem_count);

                    while (size >= 24) {
                        if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                case MACCESS_PWIDTH_16:
                                {
                                    dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w];

                                    dst = bitop(dither(mystique, (data64 >> 16) & 0xFF, (data64 >> 8) & 0xFF, data64 & 0xFF, mystique->dwgreg.xdst & 1, mystique->dwgreg.selline & 1), dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                                case MACCESS_PWIDTH_8:
                                {
                                    dst = ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask];

                                    dst = bitop(dither_24_to_8((data64 >> 16) & 0xFF, (data64 >> 8) & 0xFF, data64 & 0xFF), dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask] = MGA_PLNWT(dst, ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                                case MACCESS_PWIDTH_32:
                                    dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];

                                    dst = bitop(data64 & 0xffffff, dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                    break;

                                case MACCESS_PWIDTH_24:
                                    blit_iload_write_24bpp(mystique, data64 & 0xffffff);
                                    break;

                                default:
                                    mystique_unsupported("ILOAD RSTR/RPL BU24RGB pwidth %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
                            }
                        }

                        data64 >>= 24;
                        size -= 24;
                        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                            mystique->dwgreg.length_cur--;
                            if (!mystique->dwgreg.length_cur) {
                                mystique->busy = 0;
                                mystique->blitter_complete_refcount++;
                                break;
                            }
                            data64 = 0;
                            size   = 0;
                            break;
                        } else
                            mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                    }

                    mystique->dwgreg.iload_rem_count = size;
                    mystique->dwgreg.iload_rem_data  = data64;
                    break;

                case DWGCTRL_BLTMOD_BU32RGB:
                    size += mystique->dwgreg.iload_rem_count;
                    data64 = mystique->dwgreg.iload_rem_data | ((uint64_t) data << mystique->dwgreg.iload_rem_count);
                    while (size >= 32) {
                        int draw = (!transc || (data & bltcmsk) != bltckey) && trans[mystique->dwgreg.xdst & 3];

                        if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && draw) {
                            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                case MACCESS_PWIDTH_16:
                                {
                                    dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w];

                                    dst = bitop(dither(mystique, (data64 >> 16) & 0xFF, (data64 >> 8) & 0xFF, data64 & 0xFF, mystique->dwgreg.xdst & 1, mystique->dwgreg.selline & 1), dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                                case MACCESS_PWIDTH_8:
                                {
                                    dst = ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask];

                                    dst = bitop(dither_24_to_8((data64 >> 16) & 0xFF, (data64 >> 8) & 0xFF, data64 & 0xFF), dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask] = MGA_PLNWT(dst, ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                                case MACCESS_PWIDTH_24:
                                    blit_iload_write_24bpp(mystique, data64 & 0xffffff);
                                    break;

                                default: {
                                    dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];

                                    dst                                                                                                    = bitop(data, dst, mystique->dwgreg.dwgctrl_running);
                                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                            }
                        }

                        size = 0;

                        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                            mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
                            mystique->dwgreg.length_cur--;
                            if (!mystique->dwgreg.length_cur) {
                                mystique->busy = 0;
                                mystique->blitter_complete_refcount++;
                                break;
                            }
                            data64 = 0;
                            size   = 0;
                            break;
                        } else
                            mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                    }
                    mystique->dwgreg.iload_rem_count = size;
                    mystique->dwgreg.iload_rem_data  = data64;
                    break;

                case DWGCTRL_BLTMOD_BUYUV:
                    while (size >= 32) {
                        int draw = (!transc || (data & bltcmsk) != bltckey) && trans[mystique->dwgreg.xdst & 3];
                        if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && draw) {
                            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                case MACCESS_PWIDTH_16:
                                {
                                    dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w];

                                    dst = bitop(dither(mystique, (data64 >> 16) & 0xFF, (data64 >> 8) & 0xFF, data64 & 0xFF, mystique->dwgreg.xdst & 1, mystique->dwgreg.selline & 1), dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                                case MACCESS_PWIDTH_8:
                                {
                                    dst = ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask];

                                    dst = bitop(dither_24_to_8((data64 >> 16) & 0xFF, (data64 >> 8) & 0xFF, data64 & 0xFF), dst, mystique->dwgreg.dwgctrl_running);

                                    ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask] = MGA_PLNWT(dst, ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                                case MACCESS_PWIDTH_24:
                                    blit_iload_write_24bpp(mystique, data64 & 0xffffff);
                                    break;

                                default: {
                                    dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];

                                    dst                                                                                                    = bitop(data64 & 0xffffff, dst, mystique->dwgreg.dwgctrl_running);
                                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                    break;
                                }
                            }
                        }

                        size -= 32;
                        data64 >>= 32ULL;

                        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                            mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
                            mystique->dwgreg.length_cur--;
                            if (!mystique->dwgreg.length_cur) {
                                mystique->busy = 0;
                                mystique->blitter_complete_refcount++;
                                break;
                            }
                            data64 = 0;
                            size   = 0;
                            break;
                        } else
                            mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                    }
                    mystique->dwgreg.iload_rem_count = size;
                    mystique->dwgreg.iload_rem_data  = data64;
                    break;

                case DWGCTRL_BLTMOD_BU32BGR:
                    size += mystique->dwgreg.iload_rem_count;
                    while (size >= 32) {
                        if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                case MACCESS_PWIDTH_32:
                                    dst  = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];
                                    dst2 = ((dst >> 16) & 0xff) | (dst & 0xff00) | ((dst & 0xff) << 16); /* BGR to RGB */

                                    dst = bitop(data, dst2, mystique->dwgreg.dwgctrl_running);

                                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                    break;

                                default:
                                    mystique_unsupported("ILOAD RSTR/RPL BU32RGB pwidth %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
                            }
                        }

                        size = 0;
                        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                            mystique->dwgreg.length_cur--;
                            if (!mystique->dwgreg.length_cur) {
                                mystique->busy = 0;
                                mystique->blitter_complete_refcount++;
                                break;
                            }
                            break;
                        } else
                            mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                    }

                    mystique->dwgreg.iload_rem_count = size;
                    break;

                default:
                    mystique_unsupported("ILOAD DWGCTRL_ATYPE_RPL\n");
                    break;
            }
            break;

        default:
            mystique_unsupported("Unknown ILOAD iload atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }
}

static void
blit_iload_iload_scale(mystique_t *mystique, uint32_t data, int size)
{
    svga_t  *svga   = &mystique->svga;
    uint64_t data64 = 0;
    int      y0;
    int      y1;
    int      u;
    int      v;
    int      dR;
    int      dG;
    int      dB;
    int      r0;
    int      g0;
    int      b0;
    int      r1;
    int      g1;
    int      b1;

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
        case DWGCTRL_BLTMOD_BUYUV:
            y0 = (298 * ((int) (data & 0xff) - 16)) >> 8;
            u  = ((data >> 8) & 0xff) - 0x80;
            y1 = (298 * ((int) ((data >> 16) & 0xff) - 16)) >> 8;
            v  = ((data >> 24) & 0xff) - 0x80;

            dR = (409 * v) >> 8;
            dG = (100 * u + 208 * v) >> 8;
            dB = (516 * u) >> 8;

            r0 = y0 + dR;
            CLAMP(r0);
            g0 = y0 - dG;
            CLAMP(g0);
            b0 = y0 + dB;
            CLAMP(b0);
            r1 = y1 + dR;
            CLAMP(r1);
            g1 = y1 - dG;
            CLAMP(g1);
            b1 = y1 + dB;
            CLAMP(b1);

            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                case MACCESS_PWIDTH_16:
                    data = (b0 >> 3) | ((g0 >> 2) << 5) | ((r0 >> 3) << 11);
                    data |= (((b1 >> 3) | ((g1 >> 2) << 5) | ((r1 >> 3) << 11)) << 16);
                    size = 32;
                    break;
                case MACCESS_PWIDTH_32:
                    data64 = b0 | (g0 << 8) | (r0 << 16);
                    data64 |= ((uint64_t) b1 << 32) | ((uint64_t) g1 << 40) | ((uint64_t) r1 << 48);
                    size = 64;
                    break;

                default:
                    mystique_unsupported("blit_iload_iload_scale BUYUV pwidth %i\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
            }
            break;

        default:
            mystique_unsupported("blit_iload_iload_scale bltmod %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK);
            break;
    }

    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
        case MACCESS_PWIDTH_16:
            while (size >= 16) {
                if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                    uint16_t dst                                                                                           = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w];
                    dst                                                                                                    = bitop(data & 0xffff, dst, mystique->dwgreg.dwgctrl_running);
                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w]);
                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                }

                mystique->dwgreg.ar[6] += mystique->dwgreg.ar[2];
                if ((int32_t) mystique->dwgreg.ar[6] >= 0) {
                    mystique->dwgreg.ar[6] -= (mystique->dwgreg.fxright - mystique->dwgreg.fxleft);
                    data >>= 16;
                    size -= 16;
                }

                mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                    mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                    mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                    mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                    mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                    mystique->dwgreg.ar[6] = mystique->dwgreg.ar[2] - (mystique->dwgreg.fxright - mystique->dwgreg.fxleft);
                    mystique->dwgreg.length_cur--;
                    if (!mystique->dwgreg.length_cur) {
                        mystique->busy = 0;
                        mystique->blitter_complete_refcount++;
                        break;
                    }
                    break;
                }
            }
            break;

        case MACCESS_PWIDTH_32:
            while (size >= 32) {
                if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                    uint32_t dst                                                                                           = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];
                    dst                                                                                                    = bitop(data64, dst, mystique->dwgreg.dwgctrl_running);
                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                }

                mystique->dwgreg.ar[6] += mystique->dwgreg.ar[2];
                if ((int32_t) mystique->dwgreg.ar[6] >= 0) {
                    mystique->dwgreg.ar[6] -= (mystique->dwgreg.fxright - mystique->dwgreg.fxleft);
                    data64 >>= 32;
                    size -= 32;
                }

                mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
                if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
                    mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
                    mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                    mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                    mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                    mystique->dwgreg.ar[6] = mystique->dwgreg.ar[2] - (mystique->dwgreg.fxright - mystique->dwgreg.fxleft);
                    mystique->dwgreg.length_cur--;
                    if (!mystique->dwgreg.length_cur) {
                        mystique->busy = 0;
                        mystique->blitter_complete_refcount++;
                        break;
                    }
                    break;
                }
            }
            break;

        default:
            mystique_unsupported("ILOAD_SCALE pwidth %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
    }
}

static void
blit_iload_iload_high(mystique_t *mystique, uint32_t data, int size)
{
    svga_t  *svga = &mystique->svga;
    uint32_t out_data;
    int      y0;
    int      y1;
    int      u;
    int      v;
    int      dR;
    int      dG;
    int      dB;
    int      r = 0;
    int      g = 0;
    int      b = 0;
    int      next_r = 0;
    int      next_g = 0;
    int      next_b = 0;

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
        case DWGCTRL_BLTMOD_BUYUV:
            y0 = (298 * ((int) (data & 0xff) - 16)) >> 8;
            u  = ((data >> 8) & 0xff) - 0x80;
            y1 = (298 * ((int) ((data >> 16) & 0xff) - 16)) >> 8;
            v  = ((data >> 24) & 0xff) - 0x80;

            dR = (409 * v) >> 8;
            dG = (100 * u + 208 * v) >> 8;
            dB = (516 * u) >> 8;

            r = y0 + dR;
            CLAMP(r);
            g = y0 - dG;
            CLAMP(g);
            b = y0 + dB;
            CLAMP(b);

            next_r = y1 + dR;
            CLAMP(next_r);
            next_g = y1 - dG;
            CLAMP(next_g);
            next_b = y1 + dB;
            CLAMP(next_b);

            size = 32;
            break;

        case DWGCTRL_BLTMOD_BU32BGR:
            r = ((data >> 16) & 0xff);
            CLAMP(r);
            g = ((data >> 8) & 0xff);
            CLAMP(g);
            b = (data & 0xff);
            CLAMP(b);

            next_r = r;
            next_g = g;
            next_b = b;

            size = 32;
            break;

        default:
            mystique_unsupported("blit_iload_iload_high bltmod %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK);
            break;
    }

    while (size >= 16) {
        if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
            uint32_t dst;
            int      f1    = (mystique->dwgreg.ar[6] >> 12) & 0xf;
            int      f0    = 0x10 - f1;
            int      out_r = ((mystique->dwgreg.lastpix_r * f0) + (r * f1)) >> 4;
            int      out_g = ((mystique->dwgreg.lastpix_g * f0) + (g * f1)) >> 4;
            int      out_b = ((mystique->dwgreg.lastpix_b * f0) + (b * f1)) >> 4;

            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                case MACCESS_PWIDTH_16:
                    out_data                                                                                               = (out_b >> 3) | ((out_g >> 2) << 5) | ((out_r >> 3) << 11);
                    dst                                                                                                    = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w];
                    dst                                                                                                    = bitop(out_data, dst, mystique->dwgreg.dwgctrl_running);
                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w]);
                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                    break;
                case MACCESS_PWIDTH_32:
                    out_data                                                                                               = out_b | (out_g << 8) | (out_r << 16);
                    dst                                                                                                    = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l];
                    dst                                                                                                    = bitop(out_data, dst, mystique->dwgreg.dwgctrl_running);
                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l]);
                    svga->changedvram[((mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                    break;

                default:
                    mystique_unsupported("ILOAD_SCALE_HIGH RSTR/RPL BUYUV pwidth %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
            }
        }

        mystique->dwgreg.ar[6] += mystique->dwgreg.ar[2];
        if ((int32_t) mystique->dwgreg.ar[6] >= 0) {
            mystique->dwgreg.ar[6] -= 65536;
            size -= 16;

            mystique->dwgreg.lastpix_r = r;
            mystique->dwgreg.lastpix_g = g;
            mystique->dwgreg.lastpix_b = b;
            r                          = next_r;
            g                          = next_g;
            b                          = next_b;
        }

        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
            mystique->dwgreg.ar[6]     = mystique->dwgreg.ar[2] - (mystique->dwgreg.fxright - mystique->dwgreg.fxleft);
            mystique->dwgreg.lastpix_r = 0;
            mystique->dwgreg.lastpix_g = 0;
            mystique->dwgreg.lastpix_b = 0;

            mystique->dwgreg.length_cur--;
            if (!mystique->dwgreg.length_cur) {
                mystique->busy = 0;
                mystique->blitter_complete_refcount++;
                break;
            }
            break;
        } else
            mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
    }
}

static void
blit_iload_iload_highv(mystique_t *mystique, uint32_t data, UNUSED(int size))
{
    const uint8_t *src0;
    uint8_t       *src1;

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
        case DWGCTRL_BLTMOD_BUYUV:
            if (!mystique->dwgreg.highv_line) {
                mystique->dwgreg.highv_data = data;
                mystique->dwgreg.highv_line = 1;
                return;
            }
            mystique->dwgreg.highv_line = 0;

            src0 = (uint8_t *) &mystique->dwgreg.highv_data;
            src1 = (uint8_t *) &data;

            src1[0] = ((src0[0] * mystique->dwgreg.beta) + (src1[0] * (16 - mystique->dwgreg.beta))) >> 4;
            src1[1] = ((src0[1] * mystique->dwgreg.beta) + (src1[1] * (16 - mystique->dwgreg.beta))) >> 4;
            src1[2] = ((src0[2] * mystique->dwgreg.beta) + (src1[2] * (16 - mystique->dwgreg.beta))) >> 4;
            src1[3] = ((src0[3] * mystique->dwgreg.beta) + (src1[3] * (16 - mystique->dwgreg.beta))) >> 4;
            blit_iload_iload_high(mystique, data, 32);
            break;

        default:
            mystique_unsupported("blit_iload_iload_highv bltmod %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK);
            break;
    }
}

/* ILOAD_FILTER: horizontal up-scaling (2x or more) with simple filtering. A
   source line of n pixels is first filtered to 2n-1 pixels (between each two neighbours, their
   average), and that line is then replicated as in ILOAD_SCALE: ar2 = 2n-1, ar6 = (2n-1) - dst. */
static int
blit_iload_filter_pixel(mystique_t *mystique, int r, int g, int b)
{
    svga_t  *svga = &mystique->svga;
    uint32_t addr;
    uint32_t dst;

    while (1) {
        if (mystique->dwgreg.xdst >= mystique->dwgreg.cxleft && mystique->dwgreg.xdst <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                case MACCESS_PWIDTH_16:
                    addr                            = (mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_w;
                    dst                             = bitop((b >> 3) | ((g >> 2) << 5) | ((r >> 3) << 11), ((uint16_t *) svga->vram)[addr], mystique->dwgreg.dwgctrl_running);
                    ((uint16_t *) svga->vram)[addr] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[addr]);
                    svga->changedvram[addr >> 11]   = svga->monitor->mon_changeframecount;
                    break;
                case MACCESS_PWIDTH_32:
                    addr                            = (mystique->dwgreg.ydst_lin + mystique->dwgreg.xdst) & mystique->vram_mask_l;
                    dst                             = bitop(b | (g << 8) | (r << 16), ((uint32_t *) svga->vram)[addr], mystique->dwgreg.dwgctrl_running);
                    ((uint32_t *) svga->vram)[addr] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[addr]);
                    svga->changedvram[addr >> 10]   = svga->monitor->mon_changeframecount;
                    break;

                default:
                    mystique_unsupported("ILOAD_FILTER pwidth %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
                    break;
            }
        }

        mystique->dwgreg.ar[6] += mystique->dwgreg.ar[2];
        mystique->dwgreg.xdst = (mystique->dwgreg.xdst + 1) & 0xffff;
        if (mystique->dwgreg.xdst == mystique->dwgreg.fxright) {
            /* End of the line: the rest of its data is padding. */
            mystique->dwgreg.xdst = mystique->dwgreg.fxleft;
            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
            mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
            mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
            mystique->dwgreg.ar[6]            = mystique->dwgreg.ar[2] - (mystique->dwgreg.fxright - mystique->dwgreg.fxleft);
            mystique->dwgreg.filter_have_prev = 0;
            mystique->dwgreg.length_cur--;
            if (!mystique->dwgreg.length_cur) {
                mystique->busy = 0;
                mystique->blitter_complete_refcount++;
            }
            return 1;
        }
        if ((int32_t) mystique->dwgreg.ar[6] >= 0) {
            mystique->dwgreg.ar[6] -= (mystique->dwgreg.fxright - mystique->dwgreg.fxleft);
            return 0;
        }
    }
}

/* One source pixel: the filtered pixel between it and the previous one first, then itself.
   Returns 1 at the end of a line. */
static int
blit_iload_filter_source(mystique_t *mystique, int r, int g, int b)
{
    if (mystique->dwgreg.filter_have_prev) {
        if (blit_iload_filter_pixel(mystique, (mystique->dwgreg.lastpix_r + r) >> 1, (mystique->dwgreg.lastpix_g + g) >> 1, (mystique->dwgreg.lastpix_b + b) >> 1))
            return 1;
    }
    mystique->dwgreg.lastpix_r        = r;
    mystique->dwgreg.lastpix_g        = g;
    mystique->dwgreg.lastpix_b        = b;
    mystique->dwgreg.filter_have_prev = 1;
    return blit_iload_filter_pixel(mystique, r, g, b);
}

static void
blit_iload_iload_filter(mystique_t *mystique, uint32_t data)
{
    int y0;
    int y1;
    int u;
    int v;
    int dR;
    int dG;
    int dB;
    int r;
    int g;
    int b;

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
        case DWGCTRL_BLTMOD_BUYUV:
            y0 = (298 * ((int) (data & 0xff) - 16)) >> 8;
            u  = ((data >> 8) & 0xff) - 0x80;
            y1 = (298 * ((int) ((data >> 16) & 0xff) - 16)) >> 8;
            v  = ((data >> 24) & 0xff) - 0x80;

            dR = (409 * v) >> 8;
            dG = (100 * u + 208 * v) >> 8;
            dB = (516 * u) >> 8;

            r = y0 + dR;
            CLAMP(r);
            g = y0 - dG;
            CLAMP(g);
            b = y0 + dB;
            CLAMP(b);
            if (blit_iload_filter_source(mystique, r, g, b) || !mystique->busy)
                break;

            r = y1 + dR;
            CLAMP(r);
            g = y1 - dG;
            CLAMP(g);
            b = y1 + dB;
            CLAMP(b);
            blit_iload_filter_source(mystique, r, g, b);
            break;

        case DWGCTRL_BLTMOD_BU32BGR:
        case DWGCTRL_BLTMOD_BU32RGB:
            blit_iload_filter_source(mystique, (data >> 16) & 0xff, (data >> 8) & 0xff, data & 0xff);
            break;

        default:
            mystique_unsupported("blit_iload_iload_filter bltmod %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK);
            break;
    }
}

static void
blit_iload_write(mystique_t *mystique, uint32_t data, int size)
{
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) {
        case DWGCTRL_OPCODE_ILOAD:
            blit_iload_iload(mystique, data, size);
            break;

        case DWGCTRL_OPCODE_ILOAD_SCALE:
            blit_iload_iload_scale(mystique, data, size);
            break;

        case DWGCTRL_OPCODE_ILOAD_HIGH:
            blit_iload_iload_high(mystique, data, size);
            break;

        case DWGCTRL_OPCODE_ILOAD_HIGHV:
            blit_iload_iload_highv(mystique, data, size);
            break;

        case DWGCTRL_OPCODE_ILOAD_FILTER:
            blit_iload_iload_filter(mystique, data);
            break;

        default:
            mystique_unsupported("blit_iload_write: bad opcode %08x\n", mystique->dwgreg.dwgctrl_running);
    }

    if (!mystique->busy)
        mystique_g200_org_undo(mystique);
}

static int
z_check(uint16_t z, uint16_t old_z, uint32_t z_mode) // mystique->dwgreg.dwgctrl & DWGCTRL_ZMODE_MASK)
{
    switch (z_mode) {
        case DWGCTRL_ZMODE_ZE:
            return (z == old_z);
        case DWGCTRL_ZMODE_ZNE:
            return (z != old_z);
        case DWGCTRL_ZMODE_ZLT:
            return (z < old_z);
        case DWGCTRL_ZMODE_ZLTE:
            return (z <= old_z);
        case DWGCTRL_ZMODE_ZGT:
            return (z > old_z);
        case DWGCTRL_ZMODE_ZGTE:
            return (z >= old_z);

        case DWGCTRL_ZMODE_NOZCMP:
        default:
            return 1;
    }
}

static int
z_check_32(uint32_t z, uint32_t old_z, uint32_t z_mode) // mystique->dwgreg.dwgctrl & DWGCTRL_ZMODE_MASK)
{
    switch (z_mode) {
        case DWGCTRL_ZMODE_ZE:
            return (z == old_z);
        case DWGCTRL_ZMODE_ZNE:
            return (z != old_z);
        case DWGCTRL_ZMODE_ZLT:
            return (z < old_z);
        case DWGCTRL_ZMODE_ZLTE:
            return (z <= old_z);
        case DWGCTRL_ZMODE_ZGT:
            return (z > old_z);
        case DWGCTRL_ZMODE_ZGTE:
            return (z >= old_z);

        case DWGCTRL_ZMODE_NOZCMP:
        default:
            return 1;
    }
}

static void
blit_line(mystique_t *mystique, int closed, int autoline)
{
    svga_t  *svga = &mystique->svga;
    uint32_t src = 0;
    uint32_t dst;
    uint32_t old_dst;
    int      x = mystique->dwgreg.xdst;
    int      z_write;
    int      pattern_x, pattern_y;
    bool     transc = !!(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC);

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RSTR:
        case DWGCTRL_ATYPE_RPL:
            while (mystique->dwgreg.length >= 0) {
                if (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                    pattern_y = ((mystique->dwgreg.funcnt % (mystique->dwgreg.stylelen + 1)) >> 4) & 0x7;
                    pattern_x = (mystique->dwgreg.funcnt % (mystique->dwgreg.stylelen + 1)) & 0xf;
                    if (!transc || (mystique->dwgreg.pattern[pattern_y][pattern_x]))
                    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                        case MACCESS_PWIDTH_8:
                            src = mystique->dwgreg.pattern[pattern_y][pattern_x] ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                            dst = svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask];

                            dst                                                                              = bitop(src, dst, mystique->dwgreg.dwgctrl_running);
                            if (closed) {
                                svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && ((mystique->dwgreg.err > 0) || (mystique->dwgreg.err < 0)) && !autoline) {
                                svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && autoline) {
                                svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                            }
                            break;

                        case MACCESS_PWIDTH_16:
                            src = mystique->dwgreg.pattern[pattern_y][pattern_x] ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                            dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w];

                            dst                                                                                = bitop(src, dst, mystique->dwgreg.dwgctrl_running);
                            if (closed) {
                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && ((mystique->dwgreg.err > 0) || (mystique->dwgreg.err < 0)) && !autoline) {
                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && autoline) {
                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                            }
                            break;

                        case MACCESS_PWIDTH_24:
                            src = mystique->dwgreg.pattern[pattern_y][pattern_x] ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                            old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask];

                            dst                                                                                    = bitop(src, old_dst, mystique->dwgreg.dwgctrl_running);
                            if (closed) {
                                *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && ((mystique->dwgreg.err > 0) || (mystique->dwgreg.err < 0)) && !autoline) {
                                *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && autoline) {
                                *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                            }
                            break;

                        case MACCESS_PWIDTH_32:
                            src = mystique->dwgreg.pattern[pattern_y][pattern_x] ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                            dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l];

                            dst                                                                                = bitop(src, dst, mystique->dwgreg.dwgctrl_running);
                            if (closed) {
                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && ((mystique->dwgreg.err > 0) || (mystique->dwgreg.err < 0)) && !autoline) {
                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                            } else if (!closed && (mystique->dwgreg.length > 0) && autoline) {
                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                            }
                            break;

                        default:
                            mystique_unsupported("LINE RSTR/RPL PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                    }
                }

                if (!mystique->dwgreg.length)
                    break;

                if (mystique->dwgreg.sgn.sdydxl)
                    x += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                else {
                    mystique->dwgreg.ydst += (mystique->dwgreg.sgn.sdy ? -1 : 1);
                    mystique->dwgreg.ydst &= 0x7fffff;
                    mystique->dwgreg.ydst_lin += (mystique->dwgreg.sgn.sdy ? -(mystique->dwgreg.pitch & PITCH_MASK) : (mystique->dwgreg.pitch & PITCH_MASK));
                }
                if (mystique->dwgreg.err >= 0) {
                    mystique->dwgreg.err += mystique->dwgreg.k2;
                    if (mystique->dwgreg.sgn.sdydxl) {
                        mystique->dwgreg.ydst += (mystique->dwgreg.sgn.sdy ? -1 : 1);
                        mystique->dwgreg.ydst &= 0x7fffff;
                        mystique->dwgreg.ydst_lin += (mystique->dwgreg.sgn.sdy ? -(mystique->dwgreg.pitch & PITCH_MASK) : (mystique->dwgreg.pitch & PITCH_MASK));
                    } else
                        x += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                } else
                    mystique->dwgreg.err += mystique->dwgreg.k1;

                mystique->dwgreg.length--;
                mystique->dwgreg.funcnt--;
            }
            break;

        case DWGCTRL_ATYPE_I:
        case DWGCTRL_ATYPE_ZI:
            z_write = ((mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) == DWGCTRL_ATYPE_ZI);
            for (int left = mystique->dwgreg.length + (closed ? 1 : 0); left > 0; left--) {
                const int diagonal = (mystique->dwgreg.err >= 0);

                if (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                    bool z_check_pass = false;
                    if (mystique->maccess_running & MACCESS_ZWIDTH) {
                        uint32_t  z     = (mystique->dwgreg.extended_dr[0] & (1ull << 47ull)) ? 0 : (mystique->dwgreg.extended_dr[0] >> 15ull);
                        uint32_t *z_p   = (uint32_t *) &svga->vram[(mystique->dwgreg.ydst_lin * 4 + mystique->dwgreg.zorg) & mystique->vram_mask];
                        uint32_t  old_z = z_p[x];
                        z_check_pass = z_check_32(z, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                        if (z_write && z_check_pass) {
                            z_p[x] = z;
                        }
                    } else {
                        uint16_t  z     = ((int32_t) mystique->dwgreg.dr[0] < 0) ? 0 : (mystique->dwgreg.dr[0] >> 15);
                        uint16_t *z_p   = (uint16_t *) &svga->vram[(mystique->dwgreg.ydst_lin * 2 + mystique->dwgreg.zorg) & mystique->vram_mask];
                        uint16_t  old_z = z_p[x];
                        z_check_pass = z_check(z, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                        if (z_write && z_check_pass) {
                            z_p[x] = z;
                        }
                    }

                    if (z_check_pass) {
                        int r = 0;
                        int g = 0;
                        int b = 0;

                        switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                            case MACCESS_PWIDTH_8:
                                if (!(mystique->dwgreg.dr[4] & (1 << 23)))
                                    r = (mystique->dwgreg.dr[4] >> 20) & 0x7;
                                if (!(mystique->dwgreg.dr[8] & (1 << 23)))
                                    g = (mystique->dwgreg.dr[8] >> 20) & 0x7;
                                if (!(mystique->dwgreg.dr[12] & (1 << 23)))
                                    b = (mystique->dwgreg.dr[12] >> 21) & 0x3;
                                dst = (r << 5) | (g << 2) | b;

                                ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(dst, ((uint8_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_16:
                                if (!(mystique->dwgreg.dr[4] & (1 << 23)))
                                    r = (mystique->dwgreg.dr[4] >> 18) & 0x1f;
                                if (!(mystique->dwgreg.dr[8] & (1 << 23)))
                                    g = (mystique->dwgreg.dr[8] >> 17) & 0x3f;
                                if (!(mystique->dwgreg.dr[12] & (1 << 23)))
                                    b = (mystique->dwgreg.dr[12] >> 18) & 0x1f;
                                dst = (r << 11) | (g << 5) | b;

                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_24:
                                old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask];
                                if (!(mystique->dwgreg.dr[4] & (1 << 23)))
                                    r = (mystique->dwgreg.dr[4] >> 15) & 0xff;
                                if (!(mystique->dwgreg.dr[8] & (1 << 23)))
                                    g = (mystique->dwgreg.dr[8] >> 15) & 0xff;
                                if (!(mystique->dwgreg.dr[12] & (1 << 23)))
                                    b = (mystique->dwgreg.dr[12] >> 15) & 0xff;
                                dst = (r << 16) | (g << 8) | b;

                                ((uint32_t *) svga->vram)[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT(dst | (old_dst & 0xFF000000), ((uint32_t *) svga->vram)[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_32:
                                if (!(mystique->dwgreg.dr[4] & (1 << 23)))
                                    r = (mystique->dwgreg.dr[4] >> 15) & 0xff;
                                if (!(mystique->dwgreg.dr[8] & (1 << 23)))
                                    g = (mystique->dwgreg.dr[8] >> 15) & 0xff;
                                if (!(mystique->dwgreg.dr[12] & (1 << 23)))
                                    b = (mystique->dwgreg.dr[12] >> 15) & 0xff;
                                dst = (r << 16) | (g << 8) | b;

                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                break;

                            default:
                                mystique_unsupported("LINE I/ZI PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                        }
                    }
                }

                if (mystique->dwgreg.sgn.sdydxl)
                    x += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                else
                    mystique->dwgreg.ydst_lin += (mystique->dwgreg.sgn.sdy ? -(mystique->dwgreg.pitch & PITCH_MASK) : (mystique->dwgreg.pitch & PITCH_MASK));

                if (diagonal) {
                    mystique->dwgreg.err += mystique->dwgreg.k2;

                    if (mystique->dwgreg.sgn.sdydxl)
                        mystique->dwgreg.ydst_lin += (mystique->dwgreg.sgn.sdy ? -(mystique->dwgreg.pitch & PITCH_MASK) : (mystique->dwgreg.pitch & PITCH_MASK));
                    else
                        x += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                } else
                    mystique->dwgreg.err += mystique->dwgreg.k1;

                /* Beige: a diagonal step has increments of its own (DR3, 7, 11 and 15), which
                   take the place of the major axis's. */
                if (mystique->maccess_running & MACCESS_ZWIDTH) {
                    mystique->dwgreg.extended_dr[0] += mystique->dwgreg.extended_dr[diagonal ? 3 : 2];
                    mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
                } else {
                    mystique->dwgreg.dr[0] += mystique->dwgreg.dr[diagonal ? 3 : 2];
                    mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)mystique->dwgreg.dr[0] << 16ull);
                }
                mystique->dwgreg.dr[4] += mystique->dwgreg.dr[diagonal ? 7 : 6];
                mystique->dwgreg.dr[8] += mystique->dwgreg.dr[diagonal ? 11 : 10];
                mystique->dwgreg.dr[12] += mystique->dwgreg.dr[diagonal ? 15 : 14];
            }
            mystique->dwgreg.length = 0;
            break;

        default:
#if 0
            pclog("Unknown atype %03x %08x LINE\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
#endif
            break;
    }

    mystique->blitter_complete_refcount++;
}

static void mystique_g200_line_3d(mystique_t *mystique, int closed);

static void
blit_line_start(mystique_t *mystique, int closed, int autoline)
{
    const uint32_t atype = mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK;

    int start_x = (int32_t) mystique->dwgreg.ar[5];
    int start_y = (int32_t) mystique->dwgreg.ar[6];
    int end_x   = (int32_t) mystique->dwgreg.ar[0];
    int end_y   = (int32_t) mystique->dwgreg.ar[2];
    int dx      = end_x - start_x;
    int dy      = end_y - start_y;

    if (autoline) {
        if (ABS(dx) > ABS(dy)) {
            mystique->dwgreg.sgn.sdydxl = 1;
            mystique->dwgreg.k1         = 2 * ABS(dy);
            mystique->dwgreg.err        = 2 * ABS(dy) - ABS(dx) - ((start_y > end_y) ? 1 : 0);
            mystique->dwgreg.k2         = 2 * ABS(dy) - 2 * ABS(dx);
            mystique->dwgreg.length     = ABS(end_x - start_x);
        } else {
            mystique->dwgreg.sgn.sdydxl = 0;
            mystique->dwgreg.k1         = 2 * ABS(dx);
            mystique->dwgreg.err        = 2 * ABS(dx) - ABS(dy) - ((start_y > end_y) ? 1 : 0);
            mystique->dwgreg.k2         = 2 * ABS(dx) - 2 * ABS(dy);
            mystique->dwgreg.length     = ABS(end_y - start_y);
        }
        mystique->dwgreg.sgn.sdxl = (start_x > end_x) ? 1 : 0;
        mystique->dwgreg.sgn.sdy  = (start_y > end_y) ? 1 : 0;
    } else {
        mystique->dwgreg.k1  = (int32_t) mystique->dwgreg.ar[0];
        mystique->dwgreg.err = (int32_t) mystique->dwgreg.ar[1];
        mystique->dwgreg.k2  = (int32_t) mystique->dwgreg.ar[2];
    }

    if ((mystique->type == MGA_G200) && ((atype == DWGCTRL_ATYPE_I) || (atype == DWGCTRL_ATYPE_ZI)))
        mystique_g200_line_3d(mystique, closed);
    else
        blit_line(mystique, closed, autoline);

    if (autoline) {
        mystique->dwgreg.ar[5]    = end_x;
        mystique->dwgreg.xdst     = end_x;
        mystique->dwgreg.ar[6]    = end_y;
        mystique->dwgreg.ydst     = end_y;
        mystique->dwgreg.ydst_lin = (mga_ydst(mystique) * (int32_t) (mystique->dwgreg.pitch & PITCH_MASK)) + mystique->dwgreg.ydstorg;
        if (mystique->g200.org_applied)
            mystique->dwgreg.ydst_lin += mystique->g200.dst_off;
    }
}

static void
blit_trap(mystique_t *mystique)
{
    svga_t   *svga = &mystique->svga;
    uint64_t  z_back_32;
    uint32_t  z_back;
    uint32_t  r_back;
    uint32_t  g_back;
    uint32_t  b_back;
    int       z_write;
    int       y;
    int       err_l = (int32_t)mystique->dwgreg.ar[1];
    int       err_r = (int32_t)mystique->dwgreg.ar[4];
    const int trans_sel = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    bool transc = !!(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC);

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_BLK:
        case DWGCTRL_ATYPE_RPL:
            for (y = 0; y < mystique->dwgreg.length; y++) {
                uint8_t const *const trans = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
                int16_t              x_l   = mystique->dwgreg.fxleft & 0xffff;
                int16_t              x_r   = mystique->dwgreg.fxright & 0xffff;
                int                  yoff  = (mystique->dwgreg.yoff + mystique->dwgreg.ydst) & 7;
                int                  len;

                if (x_l > x_r)
                    len = x_l - x_r;
                else
                    len = x_r - x_l;

                while (len > 0) {
                    if (x_l >= mystique->dwgreg.cxleft && x_l <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && trans[x_l & 3]) {
                        int      xoff    = (mystique->dwgreg.xoff + (x_l & 7)) & 15;
                        int      pattern = mystique->dwgreg.pattern[yoff][xoff];
                        uint32_t dst;

                        if (!transc || pattern)
                        switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                            case MACCESS_PWIDTH_8:
                                svga->vram[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask] = MGA_PLNWT((pattern ? mystique->dwgreg.fcol : mystique->dwgreg.bcol) & 0xff, svga->vram[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_16:
                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w] = MGA_PLNWT((pattern ? mystique->dwgreg.fcol : mystique->dwgreg.bcol) & 0xffff, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_24:
                                dst                                                                                        = *(uint32_t *) (&svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask]) & 0xff000000;
                                *(uint32_t *) (&svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask]) = MGA_PLNWT(((pattern ? mystique->dwgreg.fcol : mystique->dwgreg.bcol) & 0xffffff) | dst, *(uint32_t *) (&svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask]));
                                svga->changedvram[(((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask) >> 12]   = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_32:
                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l] = MGA_PLNWT(pattern ? mystique->dwgreg.fcol : mystique->dwgreg.bcol, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                break;

                            default:
                                mystique_unsupported("TRAP BLK/RPL PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                        }
                    }
                    len--;
                    x_l++;
                }

                while ((err_l < 0) && mystique->dwgreg.ar[0]) {
                    err_l += mystique->dwgreg.ar[0];
                    mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                }
                err_l += mystique->dwgreg.ar[2];

                while ((err_r < 0) && mystique->dwgreg.ar[6]) {
                    err_r += mystique->dwgreg.ar[6];
                    mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
                }
                err_r += mystique->dwgreg.ar[5];

                mystique->dwgreg.ydst++;
                mystique->dwgreg.ydst &= 0x7fffff;
                mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);

                mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
            }
            break;

        case DWGCTRL_ATYPE_RSTR:
            for (y = 0; y < mystique->dwgreg.length; y++) {
                uint8_t const *const trans = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
                int16_t              x_l   = mystique->dwgreg.fxleft & 0xffff;
                int16_t              x_r   = mystique->dwgreg.fxright & 0xffff;
                int                  yoff  = (mystique->dwgreg.yoff + mystique->dwgreg.ydst) & 7;
                int                  len;

                if (x_l > x_r)
                    len = x_l - x_r;
                else
                    len = x_r - x_l;

                while (len > 0) {
                    if (x_l >= mystique->dwgreg.cxleft && x_l <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && trans[x_l & 3]) {
                        int      xoff    = (mystique->dwgreg.xoff + (x_l & 7)) & 15;
                        int      pattern = mystique->dwgreg.pattern[yoff][xoff];
                        uint32_t src     = pattern ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                        uint32_t dst;
                        uint32_t old_dst;

                        if (!transc || pattern)
                        switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                            case MACCESS_PWIDTH_8:
                                dst = svga->vram[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask];

                                dst                                                                                = bitop(src, dst, mystique->dwgreg.dwgctrl_running);
                                svga->vram[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_16:
                                dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w];

                                dst                                                                                  = bitop(src, dst, mystique->dwgreg.dwgctrl_running);
                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_24:
                                old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask];

                                dst                                                                                      = bitop(src, old_dst, mystique->dwgreg.dwgctrl_running);
                                *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask]);
                                svga->changedvram[(((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                break;

                            case MACCESS_PWIDTH_32:
                                dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l];

                                dst                                                                                  = bitop(src, dst, mystique->dwgreg.dwgctrl_running);
                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                break;

                            default:
                                mystique_unsupported("TRAP RSTR PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                        }
                    }
                    x_l++;
                    len--;
                }

                while ((err_l < 0) && mystique->dwgreg.ar[0]) {
                    err_l += mystique->dwgreg.ar[0];
                    mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                }
                err_l += mystique->dwgreg.ar[2];

                while ((err_r < 0) && mystique->dwgreg.ar[6]) {
                    err_r += mystique->dwgreg.ar[6];
                    mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
                }
                err_r += mystique->dwgreg.ar[5];

                mystique->dwgreg.ydst++;
                mystique->dwgreg.ydst &= 0x7fffff;
                mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);

                mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
            }
            break;

        case DWGCTRL_ATYPE_I:
        case DWGCTRL_ATYPE_ZI:
            z_write = ((mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) == DWGCTRL_ATYPE_ZI);

            for (y = 0; y < mystique->dwgreg.length; y++) {
                uint8_t const *const trans   = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
                uint16_t            *z_p     = (uint16_t *) &svga->vram[(mystique->dwgreg.ydst_lin * ((mystique->maccess_running & MACCESS_ZWIDTH) ? 4 : 2) + mystique->dwgreg.zorg) & mystique->vram_mask];
                int16_t              x_l     = mystique->dwgreg.fxleft & 0xffff;
                int16_t              x_r     = mystique->dwgreg.fxright & 0xffff;
                int16_t              old_x_l = x_l;
                int                  dx;

                z_back_32 = mystique->dwgreg.extended_dr[0];

                z_back = mystique->dwgreg.dr[0];
                r_back = mystique->dwgreg.dr[4];
                g_back = mystique->dwgreg.dr[8];
                b_back = mystique->dwgreg.dr[12];

                while (x_l != x_r) {
                    if (x_l >= mystique->dwgreg.cxleft && x_l <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && trans[x_l & 3]) {
                        bool z_check_pass = false;
                        if (mystique->maccess_running & MACCESS_ZWIDTH) {
                            uint32_t z     = (mystique->dwgreg.extended_dr[0] & (1ull << 47ull)) ? 0 : (mystique->dwgreg.extended_dr[0] >> 15ull);
                            uint32_t old_z = *(uint32_t*)&z_p[x_l * 2];
                            z_check_pass = z_check_32(z, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                        } else {
                            uint16_t z     = ((int32_t) mystique->dwgreg.dr[0] < 0) ? 0 : (mystique->dwgreg.dr[0] >> 15);
                            uint16_t old_z = z_p[x_l];
                            z_check_pass = z_check(z, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                        }

                        if (z_check_pass) {
                            uint32_t dst = 0;
                            uint32_t old_dst;
                            int      r = 0;
                            int      g = 0;
                            int      b = 0;

                            if (!(mystique->dwgreg.dr[4] & (1 << 23)))
                                r = (mystique->dwgreg.dr[4] >> 15) & 0xff;
                            if (!(mystique->dwgreg.dr[8] & (1 << 23)))
                                g = (mystique->dwgreg.dr[8] >> 15) & 0xff;
                            if (!(mystique->dwgreg.dr[12] & (1 << 23)))
                                b = (mystique->dwgreg.dr[12] >> 15) & 0xff;

                            if (z_write) {
                                if (mystique->maccess_running & MACCESS_ZWIDTH) {
                                    *(uint32_t*)(&z_p[x_l * 2]) = (mystique->dwgreg.extended_dr[0] & (1ull << 47ull)) ? 0 : (mystique->dwgreg.extended_dr[0] >> 15ull);
                                }
                                else
                                    z_p[x_l] = ((int32_t) mystique->dwgreg.dr[0] < 0) ? 0 : (mystique->dwgreg.dr[0] >> 15);
                            }

                            switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                case MACCESS_PWIDTH_8:
                                    svga->vram[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                    break;

                                case MACCESS_PWIDTH_16:
                                    dst                                                                                  = dither(mystique, r, g, b, x_l & 1, mystique->dwgreg.selline & 1);
                                    ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                    break;

                                case MACCESS_PWIDTH_24:
                                    old_dst                                                                                    = *(uint32_t *) (&svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask]) & 0xff000000;
                                    *(uint32_t *) (&svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask]) = MGA_PLNWT(old_dst | dst, *(uint32_t *) (&svga->vram[((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask]));
                                    svga->changedvram[(((mystique->dwgreg.ydst_lin + x_l) * 3) & mystique->vram_mask) >> 12]   = svga->monitor->mon_changeframecount;
                                    break;

                                case MACCESS_PWIDTH_32:
                                    ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l] = MGA_PLNWT(b | (g << 8) | (r << 16), ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l]);
                                    svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                    break;

                                default:
                                    mystique_unsupported("TRAP BLK/RPL PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                            }
                        }
                    }

                    if (mystique->maccess_running & MACCESS_ZWIDTH) {
                        mystique->dwgreg.extended_dr[0] += mystique->dwgreg.extended_dr[2];
                        mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
                    } else {
                        mystique->dwgreg.dr[0] += mystique->dwgreg.dr[2];
                        mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)mystique->dwgreg.dr[0] << 16ull);
                    }
                    mystique->dwgreg.dr[4] += mystique->dwgreg.dr[6];
                    mystique->dwgreg.dr[8] += mystique->dwgreg.dr[10];
                    mystique->dwgreg.dr[12] += mystique->dwgreg.dr[14];

                    if (x_l > x_r)
                        x_l--;
                    else
                        x_l++;
                }

                if (mystique->maccess_running & MACCESS_ZWIDTH) {
                    mystique->dwgreg.extended_dr[0] = z_back_32 + mystique->dwgreg.extended_dr[3];
                    mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
                } else {
                    mystique->dwgreg.dr[0] = z_back + mystique->dwgreg.dr[3];
                    mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)mystique->dwgreg.dr[0] << 16ull);
                }
                mystique->dwgreg.dr[4]  = r_back + mystique->dwgreg.dr[7];
                mystique->dwgreg.dr[8]  = g_back + mystique->dwgreg.dr[11];
                mystique->dwgreg.dr[12] = b_back + mystique->dwgreg.dr[15];

                while ((int32_t) mystique->dwgreg.ar[1] < 0 && mystique->dwgreg.ar[0]) {
                    mystique->dwgreg.ar[1] += mystique->dwgreg.ar[0];
                    mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                }
                mystique->dwgreg.ar[1] += mystique->dwgreg.ar[2];

                while ((int32_t) mystique->dwgreg.ar[4] < 0 && mystique->dwgreg.ar[6]) {
                    mystique->dwgreg.ar[4] += mystique->dwgreg.ar[6];
                    mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
                }
                mystique->dwgreg.ar[4] += mystique->dwgreg.ar[5];

                dx = (int16_t) ((mystique->dwgreg.fxleft - old_x_l) & 0xffff);
                if (mystique->maccess_running & MACCESS_ZWIDTH) {
                    mystique->dwgreg.extended_dr[0] += dx * mystique->dwgreg.extended_dr[2];
                    mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
                } else {
                    mystique->dwgreg.dr[0] += dx * mystique->dwgreg.dr[2];
                    mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)mystique->dwgreg.dr[0] << 16ull);
                }
                mystique->dwgreg.dr[4] += dx * mystique->dwgreg.dr[6];
                mystique->dwgreg.dr[8] += dx * mystique->dwgreg.dr[10];
                mystique->dwgreg.dr[12] += dx * mystique->dwgreg.dr[14];

                mystique->dwgreg.ydst++;
                mystique->dwgreg.ydst &= 0x7fffff;
                mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);

                mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
            }
            break;

        default:
#if 0
            pclog("Unknown atype %03x %08x TRAP\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
#endif
            break;
    }

    mystique->blitter_complete_refcount++;
}

/* Beige: the texel format, TEXCTL texformat <2:0> before the G200, tformat <3:0> on it
   (which adds TW32 and TW422). */
static inline int
mystique_texformat(const mystique_t *mystique)
{
    return (int) (mystique->dwgreg.texctl & ((mystique->type == MGA_G200) ? 0xf : TEXCTL_TEXFORMAT_MASK));
}

static uint16_t texture_texel_fetch(mystique_t *mystique, int *tex_r, int *tex_g, int *tex_b, int *tex_a, int *atransp, int s, int t, int tex_pitch)
{
    const unsigned int w_mask    = (mystique->dwgreg.texwidth & TEXWIDTH_TWMASK_MASK) >> TEXWIDTH_TWMASK_SHIFT;
    const unsigned int h_mask    = (mystique->dwgreg.texheight & TEXHEIGHT_THMASK_MASK) >> TEXHEIGHT_THMASK_SHIFT;
    const unsigned int palsel    = mystique->dwgreg.texctl & TEXCTL_PALSEL_MASK;
    svga_t*            svga      = &mystique->svga;
    uint16_t           src       = 0x0;

    int atransp_dummy = 0;

    if (!atransp)
        atransp = &atransp_dummy;

    if (mystique->dwgreg.texctl & TEXCTL_CLAMPU) {
        if (s < 0)
            s = 0;
        else if (s > w_mask)
            s = w_mask;
    } else
        s &= w_mask;

    if (mystique->dwgreg.texctl & TEXCTL_CLAMPV) {
        if (t < 0)
            t = 0;
        else if (t > h_mask)
            t = h_mask;
    } else
        t &= h_mask;

    switch (mystique_texformat(mystique)) {
        case TEXCTL_TEXFORMAT_TW4:
            src = svga->vram[(mystique->dwgreg.texorg + (((t * tex_pitch) + s) >> 1)) & mystique->vram_mask];
            if (s & 1)
                src >>= 4;
            else
                src &= 0xf;
            *tex_r   = mystique->lut[src | palsel].r;
            *tex_g   = mystique->lut[src | palsel].g;
            *tex_b   = mystique->lut[src | palsel].b;
            *atransp = 0;
            break;
        case TEXCTL_TEXFORMAT_TW8:
            src      = svga->vram[(mystique->dwgreg.texorg + (t * tex_pitch) + s) & mystique->vram_mask];
            *tex_r   = mystique->lut[src].r;
            *tex_g   = mystique->lut[src].g;
            *tex_b   = mystique->lut[src].b;
            *atransp = 0;
            break;
        case TEXCTL_TEXFORMAT_TW15:
            src    = *(uint16_t*)((&svga->vram[(mystique->dwgreg.texorg + ((t * tex_pitch) + s) * 2) & mystique->vram_mask]));
            *tex_r = ((src >> 10) & 0x1f) << 3;
            *tex_g = ((src >> 5) & 0x1f) << 3;
            *tex_b = (src & 0x1f) << 3;
            if (((src >> 15) & mystique->dwgreg.ta_mask) == mystique->dwgreg.ta_key)
                *atransp = 1;
            else
                *atransp = 0;
            break;
        case TEXCTL_TEXFORMAT_TW12:
            src    = *(uint16_t*)((&svga->vram[(mystique->dwgreg.texorg + ((t * tex_pitch) + s) * 2) & mystique->vram_mask]));
            *tex_r = ((src >> 8) & 0xf) << 4;
            *tex_g = ((src >> 4) & 0xf) << 4;
            *tex_b = (src & 0xf) << 4;
            *tex_a = ((src >> 12) & 0xf) << 4;
            if (mystique->dwgreg.texctl & TEXCTL_AZEROEXTEND) {
                *atransp = (((src >> 12) & 0xf) & mystique->dwgreg.ta_mask)  == mystique->dwgreg.ta_key;
            } else {
                uint8_t ta_mask = mystique->dwgreg.ta_mask ? 0xf : 0x0;
                uint8_t ta_key = mystique->dwgreg.ta_key ? 0xf : 0x0;
                *atransp = (((src >> 12) & 0xf) & ta_mask) == ta_key;
            }
            break;
        case TEXCTL_TEXFORMAT_TW16:
            src      = *(uint16_t*)((&svga->vram[(mystique->dwgreg.texorg + ((t * tex_pitch) + s) * 2) & mystique->vram_mask]));
            *tex_r   = (src >> 11) << 3;
            *tex_g   = ((src >> 5) & 0x3f) << 2;
            *tex_b   = (src & 0x1f) << 3;
            *atransp = 0;
            break;
        case TEXCTL_TEXFORMAT_TW32:
            {
                const uint32_t argb = *(uint32_t *) (&svga->vram[(mystique->dwgreg.texorg + ((t * tex_pitch) + s) * 4) & mystique->vram_mask & ~3]);

                *tex_r   = (argb >> 16) & 0xff;
                *tex_g   = (argb >> 8) & 0xff;
                *tex_b   = argb & 0xff;
                *tex_a   = argb >> 24;
                *atransp = ((argb >> 31) & mystique->dwgreg.ta_mask) == mystique->dwgreg.ta_key;
                src      = (uint16_t) argb;
            }
            break;
        case TEXCTL_TEXFORMAT_TW422:
            {
                /* two texels a dword, Y0 Cb Y1 Cr, the pair sharing its chroma: a
                   video frame as a texture (the driver's video scaler) */
                const uint32_t pair = mystique->dwgreg.texorg + ((t * tex_pitch) + (s & ~1)) * 2;
                const int      y    = svga->vram[(pair + ((s & 1) << 1)) & mystique->vram_mask];
                const int      cb   = svga->vram[(pair + 1) & mystique->vram_mask];
                const int      cr   = svga->vram[(pair + 3) & mystique->vram_mask];
                const uint32_t rgb  = mystique_g200_yuv_rgb(y, cb, cr);

                *tex_r   = (rgb >> 16) & 0xff;
                *tex_g   = (rgb >> 8) & 0xff;
                *tex_b   = rgb & 0xff;
                *tex_a   = 0xff;
                *atransp = 0;
                src      = (uint16_t) (((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x07e0) | ((rgb >> 3) & 0x001f));
            }
            break;
        default:
            mystique_unsupported("Unknown texture format %i\n", mystique_texformat(mystique));
            *atransp = 1;
            break;
    }
    return src;
}

static double lerp(double v0, double v1, double t) {
  return (1. - t) * v0 + t * v1;
}

// Taken from GZDoom.
static inline double
FixedToFloat(int fixed)
{
    return fixed * (1.0 / (1 << 16));
}

static inline void
persp_correct(mystique_t* mystique, int* s, int* t, int* q, double* s_frac, double* t_frac)
{
    const int s_shift = 20 - (mystique->dwgreg.texwidth & TEXWIDTH_TW_MASK);
    const int t_shift = 20 - (mystique->dwgreg.texheight & TEXHEIGHT_TH_MASK);
    double s_d = ((*s) >> s_shift);
    double t_d = ((*t) >> t_shift);
    double q_d = FixedToFloat(*q);

    double throwaway1 = 0;
    double throwaway2 = 0;
    if (q_d == 0.0)
        q_d = INFINITY;

    s_d *= 1. / q_d;
    t_d *= 1. / q_d;

    *s_frac = fabs(modf(s_d, &throwaway1));
    *t_frac = fabs(modf(t_d, &throwaway2));

    (void)throwaway1;
    (void)throwaway2;

    *s = s_d;
    *t = t_d;
}

static int
texture_read(mystique_t *mystique, int *tex_r, int *tex_g, int *tex_b, int *atransp, int *tex_a)
{
    const int          tex_shift = 3 + ((mystique->dwgreg.texctl & TEXCTL_TPITCH_MASK) >> TEXCTL_TPITCH_SHIFT);
    const uint16_t     tckey     = mystique->dwgreg.textrans & TEXTRANS_TCKEY_MASK;
    const uint16_t     tkmask    = (mystique->dwgreg.textrans & TEXTRANS_TKMASK_MASK) >> TEXTRANS_TKMASK_SHIFT;
    const unsigned int w_mask    = (mystique->dwgreg.texwidth & TEXWIDTH_TWMASK_MASK) >> TEXWIDTH_TWMASK_SHIFT;
    const unsigned int h_mask    = (mystique->dwgreg.texheight & TEXHEIGHT_THMASK_MASK) >> TEXHEIGHT_THMASK_SHIFT;
    uint16_t           src       = 0;
    int                s;
    int                t;
    int                tex_pitch = 1 << tex_shift;
    double             s_frac = 0;
    double             t_frac = 0;

    *tex_a = 255;

    if (mystique->type >= MGA_G100 && (mystique->dwgreg.texctl & TEXCTL_TPITCHLIN))
    {
        tex_pitch = (mystique->dwgreg.texctl & TEXCTL_TPITCHEXT_MASK) >> 9;
        if (tex_pitch == 0)
            tex_pitch = 2048;
    }

    if (mystique->dwgreg.texctl & TEXCTL_NPCEN) {
        const int s_shift = 20 - (mystique->dwgreg.texwidth & TEXWIDTH_TW_MASK);
        const int t_shift = 20 - (mystique->dwgreg.texheight & TEXHEIGHT_TH_MASK);

        s = (int32_t) mystique->dwgreg.tmr[6] >> s_shift;
        t = (int32_t) mystique->dwgreg.tmr[7] >> t_shift;
        s_frac = (((int32_t) mystique->dwgreg.tmr[6]) & ((1 << s_shift) - 1)) / (double)(1 << s_shift);
        t_frac = (((int32_t) mystique->dwgreg.tmr[7]) & ((1 << t_shift) - 1)) / (double)(1 << t_shift);
    } else {
        int q = (int32_t)mystique->dwgreg.tmr[8];
        s = (int32_t) mystique->dwgreg.tmr[6];
        t = (int32_t) mystique->dwgreg.tmr[7];

        persp_correct(mystique, &s, &t, &q, &s_frac, &t_frac);
    }

    if (mystique->dwgreg.texctl & TEXCTL_CLAMPU) {
        if (s < 0)
            s = 0;
        else if (s > w_mask)
            s = w_mask;
    } else
        s &= w_mask;

    if (mystique->dwgreg.texctl & TEXCTL_CLAMPV) {
        if (t < 0)
            t = 0;
        else if (t > h_mask)
            t = h_mask;
    } else
        t &= h_mask;

    src = texture_texel_fetch(mystique, tex_r, tex_g, tex_b, tex_a, atransp, s, t, tex_pitch);
    switch (mystique->dwgreg.texfilter & 3)
    {
        case 0:
            s_frac = t_frac = 0;
            break;
        case 1:
        case 2:
            break;
        case 3:
            s_frac = t_frac = .25;
            break;
    }
    if (s_frac && s != w_mask)
    {
        int s_tex_r = 0, s_tex_g = 0, s_tex_b = 0, s_tex_a = 255;
        texture_texel_fetch(mystique, &s_tex_r, &s_tex_g, &s_tex_b, &s_tex_a, NULL, s + 1, t, tex_pitch);
        *tex_r = (int)lerp(*tex_r, s_tex_r, s_frac);
        *tex_g = (int)lerp(*tex_g, s_tex_g, s_frac);
        *tex_b = (int)lerp(*tex_b, s_tex_b, s_frac);
        *tex_a = (int)lerp(*tex_a, s_tex_a, s_frac);
        if (*tex_r > 255) *tex_r = 255;
        if (*tex_g > 255) *tex_g = 255;
        if (*tex_b > 255) *tex_b = 255;
        if (*tex_a > 255) *tex_a = 255;
    }
    if (t_frac && t != h_mask)
    {
        int t_tex_r = 0, t_tex_g = 0, t_tex_b = 0, t_tex_a = 255;
        texture_texel_fetch(mystique, &t_tex_r, &t_tex_g, &t_tex_b, &t_tex_a, NULL, s, t + 1, tex_pitch);
        *tex_r = (int)lerp(*tex_r, t_tex_r, t_frac);
        *tex_g = (int)lerp(*tex_g, t_tex_g, t_frac);
        *tex_b = (int)lerp(*tex_b, t_tex_b, t_frac);
        *tex_a = (int)lerp(*tex_a, t_tex_a, t_frac);
        if (*tex_r > 255) *tex_r = 255;
        if (*tex_g > 255) *tex_g = 255;
        if (*tex_b > 255) *tex_b = 255;
        if (*tex_a > 255) *tex_a = 255;
    }

    return ((src & tkmask) == tckey);
}

static void
blit_texture_trap(mystique_t *mystique)
{
    svga_t   *svga = &mystique->svga;
    int       y;
    int       z_write;
    const int trans_sel = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    const int dest32    = ((mystique->maccess_running & MACCESS_PWIDTH_MASK) == MACCESS_PWIDTH_32);

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_I:
        case DWGCTRL_ATYPE_ZI:
            z_write = ((mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) == DWGCTRL_ATYPE_ZI);

            for (y = 0; y < mystique->dwgreg.length; y++) {
                uint8_t const *const trans   = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
                uint16_t            *z_p     = (uint16_t *) &svga->vram[(mystique->dwgreg.ydst_lin * ((mystique->maccess_running & MACCESS_ZWIDTH) ? 4 : 2) + mystique->dwgreg.zorg) & mystique->vram_mask];
                int16_t              x_l     = mystique->dwgreg.fxleft & 0xffff;
                int16_t              x_r     = mystique->dwgreg.fxright & 0xffff;
                int16_t              old_x_l = x_l;
                int                  dx;

                uint64_t z_back_32 = mystique->dwgreg.extended_dr[0];

                uint32_t z_back = mystique->dwgreg.dr[0];
                uint32_t r_back = mystique->dwgreg.dr[4];
                uint32_t g_back = mystique->dwgreg.dr[8];
                uint32_t b_back = mystique->dwgreg.dr[12];
                uint32_t s_back = mystique->dwgreg.tmr[6];
                uint32_t t_back = mystique->dwgreg.tmr[7];
                uint32_t q_back = mystique->dwgreg.tmr[8];
                uint32_t a_back = mystique->dwgreg.alphastart;
                uint32_t fog_back = mystique->dwgreg.fogstart;

                while (x_l != x_r) {
                    if (x_l >= mystique->dwgreg.cxleft && x_l <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && trans[x_l & 3]) {
                        bool z_check_pass = false;
                        if (mystique->maccess_running & MACCESS_ZWIDTH) {
                            uint32_t z     = (mystique->dwgreg.extended_dr[0] & (1ull << 47ull)) ? 0 : (mystique->dwgreg.extended_dr[0] >> 15ull);
                            uint32_t old_z = *(uint32_t*)&z_p[x_l * 2];
                            z_check_pass = z_check_32(z, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                        } else {
                            uint16_t z     = ((int32_t) mystique->dwgreg.dr[0] < 0) ? 0 : (mystique->dwgreg.dr[0] >> 15);
                            uint16_t old_z = z_p[x_l];
                            z_check_pass = z_check(z, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                        }

                        if (z_check_pass) {
                            int tex_r = 0;
                            int tex_g = 0;
                            int tex_b = 0;
                            int tex_a = 255;
                            int ctransp;
                            int atransp = 0;
                            int i_r = 0;
                            int i_g = 0;
                            int i_b = 0;
                            int i_a = 255;
                            int i_fog = 0;
                            uint8_t final_a = 255;

                            if (!(mystique->dwgreg.dr[4] & (1 << 23)))
                                i_r = (mystique->dwgreg.dr[4] >> 15) & 0xff;
                            if (!(mystique->dwgreg.dr[8] & (1 << 23)))
                                i_g = (mystique->dwgreg.dr[8] >> 15) & 0xff;
                            if (!(mystique->dwgreg.dr[12] & (1 << 23)))
                                i_b = (mystique->dwgreg.dr[12] >> 15) & 0xff;

                            /* A modulated texture whose colour start value is exactly 256.0 (bit 23 set,
                               bits 22:15 clear) is drawn at full brightness on real hardware, not black as
                               a negative value would be. Tomb Raider's Mystique patch sets DR4/DR8/DR12
                               to 0x00800000 for its text labels. Other values with bit 23 set stay
                               negative and give 0. With TMODULATE set, the iterated colours are only
                               used as the multiplier below, where 256 is (texel * 256) >> 8. */
                            if (mystique->dwgreg.texctl & TEXCTL_TMODULATE) {
                                if (((mystique->dwgreg.dr[4] >> 15) & 0x1ff) == 0x100)
                                    i_r = 256;
                                if (((mystique->dwgreg.dr[8] >> 15) & 0x1ff) == 0x100)
                                    i_g = 256;
                                if (((mystique->dwgreg.dr[12] >> 15) & 0x1ff) == 0x100)
                                    i_b = 256;
                            }

                            if (mystique->type >= MGA_G100)
                            {
                                if (!(mystique->dwgreg.alphastart & (1 << 23)))
                                    i_a = (mystique->dwgreg.alphastart >> 15) & 0xff;
                                else
                                    i_a = 0;

                                if (!(mystique->dwgreg.fogstart & (1 << 23)))
                                    i_fog = (mystique->dwgreg.fogstart >> 15) & 0xff;
                                else
                                    i_fog = 0;
                            }

                            ctransp = texture_read(mystique, &tex_r, &tex_g, &tex_b, &atransp, &tex_a);

                            if (mystique->type >= MGA_G100)
                            {
                                uint8_t alpha_sel = (mystique->dwgreg.alphactrl >> 24) & 3;

                                switch (alpha_sel)
                                {
                                    case 0x0: /* alpha from texture */
                                        final_a = tex_a;
                                        break;
                                    default:
                                    case 0x1: /* interpolated alpha */
                                        if ((mystique->dwgreg.alphactrl & (1 << 11)))
                                            final_a = i_a;
                                        break;
                                    case 0x2: /* modulated alpha */
                                        if (!(mystique->dwgreg.alphactrl & (1 << 11)))
                                            final_a = tex_a;
                                        else
                                            final_a = ((i_a * tex_a) >> 8) & 0xFF;
                                        break;
                                }
                            }

                            switch (mystique->dwgreg.texctl & (TEXCTL_TMODULATE | TEXCTL_STRANS | TEXCTL_ITRANS | TEXCTL_DECALCKEY)) {
                                case 0:
                                    if (ctransp)
                                        goto skip_pixel;
                                    if (atransp) {
                                        tex_r = i_r;
                                        tex_g = i_g;
                                        tex_b = i_b;
                                    }
                                    break;

                                case TEXCTL_DECALCKEY:
                                    if (ctransp) {
                                        tex_r = i_r;
                                        tex_g = i_g;
                                        tex_b = i_b;
                                    }
                                    break;

                                case (TEXCTL_STRANS | TEXCTL_DECALCKEY):
                                    if (ctransp)
                                        goto skip_pixel;
                                    break;

                                case TEXCTL_TMODULATE:
                                    if (ctransp)
                                        goto skip_pixel;
                                    if (mystique->dwgreg.texctl & TEXCTL_TMODULATE) {
                                        tex_r = (tex_r * i_r) >> 8;
                                        tex_g = (tex_g * i_g) >> 8;
                                        tex_b = (tex_b * i_b) >> 8;
                                    }
                                    break;

                                case (TEXCTL_TMODULATE | TEXCTL_STRANS):
                                    if (ctransp || atransp)
                                        goto skip_pixel;
                                    if (mystique->dwgreg.texctl & TEXCTL_TMODULATE) {
                                        tex_r = (tex_r * i_r) >> 8;
                                        tex_g = (tex_g * i_g) >> 8;
                                        tex_b = (tex_b * i_b) >> 8;
                                    }
                                    break;

                                case (TEXCTL_STRANS | TEXCTL_ITRANS | TEXCTL_DECALCKEY):
                                    if (!ctransp)
                                        goto skip_pixel;

                                    tex_r = i_r;
                                    tex_g = i_g;
                                    tex_b = i_b;
                                    break;

                                default:
                                    mystique_unsupported("Bad TEXCTL %08x %08x\n", mystique->dwgreg.texctl, mystique->dwgreg.texctl & (TEXCTL_TMODULATE | TEXCTL_STRANS | TEXCTL_ITRANS | TEXCTL_DECALCKEY));
                                    goto skip_pixel;
                            }

                            if (mystique->type >= MGA_G100 && (mystique->maccess_running & MACCESS_FOGEN))
                            {
                                tex_r = (tex_r * ((i_fog) / 255.)) + (mystique->dwgreg.fogcol >> 16) * ((255 - i_fog) / 255.);
                                tex_g = (tex_g * ((i_fog) / 255.)) + ((mystique->dwgreg.fogcol >> 8) & 0xFF) * ((255 - i_fog) / 255.);
                                tex_b = (tex_b * ((i_fog) / 255.)) + ((mystique->dwgreg.fogcol) & 0xFF) * ((255 - i_fog) / 255.);
                            }

                            if (final_a != 255)
                            {
                                {
                                    double threshold = bayer_mat[mystique->dwgreg.selline & 3][x_l & 3];
                                    double final_a_frac = (final_a) / 255.;
                                    if (final_a_frac >= threshold) {
                                        final_a = 255;
                                    } else {
                                        goto skip_pixel;
                                    }
                                }
                            }

                            if (dest32) {
                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l] = MGA_PLNWT(tex_b | (tex_g << 8) | (tex_r << 16), ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                            } else {
                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w] = MGA_PLNWT(dither(mystique, tex_r, tex_g, tex_b, x_l & 1, mystique->dwgreg.selline & 1), ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w]);
                                svga->changedvram[((mystique->dwgreg.ydst_lin + x_l) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                            }
                            if (z_write) {
                                if (mystique->maccess_running & MACCESS_ZWIDTH) {
                                    *(uint32_t*)(&z_p[x_l * 2]) = (mystique->dwgreg.extended_dr[0] & (1ull << 47ull)) ? 0 : (mystique->dwgreg.extended_dr[0] >> 15ull);
                                }
                                else
                                    z_p[x_l] = ((int32_t) mystique->dwgreg.dr[0] < 0) ? 0 : (mystique->dwgreg.dr[0] >> 15);
                            }
                        }
                    }
skip_pixel:
                    if (x_l > x_r)
                        x_l--;
                    else
                        x_l++;

                    if (mystique->maccess_running & MACCESS_ZWIDTH) {
                        mystique->dwgreg.extended_dr[0] += mystique->dwgreg.extended_dr[2];
                        mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
                    } else {
                        mystique->dwgreg.dr[0] += mystique->dwgreg.dr[2];
                        mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)mystique->dwgreg.dr[0] << 16ull);
                    }
                    mystique->dwgreg.dr[4] += mystique->dwgreg.dr[6];
                    mystique->dwgreg.dr[8] += mystique->dwgreg.dr[10];
                    mystique->dwgreg.dr[12] += mystique->dwgreg.dr[14];
                    mystique->dwgreg.tmr[6] += mystique->dwgreg.tmr[0];
                    mystique->dwgreg.tmr[7] += mystique->dwgreg.tmr[2];
                    mystique->dwgreg.tmr[8] += mystique->dwgreg.tmr[4];
                    mystique->dwgreg.fogstart += mystique->dwgreg.fogxinc;
                    mystique->dwgreg.alphastart += mystique->dwgreg.alphaxinc;
                    mystique->dwgreg.fogstart &= 0xFFFFFF;
                    mystique->dwgreg.alphastart &= 0xFFFFFF;
                }

                if (mystique->maccess_running & MACCESS_ZWIDTH) {
                    mystique->dwgreg.extended_dr[0] = z_back_32 + mystique->dwgreg.extended_dr[3];
                    mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
                } else {
                    mystique->dwgreg.dr[0] = z_back + mystique->dwgreg.dr[3];
                    mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)mystique->dwgreg.dr[0] << 16ull);
                }
                mystique->dwgreg.dr[4]      = r_back + mystique->dwgreg.dr[7];
                mystique->dwgreg.dr[8]      = g_back + mystique->dwgreg.dr[11];
                mystique->dwgreg.dr[12]     = b_back + mystique->dwgreg.dr[15];
                mystique->dwgreg.tmr[6]     = s_back + mystique->dwgreg.tmr[1];
                mystique->dwgreg.tmr[7]     = t_back + mystique->dwgreg.tmr[3];
                mystique->dwgreg.tmr[8]     = q_back + mystique->dwgreg.tmr[5];
                mystique->dwgreg.fogstart   = fog_back + mystique->dwgreg.fogyinc;
                mystique->dwgreg.alphastart = a_back + mystique->dwgreg.alphayinc;
                mystique->dwgreg.fogstart &= 0xFFFFFF;
                mystique->dwgreg.alphastart &= 0xFFFFFF;

                while ((int32_t) mystique->dwgreg.ar[1] < 0 && mystique->dwgreg.ar[0]) {
                    mystique->dwgreg.ar[1] += mystique->dwgreg.ar[0];
                    mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
                }
                mystique->dwgreg.ar[1] += mystique->dwgreg.ar[2];

                while ((int32_t) mystique->dwgreg.ar[4] < 0 && mystique->dwgreg.ar[6]) {
                    mystique->dwgreg.ar[4] += mystique->dwgreg.ar[6];
                    mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
                }
                mystique->dwgreg.ar[4] += mystique->dwgreg.ar[5];

                dx = (int16_t) ((mystique->dwgreg.fxleft - old_x_l) & 0xffff);
                if (mystique->maccess_running & MACCESS_ZWIDTH) {
                    mystique->dwgreg.extended_dr[0] += dx * mystique->dwgreg.extended_dr[2];
                    mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
                } else {
                    mystique->dwgreg.dr[0] += dx * mystique->dwgreg.dr[2];
                    mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t)mystique->dwgreg.dr[0] << 16ull);
                }
                mystique->dwgreg.dr[4] += dx * mystique->dwgreg.dr[6];
                mystique->dwgreg.dr[8] += dx * mystique->dwgreg.dr[10];
                mystique->dwgreg.dr[12] += dx * mystique->dwgreg.dr[14];
                mystique->dwgreg.tmr[6] += dx * mystique->dwgreg.tmr[0];
                mystique->dwgreg.tmr[7] += dx * mystique->dwgreg.tmr[2];
                mystique->dwgreg.tmr[8] += dx * mystique->dwgreg.tmr[4];
                mystique->dwgreg.fogstart += dx * mystique->dwgreg.fogxinc;
                mystique->dwgreg.alphastart += dx * mystique->dwgreg.alphaxinc;
                mystique->dwgreg.fogstart &= 0xFFFFFF;
                mystique->dwgreg.alphastart &= 0xFFFFFF;

                mystique->dwgreg.ydst++;
                mystique->dwgreg.ydst &= 0x7fffff;
                mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);

                mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
            }
            break;

        default:
            mystique_unsupported("Unknown atype %03x %08x TEXTURE_TRAP\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }

    mystique->blitter_complete_refcount++;
}

static void
blit_bitblt(mystique_t *mystique)
{
    svga_t   *svga = &mystique->svga;
    uint32_t  src_addr;
    int       y;
    int       x_dir     = mystique->dwgreg.sgn.scanleft ? -1 : 1;
    int16_t   x_start   = mystique->dwgreg.sgn.scanleft ? mystique->dwgreg.fxright : mystique->dwgreg.fxleft;
    int16_t   x_end     = mystique->dwgreg.sgn.scanleft ? mystique->dwgreg.fxleft : mystique->dwgreg.fxright;
    const int trans_sel = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    uint32_t  bltckey   = mystique->dwgreg.fcol;
    uint32_t  bltcmsk   = mystique->dwgreg.bcol;

    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
        case MACCESS_PWIDTH_8:
            bltckey &= 0xff;
            bltcmsk &= 0xff;
            break;
        case MACCESS_PWIDTH_16:
            bltckey &= 0xffff;
            bltcmsk &= 0xffff;
            break;
    }

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_BLK:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BMONOLEF:
                case DWGCTRL_BLTMOD_BMONOWF:
                    src_addr = mystique->dwgreg.ar[3];

                    for (y = 0; y < mystique->dwgreg.length; y++) {
                        int16_t x = x_start;

                        while (1) {
                            if (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot) {
                                uint32_t byte_addr  = (src_addr >> 3) & mystique->vram_mask;
                                int      bit_offset = ((mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) == DWGCTRL_BLTMOD_BMONOWF) ? (7 - (src_addr & 7)) : (src_addr & 7);
                                uint32_t old_dst;

                                switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                    case MACCESS_PWIDTH_8:
                                        if (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) {
                                            if (svga->vram[byte_addr] & (1 << bit_offset))
                                                svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(mystique->dwgreg.fcol, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                        } else
                                            svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT((svga->vram[byte_addr] & (1 << bit_offset)) ? mystique->dwgreg.fcol : mystique->dwgreg.bcol, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_16:
                                        if (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) {
                                            if (svga->vram[byte_addr] & (1 << bit_offset))
                                                ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(mystique->dwgreg.fcol, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                        } else
                                            ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT((svga->vram[byte_addr] & (1 << bit_offset)) ? mystique->dwgreg.fcol : mystique->dwgreg.bcol, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_24:
                                        old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask];
                                        if (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) {
                                            if (svga->vram[byte_addr] & (1 << bit_offset))
                                                *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((old_dst & 0xff000000) | (mystique->dwgreg.fcol & 0xffffff), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                        } else
                                            *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((old_dst & 0xff000000) | (((svga->vram[byte_addr] & (1 << bit_offset)) ? mystique->dwgreg.fcol : mystique->dwgreg.bcol) & 0xffffff), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                        svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_32:
                                        if (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) {
                                            if (svga->vram[byte_addr] & (1 << bit_offset))
                                                ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(mystique->dwgreg.fcol, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                        } else
                                            ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT((svga->vram[byte_addr] & (1 << bit_offset)) ? mystique->dwgreg.fcol : mystique->dwgreg.bcol, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 11] = svga->monitor->mon_changeframecount;
                                        break;

                                    default:
                                        mystique_unsupported("BITBLT DWGCTRL_ATYPE_BLK unknown MACCESS %i\n", mystique->maccess_running & MACCESS_PWIDTH_MASK);
                                }
                            }

                            if (src_addr == mystique->dwgreg.ar[0]) {
                                mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                src_addr = mystique->dwgreg.ar[3];
                                break;
                            } else
                                src_addr += x_dir;

                            if (x != x_end)  {
                                if ((x > x_end) && (x_dir == 1))
                                    x--;
                                else if ((x < x_end) && (x_dir == -1))
                                    x++;
                                else
                                    x += x_dir;
                            } else
                                break;
                        }

                        if (mystique->dwgreg.sgn.sdy)
                            mystique->dwgreg.ydst_lin -= (mystique->dwgreg.pitch & PITCH_MASK);
                        else
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                    }
                    break;

                default:
                    mystique_unsupported("BITBLT BLK %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK);
                    break;
            }
            break;

        case DWGCTRL_ATYPE_RPL:
            if (mystique->maccess_running & MACCESS_TLUTLOAD) {
                src_addr = mystique->dwgreg.ar[3];

                y = mystique->dwgreg.ydst;

                while (mystique->dwgreg.length) {
                    uint16_t src = ((uint16_t *) svga->vram)[src_addr & mystique->vram_mask_w];

                    mystique->lut[y & 0xff].r = (src >> 11) << 3;
                    mystique->lut[y & 0xff].g = ((src >> 5) & 0x3f) << 2;
                    mystique->lut[y & 0xff].b = (src & 0x1f) << 3;
                    src_addr++;
                    y++;
                    mystique->dwgreg.length--;
                }
                break;
            }
        case DWGCTRL_ATYPE_RSTR:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                /* TODO: This isn't exactly perfect. */
                case DWGCTRL_BLTMOD_BPLAN:
                    if (mystique->dwgreg.dwgctrl_running & DWGCTRL_PATTERN)
                        mystique_unsupported("BITBLT RPL/RSTR BPLAN with pattern\n");

                    src_addr = mystique->dwgreg.ar[3];

                    for (y = 0; y < mystique->dwgreg.length; y++) {
                        uint8_t const *const trans = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
                        int16_t              x     = x_start;

                        while (1) {
                            uint32_t byte_addr = src_addr & mystique->vram_mask;

                            if (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && ((svga->vram[byte_addr] & 1) || !(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC)) && trans[x & 3]) {
                                uint32_t src = (svga->vram[byte_addr] & 1) ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                                uint32_t dst;
                                uint32_t old_dst;

                                switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                    case MACCESS_PWIDTH_8:
                                        dst = svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask];

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_16:
                                        dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w];

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_24:
                                        old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask];

                                        dst = bitop(src, old_dst, mystique->dwgreg.dwgctrl_running); // & DWGCTRL_BOP_MASK

                                        *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                        svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_32:
                                        dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l];

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                        break;

                                    default:
                                        mystique_unsupported("BITBLT RPL BPLAN PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                                }
                            }

                            if (src_addr == mystique->dwgreg.ar[0]) {
                                mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                src_addr = mystique->dwgreg.ar[3];
                                break;
                            } else
                                src_addr += x_dir;

                            if (x != x_end)  {
                                if ((x > x_end) && (x_dir == 1))
                                    x--;
                                else if ((x < x_end) && (x_dir == -1))
                                    x++;
                                else
                                    x += x_dir;
                            } else
                                break;
                        }

                        if (mystique->dwgreg.sgn.sdy)
                            mystique->dwgreg.ydst_lin -= (mystique->dwgreg.pitch & PITCH_MASK);
                        else
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                    }
                    break;
                case DWGCTRL_BLTMOD_BMONOLEF:
                case DWGCTRL_BLTMOD_BMONOWF:
                    if (mystique->dwgreg.dwgctrl_running & DWGCTRL_PATTERN)
                        mystique_unsupported("BITBLT RPL/RSTR BMONOLEF with pattern\n");

                    src_addr = mystique->dwgreg.ar[3];

                    for (y = 0; y < mystique->dwgreg.length; y++) {
                        uint8_t const *const trans = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
                        int16_t              x     = x_start;

                        while (1) {
                            uint32_t byte_addr  = (src_addr >> 3) & mystique->vram_mask;
                            int      bit_offset = ((mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) == DWGCTRL_BLTMOD_BMONOWF) ? (7 - (src_addr & 7)) : (src_addr & 7);

                            if (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && ((svga->vram[byte_addr] & (1 << bit_offset)) || !(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC)) && trans[x & 3]) {
                                uint32_t src = (svga->vram[byte_addr] & (1 << bit_offset)) ? mystique->dwgreg.fcol : mystique->dwgreg.bcol;
                                uint32_t dst;
                                uint32_t old_dst;

                                switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                    case MACCESS_PWIDTH_8:
                                        dst = svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask];

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_16:
                                        dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w];

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_24:
                                        old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask];

                                        dst = bitop(src, old_dst, mystique->dwgreg.dwgctrl_running); // & DWGCTRL_BOP_MASK

                                        *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                        svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_32:
                                        dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l];

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                        break;

                                    default:
                                        mystique_unsupported("BITBLT RPL BMONOLEF PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                                }
                            }

                            if (src_addr == mystique->dwgreg.ar[0]) {
                                mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                src_addr = mystique->dwgreg.ar[3];
                                break;
                            } else
                                src_addr += x_dir;

                            if (x != x_end)  {
                                if ((x > x_end) && (x_dir == 1))
                                    x--;
                                else if ((x < x_end) && (x_dir == -1))
                                    x++;
                                else
                                    x += x_dir;
                            } else
                                break;
                        }

                        if (mystique->dwgreg.sgn.sdy)
                            mystique->dwgreg.ydst_lin -= (mystique->dwgreg.pitch & PITCH_MASK);
                        else
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                    }
                    break;

                case DWGCTRL_BLTMOD_BFCOL:
                case DWGCTRL_BLTMOD_BU32RGB:
                    src_addr = mystique->dwgreg.ar[3];

                    for (y = 0; y < mystique->dwgreg.length; y++) {
                        uint8_t const *const trans        = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
                        uint32_t             old_src_addr = src_addr;
                        int16_t              x            = x_start;

                        while (1) {
                            if (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright && mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop && mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot && trans[x & 3]) {
                                uint32_t src;
                                uint32_t dst;
                                uint32_t old_dst;

                                switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
                                    case MACCESS_PWIDTH_8:
                                        src = svga->vram[src_addr & mystique->vram_mask];
                                        dst = svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask];
                                        if (!((!(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) || (src & bltcmsk) != bltckey)))
                                            break;

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask] = MGA_PLNWT(dst, svga->vram[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_16:
                                        src = ((uint16_t *) svga->vram)[src_addr & mystique->vram_mask_w];
                                        dst = ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w];
                                        if (!((!(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) || (src & bltcmsk) != bltckey)))
                                            break;

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w] = MGA_PLNWT(dst, ((uint16_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_w) >> 11] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_24:
                                        src     = *(uint32_t *) &svga->vram[(src_addr * 3) & mystique->vram_mask];
                                        old_dst = *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask];
                                        if (!((!(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) || (src & bltcmsk) != bltckey)))
                                            break;

                                        dst = bitop(src, old_dst, mystique->dwgreg.dwgctrl_running);

                                        *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask] = MGA_PLNWT((dst & 0xffffff) | (old_dst & 0xff000000), *(uint32_t *) &svga->vram[((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask]);
                                        svga->changedvram[(((mystique->dwgreg.ydst_lin + x) * 3) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                                        break;

                                    case MACCESS_PWIDTH_32:
                                        src = ((uint32_t *) svga->vram)[src_addr & mystique->vram_mask_l];
                                        dst = ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l];
                                        if (!((!(mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) || (src & bltcmsk) != bltckey)))
                                            break;

                                        dst = bitop(src, dst, mystique->dwgreg.dwgctrl_running);

                                        ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l] = MGA_PLNWT(dst, ((uint32_t *) svga->vram)[(mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l]);
                                        svga->changedvram[((mystique->dwgreg.ydst_lin + x) & mystique->vram_mask_l) >> 10] = svga->monitor->mon_changeframecount;
                                        break;

                                    default:
                                        mystique_unsupported("BITBLT RPL BFCOL PWIDTH %x %08x\n", mystique->maccess_running & MACCESS_PWIDTH_MASK, mystique->dwgreg.dwgctrl_running);
                                }
                            }

                            if (mystique->dwgreg.dwgctrl_running & DWGCTRL_PATTERN)
                                src_addr = ((src_addr + x_dir) & 7) | (src_addr & ~7);
                            else if (src_addr == mystique->dwgreg.ar[0]) {
                                mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
                                mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
                                src_addr = mystique->dwgreg.ar[3];
                                break;
                            } else
                                src_addr += x_dir;

                            if (x != x_end)  {
                                if ((x > x_end) && (x_dir == 1))
                                    x--;
                                else if ((x < x_end) && (x_dir == -1))
                                    x++;
                                else
                                    x += x_dir;
                            } else
                                break;
                        }

                        if (mystique->dwgreg.dwgctrl_running & DWGCTRL_PATTERN) {
                            src_addr = old_src_addr;
                            if (mystique->dwgreg.sgn.sdy)
                                src_addr = ((src_addr - 32) & 0xe0) | (src_addr & ~0xe0);
                            else
                                src_addr = ((src_addr + 32) & 0xe0) | (src_addr & ~0xe0);
                        }

                        if (mystique->dwgreg.sgn.sdy)
                            mystique->dwgreg.ydst_lin -= (mystique->dwgreg.pitch & PITCH_MASK);
                        else
                            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
                    }
                    break;

                default:
                    mystique_unsupported("BITBLT DWGCTRL_ATYPE_RPL unknown BLTMOD %08x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK, mystique->dwgreg.dwgctrl_running);
            }
            break;

        default:
#if 0
            pclog("Unknown BITBLT atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
#endif
            break;
    }

    mystique->blitter_complete_refcount++;
}

static void
blit_iload(mystique_t *mystique)
{
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
        case DWGCTRL_ATYPE_RSTR:
        case DWGCTRL_ATYPE_BLK:
#if 0
            pclog("ILOAD BLTMOD DWGCTRL = %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK);
#endif
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BFCOL:
                case DWGCTRL_BLTMOD_BMONOLEF:
                case DWGCTRL_BLTMOD_BMONOWF:
                case DWGCTRL_BLTMOD_BU24BGR:
                case DWGCTRL_BLTMOD_BU24RGB:
                case DWGCTRL_BLTMOD_BU32BGR:
                case DWGCTRL_BLTMOD_BU32RGB:
                case DWGCTRL_BLTMOD_BUYUV:
                    mystique->dwgreg.length_cur      = mystique->dwgreg.length;
                    mystique->dwgreg.xdst            = mystique->dwgreg.fxleft;
                    mystique->dwgreg.iload_rem_data  = 0;
                    mystique->dwgreg.iload_rem_count = 0;
                    mystique->busy                   = 1;
#if 0
                    pclog("ILOAD busy\n");
#endif
                    mystique->dwgreg.words = 0;
                    break;

                default:
                    mystique_unsupported("ILOAD DWGCTRL_ATYPE_RPL %08x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK, mystique->dwgreg.dwgctrl_running);
                    break;
            }
            break;

        default:
            mystique_unsupported("Unknown ILOAD atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }
}

static void
blit_idump(mystique_t *mystique)
{
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BU32BGR:
                case DWGCTRL_BLTMOD_BU32RGB:
                case DWGCTRL_BLTMOD_BFCOL:
                    break;
                default:
                    mystique_unsupported("IDUMP bltmod %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK);
                    return;
            }
            mystique->dwgreg.length_cur        = mystique->dwgreg.length;
            mystique->dwgreg.xdst              = mystique->dwgreg.fxleft;
            mystique->dwgreg.src_addr          = mystique->dwgreg.ar[3];
            mystique->dwgreg.words             = 0;
            mystique->dwgreg.iload_rem_count   = 0;
            mystique->dwgreg.iload_rem_data    = 0;
            mystique->dwgreg.idump_end_of_line = 0;
            mystique->busy                     = 1;
#if 0
            pclog("IDUMP ATYPE RPL busy\n");
#endif
            break;

        default:
            mystique_unsupported("Unknown IDUMP atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }
}

static void
blit_iload_scale(mystique_t *mystique)
{
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BUYUV:
                    mystique->dwgreg.length_cur      = mystique->dwgreg.length;
                    mystique->dwgreg.xdst            = mystique->dwgreg.fxleft;
                    mystique->dwgreg.iload_rem_data  = 0;
                    mystique->dwgreg.iload_rem_count = 0;
                    mystique->busy                   = 1;
                    mystique->dwgreg.words           = 0;
                    /* pclog("ILOAD SCALE ATYPE RPL BLTMOD BUYUV busy\n"); */
                    break;

                default:
                    mystique_unsupported("ILOAD_SCALE DWGCTRL_ATYPE_RPL %08x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK, mystique->dwgreg.dwgctrl_running);
                    break;
            }
            break;

        default:
            mystique_unsupported("Unknown ILOAD_SCALE atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }
}

static void
blit_iload_filter(mystique_t *mystique)
{
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BUYUV:
                case DWGCTRL_BLTMOD_BU32BGR:
                case DWGCTRL_BLTMOD_BU32RGB:
                    mystique->dwgreg.length_cur       = mystique->dwgreg.length;
                    mystique->dwgreg.xdst             = mystique->dwgreg.fxleft;
                    mystique->dwgreg.iload_rem_data   = 0;
                    mystique->dwgreg.iload_rem_count  = 0;
                    mystique->dwgreg.filter_have_prev = 0;
                    mystique->busy                    = 1;
                    mystique->dwgreg.words            = 0;
                    break;

                default:
                    mystique_unsupported("ILOAD_FILTER DWGCTRL_ATYPE_RPL %08x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK, mystique->dwgreg.dwgctrl_running);
                    break;
            }
            break;

        default:
            mystique_unsupported("Unknown ILOAD_FILTER atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }
}

static void
blit_iload_high(mystique_t *mystique)
{
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BUYUV:
                case DWGCTRL_BLTMOD_BU32BGR:
                    mystique->dwgreg.length_cur      = mystique->dwgreg.length;
                    mystique->dwgreg.xdst            = mystique->dwgreg.fxleft;
                    mystique->dwgreg.iload_rem_data  = 0;
                    mystique->dwgreg.iload_rem_count = 0;
                    mystique->busy                   = 1;
                    mystique->dwgreg.words           = 0;
                    /* pclog("ILOAD HIGH ATYPE RPL BLTMOD BUYUV busy\n"); */
                    break;

                default:
                    mystique_unsupported("ILOAD_HIGH DWGCTRL_ATYPE_RPL %08x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK, mystique->dwgreg.dwgctrl_running);
                    break;
            }
            break;

        default:
            mystique_unsupported("Unknown ILOAD_HIGH atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }
}

static void
blit_iload_highv(mystique_t *mystique)
{
    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) {
        case DWGCTRL_ATYPE_RPL:
            switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK) {
                case DWGCTRL_BLTMOD_BUYUV:
                    mystique->dwgreg.length_cur      = mystique->dwgreg.length;
                    mystique->dwgreg.xdst            = mystique->dwgreg.fxleft;
                    mystique->dwgreg.iload_rem_data  = 0;
                    mystique->dwgreg.iload_rem_count = 0;
                    mystique->busy                   = 1;
                    mystique->dwgreg.words           = 0;
                    mystique->dwgreg.highv_line      = 0;
                    mystique->dwgreg.lastpix_r       = 0;
                    mystique->dwgreg.lastpix_g       = 0;
                    mystique->dwgreg.lastpix_b       = 0;
                    /* pclog("ILOAD HIGHV ATYPE RPL BLTMOD BUYUV busy\n"); */
                    break;

                default:
                    mystique_unsupported("ILOAD_HIGHV DWGCTRL_ATYPE_RPL %08x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK, mystique->dwgreg.dwgctrl_running);
                    break;
            }
            break;

        default:
            mystique_unsupported("Unknown ILOAD_HIGHV atype %03x %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK, mystique->dwgreg.dwgctrl_running);
    }
}

/* Beige: G200 blits to or from system memory (DSTORG/SRCORG: dstmap/srcmap = 1,
   the surface's origin a physical address reached by bus mastering). The Windows driver
   saves the screen under its menus this way. Done here a line at a time between the frame
   buffer and memory (dma_bm_read/write), with the clipper, the plane mask and the raster
   operation; the colour key of a transparent blit too. Other primitives with a surface in
   system memory are not emulated, and draw nothing. Returns 1 when it took the primitive. */
static int
mystique_g200_sysmem_blit(mystique_t *mystique)
{
    svga_t        *svga   = &mystique->svga;
    const uint32_t op     = mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK;
    const int      dstsys = mystique->g200.dstorg & 1;
    const int      srcsys = mystique->g200.srcorg & 1;
    const uint32_t dstorg = mystique->g200.dstorg & ~7;
    const uint32_t srcorg = mystique->g200.srcorg & ~7;
    const int      x_dir  = mystique->dwgreg.sgn.scanleft ? -1 : 1;
    const int16_t  x_start = mystique->dwgreg.sgn.scanleft ? mystique->dwgreg.fxright : mystique->dwgreg.fxleft;
    const int16_t  x_end   = mystique->dwgreg.sgn.scanleft ? mystique->dwgreg.fxleft : mystique->dwgreg.fxright;
    uint32_t       bltckey = mystique->dwgreg.fcol;
    uint32_t       bltcmsk = mystique->dwgreg.bcol;
    uint32_t       pmask;
    int            bpp;
    int            count;
    uint8_t       *sbuf;
    uint8_t       *dbuf;
    int            mono;
    int            clipdis;
    uint32_t       bltmod;

    if ((mystique->type != MGA_G200) || !(dstsys || srcsys))
        return 0;

    /* A monochrome source (BMONOLEF/BMONOWF) is one bit a pixel, AR0/AR3/AR5
       counted in bits from SRCORG, expanded to FCOL/BCOL (transc: BCOL
       transparent). PC-VCR's remote draws its round buttons through a mask in
       system memory this way. clipdis: no clipping. */
    bltmod  = mystique->dwgreg.dwgctrl_running & DWGCTRL_BLTMOD_MASK;
    mono    = (op == DWGCTRL_OPCODE_BITBLT) && ((bltmod == DWGCTRL_BLTMOD_BMONOLEF) || (bltmod == DWGCTRL_BLTMOD_BMONOWF));
    clipdis = !!(mystique->dwgreg.dwgctrl_running & DWGCTRL_CLIPDIS);

    if ((op != DWGCTRL_OPCODE_BITBLT) && (op != DWGCTRL_OPCODE_FBITBLT)) {
        mystique_unsupported("G200 primitive %08x with a surface in system memory (DSTORG %08x, SRCORG %08x)\n",
                             mystique->dwgreg.dwgctrl_running, mystique->g200.dstorg, mystique->g200.srcorg);
        mystique->blitter_complete_refcount++;
        return 1;
    }

    switch (mystique->maccess_running & MACCESS_PWIDTH_MASK) {
        case MACCESS_PWIDTH_16:
            bpp   = 2;
            pmask = 0xffff;
            break;
        case MACCESS_PWIDTH_32:
            bpp   = 4;
            pmask = 0xffffffff;
            break;
        case MACCESS_PWIDTH_24:
            bpp   = 3;
            pmask = 0xffffff;
            break;
        default:
            bpp   = 1;
            pmask = 0xff;
            break;
    }
    bltckey &= pmask;
    bltcmsk &= pmask;

    count = ((x_end - x_start) * x_dir) + 1;
    if (count <= 0) {
        mystique->blitter_complete_refcount++;
        return 1;
    }
    sbuf = malloc(count * bpp + 8);
    dbuf = malloc(count * bpp);

    for (int y = 0; y < mystique->dwgreg.length; y++) {
        uint32_t src_pix = mystique->dwgreg.ar[3];
        uint32_t dst_pix = mystique->dwgreg.ydst_lin + x_start;
        int      ydst_in = clipdis || ((mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop) && (mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot));
        /* The line's first pixel, wherever it is in memory: scanning left, the rightmost. */
        uint32_t src_first = (x_dir < 0) ? (src_pix - (count - 1)) : src_pix;
        uint32_t dst_first = (x_dir < 0) ? (dst_pix - (count - 1)) : dst_pix;
        uint32_t src_addr  = mono ? (srcorg + (src_first >> 3)) : (srcorg + src_first * bpp);
        uint32_t dst_addr  = dstorg + dst_first * bpp;
        int      src_len   = mono ? ((int) (((src_first & 7) + count + 7) >> 3)) : (count * bpp);

        if (srcsys)
            dma_bm_read(src_addr, sbuf, src_len, 4);
        else {
            for (int i = 0; i < src_len; i++)
                sbuf[i] = svga->vram[(src_addr + i) & mystique->vram_mask];
        }
        if (dstsys)
            dma_bm_read(dst_addr, dbuf, count * bpp, 4);
        else {
            for (int i = 0; i < count * bpp; i++)
                dbuf[i] = svga->vram[(dst_addr + i) & mystique->vram_mask];
        }

        for (int i = 0; i < count; i++) {
            int      x   = (x_dir < 0) ? (x_end + i) : (x_start + i);
            uint32_t src = 0;
            uint32_t dst = 0;

            if (!ydst_in || (!clipdis && ((x < mystique->dwgreg.cxleft) || (x > mystique->dwgreg.cxright))))
                continue;

            if (mono) {
                const uint32_t b   = (src_first & 7) + i;
                const int      bit = (bltmod == DWGCTRL_BLTMOD_BMONOWF) ? (7 - (b & 7)) : (b & 7);

                if (sbuf[b >> 3] & (1 << bit))
                    src = mystique->dwgreg.fcol & pmask;
                else if (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC)
                    continue;
                else
                    src = mystique->dwgreg.bcol & pmask;
            } else
                memcpy(&src, &sbuf[i * bpp], bpp);
            memcpy(&dst, &dbuf[i * bpp], bpp);
            if (!mono && (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANSC) && ((src & bltcmsk) == bltckey))
                continue;

            dst = MGA_PLNWT(bitop(src, dst, mystique->dwgreg.dwgctrl_running) & pmask, dst);
            memcpy(&dbuf[i * bpp], &dst, bpp);
        }

        if (dstsys)
            dma_bm_write(dst_addr, dbuf, count * bpp, 4);
        else {
            for (int i = 0; i < count * bpp; i++) {
                svga->vram[(dst_addr + i) & mystique->vram_mask]               = dbuf[i];
                svga->changedvram[((dst_addr + i) & mystique->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
            }
        }

        mystique->dwgreg.ar[0] += mystique->dwgreg.ar[5];
        mystique->dwgreg.ar[3] += mystique->dwgreg.ar[5];
        if (mystique->dwgreg.sgn.sdy)
            mystique->dwgreg.ydst_lin -= (mystique->dwgreg.pitch & PITCH_MASK);
        else
            mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);
    }

    free(sbuf);
    free(dbuf);

    mystique->blitter_complete_refcount++;
    return 1;
}

/* Beige: the GPU lane ("Draw 3D on the host GPU (Vulkan)", vid_mga_gpu.c). A
   TRAP or TEXTURE_TRAP with ATYPE I/ZI at 16 or 32 bpp is walked here as
   blit_trap() / blit_texture_trap() walk it -- the registers end as they
   would -- and each visible row goes to the lane as a span with the
   registers at its first pixel; the lane's kernel draws the pixels. What it
   cannot take is drawn here, after every batch is done. */

typedef struct {
    __typeof__(((mystique_t *) 0)->dwgreg) dwgreg;
    uint32_t maccess_running;
    __typeof__(((mystique_t *) 0)->lut) lut;
} mga_gpu_snap_t;

#define MGA_GPU_WALK_MAX 4096

/* MGA_GPU_VERIFY, and a batch the GPU could not take: the trapezoids drawn
   again by the CPU's own functions, on <vram>. */
static void
mga_gpu_replay(void *priv, uint8_t *vram, const uint8_t *snap, int n)
{
    const mystique_t *mystique = (const mystique_t *) priv;
    mystique_t       *c        = malloc(sizeof(mystique_t));
    uint8_t          *changed  = calloc((mystique->vram_mask + 1) >> 12 | 1, 2);

    if (!c || !changed) {
        free(c);
        free(changed);
        return;
    }
    memcpy(c, mystique, sizeof(mystique_t));
    c->svga.vram        = vram;
    c->svga.changedvram = changed;
    for (int i = 0; i < n; i++) {
        const mga_gpu_snap_t *s = (const mga_gpu_snap_t *) (snap + i * sizeof(mga_gpu_snap_t));

        c->dwgreg          = s->dwgreg;
        c->maccess_running = s->maccess_running;
        memcpy(c->lut, s->lut, sizeof(c->lut));
        if ((c->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) == DWGCTRL_OPCODE_TEXTURE_TRAP)
            blit_texture_trap(c);
        else
            blit_trap(c);
    }
    free(changed);
    free(c);
}

/* The rows of blit_trap() / blit_texture_trap(), registers only; the spans
   into <sp> (cap MGA_GPU_WALK_MAX: 0 past it, the walk still done). */
static int
mga_gpu_walk(mystique_t *mystique, int tex, mga_gpu_span_t *sp, int *nsp)
{
    const int trans_sel = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    const int zwidth    = !!(mystique->maccess_running & MACCESS_ZWIDTH);
    int       ok        = 1;

    *nsp = 0;
    for (int y = 0; y < mystique->dwgreg.length; y++) {
        uint8_t const *const trans   = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
        int16_t              x_l     = mystique->dwgreg.fxleft & 0xffff;
        int16_t              x_r     = mystique->dwgreg.fxright & 0xffff;
        int16_t              old_x_l = x_l;
        int                  dx;
        uint64_t             z_back_32 = mystique->dwgreg.extended_dr[0];
        uint32_t             z_back    = mystique->dwgreg.dr[0];
        uint32_t             r_back    = mystique->dwgreg.dr[4];
        uint32_t             g_back    = mystique->dwgreg.dr[8];
        uint32_t             b_back    = mystique->dwgreg.dr[12];
        uint32_t             s_back    = mystique->dwgreg.tmr[6];
        uint32_t             t_back    = mystique->dwgreg.tmr[7];
        uint32_t             q_back    = mystique->dwgreg.tmr[8];
        uint32_t             a_back    = mystique->dwgreg.alphastart;
        uint32_t             fog_back  = mystique->dwgreg.fogstart;
        const int            n         = (x_l > x_r) ? (x_l - x_r) : (x_r - x_l);

        if (n && (mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop) && (mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot)) {
            const int lo  = (x_l < x_r) ? x_l : (x_r + 1);
            const int hi  = (x_l < x_r) ? (x_r - 1) : x_l;
            const int cx0 = MAX(lo, (int) mystique->dwgreg.cxleft);
            const int cx1 = MIN(hi, (int) mystique->dwgreg.cxright);
            uint32_t  tb  = 0;

            for (int k = 0; k < 4; k++)
                if (trans[k])
                    tb |= 1u << k;
            if ((cx0 <= cx1) && tb) {
                if (*nsp >= MGA_GPU_WALK_MAX)
                    ok = 0;
                else {
                    mga_gpu_span_t *s = &sp[(*nsp)++];

                    s->state    = 0;
                    s->ydst_lin = mystique->dwgreg.ydst_lin;
                    s->zrow     = (mystique->dwgreg.ydst_lin * (zwidth ? 4 : 2) + mystique->dwgreg.zorg) & mystique->vram_mask;
                    s->x_l      = x_l;
                    s->x_r      = x_r;
                    s->cx0      = cx0;
                    s->cx1      = cx1;
                    s->trans    = tb;
                    s->selline  = mystique->dwgreg.selline;
                    s->z_lo     = zwidth ? (uint32_t) z_back_32 : z_back;
                    s->z_hi     = zwidth ? (uint32_t) (z_back_32 >> 32) : 0;
                    s->r        = r_back;
                    s->g        = g_back;
                    s->b        = b_back;
                    s->s        = s_back;
                    s->t        = t_back;
                    s->q        = q_back;
                    s->fog      = fog_back;
                    s->alpha    = a_back;
                    s->row      = 0;
                }
            }
        }

        /* the pixels' steps: all undone below but for the 16-bit Z's ORs into
           extended_dr[0] */
        if (!zwidth && n) {
            uint32_t acc = 0;
            uint32_t d   = z_back;

            for (int k = 0; (k < n) && (acc != 0xffffffff); k++) {
                d += mystique->dwgreg.dr[2];
                acc |= d;
            }
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t) acc << 16ull);
        }

        if (zwidth) {
            mystique->dwgreg.extended_dr[0] = z_back_32 + mystique->dwgreg.extended_dr[3];
            mystique->dwgreg.dr[0]          = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
        } else {
            mystique->dwgreg.dr[0]          = z_back + mystique->dwgreg.dr[3];
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t) mystique->dwgreg.dr[0] << 16ull);
        }
        mystique->dwgreg.dr[4]  = r_back + mystique->dwgreg.dr[7];
        mystique->dwgreg.dr[8]  = g_back + mystique->dwgreg.dr[11];
        mystique->dwgreg.dr[12] = b_back + mystique->dwgreg.dr[15];
        if (tex) {
            mystique->dwgreg.tmr[6]     = s_back + mystique->dwgreg.tmr[1];
            mystique->dwgreg.tmr[7]     = t_back + mystique->dwgreg.tmr[3];
            mystique->dwgreg.tmr[8]     = q_back + mystique->dwgreg.tmr[5];
            mystique->dwgreg.fogstart   = fog_back + mystique->dwgreg.fogyinc;
            mystique->dwgreg.alphastart = a_back + mystique->dwgreg.alphayinc;
            mystique->dwgreg.fogstart &= 0xFFFFFF;
            mystique->dwgreg.alphastart &= 0xFFFFFF;
        }

        while ((int32_t) mystique->dwgreg.ar[1] < 0 && mystique->dwgreg.ar[0]) {
            mystique->dwgreg.ar[1] += mystique->dwgreg.ar[0];
            mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
        }
        mystique->dwgreg.ar[1] += mystique->dwgreg.ar[2];

        while ((int32_t) mystique->dwgreg.ar[4] < 0 && mystique->dwgreg.ar[6]) {
            mystique->dwgreg.ar[4] += mystique->dwgreg.ar[6];
            mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
        }
        mystique->dwgreg.ar[4] += mystique->dwgreg.ar[5];

        dx = (int16_t) ((mystique->dwgreg.fxleft - old_x_l) & 0xffff);
        if (zwidth) {
            mystique->dwgreg.extended_dr[0] += dx * mystique->dwgreg.extended_dr[2];
            mystique->dwgreg.dr[0] = (mystique->dwgreg.extended_dr[0] >> 16) & 0xFFFFFFFF;
        } else {
            mystique->dwgreg.dr[0] += dx * mystique->dwgreg.dr[2];
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xFFFFull) | ((uint64_t) mystique->dwgreg.dr[0] << 16ull);
        }
        mystique->dwgreg.dr[4] += dx * mystique->dwgreg.dr[6];
        mystique->dwgreg.dr[8] += dx * mystique->dwgreg.dr[10];
        mystique->dwgreg.dr[12] += dx * mystique->dwgreg.dr[14];
        if (tex) {
            mystique->dwgreg.tmr[6] += dx * mystique->dwgreg.tmr[0];
            mystique->dwgreg.tmr[7] += dx * mystique->dwgreg.tmr[2];
            mystique->dwgreg.tmr[8] += dx * mystique->dwgreg.tmr[4];
            mystique->dwgreg.fogstart += dx * mystique->dwgreg.fogxinc;
            mystique->dwgreg.alphastart += dx * mystique->dwgreg.alphaxinc;
            mystique->dwgreg.fogstart &= 0xFFFFFF;
            mystique->dwgreg.alphastart &= 0xFFFFFF;
        }

        mystique->dwgreg.ydst++;
        mystique->dwgreg.ydst &= 0x7fffff;
        mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);

        mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
    }
    return ok;
}

/* The rows of blit_trap()'s RPL/BLK/RSTR loops, registers only. Those keep
   the edges' error terms in locals (ar[1]/ar[4] stay) and walk each row from
   x_l upwards for |x_r - x_l| pixels, whichever side x_r is on. 0 past the
   span cap, -1 for x past int16_t (the CPU's x_l wraps there). */
static int
mga_gpu_walk_2d(mystique_t *mystique, mga_gpu_span_t *sp, int *nsp)
{
    const int trans_sel = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    int       err_l     = (int32_t) mystique->dwgreg.ar[1];
    int       err_r     = (int32_t) mystique->dwgreg.ar[4];
    int       ok        = 1;

    *nsp = 0;
    for (int y = 0; y < mystique->dwgreg.length; y++) {
        uint8_t const *const trans = &trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
        const int16_t        x_l   = mystique->dwgreg.fxleft & 0xffff;
        const int16_t        x_r   = mystique->dwgreg.fxright & 0xffff;
        const int            len   = (x_l > x_r) ? (x_l - x_r) : (x_r - x_l);

        if (len && (mystique->dwgreg.ydst_lin >= mystique->dwgreg.ytop) && (mystique->dwgreg.ydst_lin <= mystique->dwgreg.ybot)) {
            const int cx0 = MAX((int) x_l, (int) mystique->dwgreg.cxleft);
            const int cx1 = MIN((int) x_l + len - 1, (int) mystique->dwgreg.cxright);
            uint32_t  tb  = 0;

            for (int k = 0; k < 4; k++)
                if (trans[k])
                    tb |= 1u << k;
            if (((int) x_l + len - 1) > INT16_MAX)
                ok = -1;
            else if ((cx0 <= cx1) && tb) {
                if (*nsp >= MGA_GPU_WALK_MAX) {
                    if (ok > 0)
                        ok = 0;
                } else {
                    mga_gpu_span_t *s = &sp[(*nsp)++];

                    memset(s, 0, sizeof(mga_gpu_span_t));
                    s->ydst_lin = mystique->dwgreg.ydst_lin;
                    s->x_l      = x_l;
                    s->x_r      = x_l + len;
                    s->cx0      = cx0;
                    s->cx1      = cx1;
                    s->trans    = tb;
                    s->selline  = mystique->dwgreg.selline;
                    s->z_lo     = (mystique->dwgreg.yoff + mystique->dwgreg.ydst) & 7;
                }
            }
        }

        while ((err_l < 0) && mystique->dwgreg.ar[0]) {
            err_l += mystique->dwgreg.ar[0];
            mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
        }
        err_l += mystique->dwgreg.ar[2];

        while ((err_r < 0) && mystique->dwgreg.ar[6]) {
            err_r += mystique->dwgreg.ar[6];
            mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
        }
        err_r += mystique->dwgreg.ar[5];

        mystique->dwgreg.ydst++;
        mystique->dwgreg.ydst &= 0x7fffff;
        mystique->dwgreg.ydst_lin += (mystique->dwgreg.pitch & PITCH_MASK);

        mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
    }
    return ok;
}

/* 1: the trapezoid went to the GPU lane (drawn, as far as the chip goes) */
static int
mga_gpu_trap(mystique_t *mystique, int tex)
{
    mga_gpu_t      *g      = mystique->gpu;
    const uint32_t  ctl    = mystique->dwgreg.dwgctrl_running;
    const uint32_t  pw     = mystique->maccess_running & MACCESS_PWIDTH_MASK;
    const uint32_t  atype  = ctl & DWGCTRL_ATYPE_MASK;
    const int       zwidth = !!(mystique->maccess_running & MACCESS_ZWIDTH);
    mga_gpu_snap_t *snap   = (mga_gpu_snap_t *) mystique->gpu_snap;
    mga_gpu_state_t st;
    uint32_t        tlo = 0, thi = 0;
    int             why = -1, nsp;

    memset(&st, 0, sizeof(st));
    if (tex && (atype != DWGCTRL_ATYPE_I) && (atype != DWGCTRL_ATYPE_ZI))
        why = MGA_GPU_CPU_ATYPE; /* blit_texture_trap() draws nothing: its unsupported path */
    else if (!tex && (atype != DWGCTRL_ATYPE_I) && (atype != DWGCTRL_ATYPE_ZI) && (atype != DWGCTRL_ATYPE_RPL)
             && (atype != DWGCTRL_ATYPE_RSTR) && (atype != DWGCTRL_ATYPE_BLK))
        why = MGA_GPU_CPU_ATYPE;
    else if ((pw != MACCESS_PWIDTH_16) && (pw != MACCESS_PWIDTH_32))
        why = MGA_GPU_CPU_PWIDTH;
    if (tex && (why < 0)) {
        const uint32_t texctl = mystique->dwgreg.texctl;
        const uint32_t mode   = texctl & (TEXCTL_TMODULATE | TEXCTL_STRANS | TEXCTL_ITRANS | TEXCTL_DECALCKEY);
        const int      fmt    = mystique_texformat(mystique);
        const uint32_t w_mask = (mystique->dwgreg.texwidth & TEXWIDTH_TWMASK_MASK) >> TEXWIDTH_TWMASK_SHIFT;
        const uint32_t h_mask = (mystique->dwgreg.texheight & TEXHEIGHT_THMASK_MASK) >> TEXHEIGHT_THMASK_SHIFT;
        int            pitch  = 1 << (3 + ((texctl & TEXCTL_TPITCH_MASK) >> TEXCTL_TPITCH_SHIFT));
        uint32_t       last;

        if ((mystique->type >= MGA_G100) && (texctl & TEXCTL_TPITCHLIN)) {
            pitch = (texctl & TEXCTL_TPITCHEXT_MASK) >> 9;
            if (pitch == 0)
                pitch = 2048;
        }
        st.tex_pitch = pitch;
        last         = h_mask * pitch + w_mask; /* the last texel */
        if (fmt > TEXCTL_TEXFORMAT_TW12)
            why = MGA_GPU_CPU_TEXFMT;
        else if ((mode != 0) && (mode != TEXCTL_DECALCKEY) && (mode != (TEXCTL_STRANS | TEXCTL_DECALCKEY))
                 && (mode != TEXCTL_TMODULATE) && (mode != (TEXCTL_TMODULATE | TEXCTL_STRANS))
                 && (mode != (TEXCTL_STRANS | TEXCTL_ITRANS | TEXCTL_DECALCKEY)))
            why = MGA_GPU_CPU_TEXCTL;
        else if (((20 - (int) (mystique->dwgreg.texwidth & TEXWIDTH_TW_MASK)) < 0)
                 || ((20 - (int) (mystique->dwgreg.texheight & TEXHEIGHT_TH_MASK)) < 0))
            why = MGA_GPU_CPU_SHIFT;
        else if ((mystique->type >= MGA_G100) && (mystique->maccess_running & MACCESS_FOGEN) && (mystique->dwgreg.fogcol > 0xffffff))
            why = MGA_GPU_CPU_FOGCOL;
        else {
            tlo = mystique->dwgreg.texorg & mystique->vram_mask;
            if (fmt == TEXCTL_TEXFORMAT_TW4)
                thi = tlo + (last >> 1) + 1;
            else if (fmt == TEXCTL_TEXFORMAT_TW8)
                thi = tlo + last + 1;
            else
                thi = tlo + last * 2 + 2;
        }
    }
    if (why >= 0) {
        mga_gpu_cpu(g, why);
        mga_gpu_sync_all(g);
        return 0;
    }

    if (!tex && (atype != DWGCTRL_ATYPE_I) && (atype != DWGCTRL_ATYPE_ZI)) {
        /* RPL, RSTR, BLK: no Z, no shading -- the pattern picks fcol or bcol */
        st.flags = MGA_GS_2D | ((atype == DWGCTRL_ATYPE_RSTR) ? MGA_GS_RSTR : 0) | ((ctl & DWGCTRL_TRANSC) ? MGA_GS_TRANSC : 0)
            | ((pw == MACCESS_PWIDTH_32) ? MGA_GS_DEST32 : 0);
        st.plnwt = mystique->dwgreg.plnwt;
        st.fcol  = mystique->dwgreg.fcol;
        st.bcol  = mystique->dwgreg.bcol;
        st.bop   = (ctl & DWGCTRL_BOP_MASK) >> 16;
        st.xoff  = mystique->dwgreg.xoff;
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 16; x++)
                if (mystique->dwgreg.pattern[y][x])
                    st.pat[y >> 1] |= 1u << ((y & 1) * 16 + x);

        snap->dwgreg          = mystique->dwgreg;
        snap->maccess_running = mystique->maccess_running;
        memcpy(snap->lut, mystique->lut, sizeof(snap->lut));

        const int w = mga_gpu_walk_2d(mystique, mystique->gpu_spans, &nsp);

        if (w <= 0) {
            mga_gpu_cpu(g, (w < 0) ? MGA_GPU_CPU_XWRAP : MGA_GPU_CPU_BIG);
        } else if (!nsp || mga_gpu_add(g, &st, (const uint8_t *) mystique->lut, 0, 0, mystique->gpu_spans, nsp, snap)) {
            mystique->blitter_complete_refcount++;
            return 1;
        }
        mystique->dwgreg = snap->dwgreg;
        mga_gpu_sync_all(g);
        return 0;
    }

    st.flags = (tex ? MGA_GS_TEX : 0) | ((atype == DWGCTRL_ATYPE_ZI) ? MGA_GS_ZWRITE : 0) | (zwidth ? MGA_GS_ZWIDTH : 0)
        | ((pw == MACCESS_PWIDTH_32) ? MGA_GS_DEST32 : 0) | ((mystique->type >= MGA_G100) ? MGA_GS_G100 : 0)
        | ((mystique->maccess_running & MACCESS_FOGEN) ? MGA_GS_FOGEN : 0);
    st.zmode     = (ctl & DWGCTRL_ZMODE_MASK) >> 8;
    st.dither    = mystique->dwgreg.dither;
    st.plnwt     = mystique->dwgreg.plnwt;
    st.dz_lo     = zwidth ? (uint32_t) mystique->dwgreg.extended_dr[2] : mystique->dwgreg.dr[2];
    st.dz_hi     = zwidth ? (uint32_t) (mystique->dwgreg.extended_dr[2] >> 32) : 0;
    st.dr        = mystique->dwgreg.dr[6];
    st.dg        = mystique->dwgreg.dr[10];
    st.db        = mystique->dwgreg.dr[14];
    st.d_s       = mystique->dwgreg.tmr[0];
    st.d_t       = mystique->dwgreg.tmr[2];
    st.d_q       = mystique->dwgreg.tmr[4];
    st.dfog      = mystique->dwgreg.fogxinc;
    st.dalpha    = mystique->dwgreg.alphaxinc;
    st.texctl    = mystique->dwgreg.texctl;
    st.texorg    = mystique->dwgreg.texorg;
    st.texwidth  = mystique->dwgreg.texwidth;
    st.texheight = mystique->dwgreg.texheight;
    st.textrans  = mystique->dwgreg.textrans;
    st.texfilter = mystique->dwgreg.texfilter;
    st.ta_key    = mystique->dwgreg.ta_key;
    st.ta_mask   = mystique->dwgreg.ta_mask;
    st.alphactrl = mystique->dwgreg.alphactrl;
    st.fogcol    = mystique->dwgreg.fogcol;

    snap->dwgreg          = mystique->dwgreg;
    snap->maccess_running = mystique->maccess_running;
    memcpy(snap->lut, mystique->lut, sizeof(snap->lut));

    if (!mga_gpu_walk(mystique, tex, mystique->gpu_spans, &nsp)) {
        mga_gpu_cpu(g, MGA_GPU_CPU_BIG);
    } else if (!nsp || mga_gpu_add(g, &st, (const uint8_t *) mystique->lut, tlo, thi, mystique->gpu_spans, nsp, snap)) {
        mystique->blitter_complete_refcount++;
        return 1;
    }
    /* the CPU's, from the registers it started with */
    mystique->dwgreg = snap->dwgreg;
    mga_gpu_sync_all(g);
    return 0;
}

/* The G200's 3D state for g200_3d_begin(), from the drawing registers. dst_off: DSTORG in
   pixels, where mystique_g200_org_apply() has not added it to them already. */
static int
mystique_g200_3d_state(mystique_t *mystique, uint32_t dwgctl, uint32_t maccess, uint32_t texwidth, uint32_t texheight)
{
    g200_3d_t     *g       = mystique->g200.draw3d;
    svga_t        *svga    = &mystique->svga;
    const uint32_t dst_off = mystique->g200.org_applied ? 0 : ((mystique->g200.dstorg & ~7) / (((maccess & MACCESS_PWIDTH_MASK) == MACCESS_PWIDTH_32) ? 4 : 2));

    g->vram         = svga->vram;
    g->changed      = svga->changedvram;
    g->vram_mask    = mystique->vram_mask;
    g->changed_val  = svga->monitor->mon_changeframecount;
    g->dwgctl       = dwgctl;
    g->maccess      = maccess;
    g->plnwt        = mystique->dwgreg.plnwt;
    g->fcol         = mystique->dwgreg.fcol;
    g->fogcol       = mystique->dwgreg.fogcol;
    g->alphactrl    = mystique->dwgreg.alphactrl;
    g->texorg[0]    = mystique->dwgreg.texorg;
    for (int i = 0; i < 4; i++)
        g->texorg[i + 1] = mystique->dwgreg.texorg_map[i];
    g->texctl       = mystique->dwgreg.texctl;
    g->texctl2      = mystique->dwgreg.texctl2;
    g->textrans     = mystique->dwgreg.textrans;
    g->textranshigh = mystique->dwgreg.textranshigh;
    g->texfilter    = mystique->dwgreg.texfilter;
    g->texbordercol = mystique->dwgreg.texbordercol;
    g->dither       = maccess >> 30;
    g->org          = mystique->dwgreg.ydstorg + dst_off;
    g->pitch        = mystique->dwgreg.pitch & PITCH_MASK;
    g->zorg         = mystique->dwgreg.zorg - dst_off * ((maccess & MACCESS_ZWIDTH) ? 4 : 2);
    if (dwgctl & DWGCTRL_CLIPDIS) {
        g->ytop    = 0;
        g->ybot    = 0xffffffff;
        g->cxleft  = 0;
        g->cxright = 0xffff;
    } else {
        g->ytop    = mystique->dwgreg.ytop + dst_off;
        g->ybot    = mystique->dwgreg.ybot + dst_off;
        g->cxleft  = mystique->dwgreg.cxleft;
        g->cxright = mystique->dwgreg.cxright;
    }
    g->mask_w  = (texwidth & TEXWIDTH_TWMASK_MASK) >> TEXWIDTH_TWMASK_SHIFT;
    g->mask_h  = (texheight & TEXHEIGHT_THMASK_MASK) >> TEXHEIGHT_THMASK_SHIFT;
    g->dither5 = (const int8_t(*)[2][2]) dither5;
    g->dither6 = (const int8_t(*)[2][2]) dither6;
    g->trans   = trans_masks[(dwgctl & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT];
    g->lut     = &mystique->lut[0].r;
    return g200_3d_begin(g);
}

/* What the WARP programs read from the registers the driver gives them. The long ones (the
   Linux driver has them too): WR24 and WR34 the texture's width and height as for TEXWIDTH
   and TEXHEIGHT but with 28 added to the log2; a Z of 1.0 is 65536. The short ones: WR26 and
   WR27 the texture's size, WR25 what Z is multiplied by.
   Both round edges up. The long ones add WR60 before the fraction goes: with FFFFh (Direct3D,
   Linux) pixels are sampled at whole coordinates, with 7FFFh (Matrox's OpenGL) at their
   centres. */
static int
mystique_g200_warp_state(mystique_t *mystique)
{
    g200_3d_t      *g    = mystique->g200.draw3d;
    const uint32_t *wr   = mystique->g200.wr;
    const uint32_t  tw   = mystique->g200.warp_short ? wr[26] : wr[24];
    const uint32_t  th   = mystique->g200.warp_short ? wr[27] : wr[34];
    const uint32_t  flag = mystique->g200.wflag;

    if (!mystique_g200_3d_state(mystique, mystique->dwgreg.dwgctrl, mystique->maccess, tw, th))
        return 0;
    g->log2_w = MIN(MAX((int) (tw & TEXWIDTH_TW_MASK) - 28, 0), 11);
    g->log2_h = MIN(MAX((int) (th & TEXHEIGHT_TH_MASK) - 28, 0), 11);
    if (mystique->g200.warp_short) {
        float scale;

        memcpy(&scale, &wr[25], 4);
        g->zscale = scale;
        g->sample = 0.0f;
    } else {
        g->zscale = 65536.0;
        g->sample = (float) (0xffff - (wr[60] & 0xffff)) / 65536.0f;
    }
    if (mystique->maccess & MACCESS_ZWIDTH) /* DR0 is the upper part of a 32-bit Z */
        g->zscale *= 65536.0;

    /* bit 11 enables culling, bit 5 inverts the sign it goes by */
    g->cull = (flag & (1 << 11)) ? ((flag & (1 << 5)) ? 1 : -1) : 0;
    return 1;
}

/* A drawing register the WARP program writes: a value with n bits of fraction. */
static void
mystique_g200_warp_out(mystique_t *mystique, uint32_t reg, double val, int n)
{
    val = floor(val * (double) (1u << n) + 0.5);
    if (!(val > -2147483648.0))
        val = -2147483648.0;
    if (val > 2147483647.0)
        val = 2147483647.0;
    mystique_accel_ctrl_write_l(reg, (uint32_t) (int32_t) val, mystique);
}

/* One line. The programs for lines set up the drawing engine's own lines, from the whole
   parts of the coordinates; the values are spread evenly over the longer axis.
   Plain: an AUTOLINE, its vertices as a triangle's.
   Antialiased: X, Y, Z and the colour only, and two Bresenham lines side by side, which share
   the first vertex's alpha by how far the ideal line is from each. */
static void
mystique_g200_warp_line(mystique_t *mystique, const uint32_t *a, const uint32_t *b, int smooth)
{
    static const struct {
        uint16_t start, xinc, yinc;
        uint8_t  shift;
    } reg[5] = {
        { REG_DR4, REG_DR6, REG_DR7, 16 },
        { REG_DR8, REG_DR10, REG_DR11, 8 },
        { REG_DR12, REG_DR14, REG_DR15, 0 },
        { REG_ALPHASTART, REG_ALPHAXINC, REG_ALPHAYINC, 24 },
        { REG_FOGSTART, REG_FOGXINC, REG_FOGYINC, 24 }
    };
    const int col = smooth ? 3 : 4;
    float     p[2][3];
    int       x0, y0, dx, dy, major, minor;

    memcpy(p[0], a, sizeof(p[0]));
    memcpy(p[1], b, sizeof(p[1]));
    for (int i = 0; i < 2; i++) {
        if (!(fabsf(p[i][0]) < 32768.0f) || !(fabsf(p[i][1]) < 32768.0f))
            return;
    }
    x0    = (int) floorf(p[0][0]);
    y0    = (int) floorf(p[0][1]);
    dx    = (int) floorf(p[1][0]) - x0;
    dy    = (int) floorf(p[1][1]) - y0;
    major = MAX(ABS(dx), ABS(dy));
    minor = MIN(ABS(dx), ABS(dy));
    if (!major)
        return;

    /* A primitive still waiting for data gives way, before its registers are written. */
    if (mystique->busy) {
        mystique->busy = 0;
        mystique->blitter_complete_refcount++;
    }
    mystique_g200_org_undo(mystique);

    for (int pass = 0; pass <= smooth; pass++) {
        const double z    = p[0][2];
        const double zinc = ((double) p[1][2] - z) / major;

        mystique_g200_warp_out(mystique, REG_DR0, z, 31);
        mystique_g200_warp_out(mystique, REG_DR2, zinc, 31);
        mystique_g200_warp_out(mystique, REG_DR3, zinc, 31);
        for (int i = 0; i < (smooth ? 4 : 5); i++) {
            const int c = (i == 4) ? 5 : col;
            double    v = (a[c] >> reg[i].shift) & 0xff;
            double    s = ((double) ((b[c] >> reg[i].shift) & 0xff) - v) / major;
            double    d = s;

            if (smooth && (i == 3)) {
                s = -v * minor / major;
                d = v + s;
                if (pass) {
                    v = 0.0;
                    s = -s;
                    d = -d;
                }
            }
            mystique_g200_warp_out(mystique, reg[i].start, v, 15);
            mystique_g200_warp_out(mystique, reg[i].xinc, s, 15);
            mystique_g200_warp_out(mystique, reg[i].yinc, d, 15);
        }

        mystique->blitter_submit_dma_refcount++; /* or the engine would seem busy for ever */
        if (smooth) {
            const int flat = (ABS(dx) >= ABS(dy)); /* the longer axis is X */

            mystique_accel_ctrl_write_l(REG_SGN, flat | ((dx < 0) ? 2 : 0) | ((dy < 0) ? 4 : 0), mystique);
            mystique_accel_ctrl_write_l(REG_XDST, (uint32_t) (x0 + ((pass && !flat) ? ((dx < 0) ? -1 : 1) : 0)), mystique);
            mystique_accel_ctrl_write_l(REG_YDST, (uint32_t) (y0 + ((pass && flat) ? ((dy < 0) ? -1 : 1) : 0)), mystique);
            mystique_accel_ctrl_write_l(REG_AR0, minor, mystique);
            mystique_accel_ctrl_write_l(REG_AR1, minor - major, mystique);
            mystique_accel_ctrl_write_l(REG_AR2, minor - major, mystique);
            mystique_accel_ctrl_write_l(REG_LEN | 0x100, major, mystique);
        } else {
            mystique_accel_ctrl_write_l(REG_XYEND, ((uint32_t) (y0 + dy) << 16) | ((x0 + dx) & 0xffff), mystique);
            mystique_accel_ctrl_write_l(REG_XYSTRT | 0x100, ((uint32_t) y0 << 16) | (x0 & 0xffff), mystique);
        }
    }
}

/* Vertices for lines: plain ones in pairs, antialiased ones in strips, each with the number
   of its vertices before it. */
static void
mystique_g200_warp_line_data(mystique_t *mystique, const uint32_t *data, int count, int smooth, int size)
{
    uint32_t *v = mystique->g200.warp_vertex;

    for (int i = 0; i < count; i++) {
        if (smooth && (mystique->g200.warp_strip <= 0)) {
            mystique->g200.warp_strip  = (int) (data[i] & 0xffff);
            mystique->g200.warp_joined = 0;
            mystique->g200.warp_dwords = 0;
            continue;
        }
        v[(mystique->g200.warp_joined ? size : 0) + mystique->g200.warp_dwords++] = data[i];
        if (mystique->g200.warp_dwords < size)
            continue;
        mystique->g200.warp_dwords = 0;
        if (mystique->g200.warp_joined) {
            mystique_g200_warp_line(mystique, v, &v[size], smooth);
            memcpy(v, &v[size], size * 4);
        }
        mystique->g200.warp_joined = smooth || !mystique->g200.warp_joined;
        if (smooth)
            mystique->g200.warp_strip--;
    }
}

/* Takes bands of the job that is on until none is left, and draws them. */
static void
mystique_g200_draw_bands(mystique_t *mystique, g200_3d_t *g)
{
    const g200_3d_t *from = mystique->g200.draw3d;
    unsigned         have = 0;

    while (1) {
        const unsigned claim = atomic_fetch_add(&mystique->g200.pool.next, 1);

        if ((claim & 0xff) >= G200_BANDS)
            return;
        if ((g != from) && (!have || (have != (claim | 0xff)))) {
            g200_3d_share(g, from);
            have = claim | 0xff;
        }
        g->row0   = mystique->g200.pool.row0 + ((mystique->g200.pool.rows * (int) (claim & 0xff)) / G200_BANDS);
        g->row1   = mystique->g200.pool.row0 + ((mystique->g200.pool.rows * (int) ((claim & 0xff) + 1)) / G200_BANDS);
        g->pixels = 0;
        for (int i = 0; i < mystique->g200.pool.triangles; i++)
            g200_3d_triangle(g, &mystique->g200.pool.vertex[i * 3]);
        atomic_fetch_add(&mystique->g200.pool.pixels, g->pixels);
        atomic_fetch_add(&mystique->g200.pool.done, 1);
    }
}

typedef struct {
    mystique_t *mystique;
    int         n;
} g200_helper_t;

static void
mystique_g200_helper(void *priv)
{
    g200_helper_t *const h        = (g200_helper_t *) priv;
    mystique_t *const    mystique = h->mystique;
    const int            n        = h->n;

    free(h);
    while (!atomic_load(&mystique->g200.pool.quit)) {
        int i;

        /* The next job mostly comes at once: look for it for some 50 us before sleeping. */
        for (i = 0; (i < 1500) && ((atomic_load(&mystique->g200.pool.next) & 0xff) >= G200_BANDS); i++)
            thread_pause();
        if (i == 1500) {
            thread_reset_event(mystique->g200.pool.wake[n]);
            atomic_store(&mystique->g200.pool.asleep[n], 1);
            if (((atomic_load(&mystique->g200.pool.next) & 0xff) >= G200_BANDS) && !atomic_load(&mystique->g200.pool.quit))
                thread_wait_event(mystique->g200.pool.wake[n], -1);
            atomic_store(&mystique->g200.pool.asleep[n], 0);
            continue;
        }
        mystique_g200_draw_bands(mystique, mystique->g200.pool.draw3d[n]);
    }
}

static void
mystique_g200_pool_start(mystique_t *mystique)
{
    mystique->g200.pool.helpers = MIN(MAX(g200_3d_host_threads() / 4, 0), G200_HELPERS);
    atomic_store(&mystique->g200.pool.next, 0xff);
    for (int i = 0; i < mystique->g200.pool.helpers; i++) {
        g200_helper_t *h = (g200_helper_t *) calloc(1, sizeof(g200_helper_t));

        h->mystique                    = mystique;
        h->n                           = i;
        mystique->g200.pool.draw3d[i]  = (g200_3d_t *) calloc(1, sizeof(g200_3d_t));
        mystique->g200.pool.wake[i]    = thread_create_event();
        mystique->g200.pool.thread[i]  = thread_create(mystique_g200_helper, h);
    }
}

static void
mystique_g200_pool_close(mystique_t *mystique)
{
    atomic_store(&mystique->g200.pool.quit, 1);
    for (int i = 0; i < mystique->g200.pool.helpers; i++) {
        thread_set_event(mystique->g200.pool.wake[i]);
        thread_wait(mystique->g200.pool.thread[i]);
        thread_destroy_event(mystique->g200.pool.wake[i]);
        free(mystique->g200.pool.draw3d[i]);
    }
    mystique->g200.pool.helpers = 0;
}

/* Draws triangles with the state that g200_3d_begin() has seen. Large ones are shared with the
   helpers: each takes bands of rows (neighbours, that share texels), so every pixel sees the
   triangles in their order. This thread draws what no helper has taken, and waits only for
   bands that are being drawn. */
static void
mystique_g200_draw(mystique_t *mystique, const g200_3d_vertex_t *v, int triangles)
{
    g200_3d_t *g = mystique->g200.draw3d;
    int64_t    pixels;
    int        row0;
    int        row1;

    if (mystique->g200.pool.helpers < 0)
        mystique_g200_pool_start(mystique);
    if (mystique->g200.pool.helpers && (g200_3d_area(g, v, triangles, &row0, &row1) >= 1500)) {
        mystique->g200.pool.vertex    = v;
        mystique->g200.pool.triangles = triangles;
        mystique->g200.pool.row0      = row0;
        mystique->g200.pool.rows      = MAX(row1 - row0, 0);
        atomic_store(&mystique->g200.pool.pixels, 0);
        atomic_store(&mystique->g200.pool.done, 0);
        atomic_store(&mystique->g200.pool.next, (atomic_load(&mystique->g200.pool.next) | 0xff) + 1);
        for (int i = 0; i < mystique->g200.pool.helpers; i++) {
            if (atomic_load(&mystique->g200.pool.asleep[i]))
                thread_set_event(mystique->g200.pool.wake[i]);
        }
        mystique_g200_draw_bands(mystique, g);
        while (atomic_load(&mystique->g200.pool.done) < G200_BANDS)
            thread_pause();
        pixels = atomic_load(&mystique->g200.pool.pixels);
    } else {
        g->row0   = 0;
        g->row1   = 0x7fffffff;
        g->pixels = 0;
        for (int i = 0; i < triangles; i++)
            g200_3d_triangle(g, &v[i * 3]);
        pixels = g->pixels;
    }
    if (!mystique->g200.unlocked && (atomic_load(&mystique->g200.draw_ns) < 1000000000))
        atomic_fetch_add(&mystique->g200.draw_ns, (int) MIN(g200_3d_time(g, pixels, triangles), 100000000));
    atomic_store(&mystique->g200.draw_pos, atomic_load(&mystique->dma.primaddress));
}

/* Vertex data for the WARP engine, however it came: three vertices are a triangle, unless
   the drawing command is a line's. */
static void
mystique_g200_warp_vertices(mystique_t *mystique, const uint32_t *data, int count)
{
    const int size  = (mystique->g200.wvrtxsz & 0x3f) + 1;
    int       ready = -1;
    int       waiting = 0; /* triangles in tri[] */
    g200_3d_vertex_t tri[G200_TRIANGLES * 3];

    if (!mystique->g200.warp_on)
        return;
    switch (mystique->dwgreg.dwgctrl & DWGCTRL_OPCODE_MASK) {
        case DWGCTRL_OPCODE_LINE_OPEN:
        case DWGCTRL_OPCODE_LINE_CLOSE:
            mystique_g200_warp_line_data(mystique, data, count, 1, 4);
            return;
        case DWGCTRL_OPCODE_AUTOLINE_OPEN:
        case DWGCTRL_OPCODE_AUTOLINE_CLOSE:
            if (size >= 8)
                mystique_g200_warp_line_data(mystique, data, count, 0, size);
            return;
        default:
            break;
    }
    if (size < 8)
        return;

    for (int i = 0; i < count; i++) {
        mystique->g200.warp_vertex[mystique->g200.warp_dwords++] = data[i];
        if (mystique->g200.warp_dwords < (size * 3))
            continue;
        mystique->g200.warp_dwords = 0;

        if (ready < 0) {
            const uint32_t op    = mystique->dwgreg.dwgctrl & DWGCTRL_OPCODE_MASK;
            const uint32_t atype = mystique->dwgreg.dwgctrl & DWGCTRL_ATYPE_MASK;

            /* A primitive still waiting for data gives way, as in mystique_start_blit(). */
            if (mystique->busy) {
                mystique->busy = 0;
                mystique->blitter_complete_refcount++;
            }
            mystique_g200_org_undo(mystique);
            if (mystique->gpu)
                mga_gpu_sync_all(mystique->gpu);
            ready = ((op == DWGCTRL_OPCODE_TRAP) || (op == DWGCTRL_OPCODE_TEXTURE_TRAP))
                && ((atype == DWGCTRL_ATYPE_I) || (atype == DWGCTRL_ATYPE_ZI)) && !(mystique->g200.dstorg & 1)
                && mystique_g200_warp_state(mystique);
            if (!ready)
                mystique_unsupported("G200 WARP triangle with DWGCTL %08x MACCESS %08x TEXCTL %08x DSTORG %08x\n", mystique->dwgreg.dwgctrl,
                                     mystique->maccess, mystique->dwgreg.texctl, mystique->g200.dstorg);
        }
        if (!ready)
            continue;
        for (int n = 0; n < 3; n++)
            memcpy(&tri[waiting * 3 + n], &mystique->g200.warp_vertex[n * size], sizeof(g200_3d_vertex_t));
        if (++waiting == G200_TRIANGLES) {
            mystique_g200_draw(mystique, tri, waiting);
            waiting = 0;
        }
    }
    if (waiting)
        mystique_g200_draw(mystique, tri, waiting);
}

static inline int32_t
mystique_sext24(uint32_t v)
{
    return (int32_t) (v << 8) >> 8;
}

/* A TRAP or TEXTURE_TRAP with ATYPE I or ZI on the G200, programmed by register: walked as
   blit_texture_trap() walks it, with the G200's pixels (blending, the alpha test, specular,
   fog, mip-mapping, its texture formats). */
static void
mystique_g200_trap_3d(mystique_t *mystique, int tex)
{
    __typeof__(mystique->dwgreg) *r     = &mystique->dwgreg;
    const int                     z32   = !!(mystique->maccess_running & MACCESS_ZWIDTH);
    /* 2^(tw - 4) texels for an S/Q of 1, tw being signed */
    const double   scale_s = ldexp(1.0, (int) (((r->texwidth & TEXWIDTH_TW_MASK) ^ 0x20) - 0x20) - 4);
    const double   scale_t = ldexp(1.0, (int) (((r->texheight & TEXHEIGHT_TH_MASK) ^ 0x20) - 0x20) - 4);
    uint32_t       v[15], xinc[15], yinc[15]; /* red, green, blue, alpha, fog, specular r g b, s, t, q */
    int64_t        z     = z32 ? (int64_t) r->extended_dr[0] : ((int64_t) (int32_t) r->dr[0] << 16);
    const int64_t  zxinc = z32 ? ((int64_t) (r->extended_dr[2] << 16) >> 16) : ((int64_t) (int32_t) r->dr[2] << 16);
    const int64_t  zyinc = z32 ? ((int64_t) (r->extended_dr[3] << 16) >> 16) : ((int64_t) (int32_t) r->dr[3] << 16);
    g200_3d_span_t s;
    int            ready;

    ready = mystique_g200_3d_state(mystique, r->dwgctrl_running, mystique->maccess_running, r->texwidth, r->texheight);
    g200_3d_flush(mystique->g200.draw3d);

    for (int i = 0; i < 3; i++) {
        v[i]    = r->dr[4 + 4 * i];
        xinc[i] = r->dr[6 + 4 * i];
        yinc[i] = r->dr[7 + 4 * i];
        for (int j = 0; j < 3; j++)
            (j ? ((j == 1) ? xinc : yinc) : v)[5 + i] = r->spec[3 * i + j];
        v[8 + i]    = r->tmr[6 + i];
        xinc[8 + i] = r->tmr[2 * i];
        yinc[8 + i] = r->tmr[2 * i + 1];
    }
    if (r->texctl & TEXCTL_NPCEN) { /* no perspective: a Q of 1 */
        v[10]    = 65536;
        xinc[10] = yinc[10] = 0;
    }
    v[3]    = r->alphastart;
    xinc[3] = r->alphaxinc;
    yinc[3] = r->alphayinc;
    v[4]    = r->fogstart;
    xinc[4] = r->fogxinc;
    yinc[4] = r->fogyinc;

    s.dz = z32 ? (zxinc * 512) : (zxinc >> 7); /* 15 and 31 bits of fraction to 24 */
    for (int i = 0; i < 8; i++)
        s.dc[i] = mystique_sext24(xinc[i]);
    for (int i = 0; i < 3; i++) {
        const double scale = (i == 0) ? scale_s : ((i == 1) ? scale_t : 1.0);

        s.dx[i] = tex ? ((double) (int32_t) xinc[8 + i] * scale) : 0.0;
        s.dy[i] = tex ? ((double) (int32_t) yinc[8 + i] * scale) : 0.0;
    }

    for (int y = 0; y < r->length; y++) {
        const int16_t x_l = r->fxleft;
        const int16_t x_r = r->fxright;
        int           dx;

        if (ready && (x_l < x_r)) {
            s.x0  = x_l;
            s.x1  = x_r;
            s.y   = r->selline;
            s.lin = r->ydst_lin;
            s.z   = z32 ? (((int64_t) ((uint64_t) z << 16) >> 16) * 512) : ((int64_t) (int32_t) (z >> 16) * 512);
            for (int i = 0; i < 8; i++)
                s.c[i] = mystique_sext24(v[i]);
            s.st[0] = tex ? ((double) (int32_t) v[8] * scale_s) : 0.0;
            s.st[1] = tex ? ((double) (int32_t) v[9] * scale_t) : 0.0;
            s.st[2] = tex ? (double) (int32_t) v[10] : 0.0;
            g200_3d_span(mystique->g200.draw3d, &s);
        }

        while (((int32_t) r->ar[1] < 0) && r->ar[0]) {
            r->ar[1] += r->ar[0];
            r->fxleft += (r->sgn.sdxl ? -1 : 1);
        }
        r->ar[1] += r->ar[2];
        while (((int32_t) r->ar[4] < 0) && r->ar[6]) {
            r->ar[4] += r->ar[6];
            r->fxright += (r->sgn.sdxr ? -1 : 1);
        }
        r->ar[4] += r->ar[5];

        dx = (int16_t) (r->fxleft - x_l);
        z += zyinc + dx * zxinc;
        for (int i = 0; i < 11; i++)
            v[i] += yinc[i] + (uint32_t) dx * xinc[i];

        r->ydst     = (r->ydst + 1) & 0x7fffff;
        r->ydst_lin += r->pitch & PITCH_MASK;
        r->selline  = (r->selline + 1) & 7;
    }

    if (z32) {
        r->extended_dr[0] = (uint64_t) z;
        r->dr[0]          = (uint32_t) (z >> 16);
    } else {
        r->dr[0]          = (uint32_t) (z >> 16);
        r->extended_dr[0] = (uint64_t) r->dr[0] << 16;
    }
    for (int i = 0; i < 3; i++) {
        r->dr[4 + 4 * i] = v[i];
        r->spec[3 * i]   = v[5 + i];
        if (tex && ((i < 2) || !(r->texctl & TEXCTL_NPCEN)))
            r->tmr[6 + i] = v[8 + i];
    }
    r->alphastart = v[3];
    r->fogstart   = v[4];
    mystique->blitter_complete_refcount++;
}

/* A shaded line on the G200, with its pixels as mystique_g200_trap_3d()'s. Each step adds the
   values' increments for the major axis or those for the diagonal. */
static void
mystique_g200_line_3d(mystique_t *mystique, int closed)
{
    __typeof__(mystique->dwgreg) *r     = &mystique->dwgreg;
    const int                     z32   = !!(mystique->maccess_running & MACCESS_ZWIDTH);
    const int                     sx    = r->sgn.sdxl ? -1 : 1;
    const int                     sy    = r->sgn.sdy ? -1 : 1;
    const int32_t                 pitch = r->pitch & PITCH_MASK;
    const int                     ready = mystique_g200_3d_state(mystique, r->dwgctrl_running, mystique->maccess_running, r->texwidth, r->texheight);
    uint32_t                      v[8], inc[2][8]; /* red, green, blue, alpha, fog, specular r g b */
    int64_t                       z = z32 ? (int64_t) r->extended_dr[0] : ((int64_t) (int32_t) r->dr[0] << 16);
    int64_t                       zinc[2];
    int                           x = (int16_t) r->xdst;
    g200_3d_span_t                s = { 0 };

    for (int d = 0; d < 2; d++) {
        zinc[d] = z32 ? ((int64_t) (r->extended_dr[2 + d] << 16) >> 16) : ((int64_t) (int32_t) r->dr[2 + d] << 16);
        for (int i = 0; i < 3; i++) {
            inc[d][i]     = r->dr[6 + 4 * i + d];
            inc[d][5 + i] = r->spec[3 * i + 1 + d];
        }
        inc[d][3] = d ? r->alphayinc : r->alphaxinc;
        inc[d][4] = d ? r->fogyinc : r->fogxinc;
    }
    for (int i = 0; i < 3; i++) {
        v[i]     = r->dr[4 + 4 * i];
        v[5 + i] = r->spec[3 * i];
    }
    v[3] = r->alphastart;
    v[4] = r->fogstart;

    for (int left = r->length + (closed ? 1 : 0); left > 0; left--) {
        const int d = (r->err >= 0);

        if (ready) {
            s.x0  = x;
            s.x1  = x + 1;
            s.y   = r->selline;
            s.lin = r->ydst_lin;
            s.z   = z32 ? (((int64_t) ((uint64_t) z << 16) >> 16) * 512) : ((int64_t) (int32_t) (z >> 16) * 512);
            for (int i = 0; i < 8; i++)
                s.c[i] = mystique_sext24(v[i]);
            g200_3d_span(mystique->g200.draw3d, &s);
        }

        if (d || r->sgn.sdydxl)
            x += sx;
        if (d || !r->sgn.sdydxl) {
            r->ydst_lin += sy * pitch;
            r->selline = (r->selline + sy) & 7;
        }
        r->err += d ? r->k2 : r->k1;
        z += zinc[d];
        for (int i = 0; i < 8; i++)
            v[i] += inc[d][i];
    }
    r->length = 0;

    r->dr[0]          = (uint32_t) (z >> 16);
    r->extended_dr[0] = z32 ? (uint64_t) z : ((uint64_t) r->dr[0] << 16);
    for (int i = 0; i < 3; i++) {
        r->dr[4 + 4 * i] = v[i];
        r->spec[3 * i]   = v[5 + i];
    }
    r->alphastart = v[3];
    r->fogstart   = v[4];
    mystique->blitter_complete_refcount++;
}

/* Whether a trapezoid is mystique_g200_trap_3d()'s. The GPU lane draws the G100's pixels, so
   it keeps only the plain shaded ones. */
static int
mystique_g200_takes_trap(const mystique_t *mystique, int tex)
{
    const uint32_t atype = mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK;

    if ((mystique->type != MGA_G200) || ((atype != DWGCTRL_ATYPE_I) && (atype != DWGCTRL_ATYPE_ZI)))
        return 0;
    return tex || !mystique->gpu || (mystique->maccess_running & MACCESS_FOGEN) || (mystique->dwgreg.texctl2 & 0x40)
        || ((mystique->dwgreg.alphactrl & 0xfbff) != 1) || ((mystique->dwgreg.dwgctrl_running & DWGCTRL_BOP_MASK) != (0xc << 16));
}

/* Every batch done: before the CPU draws or the display reads */
static inline void
mga_gpu_sync(mystique_t *mystique)
{
    if (mystique->gpu)
        mga_gpu_sync_all(mystique->gpu);
}

static void
mystique_start_blit(mystique_t *mystique)
{
    svga_t *svga = &mystique->svga;
    uint64_t start_time = plat_timer_read();
    uint64_t end_time;
    int      completed;

    /* A new drawing command supersedes an unfinished host transfer. */
    if (mystique->busy) {
        mystique->busy = 0;
        mystique->blitter_complete_refcount++;
    }
    completed = mystique->blitter_complete_refcount;

    /*Make sure we don't get any artifacts.*/
    svga->chain2_write = 0;
    svga->chain2_read = 0;

    /* Beige: a primitive still waiting for data gives way to the new one. */
    mystique_g200_org_undo(mystique);

    mystique->dwgreg.dwgctrl_running = mystique->dwgreg.dwgctrl;
    mystique->maccess_running        = mystique->maccess;

    /* Beige: everything but the trapezoids reads or writes VRAM on the CPU */
    if (mystique->gpu && ((mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) != DWGCTRL_OPCODE_TRAP)
        && ((mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) != DWGCTRL_OPCODE_TEXTURE_TRAP))
        mga_gpu_sync_all(mystique->gpu);

    if (mystique_g200_sysmem_blit(mystique)) {
        mystique->blitter_time += plat_timer_read() - start_time;
        return;
    }

    mystique_g200_org_apply(mystique);

    /* Beige: BEIGE_MGA_TRACE=<n> logs the next n primitives as they start. */
    {
        static int trace = -1;

        if (trace < 0) {
            const char *e = getenv("BEIGE_MGA_TRACE");

            trace = e ? atoi(e) : 0;
        }
        if (trace > 0) {
            trace--;
            pclog("MGA prim: dwgctl %08X maccess %08X pitch %04X ydstorg %08X dstorg %08X srcorg %08X ydst %i ydstlin %08X "
                  "len %i fx %i-%i cx %i-%i ytop %08X ybot %08X fcol %08X bcol %08X plnwt %08X ar0 %08X ar3 %08X ar5 %08X sgn %i%i%i "
                  "pat %08X%08X shift %08X\n",
                  mystique->dwgreg.dwgctrl_running, mystique->maccess_running, mystique->dwgreg.pitch, mystique->dwgreg.ydstorg,
                  mystique->g200.dstorg, mystique->g200.srcorg, mystique->dwgreg.ydst, mystique->dwgreg.ydst_lin,
                  mystique->dwgreg.length, mystique->dwgreg.fxleft, mystique->dwgreg.fxright, mystique->dwgreg.cxleft,
                  mystique->dwgreg.cxright, mystique->dwgreg.ytop, mystique->dwgreg.ybot, mystique->dwgreg.fcol,
                  mystique->dwgreg.bcol, mystique->dwgreg.plnwt, mystique->dwgreg.ar[0], mystique->dwgreg.ar[3],
                  mystique->dwgreg.ar[5], mystique->dwgreg.sgn.scanleft, mystique->dwgreg.sgn.sdxl, mystique->dwgreg.sgn.sdy,
                  mystique->dwgreg.src[1], mystique->dwgreg.src[0], mystique->dwgreg.funcnt);
        }
    }

    switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) {
        case DWGCTRL_OPCODE_LINE_OPEN:
            blit_line_start(mystique, 0, 0);
            break;

        case DWGCTRL_OPCODE_AUTOLINE_OPEN:
            blit_line_start(mystique, 0, 1);
            break;

        case DWGCTRL_OPCODE_LINE_CLOSE:
            blit_line_start(mystique, 1, 0);
            break;

        case DWGCTRL_OPCODE_AUTOLINE_CLOSE:
            blit_line_start(mystique, 1, 1);
            break;

        case DWGCTRL_OPCODE_TRAP:
            if (mystique_g200_takes_trap(mystique, 0)) {
                mga_gpu_sync(mystique);
                mystique_g200_trap_3d(mystique, 0);
            } else if (!mystique->gpu || !mga_gpu_trap(mystique, 0))
                blit_trap(mystique);
            break;

        case DWGCTRL_OPCODE_TEXTURE_TRAP:
            if (mystique_g200_takes_trap(mystique, 1)) {
                mga_gpu_sync(mystique);
                mystique_g200_trap_3d(mystique, 1);
            } else if (!mystique->gpu || !mga_gpu_trap(mystique, 1))
                blit_texture_trap(mystique);
            break;

        case DWGCTRL_OPCODE_ILOAD_HIGH:
            blit_iload_high(mystique);
            break;

        case DWGCTRL_OPCODE_BITBLT:
            blit_bitblt(mystique);
            break;

        case DWGCTRL_OPCODE_FBITBLT:
            blit_fbitblt(mystique);
            break;

        case DWGCTRL_OPCODE_ILOAD:
            blit_iload(mystique);
            break;

        case DWGCTRL_OPCODE_IDUMP:
            blit_idump(mystique);
            break;

        case DWGCTRL_OPCODE_ILOAD_SCALE:
            blit_iload_scale(mystique);
            break;

        case DWGCTRL_OPCODE_ILOAD_HIGHV:
            blit_iload_highv(mystique);
            break;

        case DWGCTRL_OPCODE_ILOAD_FILTER:
            blit_iload_filter(mystique);
            break;

        default:
            mystique_unsupported("mystique_start_blit: unknown blit %08x\n", mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK);
            break;
    }

    if (!mystique->busy)
        mystique_g200_org_undo(mystique);
    /* Count commands that were rejected before drawing or starting a host transfer. */
    if (!mystique->busy && mystique->blitter_complete_refcount == completed)
        mystique->blitter_complete_refcount++;

    end_time = plat_timer_read();
    mystique->blitter_time += end_time - start_time;
}

static void
mystique_hwcursor_draw(svga_t *svga, int displine)
{
    const mystique_t *mystique = (mystique_t *) svga->priv;
    uint64_t          dat[2];
    int               offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    uint32_t          col[3];

    /* The colour registers have red in the lowest byte. */
    for (uint8_t c = 0; c < 3; c++)
        col[c] = makecol32(mystique->cursor.col[c] & 0xff, (mystique->cursor.col[c] >> 8) & 0xff, (mystique->cursor.col[c] >> 16) & 0xff);

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;

    dat[0] = *(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr]);
    dat[1] = *(uint64_t *) (&svga->vram[svga->hwcursor_latch.addr + 8]);
    svga->hwcursor_latch.addr += 16;
    switch (mystique->xcurctrl & XCURCTRL_CURMODE_MASK) {
        case XCURCTRL_CURMODE_3COL:
            for (uint8_t x = 0; x < 64; x++) {
                const int c = ((dat[1] >> 63) << 1) | (dat[0] >> 63);

                if (c)
                    svga->monitor->target_buffer->line[displine][(offset + svga->x_add) & 2047] = svga_lookup_lut_ram(svga, col[c - 1]);

                offset++;
                dat[0] <<= 1;
                dat[1] <<= 1;
            }
            break;

        case XCURCTRL_CURMODE_XGA:
            for (uint8_t x = 0; x < 64; x++) {
                if (!(dat[1] & (1ULL << 63)))
                    svga->monitor->target_buffer->line[displine][(offset + svga->x_add) & 2047] = (dat[0] & (1ULL << 63)) ? svga_lookup_lut_ram(svga, col[1]) : svga_lookup_lut_ram(svga, col[0]);
                else if (dat[0] & (1ULL << 63))
                    svga->monitor->target_buffer->line[displine][(offset + svga->x_add) & 2047] ^= 0xffffff;

                offset++;
                dat[0] <<= 1;
                dat[1] <<= 1;
            }
            break;

        case XCURCTRL_CURMODE_XWIN:
            for (uint8_t x = 0; x < 64; x++) {
                if ((dat[1] & (1ULL << 63)))
                    svga->monitor->target_buffer->line[displine][(offset + svga->x_add) & 2047] = (dat[0] & (1ULL << 63)) ? col[1] : col[0];

                offset++;
                dat[0] <<= 1;
                dat[1] <<= 1;
            }
            break;

        default:
            break;
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;
}

/* Beige: a cursor colour register (red in bits 7:0) as a pixel, through the LUT when the
   LUT is in use. */
static uint32_t
mystique_g200_curcol(svga_t *svga, uint32_t col)
{
    return svga_lookup_lut_ram(svga, makecol32(col & 0xff, (col >> 8) & 0xff, (col >> 16) & 0xff));
}

/* Beige: the MGA-G200's cursor (XCURCTRL, XCURADDH): the three two-slice modes (16 bytes a
   line: plane 0, then plane 1, pixel 0 in bit 63) and the 16-colour palettized six-slice mode
   (48 bytes a line: four slices of 4-bit colours, 16 pixels each, then the complement and
   the transparency slices). */
static void
mystique_g200_hwcursor_draw(svga_t *svga, int displine)
{
    const mystique_t *mystique = (mystique_t *) svga->priv;
    uint32_t         *line     = svga->monitor->target_buffer->line[displine];
    int               offset   = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    int               mode     = mystique->xcurctrl & XCURCTRL_CURMODE_G200_MASK;
    int               size     = (mode == XCURCTRL_CURMODE_16COL) ? 48 : 16;
    uint64_t          dat[6];
    uint32_t          col[16];

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += size;

    for (int i = 0; i < (size >> 3); i++)
        dat[i] = *(uint64_t *) (&svga->vram[(svga->hwcursor_latch.addr + (i << 3)) & svga->vram_mask]);
    svga->hwcursor_latch.addr += size;

    for (int i = 0; i < 16; i++)
        col[i] = mystique_g200_curcol(svga, (i < 3) ? mystique->cursor.col[i] : mystique->g200.curcol[i]);

    for (int x = 0; x < 64; x++) {
        uint32_t *p = &line[(offset + svga->x_add) & 2047];
        int       bit = 63 - x;

        if (mode == XCURCTRL_CURMODE_16COL) {
            int c = (int) ((dat[x >> 4] >> ((15 - (x & 15)) << 2)) & 0xf);

            if (!((dat[5] >> bit) & 1)) {
                if ((dat[4] >> bit) & 1)
                    *p ^= 0xffffff;
                else
                    *p = col[c];
            }
        } else {
            int c = (int) (((dat[1] >> bit) & 1) << 1) | (int) ((dat[0] >> bit) & 1);

            switch (mode) {
                case XCURCTRL_CURMODE_3COL:
                    if (c)
                        *p = col[c - 1];
                    break;
                case XCURCTRL_CURMODE_XGA:
                    if (c < 2)
                        *p = col[c];
                    else if (c == 3)
                        *p ^= 0xffffff;
                    break;
                case XCURCTRL_CURMODE_XWIN:
                    if (c >= 2)
                        *p = col[c - 2];
                    break;
                default:
                    break;
            }
        }
        offset++;
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += size;
}

#include "vid_mga_crtc.h"
#include "vid_mga_core.c" /* Beige: these cards on the new VGA core */

static uint8_t
mystique_tvp3026_gpio_read(UNUSED(uint8_t cntl), void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    uint8_t ret = 0xff;
    if (!i2c_gpio_get_scl(mystique->i2c_ddc))
        ret &= ~0x10;
    if (!i2c_gpio_get_sda(mystique->i2c_ddc))
        ret &= ~0x04;
    return ret;
}

static void
mystique_tvp3026_gpio_write(uint8_t cntl, uint8_t data, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    i2c_gpio_set(mystique->i2c_ddc, !(cntl & 0x10) || (data & 0x10), !(cntl & 0x04) || (data & 0x04));
}

/* ---------------------------------------------------------------------------------------
   Beige: MGA-Atlas and MGA-Athena (Matrox Ultima, Ultima Plus, Impression). The chip is a
   VGA (Matrox VC-004 core, with auxiliary registers at 3DEh/3DFh) and a "Power Graphic"
   drawing engine behind a 16 KB window: the 2064W's ancestor -- the same drawing register
   map at 1C00h, the host registers at 1E00h, the VGA registers at 1F00h -- but with no
   linear frame buffer: a 7 KB VRAM window (VRAMPAGE) at 0000h, or the pseudo-DMA window
   when OPMODE says so. The RAMDAC and the clock generator are external devices at 3C00h
   and 3D80h of the window, one per double word, byte 0 only. On ISA and VL-Bus the window
   sits where the mapsel straps put it and the PCI configuration space shows at 2000h
   while the VGA is on (the VGA BIOS scans for it there); on PCI TERMBASE places it.
   ------------------------------------------------------------------------------------- */

#define ATHENA_CONFIG_BIOSEN      (1 << 9)
#define ATHENA_CONFIG_VGAEN       (1 << 10)
#define ATHENA_CONFIG_EXPDEV      (1 << 16)
#define ATHENA_OPMODE_PSEUDODMA   (1 << 0)
#define ATHENA_OPMODE_DMAMOD      (3 << 2) /* 3 = DMA BLIT Read */
#define ATHENA_TEST_ROBITWREN     (1 << 8)
#define ATHENA_STATUS_VSYNCSTS    (1 << 3)
#define ATHENA_IEN_VSYNCIEN       (1 << 3)

enum {
    ATHENA_RAMDAC_BT485 = 0,
    ATHENA_RAMDAC_TVP3020
};

/* A trace of the Power Graphic window and VGA port accesses made with the VGA off. */
#ifdef ENABLE_MGA_ATHENA_LOG
static int athena_dbg_count = 0;
#    define ATHENA_DBG(m, ...)                                           \
        do {                                                             \
            if (!mga_athena_vgaen(m) && (athena_dbg_count++ < 300000)) { \
                pclog("MGA Athena: @%04X:%08X ", CS, cpu_state.pc);      \
                pclog(__VA_ARGS__);                                      \
            }                                                            \
        } while (0)
#else
#    define ATHENA_DBG(m, ...)
#endif

static const uint32_t athena_isa_bases[8] = { 0, 0xac000, 0xc8000, 0xcc000, 0xd0000, 0xd4000, 0xd8000, 0xdc000 };

static void    mga_athena_recalc_mapping(mystique_t *mystique);
static void    mga_athena_out(uint16_t addr, uint8_t val, void *priv);
static void    mga_athena_core_out(mystique_t *mystique, uint16_t addr, uint8_t val);
static uint8_t mga_athena_core_in(mystique_t *mystique, uint16_t addr);
static uint8_t mga_athena_in(uint16_t addr, void *priv);
static uint8_t mystique_pci_read(int func, int addr, int len, void *priv);
static void    mystique_pci_write(int func, int addr, int len, uint8_t val, void *priv);

static inline int
mga_is_athena(const mystique_t *mystique)
{
    return (mystique->type == MGA_ATLAS) || (mystique->type == MGA_ATHENA);
}

static inline int
mga_athena_vgaen(const mystique_t *mystique)
{
    return !!(mystique->athena.config & ATHENA_CONFIG_VGAEN);
}

/* The strapping read back from DST1-0: what the board's pull-ups put on the
   VD bus at reset. */
static void
mga_athena_straps(mystique_t *mystique)
{
    uint64_t vd = 0;
    uint32_t rambank;

    /* The memory straps as the Matrox drivers decode them (SXCIEXT's MTXCHECKHWALL): an
       Atlas or Athena board is one of two memory configurations, rambank<1> alone (the
       2 MB boards) or with rambank<8> (4 MB); any other value is refused. */
    rambank = (mystique->vram_size >= 4) ? 0x102 : 0x002;

    vd |= 0x19;                                       /* internal */
    vd |= (uint64_t) (mystique->athena.isa ? 1 : 0) << 5; /* vgaen0: the 46E8h feature on ISA */
    vd |= (uint64_t) 0x027 << 6;                      /* internal */
    vd |= (uint64_t) 1 << 19;                         /* block8/: 4-bit block mode */
    vd |= (uint64_t) (mystique->athena.isa ? 0xa : 0x6) << 20; /* product: VL-Bus / PCI */
    vd |= (uint64_t) 1 << 24;                         /* vgabank0: boot in bank 0 */
    vd |= (uint64_t) (rambank & 0xff) << 25;          /* rambank<7:0> */
    vd |= (uint64_t) 3 << 33;                         /* ramspeed: -80 */
    vd |= (uint64_t) ((rambank >> 8) & 1) << 35;      /* rambank<8> */
    vd |= (uint64_t) (mystique->athena.isa ? 0 : 1) << 37; /* vgaen1: PCI */
    vd |= (uint64_t) 1 << 38;                         /* testwren pulled up */
    vd |= (uint64_t) 1 << 39;
    vd |= (uint64_t) 0xdf << 40;                      /* internal */
    vd |= (uint64_t) 1 << 48;                         /* 200MHz/: regular RAMDAC */
    vd |= (uint64_t) 1 << 49;                         /* nodubic<1>/: no DUBIC... */
    /* nodubic<0> (VD50) low: ...external multiplexers on the VRAM serial outputs */
    vd |= (uint64_t) 1 << 54;                         /* tram/ */
    vd |= (uint64_t) (mystique->athena.isa ? 1 : 0) << 55; /* isa */
    vd |= (uint64_t) (mystique->athena.isa ? 1 : 0) << 56; /* pci/ */
    vd |= (uint64_t) 1 << 57;                         /* above1meg/ */
    vd |= (uint64_t) (mystique->athena.isa ? mystique->athena.mapsel : 2) << 59;
    vd |= (uint64_t) (mystique->athena.isa ? 1 : 0) << 62; /* config: 16-bit BIOS */

    mystique->athena.dst[0] = (uint32_t) vd;
    mystique->athena.dst[1] = (uint32_t) (vd >> 32);

    /* The hard bits loaded into the host registers. */
    mystique->athena.config = ((vd >> 62) & 3) |                       /* config */
                              (((~vd >> 50) & 1) << 4) |                /* nodubic<0> */
                              (((~vd >> 58) & 1) << 8) |                /* driverdy */
                              (ATHENA_CONFIG_BIOSEN | ATHENA_CONFIG_VGAEN) |
                              (((~vd >> 57) & 1) << 12) |               /* above1meg */
                              (((vd >> 59) & 7) << 24) |                /* mapsel */
                              (((~vd >> 56) & 1) << 27) |               /* pci */
                              (((vd >> 55) & 1) << 28);                 /* isa */
    mystique->athena.opmode = (((vd >> 24) & 1) << 11);                /* vgabank0 */
}

static void
mga_athena_update_irq(mystique_t *mystique)
{
    int irq = !!(mystique->athena.status & mystique->athena.ien & 0x0f);

    if (mystique->athena.isa)
        return; /* the VL-Bus board's interrupt jumper is not modelled */

    if (irq)
        pci_set_irq(mystique->pci_slot, PCI_INTA, &mystique->irq_state);
    else
        pci_clear_irq(mystique->pci_slot, PCI_INTA, &mystique->irq_state);
}

/* The configuration space: PCI's, or the window's copy at 2000h on ISA/VL-Bus. */
static uint8_t
mga_athena_cfg_read(mystique_t *mystique, int addr)
{
    switch (addr) {
        case 0x00:
            return 0x2b;
        case 0x01:
            return 0x10;
        case 0x02:
            return (mystique->type == MGA_ATLAS) ? 0x18 : 0x10;
        case 0x03:
            return (mystique->type == MGA_ATLAS) ? 0x05 : 0x0d;
        case 0x04:
            return (mystique->pci_regs[0x04] & 0x23) | 0x80; /* waitcycle reads 1 */
        case 0x07:
            return 0x02; /* devseltim 01 */
        case 0x0a:
            return mga_athena_vgaen(mystique) ? 0x00 : 0x80;
        case 0x0b:
            return 0x03;
        case 0x11:
            return (mystique->ctrl_base >> 8) & 0xc0;
        case 0x12:
            return (mystique->ctrl_base >> 16) & 0xff;
        case 0x13:
            return mystique->ctrl_base >> 24;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            if (!(mystique->athena.config & ATHENA_CONFIG_BIOSEN))
                return 0x00;
            return mystique->pci_regs[addr];
        case 0x3c:
            return mystique->int_line;
        case 0x3d:
            return 0x01;
        case 0x40:
            return mystique->pci_regs[0x40] & 3;
        default:
            return 0x00;
    }
}

static void
mga_athena_cfg_write(mystique_t *mystique, int addr, uint8_t val)
{
    switch (addr) {
        case 0x04:
            mystique->pci_regs[0x04] = val & 0x23;
            mga_athena_recalc_mapping(mystique);
            break;
        case 0x11:
            mystique->ctrl_base = (mystique->ctrl_base & 0xffff0000) | ((val & 0xc0) << 8);
            mga_athena_recalc_mapping(mystique);
            break;
        case 0x12:
            mystique->ctrl_base = (mystique->ctrl_base & 0xff00c000) | (val << 16);
            mga_athena_recalc_mapping(mystique);
            break;
        case 0x13:
            mystique->ctrl_base = (mystique->ctrl_base & 0x00ffc000) | ((uint32_t) val << 24);
            mga_athena_recalc_mapping(mystique);
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            if (!(mystique->athena.config & ATHENA_CONFIG_BIOSEN) || !mystique->has_rom)
                break;
            mystique->pci_regs[addr] = val & ((addr == 0x30) ? 0x01 : ((addr == 0x31) ? 0x80 : 0xff));
            mga_athena_recalc_mapping(mystique);
            break;
        case 0x3c:
            mystique->int_line = val;
            break;
        case 0x40:
            mystique->pci_regs[0x40] = val & 3;
            break;
        default:
            break;
    }
}

static void
mga_athena_recalc_banks(mystique_t *mystique)
{
    svga_t *svga = &mystique->svga;

    svga->read_bank = svga->write_bank = mga_athena_vga_bank(svga, mystique->athena.aux);
}

static void
mga_athena_recalc_mapping(mystique_t *mystique)
{
    svga_t *svga   = &mystique->svga;
    int     vgaen  = mga_athena_vgaen(mystique);
    int     memen  = mystique->athena.isa || (mystique->pci_regs[0x04] & PCI_COMMAND_MEM);
    int     ioen   = mystique->athena.isa || (mystique->pci_regs[0x04] & PCI_COMMAND_IO);
    uint32_t base;

    /* The VGA's registers answer at their ports only while the VGA is enabled: with
       it off they are reached through the window at 1FB0h-1FDFh. The Windows drivers' VxDs test the
       sequencer index at 3C4h to tell whether they still have to switch the board to VGA. */
    io_removehandler(0x03b0, 0x0030, mga_athena_in, NULL, NULL, mga_athena_out, NULL, NULL, mystique);
    if (ioen && vgaen)
        io_sethandler(0x03b0, 0x0030, mga_athena_in, NULL, NULL, mga_athena_out, NULL, NULL, mystique);

    /* The VGA frame buffer. */
    if (vgaen && memen) {
        switch (svga->gdcreg[6] & 0x0c) {
            case 0x0: /*128k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x4: /*64k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                break;
            case 0x8: /*32k at B0000*/
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            default: /*32k at B8000*/
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
        }
    } else
        mem_mapping_disable(&svga->mapping);
    mga_athena_recalc_banks(mystique);

    /* The 16 KB Power Graphic window. MAPSEL1 (ACxxxh) is decoded only while the VGA is
       off or maps itself at B0000h (VMAPSEL, GR06 bit 3). */
    if (mystique->athena.isa) {
        int mapsel = (mystique->athena.config >> 24) & 7;

        base = athena_isa_bases[mapsel];
        if ((mapsel == 1) && vgaen && !(svga->gdcreg[6] & 0x08))
            base = 0;
    } else
        base = memen ? (mystique->ctrl_base & 0xffffc000) : 0;
    mystique->athena.isa_base = base;
    if (base)
        mem_mapping_set_addr(&mystique->ctrl_mapping, base, 0x4000);
    else
        mem_mapping_disable(&mystique->ctrl_mapping);

    /* The BIOS: at C0000h on ISA while biosen is on; through ROMBASE on PCI. */
    if (!mystique->has_rom)
        return;
    if (!(mystique->athena.config & ATHENA_CONFIG_BIOSEN))
        mem_mapping_disable(&mystique->bios_rom.mapping);
    else if (mystique->athena.isa)
        mem_mapping_set_addr(&mystique->bios_rom.mapping, 0xc0000, 0x8000);
    else if ((mystique->pci_regs[0x30] & 0x01) && memen)
        mem_mapping_set_addr(&mystique->bios_rom.mapping,
                             ((mystique->pci_regs[0x31] & 0x80) << 8) | (mystique->pci_regs[0x32] << 16) |
                             ((uint32_t) mystique->pci_regs[0x33] << 24), 0x8000);
    else if (vgaen && memen)
        mem_mapping_set_addr(&mystique->bios_rom.mapping, 0xc0000, 0x8000);
    else
        mem_mapping_disable(&mystique->bios_rom.mapping);
}

/* The RAMDAC, at 3C00h of the window: RS3-RS0 are address bits 5-2. RS1-RS0 as the VGA
   palette port they stand for (the RAMDAC code passes palette accesses on to the VGA's). */
static const uint16_t athena_rs_ports[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

static void
mga_athena_ramdac_out(mystique_t *mystique, int rs, uint8_t val)
{
    svga_t *svga = &mystique->svga;

    if (mystique->core)
        vgacore_catch_up(svga);
    /* The TVP3020 has three select lines (RS3 is not connected to it). */
    if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020) {
        tvp3020_ramdac_out(rs & 7, val, svga->ramdac, svga);
        return;
    }
    bt48x_ramdac_out(athena_rs_ports[rs & 3], rs & 4, rs & 8, val, svga->ramdac, svga);
}

/* The Ultima Plus wires the TVP3020's I/O0 terminal to its 8/6 input: the Matrox drivers
   make I/O0 an output at 1 for their 8-bit palettes (index 2Ah = 03h, 2Bh = 01h); at reset
   the terminal is an input and the DAC is the VGA's 6-bit one. */
static void
mga_athena_tvp3020_gpio(uint8_t oe, uint8_t data, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    if (mystique->core)
        vgacore_set_ramdac_type(&mystique->svga, ((oe & data) & 0x01) ? RAMDAC_8BIT : RAMDAC_6BIT);
    else
        svga_set_ramdac_type(&mystique->svga, ((oe & data) & 0x01) ? RAMDAC_8BIT : RAMDAC_6BIT);
}

static uint8_t
mga_athena_ramdac_in(mystique_t *mystique, int rs)
{
    svga_t *svga = &mystique->svga;

    if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020)
        return tvp3020_ramdac_in(rs & 7, svga->ramdac, svga);
    return bt48x_ramdac_in(athena_rs_ports[rs & 3], rs & 4, rs & 8, svga->ramdac, svga);
}

static void
mga_athena_aux_write(mystique_t *mystique, int idx, uint8_t val)
{
    svga_t *svga = &mystique->svga;
    uint8_t old  = mystique->athena.aux[idx];

    switch (idx) {
        case 0x05: /* trap flag */
        case 0x06: /* CRTC FIFO read */
        case 0x07: /* auxiliary inputs */
        case 0x08:
            return;
        default:
            break;
    }
    if (mystique->core)
        vgacore_catch_up(svga);
    mystique->athena.aux[idx] = val;
    if (old == val)
        return;

    switch (idx) {
        case 0x01: /* extended function */
        case 0x09: /* CPU page select */
            mga_athena_recalc_banks(mystique);
            svga_recalctimings(svga);
            break;
        case 0x0a: /* CRTC extended address */
        case 0x0d: /* interlace support */
            mga_athena_recalc_banks(mystique);
            svga->fullchange = svga->monitor->mon_changeframecount;
            svga_recalctimings(svga);
            break;
        default:
            break;
    }
}

static uint8_t
mga_athena_aux_read(mystique_t *mystique, int idx)
{
    switch (idx) {
        case 0x05:
        case 0x06:
        case 0x07: /* monitor sense, panel and DIP switch inputs: always 0 */
            return 0x00;
        case 0x08: /* revision 0, memory configuration 00, display type inputs 111 */
            return 0x07;
        case 0x0a:
            return mystique->athena.aux[0x0a] | 0x20; /* auxiliary clock status */
        default:
            return mystique->athena.aux[idx];
    }
}

static void
mga_athena_out(uint16_t addr, uint8_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;
    uint8_t     old;

    ATHENA_DBG(mystique, "io out %03x %02x\n", addr, val);

    if (mystique->core) {
        mga_athena_core_out(mystique, addr, val);
        return;
    }

    if ((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && (addr < 0x3de) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            mga_athena_ramdac_out(mystique, addr - 0x3c8 + ((addr < 0x3c8) ? 4 : 0), val);
            return;

        case 0x3cf:
            old = svga->gdcreg[svga->gdcaddr & 15];
            svga_out(addr, val, svga);
            if (((svga->gdcaddr & 15) == 6) && (old != val))
                mga_athena_recalc_mapping(mystique);
            else if ((svga->gdcaddr & 15) == 5)
                mga_athena_recalc_banks(mystique);
            return;

        case 0x3c2:
            /* The ICD2061A's serial interface is on the clock select lines: bit 2 clock,
               bit 3 data. */
            svga_out(addr, val, svga);
            icd2061_write(svga->clock_gen, (val >> 2) & 3);
            svga_recalctimings(svga);
            return;

        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3d5:
            if (((svga->crtcreg & 0x3f) < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if (((svga->crtcreg & 0x3f) == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                              = svga->crtc[svga->crtcreg & 0x3f];
            svga->crtc[svga->crtcreg & 0x3f] = val;
            if (old != val) {
                if (((svga->crtcreg & 0x3f) < 0x0e) || ((svga->crtcreg & 0x3f) > 0x10)) {
                    if (((svga->crtcreg & 0x3f) == 0x0c) || ((svga->crtcreg & 0x3f) == 0x0d)) {
                        svga->fullchange = 3;
                        svga_recalctimings(svga);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            return;

        case 0x3de:
            mystique->athena.aux_idx = val & 0x0f;
            return;
        case 0x3df:
            mga_athena_aux_write(mystique, mystique->athena.aux_idx, val);
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
mga_athena_in(uint16_t addr, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;

    if (mystique->core)
        return mga_athena_core_in(mystique, addr);

    if ((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && (addr < 0x3de) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c1:
            /* The attribute registers read back. */
            return (svga->attraddr >= 0x15) ? 0x00 : svga->attrregs[svga->attraddr];
        case 0x3c7:
            /* Beige: the VGA's DAC state (0 after a write index, 3 after a read one), not the
               RAMDAC's address register, which stays in the RAMDAC's own window. The boards'
               BIOSes save the DAC by its bit 0 (INT 10h, 1C01h). */
            return svga->dac_status;
        case 0x3c6:
        case 0x3c8:
        case 0x3c9:
            return mga_athena_ramdac_in(mystique, addr - 0x3c8 + ((addr < 0x3c8) ? 4 : 0));
        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            return svga->crtc[svga->crtcreg & 0x3f];
        case 0x3de:
            return mystique->athena.aux_idx;
        case 0x3df:
            return mga_athena_aux_read(mystique, mystique->athena.aux_idx);
        default:
            return svga_in(addr, svga);
    }
}

/* 46E8h and 102h (ISA, VGAEN0): the video subsystem setup, kept and read back. */
static void
mga_athena_vss_out(uint16_t addr, uint8_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    if (addr == 0x46e8)
        mystique->athena.vss = val & 0x18;
    else if (mystique->athena.vss & 0x10)
        mystique->athena.pos102 = val;
}

static uint8_t
mga_athena_vss_in(uint16_t addr, void *priv)
{
    const mystique_t *mystique = (mystique_t *) priv;

    if ((addr == 0x102) && (mystique->athena.vss & 0x10))
        return mystique->athena.pos102;
    return 0xff;
}

/* The double words an IDUMP still has to hand over. */
static int
mga_athena_idump_left(const mystique_t *mystique)
{
    static const int shift[4] = { 0, 1, 2, 0 }; /* PW8, PW16, PW32; PW24 is not used */
    int              s        = shift[mystique->maccess_running & MACCESS_PWIDTH_MASK];
    int              width    = ((mystique->dwgreg.fxright - mystique->dwgreg.fxleft) & 0xffff) + 1;
    int              left     = ((mystique->dwgreg.fxright - mystique->dwgreg.xdst) & 0xffff) + 1;

    return (((left << s) + 3) >> 2) + (mystique->dwgreg.length_cur - 1) * (((width << s) + 3) >> 2);
}

static int
mga_athena_busy(mystique_t *mystique)
{
    /* An IDUMP's engine is done once the rest of its data fits in the bus FIFO: the
       drivers read all but the last double word of a line and then expect dwgengsts
       clear (a set bit makes them drain the window and dump the line again). */
    if (mystique->busy && FIFO_EMPTY && ((mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) == DWGCTRL_OPCODE_IDUMP))
        return mga_athena_idump_left(mystique) > 32;

    return mystique->busy || ((mystique->blitter_submit_refcount + mystique->blitter_submit_dma_refcount) != mystique->blitter_complete_refcount) ||
           !FIFO_EMPTY;
}

static uint32_t
mga_athena_host_read(mystique_t *mystique, uint32_t addr)
{
    svga_t *svga = &mystique->svga;
    int     fifocount;

    switch (addr & 0xfc) {
        case 0x00: /* VRAMPAGE */
        case 0x04: /* VRAMPAGE again: the Matrox drivers write it here (the TITAN's DSTPAGE) */
            return mystique->athena.vrampage;
        case 0x10: /* FIFOSTATUS */
            fifocount = FIFO_SIZE - FIFO_ENTRIES;
            if (fifocount > 32)
                fifocount = 32;
            return 0x21000000 | fifocount | (FIFO_EMPTY ? 0x200 : ((FIFO_ENTRIES >= 32) ? 0x100 : 0));
        case 0x14: /* STATUS */
            /* An IDUMP just sent starts at once on the chip; here it waits for the FIFO thread, which
               is woken late. NT 4.0's driver reads STATUS seven times after a one-dword IDUMP and
               takes a set dwgengsts for a failed dump (1000 retries, then garbage). */
            if ((mystique->athena.opmode & (ATHENA_OPMODE_DMAMOD | ATHENA_OPMODE_PSEUDODMA)) == (ATHENA_OPMODE_DMAMOD | ATHENA_OPMODE_PSEUDODMA))
                wait_fifo_idle(mystique);
            return (mystique->athena.status & 0x07) | ((mystique->core ? vgacore_vretrace(svga) : (svga->cgastat & 8)) ? ATHENA_STATUS_VSYNCSTS : 0) |
                   (mga_athena_busy(mystique) ? STATUS_DWGENGSTS : 0);
        case 0x1c: /* IEN */
            return mystique->athena.ien;
        case 0x28: /* INTSTS (PCI): tirqsts low while the chip interrupts */
            return mystique->athena.isa ? 0 : ((mystique->athena.status & mystique->athena.ien & 0x0f) ? 0x00 : 0x01);
        case 0x40: /* RST */
            return mystique->athena.rst;
        case 0x44: /* TEST */
            return mystique->athena.test;
        case 0x48: /* REV */
            return mystique->athena.rev;
        case 0x50: /* CONFIG */
            return mystique->athena.config;
        case 0x54: /* OPMODE */
            return mystique->athena.opmode;
        case 0x5c: /* CRTC_CTRL */
            return mystique->athena.crtc_ctrl;
        default:
            return 0;
    }
}

static void
mga_athena_soft_reset(mystique_t *mystique)
{
    wait_fifo_idle(mystique);
    mystique->busy                        = 0;
    mystique->blitter_submit_refcount     = 0;
    mystique->blitter_submit_dma_refcount = 0;
    mystique->blitter_complete_refcount   = 0;
    mystique->dwgreg.iload_rem_count      = 0;
    mystique->dma.iload_state             = 0;
    mystique->athena.status               = 0;
    mga_athena_update_irq(mystique);
}

static void
mga_athena_host_write(mystique_t *mystique, uint32_t addr, uint8_t val)
{
    svga_t  *svga = &mystique->svga;
    uint32_t old;
    int      wren = !!(mystique->athena.test & ATHENA_TEST_ROBITWREN);

    if (mystique->core && ((addr & 0xf0) == 0x50)) /* CONFIG and CRTC_CTRL change the picture */
        vgacore_catch_up(svga);
    switch (addr & 0xff) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03: /* VRAMPAGE */
        case 0x04:
        case 0x05:
        case 0x06:
        case 0x07: /* VRAMPAGE again (address bit 2 not decoded): the Matrox drivers set the
                      page for their font cache uploads here, the TITAN's DSTPAGE */
            WRITE8(addr, mystique->athena.vrampage, val);
            mystique->athena.vrampage &= 0x00ffffe0;
            break;

        case 0x18: /* ICLEAR */
            mystique->athena.status &= ~(val & 0x07);
            mga_athena_update_irq(mystique);
            break;
        case 0x1c: /* IEN */
            mystique->athena.ien = val & 0x0f;
            mga_athena_update_irq(mystique);
            break;

        case 0x40: /* RST */
            if ((val & 1) && !(mystique->athena.rst & 1))
                mga_athena_soft_reset(mystique);
            mystique->athena.rst = val & 1;
            break;

        case 0x47: /* TEST: 10001101b in byte 3 opens the strap bits of CONFIG */
            mystique->athena.test = (mystique->athena.test & ~ATHENA_TEST_ROBITWREN) | ((val == 0x8d) ? ATHENA_TEST_ROBITWREN : 0);
            break;

        case 0x50:
        case 0x51:
        case 0x52:
        case 0x53: /* CONFIG */
            {
                static const uint8_t mask[4] = { 0x3f, 0x0e, 0x01, 0x00 };
                uint8_t              m       = mask[addr & 3];
                int                  shift   = (addr & 3) << 3;

                if (wren)
                    m |= ((addr & 3) == 1) ? 0x10 : (((addr & 3) == 3) ? 0x1f : 0x00);
                old = mystique->athena.config;
                mystique->athena.config = (old & ~((uint32_t) m << shift)) | ((uint32_t) (val & m) << shift);
                if ((old ^ mystique->athena.config) & (ATHENA_CONFIG_BIOSEN | ATHENA_CONFIG_VGAEN | (7 << 24))) {
                    mga_athena_recalc_mapping(mystique);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    svga_recalctimings(svga);
                }
            }
            break;

        case 0x54: /* OPMODE: the DMA mode goes to the drawing engine through the FIFO */
            mystique->athena.opmode = (mystique->athena.opmode & ~0x1f) | (val & 0x1f) | (mystique->athena.opmode & 0x02);
            mystique->dmamod        = (val >> 2) & 3;
            mystique_queue(mystique, REG_OPMODE, val, FIFO_WRITE_CTRL_BYTE);
            break;
        case 0x55:
            mystique->athena.opmode = (mystique->athena.opmode & ~0xb00) | ((val & 0x0b) << 8);
            break;
        case 0x56:
            mystique->athena.opmode = (mystique->athena.opmode & ~0xff0000) | (val << 16);
            break;
        case 0x57:
            mystique->athena.opmode = (mystique->athena.opmode & 0x00ffffff) | ((uint32_t) (val & 0x0f) << 24);
            break;

        case 0x5c:
        case 0x5d:
        case 0x5e:
        case 0x5f: /* CRTC_CTRL */
            old = mystique->athena.crtc_ctrl;
            WRITE8(addr, mystique->athena.crtc_ctrl, val);
            mystique->athena.crtc_ctrl &= 0x000f07ff;
            if (old != mystique->athena.crtc_ctrl) {
                svga->fullchange = svga->monitor->mon_changeframecount;
                svga_recalctimings(svga);
            }
            break;

        default:
            break;
    }
}

/* The Athena's DWGCTL in the 2064W's terms: atype is 2 bits with blockm beside it (the
   2064W's BLK is atype 4), bits 15-8 are reserved (no zmode/solid/arzero/sgnzero/shftzero),
   and bltmod/hbgr/hcprs (28-25) line up with the 2064W's 4-bit bltmod. Anti-aliasing
   (atype 2) is not emulated and draws as RPL. */
static uint32_t
mga_athena_dwgctl(uint32_t val)
{
    uint32_t atype = (val >> 4) & 3;

    if (atype == 2)
        atype = 0;
    if (val & 0x40)
        atype |= 4;
    return (val & 0x7eff008f) | (atype << 4);
}

/* No ZORG, PAT0/1 (DST1-0 is read-only there) nor ZMSK on these chips. */
static inline int
mga_athena_no_reg(uint32_t addr)
{
    uint32_t reg = (addr & 0x3fff) & ~0x100;

    return (reg >= 0x1c0c) && (reg < 0x1c1c);
}

static void
mga_athena_queue_drawing(mystique_t *mystique, uint32_t addr, uint32_t val, int is_long)
{
    uint32_t reg = (addr & 0x3fff) & ~0x100;

    if (is_long) {
        /* Double words go through the bus FIFO as they are: the drawing engine decides
           whether each is a register write or ILOAD data (mga_athena_fifo_write_l()). */
        if (mystique_starts_blit(mystique, addr))
            mystique->blitter_submit_refcount++;
        mystique_queue(mystique, addr & 0x3fff, val, FIFO_WRITE_ATHENA_LONG);
        return;
    }

    if (mga_athena_no_reg(addr))
        return;
    if ((reg & ~3) == REG_DWGCTL) {
        /* a byte-wise write: kept until its last byte */
        WRITE8(addr, mystique->athena.dwgctl, val);
        if ((addr & 3) != 3)
            return;
        addr    = addr & ~3;
        val     = mga_athena_dwgctl(mystique->athena.dwgctl);
        is_long = 1;
    }

    if (mystique_starts_blit(mystique, addr))
        mystique->blitter_submit_refcount++;
    mystique_queue(mystique, addr & 0x3fff, val, is_long ? FIFO_WRITE_CTRL_LONG : FIFO_WRITE_CTRL_BYTE);
}

/* A double word the bus FIFO hands the drawing engine. Once an ILOAD has started, the next
   FIFO locations are its data whatever their address (the Athena's bus FIFO, like the
   2064W's): the Matrox 24-bit Windows driver (MGA24.DRV) sends its
   character and pattern ILOADs to the drawing registers at 1C00h, not through the
   pseudo-DMA window. */
static void
mga_athena_fifo_write_l(mystique_t *mystique, uint32_t addr, uint32_t val)
{
    uint32_t reg = addr & ~0x100;

    if (mystique->busy) {
        switch (mystique->dwgreg.dwgctrl_running & DWGCTRL_OPCODE_MASK) {
            case DWGCTRL_OPCODE_ILOAD:
            case DWGCTRL_OPCODE_ILOAD_SCALE:
            case DWGCTRL_OPCODE_ILOAD_HIGH:
            case DWGCTRL_OPCODE_ILOAD_HIGHV:
            case DWGCTRL_OPCODE_ILOAD_FILTER:
                blit_iload_write(mystique, val, 32);
                if (mystique_starts_blit(mystique, addr))
                    mystique->blitter_complete_refcount++; /* data, not a start */
                return;
            default:
                break;
        }
    }

    if (mga_athena_no_reg(addr)) {
        if (mystique_starts_blit(mystique, addr))
            mystique->blitter_complete_refcount++;
        return;
    }
    if (reg == REG_DWGCTL) {
        mystique->athena.dwgctl = val;
        val                     = mga_athena_dwgctl(val);
    }
    mystique_accel_ctrl_write_l(addr, val, mystique);
}

static inline uint32_t
mga_athena_vram_addr(const mystique_t *mystique, uint32_t addr)
{
    return (mystique->athena.vrampage + (addr & 0x1fff)) & mystique->vram_mask;
}

/* 0000h-1BFFh, and its copy at 2000h-3BFFh: the VRAM window, or the pseudo-DMA window.
   On ISA and VL-Bus the configuration space keeps 2000h-20FFh (the drivers read DEVID
   there in Power Graphic mode too). */
static int
mga_athena_vramwin(const mystique_t *mystique, uint32_t addr)
{
    if (mga_athena_vgaen(mystique) || (mystique->athena.opmode & ATHENA_OPMODE_PSEUDODMA))
        return 0;
    if (mystique->athena.isa && ((addr & 0x3f00) == 0x2000))
        return 0;
    return (addr < 0x1c00) || ((addr >= 0x2000) && (addr < 0x3c00));
}

static uint8_t
mga_athena_ctrl_read_b(uint32_t addr, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    uint32_t    ret;

    addr &= 0x3fff;
    ATHENA_DBG(mystique, "readb %04x\n", addr);

    if (mga_athena_vramwin(mystique, addr))
        return mystique->svga.vram[mga_athena_vram_addr(mystique, addr)];
    if (addr < 0x1c00) {
        if (!mga_athena_vgaen(mystique))
            return mystique_iload_read_b(addr, priv); /* IDUMP through the pseudo-DMA window */
        return 0xff;
    }
    if (addr < 0x1e00) {
        /* DST1-0 */
        if (((addr & 0xff) >= 0x10) && ((addr & 0xff) < 0x18))
            return mystique->athena.dst[((addr & 0xff) - 0x10) >> 2] >> ((addr & 3) << 3);
        return 0xff;
    }
    if (addr < 0x1f00) {
        ret = mga_athena_host_read(mystique, addr);
        return ret >> ((addr & 3) << 3);
    }
    if (addr < 0x2000) {
        if ((addr >= 0x1fb0) && (addr <= 0x1fdf))
            return mga_athena_in(0x300 | (addr & 0xff), mystique);
        return 0xff;
    }
    if (addr < 0x2100) {
        if (mystique->athena.isa)
            return mga_athena_cfg_read(mystique, addr & 0xff);
        return 0xff;
    }
    if ((addr >= 0x3c00) && (addr < 0x3c80))
        return mga_athena_ramdac_in(mystique, (addr >> 2) & 0x0f);

    return 0xff;
}

static uint16_t
mga_athena_ctrl_read_w(uint32_t addr, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    addr &= 0x3fff;
    ATHENA_DBG(mystique, "readw %04x\n", addr);
    if (mga_athena_vramwin(mystique, addr) && !(addr & 1) && ((addr & 0x1fff) < 0x1bff))
        return *(uint16_t *) &mystique->svga.vram[mga_athena_vram_addr(mystique, addr)];

    return mga_athena_ctrl_read_b(addr, priv) | (mga_athena_ctrl_read_b(addr + 1, priv) << 8);
}

static uint32_t
mga_athena_ctrl_read_l(uint32_t addr, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    addr &= 0x3fff;
    ATHENA_DBG(mystique, "readl %04x\n", addr);
    if (mga_athena_vramwin(mystique, addr)) {
        /* The host's own byte lanes: a misaligned double word is two bus cycles. */
        if (!(addr & 3) && ((addr & 0x1fff) < 0x1bfd))
            return *(uint32_t *) &mystique->svga.vram[mga_athena_vram_addr(mystique, addr)];
        return mga_athena_ctrl_read_b(addr, priv) | (mga_athena_ctrl_read_b(addr + 1, priv) << 8) |
               (mga_athena_ctrl_read_b(addr + 2, priv) << 16) | ((uint32_t) mga_athena_ctrl_read_b(addr + 3, priv) << 24);
    }
    if ((addr < 0x1c00) && !mga_athena_vgaen(mystique))
        return mystique_iload_read_l(addr, priv);
    if ((addr >= 0x1e00) && (addr < 0x1f00))
        return mga_athena_host_read(mystique, addr);

    return mga_athena_ctrl_read_b(addr, priv) | (mga_athena_ctrl_read_b(addr + 1, priv) << 8) |
           (mga_athena_ctrl_read_b(addr + 2, priv) << 16) | ((uint32_t) mga_athena_ctrl_read_b(addr + 3, priv) << 24);
}

static void
mga_athena_ctrl_write_b(uint32_t addr, uint8_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;
    uint32_t    vaddr;

    addr &= 0x3fff;
    ATHENA_DBG(mystique, "writeb %04x %02x\n", addr, val);

    if (mga_athena_vramwin(mystique, addr)) {
        vaddr             = mga_athena_vram_addr(mystique, addr);
        svga->vram[vaddr] = val;
        svga->changedvram[vaddr >> 12] = svga->monitor->mon_changeframecount;
        return;
    }
    if (addr < 0x1c00)
        return; /* the pseudo-DMA window takes double words */
    if (addr < 0x1e00) {
        mga_athena_queue_drawing(mystique, addr, val, 0);
        return;
    }
    if (addr < 0x1f00) {
        mga_athena_host_write(mystique, addr, val);
        return;
    }
    if (addr < 0x2000) {
        if ((addr >= 0x1fb0) && (addr <= 0x1fdf))
            mga_athena_out(0x300 | (addr & 0xff), val, mystique);
        return;
    }
    if (addr < 0x2100) {
        if (mystique->athena.isa)
            mga_athena_cfg_write(mystique, addr & 0xff, val);
        return;
    }
    if ((addr >= 0x3c00) && (addr < 0x3c80)) {
        mga_athena_ramdac_out(mystique, (addr >> 2) & 0x0f, val);
        return;
    }
}

static void
mga_athena_ctrl_write_w(uint32_t addr, uint16_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;
    uint32_t    vaddr;

    addr &= 0x3fff;
    ATHENA_DBG(mystique, "writew %04x %04x\n", addr, val);
    if (mga_athena_vramwin(mystique, addr) && !(addr & 1) && ((addr & 0x1fff) < 0x1bff)) {
        vaddr                              = mga_athena_vram_addr(mystique, addr);
        *(uint16_t *) &svga->vram[vaddr]   = val;
        svga->changedvram[vaddr >> 12]     = svga->monitor->mon_changeframecount;
        return;
    }
    mga_athena_ctrl_write_b(addr, val & 0xff, priv);
    mga_athena_ctrl_write_b(addr + 1, val >> 8, priv);
}

static void
mga_athena_ctrl_write_l(uint32_t addr, uint32_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    svga_t     *svga     = &mystique->svga;
    uint32_t    vaddr;

    addr &= 0x3fff;
    ATHENA_DBG(mystique, "writel %04x %08x\n", addr, val);
    if (mga_athena_vramwin(mystique, addr)) {
        /* The host's own byte lanes: a misaligned double word (the Matrox Windows 95
           drivers update their font cache so) is two bus cycles, each byte where it
           was addressed. */
        if ((addr & 3) || ((addr & 0x1fff) >= 0x1bfd)) {
            mga_athena_ctrl_write_b(addr, val & 0xff, priv);
            mga_athena_ctrl_write_b(addr + 1, (val >> 8) & 0xff, priv);
            mga_athena_ctrl_write_b(addr + 2, (val >> 16) & 0xff, priv);
            mga_athena_ctrl_write_b(addr + 3, (val >> 24) & 0xff, priv);
            return;
        }
        vaddr                              = mga_athena_vram_addr(mystique, addr);
        *(uint32_t *) &svga->vram[vaddr]   = val;
        svga->changedvram[vaddr >> 12]     = svga->monitor->mon_changeframecount;
        return;
    }
    if (addr < 0x1c00) {
        if (!mga_athena_vgaen(mystique))
            mystique_iload_write_l(addr, val, priv); /* the pseudo-DMA window */
        return;
    }
    if (addr < 0x1e00) {
        mga_athena_queue_drawing(mystique, addr, val, 1);
        return;
    }
    mga_athena_ctrl_write_b(addr, val & 0xff, priv);
    mga_athena_ctrl_write_b(addr + 1, (val >> 8) & 0xff, priv);
    mga_athena_ctrl_write_b(addr + 2, (val >> 16) & 0xff, priv);
    mga_athena_ctrl_write_b(addr + 3, (val >> 24) & 0xff, priv);
}

static float
mga_athena_getclock(int clock, void *priv)
{
    return icd2061_getclock(clock, priv);
}

static void
mga_athena_recalctimings(svga_t *svga)
{
    mystique_t *mystique = (mystique_t *) svga->priv;
    int         clk_sel  = (svga->miscout >> 2) & 3;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock(clk_sel, svga->clock_gen);

    if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020)
        tvp3020_recalctimings(svga->ramdac, svga);
    else
        bt48x_recalctimings(svga->ramdac, svga);

    if (mga_athena_vgaen(mystique)) {
        /* VGA mode: the auxiliary registers' extensions. */
        if (mystique->athena.aux[0x0a] & 0x10)
            svga->memaddr_latch |= (mystique->athena.aux[0x0a] & 0x03) << 16;
        if (mystique->athena.aux[0x0d] & 0x40)
            svga->interlace = 1;

        /* Extended page enable: chain-4 memory is linear past 64 KB. */
        svga->packed_chain4 = !!(mystique->athena.aux[1] & 0x01);
        svga->fb_only       = 0;
        svga->hoverride     = 0;

        /* HR256: 256 colours at the full dot clock. */
        if ((mystique->athena.aux[1] & 0x08) && (svga->render == svga_render_8bpp_lowres))
            svga->render = svga_render_8bpp_highres;
    } else {
        /* Power Graphic mode: the CRTC counts 8-pixel units of the video clock, and the
           VRAM's serial port feeds the RAMDAC. */
        svga->lowres         = 0;
        svga->packed_chain4  = 1;
        svga->fb_only        = 1;
        svga->char_width     = 8;
        svga->dots_per_clock = 8;
        /* The blanking the drivers program ends in the next line (CR03 = 0), which the VGA
           blanking logic would take as a character cut from the display: the display end
           alone gives the width here. */
        svga->hoverride      = 1;
        svga->hdisp          = (svga->crtc[1] + 1) << 3;
        svga->hdisp_time     = svga->hdisp;
        svga->memaddr_latch  = ((mystique->athena.aux[0x0a] & 0x03) << 16) | (svga->crtc[0x0c] << 8) | svga->crtc[0x0d];
        /* The start address and offset count pixels whatever the depth (panning goes by
           16 pixels at every depth). */
        svga->memaddr_latch *= ((svga->bpp + 7) >> 3) << 1;
        svga->rowoffset      = (svga->crtc[0x13] << 1) * ((svga->bpp + 7) >> 3);
        if ((mystique->athena.crtc_ctrl >> 3) & 3)
            svga->interlace = 1;

        switch (svga->bpp) {
            case 4:
                svga->render = svga_render_4bpp_highres;
                break;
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
    }

    svga->disable_blink = (svga->bpp > 4);
}

#include "vid_mga_athena_core.c" /* Beige: these boards on the new VGA core */

static void *
mga_athena_init(const device_t *info)
{
    mystique_t *mystique = calloc(1, sizeof(mystique_t));
    const char *romfn;

    mystique->type    = info->local & MGA_TYPE_MASK;
    mystique->has_rom = 1;
    mystique->athena.isa    = !(info->flags & DEVICE_PCI);
    mystique->athena.ramdac = (info->local & MGA_TVP3020) ? ATHENA_RAMDAC_TVP3020 : ATHENA_RAMDAC_BT485;
    mystique->athena.rev    = (mystique->type == MGA_ATLAS) ? 0xa2681701 : 0xa2681702;

    if (mystique->type == MGA_ATLAS)
        romfn = ROM_ULTIMA_PCI;
    else if (mystique->athena.isa)
        romfn = ROM_ULTIMA_VLB;
    else
        romfn = ROM_ULTIMA_PLUS_PCI;
    rom_init(&mystique->bios_rom, romfn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&mystique->bios_rom.mapping);

    mystique->vram_size   = device_get_config_int("memory");
    mystique->vram_mask   = (mystique->vram_size << 20) - 1;
    mystique->vram_mask_w = mystique->vram_mask >> 1;
    mystique->vram_mask_l = mystique->vram_mask >> 2;
    mystique->athena.mapsel = mystique->athena.isa ? device_get_config_int("mapsel") : 2;

    video_inform_card(&mystique->svga.timing, mystique->athena.isa ? &timing_matrox_athena_vlb : &timing_matrox_millennium, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    svga_init(info, &mystique->svga, mystique, mystique->vram_size << 20,
              mga_athena_recalctimings,
              mga_athena_in, mga_athena_out,
              NULL,
              NULL);
    if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020) {
        mystique->svga.dac_hwcursor_draw = tvp3020_hwcursor_draw;
        mystique->svga.ramdac            = device_add(&tvp3020_ramdac_device);
        mystique->svga.dac_hwcursor.cur_xsize = mystique->svga.dac_hwcursor.cur_ysize = 64;
        tvp3020_set_gpio(mystique->svga.ramdac, mga_athena_tvp3020_gpio, mystique);
    } else {
        mystique->svga.dac_hwcursor_draw = bt48x_hwcursor_draw;
        mystique->svga.ramdac            = device_add(&bt485_ramdac_device);
        /* The Matrox drivers (SXCIEXT's RAMDAC probe) take a Bt485 for one only if its status
           register's identification bits read 10b, as the parts did (the data sheet says 01b,
           which they take for another RAMDAC, and then drive it as a Bt482). */
        bt48x_set_id(mystique->svga.ramdac, 0x80);
    }
    mystique->svga.clock_gen         = device_add(&icd2061_device);
    mystique->svga.getclock          = mga_athena_getclock;
    icd2061_set_clocks(mystique->svga.clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
    mystique->svga.miscout           = 1;

    /* The VGA's I/O handlers (3B0h-3DFh) are placed by mga_athena_recalc_mapping(). */
    if (mystique->athena.isa) {
        io_sethandler(0x46e8, 0x0001, mga_athena_vss_in, NULL, NULL, mga_athena_vss_out, NULL, NULL, mystique);
        io_sethandler(0x0102, 0x0001, mga_athena_vss_in, NULL, NULL, mga_athena_vss_out, NULL, NULL, mystique);
    }

    mem_mapping_add(&mystique->ctrl_mapping, 0, 0,
                    mga_athena_ctrl_read_b, mga_athena_ctrl_read_w, mga_athena_ctrl_read_l,
                    mga_athena_ctrl_write_b, mga_athena_ctrl_write_w, mga_athena_ctrl_write_l,
                    NULL, MEM_MAPPING_EXTERNAL, mystique);
    mem_mapping_disable(&mystique->ctrl_mapping);
    mem_mapping_add(&mystique->lfb_mapping, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, mystique);
    mem_mapping_disable(&mystique->lfb_mapping);
    mem_mapping_add(&mystique->iload_mapping, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, mystique);
    mem_mapping_disable(&mystique->iload_mapping);

    if (!mystique->athena.isa) {
        pci_add_card(PCI_ADD_NORMAL, mystique_pci_read, mystique_pci_write, mystique, &mystique->pci_slot);
        mystique->pci_regs[0x04] = 0x00;
    } else
        mystique->pci_regs[0x04] = PCI_COMMAND_IO | PCI_COMMAND_MEM;
    mystique->int_line = 0xff;

    mga_athena_straps(mystique);
    mga_athena_recalc_mapping(mystique);

    for (uint16_t c = 0; c < 256; c++) {
        dither5[c][0][0] = c >> 3;
        dither5[c][1][1] = MIN((c + 2) >> 3, 31);
        dither5[c][1][0] = MIN((c + 4) >> 3, 31);
        dither5[c][0][1] = MIN((c + 6) >> 3, 31);
        dither6[c][0][0] = c >> 2;
        dither6[c][1][1] = MIN((c + 1) >> 2, 63);
        dither6[c][1][0] = MIN((c + 2) >> 2, 63);
        dither6[c][0][1] = MIN((c + 3) >> 2, 63);
    }

    mystique->wake_fifo_thread    = thread_create_event();
    mystique->fifo_not_full_event = thread_create_event();
    mystique->thread_run          = 1;
    mystique->fifo_thread         = thread_create(mach64_fifo_thread, mystique);
    mystique->dma.lock            = thread_create_mutex();

    timer_add(&mystique->wake_timer, mystique_wake_timer, (void *) mystique, 0);
    timer_add(&mystique->softrap_pending_timer, mystique_softrap_pending_timer, (void *) mystique, 1);

    mystique->softrap_status_read = 1;

    mystique->i2c     = i2c_gpio_init("i2c_mga");
    mystique->i2c_ddc = i2c_gpio_init("ddc_mga");
    mystique->ddc     = ddc_init(i2c_gpio_get_bus(mystique->i2c_ddc));

    mystique->dwgreg.plnwt = 0xffffffff;

    if (!vgacore_legacy_forced())
        mga_athena_core_init(mystique);

    return mystique;
}

static uint8_t
mystique_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;
    uint8_t     ret      = 0x00;

    if (mga_is_athena(mystique))
        return mga_athena_cfg_read(mystique, addr);

    if ((addr >= 0x30) && (addr <= 0x33) && !(mystique->pci_regs[0x43] & 0x40))
        ret = 0x00;
    else
        switch (addr) {
            case 0x00:
                ret = 0x2b;
                break; /*Matrox*/
            case 0x01:
                ret = 0x10;
                break;

            case 0x02:
                if (mystique->type == MGA_G200)
                    ret = mystique->is_agp ? 0x21 : 0x20; /* Beige: 0521h AGP, 0520h PCI */
                else if (mystique->type == MGA_G100)
                    ret = 0x01;
                else
                    ret = (mystique->type == MGA_2164W) ? (mystique->is_agp ? 0x1f : 0x1b) : ((mystique->type == MGA_2064W) ? 0x19 : 0x1a);
                break; /*MGA*/
            case 0x03:
                if (mystique->type == MGA_G100)
                    ret = 0x10;
                else if (mystique->type == MGA_G200)
                    ret = 0x05;
                else
                    ret = 0x05;
                break;

            case PCI_REG_COMMAND:
                ret = mystique->pci_regs[PCI_REG_COMMAND] | 0x80;
                break; /*Respond to IO and memory accesses*/
            case 0x05:
                ret = 0x00;
                break;

            case 0x06:
                ret = PCI_STATUS_L_FAST_B2B | (mystique->is_agp ? PCI_STATUS_L_CAPAB : 0);
                break;
            case 0x07:
                ret = mystique->pci_regs[0x07];
                break; /*Fast DEVSEL timing*/

            case 0x08:
                if (mystique->type == MGA_G200)
                    ret = 0x01; /* Beige: the G200's CLASS */
                else
                    ret = (mystique->type == MGA_1164SG) ? 3 : 0;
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

            case 0x10:
                ret = 0x00;
                break; /*Control aperture for Millennium and Mystique, LFB for Mystique 220 and later*/
            case 0x11:
                if (mystique->type >= MGA_1164SG)
                    ret = 0x00;
                else
                    ret = (mystique->ctrl_base >> 8) & 0xc0;
                break;
            case 0x12:
                if (mystique->type >= MGA_1164SG)
                    ret = (mystique->type >= MGA_2164W) ? 0x00 : ((mystique->lfb_base >> 16) & 0x80);
                else
                    ret = mystique->ctrl_base >> 16;
                break;
            case 0x13:
                if (mystique->type >= MGA_1164SG)
                    ret = mystique->lfb_base >> 24;
                else
                    ret = mystique->ctrl_base >> 24;
                break;

            case 0x14:
                ret = 0x00;
                break; /*LFB for Millennium and Mystique, Control aperture for Mystique 220 and later*/
            case 0x15:
                if (mystique->type >= MGA_1164SG)
                    ret = (mystique->ctrl_base >> 8) & 0xc0;
                else
                    ret = 0x00;
                break;
            case 0x16:
                if (mystique->type >= MGA_1164SG)
                    ret = mystique->ctrl_base >> 16;
                else
                    ret = (mystique->lfb_base >> 16) & 0x80;
                break;
            case 0x17:
                if (mystique->type >= MGA_1164SG)
                    ret = mystique->ctrl_base >> 24;
                else
                    ret = mystique->lfb_base >> 24;
                break;

            case 0x18:
                ret = 0x00;
                break; /*Pseudo-DMA (ILOAD)*/
            case 0x1a:
                ret = (mystique->iload_base >> 16) & 0x80;
                break;
            case 0x1b:
                ret = mystique->iload_base >> 24;
                break;

            case 0x2c:
                ret = mystique->pci_regs[0x2c];
                break;
            case 0x2d:
                ret = mystique->pci_regs[0x2d];
                break;
            case 0x2e:
                ret = mystique->pci_regs[0x2e];
                break;
            case 0x2f:
                ret = mystique->pci_regs[0x2f];
                break;

            case 0x30:
                ret = mystique->pci_regs[0x30] & 0x01;
                break; /*BIOS ROM address*/
            case 0x31:
                ret = 0x00;
                break;
            case 0x32:
                ret = mystique->pci_regs[0x32];
                break;
            case 0x33:
                ret = mystique->pci_regs[0x33];
                break;

            case 0x34:
                ret = mystique->is_agp ? 0xdc : 0x00;
                break;

            case 0x3c:
                ret = mystique->int_line;
                break;
            case 0x3d:
                ret = PCI_INTA;
                break;

            case 0x40:
                ret = mystique->pci_regs[0x40];
                break;
            case 0x41:
                ret = mystique->pci_regs[0x41];
                break;
            case 0x42:
                ret = mystique->pci_regs[0x42];
                break;
            case 0x43:
                ret = mystique->pci_regs[0x43];
                break;

            case 0x44:
                ret = mystique->pci_regs[0x44];
                break;
            case 0x45:
                ret = mystique->pci_regs[0x45];
                break;

            case 0x48:
            case 0x49:
            case 0x4a:
            case 0x4b:
                addr = (mystique->pci_regs[0x44] & 0xfc) | ((mystique->pci_regs[0x45] & 0x3f) << 8) | (addr & 3);
                ret  = mystique_ctrl_read_b(addr, mystique);
                break;

            case 0x50:
            case 0x51:
            case 0x52:
            case 0x53:
                /* Beige: OPTION2 (G200) */
                if (mystique->type == MGA_G200)
                    ret = mystique->pci_regs[addr];
                break;

            case 0xdc:
                ret = 0x01;
                break;

            case 0xdd:
                ret = 0xf0;
                break;

            case 0xde:
                ret = 0x21;
                break;

            /* No support for turning off the video adapter yet. */
            case 0xe0:
                /* Beige: the G200 keeps the power state written (D0 or D3). */
                ret = (mystique->type == MGA_G200) ? mystique->pci_regs[0xe0] : 0x0;
                break;

            case 0xf0:
                ret = 0x02;
                break;

            case 0xf1:
                ret = 0x00;
                break;

            case 0xf2:
                ret = 0x10;
                break;

            case 0xf4:
                /* Beige: the G200 does 1x and 2x (AGP_STS). */
                ret = (mystique->type == MGA_G200) ? 0x3 : 0x1;
                break;

            case 0xf5:
                ret = 0x2;
                break;

            case 0xf7:
                ret = (mystique->type == MGA_G200) ? 0x1f : 0x1;
                break;

            case 0xf8:
                ret = mystique->pci_regs[0xf8] & ((mystique->type == MGA_G200) ? 0x7 : 0x1);
                break;

            case 0xf9:
                ret = mystique->pci_regs[0xf9] & 0x3;
                break;

            case 0xfb:
                ret = mystique->pci_regs[0xfb];
                break;

            default:
                break;
        }

    return ret;
}

static void
mystique_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    if (mga_is_athena(mystique)) {
        mga_athena_cfg_write(mystique, addr, val);
        return;
    }

    switch (addr) {
        case PCI_REG_COMMAND:
            mystique->pci_regs[PCI_REG_COMMAND] = (val & 0x27) | 0x80;
            mystique_recalc_mapping(mystique);
            break;

        case 0x07:
            mystique->pci_regs[0x07] &= ~(val & 0x38);
            break;

        case 0x0d:
            mystique->pci_regs[0x0d] = val;
            break;

        case 0x11:
            if (mystique->type >= MGA_1164SG)
                break;
            else {
                mystique->ctrl_base = (mystique->ctrl_base & 0xffff0000) | ((val & 0xc0) << 8);
                mystique_recalc_mapping(mystique);
            }
            break;
        case 0x12:
            if (mystique->type >= MGA_1164SG) {
                if (mystique->type >= MGA_2164W)
                    break;
                mystique->lfb_base = (mystique->lfb_base & 0xff000000) | ((val & 0x80) << 16);
                mystique_recalc_mapping(mystique);
            } else {
                mystique->ctrl_base = (mystique->ctrl_base & 0xff00c000) | (val << 16);
                mystique_recalc_mapping(mystique);
            }
            break;
        case 0x13:
            if (mystique->type >= MGA_1164SG) {
                if (mystique->type >= MGA_2164W)
                    mystique->lfb_base = val << 24;
                else
                    mystique->lfb_base = (mystique->lfb_base & 0x00800000) | (val << 24);

                mystique_recalc_mapping(mystique);
            } else {
                mystique->ctrl_base = (mystique->ctrl_base & 0x00ffc000) | (val << 24);
                mystique_recalc_mapping(mystique);
            }
            break;

        case 0x15:
            if (mystique->type >= MGA_1164SG) {
                mystique->ctrl_base = (mystique->ctrl_base & 0xffff0000) | ((val & 0xc0) << 8);
                mystique_recalc_mapping(mystique);
            }
            break;
        case 0x16:
            if (mystique->type >= MGA_1164SG) {
                mystique->ctrl_base = (mystique->ctrl_base & 0xff00c000) | (val << 16);
                mystique_recalc_mapping(mystique);
            } else {
                mystique->lfb_base = (mystique->lfb_base & 0xff000000) | ((val & 0x80) << 16);
                mystique_recalc_mapping(mystique);
            }
            break;
        case 0x17:
            if (mystique->type >= MGA_1164SG) {
                mystique->ctrl_base = (mystique->ctrl_base & 0x00ffc000) | (val << 24);
                mystique_recalc_mapping(mystique);
            } else {
                mystique->lfb_base = (mystique->lfb_base & 0x00800000) | (val << 24);
                mystique_recalc_mapping(mystique);
            }
            break;

        case 0x1a:
            mystique->iload_base = (mystique->iload_base & 0xff000000) | ((val & 0x80) << 16);
            mystique_recalc_mapping(mystique);
            break;
        case 0x1b:
            mystique->iload_base = (mystique->iload_base & 0x00800000) | (val << 24);
            mystique_recalc_mapping(mystique);
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            if (!(mystique->pci_regs[0x43] & 0x40) || !mystique->has_rom)
                return;
            mystique->pci_regs[addr] = val;
            if (addr == 0x30)
                mystique->pci_regs[addr] &= 1;

            if (mystique->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (mystique->pci_regs[0x32] << 16) | (mystique->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&mystique->bios_rom.mapping, biosaddr, (mystique->type == MGA_G100) ? 0x10000 : 0x8000);
            } else
                mem_mapping_disable(&mystique->bios_rom.mapping);
            return;

        case 0x3c:
            mystique->int_line = val;
            return;

        case 0x40:
            mystique->pci_regs[0x40] = val & ((mystique->type == MGA_G200) ? 0x7f : 0x3f);
            break;
        case 0x41: {
            const uint8_t old = mystique->pci_regs[0x41];

            mystique->pci_regs[0x41] = val;
            /* Beige: interleave counts in the display's pitch and start */
            if (mystique->core && ((old ^ val) & (OPTION_INTERLEAVE >> 8)))
                svga_recalctimings(&mystique->svga);
            break;
        }
        case 0x42:
            mystique->pci_regs[0x42] = val & ((mystique->type == MGA_G200) ? 0x5f : 0x1f);
            break;
        case 0x43:
            if (!mystique->has_rom) {
                /* Beige: an on-board G200 has no ROM of its own (biosen strapped 0; its BIOS
                   is the system BIOS's): ROMBASE stays disabled. */
                mystique->pci_regs[0x43] = val & ~0x40;
                break;
            }
            mystique->pci_regs[0x43] = val;
            if (val & 0x40) {
                if (mystique->pci_regs[0x30] & 0x01) {
                    uint32_t biosaddr = (mystique->pci_regs[0x32] << 16) | (mystique->pci_regs[0x33] << 24);
                    mem_mapping_set_addr(&mystique->bios_rom.mapping, biosaddr, (mystique->type == MGA_G100) ? 0x10000 : 0x8000);
                } else
                    mem_mapping_disable(&mystique->bios_rom.mapping);
            } else
                mem_mapping_set_addr(&mystique->bios_rom.mapping, 0x000c0000, (mystique->type == MGA_G100) ? 0x10000 : 0x8000);
            break;

        case 0x4c:
        case 0x4d:
        case 0x4e:
        case 0x4f:
            mystique->pci_regs[addr - 0x20] = val;
            break;

        case 0x44:
            mystique->pci_regs[addr] = val & 0xfc;
            break;
        case 0x45:
            mystique->pci_regs[addr] = val & 0x3f;
            break;

        case 0x48:
        case 0x49:
        case 0x4a:
        case 0x4b:
            addr = (mystique->pci_regs[0x44] & 0xfc) | ((mystique->pci_regs[0x45] & 0x3f) << 8) | (addr & 3);
#if 0
            pclog("mystique_ctrl_write_b(%04X, %02X)\n", addr, val);
#endif
            mystique_ctrl_write_b(addr, val, mystique);
            break;

        case 0x50:
        case 0x51:
        case 0x52:
        case 0x53:
            /* Beige: OPTION2 (G200), its defined bits. */
            if (mystique->type == MGA_G200) {
                static const uint8_t option2_mask[4] = { 0x00, 0xf1, 0x3b, 0x00 };

                mystique->pci_regs[addr] = val & option2_mask[addr & 3];
            }
            break;

        case 0xe0:
            /* Beige: PM_CSR powerstate (G200): D0 or D3 only. */
            if ((mystique->type == MGA_G200) && (((val & 3) == 0) || ((val & 3) == 3)))
                mystique->pci_regs[0xe0] = val & 3;
            break;

        case 0xf8:
            /* Beige: AGP command DATA_RATE takes 1x only, the one rate the
               status (F4h) offers (AGP 2.0 6.1.10: unimplemented fields read 0);
               1x or 2x on the G200. */
            mystique->pci_regs[0xf8] = val & ((mystique->type == MGA_G200) ? 0x7 : 0x1);
            break;

        case 0xf9:
            mystique->pci_regs[0xf9] = val & 0x3;
            break;

        case 0xfb:
            mystique->pci_regs[0xfb] = val & ((mystique->type == MGA_G200) ? 0x1f : 0xff);
            break;

        default:
            break;
    }
}

static uint32_t
mystique_conv_16to32(svga_t* svga, uint16_t color, uint8_t bpp)
{
    mystique_t *mystique = (mystique_t*)svga->priv;
    uint32_t ret = 0x00000000;

    if (svga->lut_map) {
        if (bpp == 15) {
            if (mystique->xgenctrl & (1 << 2))
                color &= 0x7FFF;
#if 0
            uint8_t b = getcolr(svga->pallook[(color & 0x1F) | (!!(color & 0x8000) >> 8)]);
            uint8_t g = getcolg(svga->pallook[((color & 0x3E0) >> 5) | (!!(color & 0x8000) >> 8)]);
            uint8_t r = getcolb(svga->pallook[((color & 0x7C00) >> 10) | (!!(color & 0x8000) >> 8)]);
#else
            uint8_t b = getcolr(svga->pallook[color & 0x1f]);
            uint8_t g = getcolg(svga->pallook[(color & 0x3e0) >> 5]);
            uint8_t r = getcolb(svga->pallook[(color & 0x7c00) >> 10]);
#endif
            ret = (video_15to32[color] & 0xFF000000) | makecol(r, g, b);
        } else {
            uint8_t b = getcolr(svga->pallook[color & 0x1f]);
            uint8_t g = getcolg(svga->pallook[(color & 0x7e0) >> 5]);
            uint8_t r = getcolb(svga->pallook[(color & 0xf800) >> 11]);
            ret = (video_16to32[color] & 0xFF000000) | makecol(r, g, b);
        }
    } else
        ret = (bpp == 15) ? video_15to32[color] : video_16to32[color];

    return ret;
}

/* Beige: the video-in port's hooks into the chip */
static void
mystique_vin_irq_update(void *priv)
{
    mystique_update_irqs((mystique_t *) priv);
}

static void
mystique_vin_vram_access(void *priv, uint32_t addr, int write)
{
    mystique_t *mystique = (mystique_t *) priv;

    if (mystique->gpu)
        mga_gpu_access(mystique->gpu, addr, write);
}

static void *
mystique_init(const device_t *info)
{
    mystique_t *mystique = calloc(1, sizeof(mystique_t));
    const char *romfn = NULL;

    mystique->type    = info->local & MGA_TYPE_MASK;
    mystique->is_agp  = !!(info->flags & DEVICE_AGP);
    mystique->has_rom = !(info->local & MGA_ONBOARD);

    /* Beige: the G200's pixel PLL runs from 14.31818 MHz. */
    if (mystique->type == MGA_G100)
        mystique->pll_ref_clock = 27000000.0f;
    else
        mystique->pll_ref_clock = 14318181.0f;

    if (mystique->type == MGA_2064W)
        romfn = ROM_MILLENNIUM;
    else if (mystique->type == MGA_2164W)
        romfn = mystique->is_agp ? ROM_MILLENNIUM_II_AGP : ROM_MILLENNIUM_II;
    else if (mystique->type == MGA_1064SG)
        romfn = ROM_MYSTIQUE;
    else if (mystique->type == MGA_G100)
        romfn = ROM_G100;
    else if (mystique->type == MGA_G200)
        romfn = ROM_G200_AGP;
    else
        romfn = ROM_MYSTIQUE_220;

    /* Beige: an on-board chip's VGA BIOS is part of the system BIOS. */
    if (!mystique->has_rom)
        romfn = NULL;

    if (romfn != NULL) {
        if (mystique->type == MGA_G100)
            rom_init(&mystique->bios_rom, romfn, 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL);
        else
            rom_init(&mystique->bios_rom, romfn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
        mem_mapping_disable(&mystique->bios_rom.mapping);
    }

    mystique->vram_size   = device_get_config_int("memory");
    mystique->vram_mask   = (mystique->vram_size << 20) - 1;
    mystique->vram_mask_w = mystique->vram_mask >> 1;
    mystique->vram_mask_l = mystique->vram_mask >> 2;

    video_inform_card(&mystique->svga.timing, &timing_matrox_mystique, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    if (mystique->type == MGA_2064W || mystique->type == MGA_2164W) {
        video_inform_card(&mystique->svga.timing, (mystique->type == MGA_2164W) ? (mystique->is_agp ? &timing_matrox_mystique_agp : &timing_matrox_mystique) : &timing_matrox_millennium, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
        svga_init(info, &mystique->svga, mystique, mystique->vram_size << 20,
                  mystique_recalctimings,
                  mystique_in, mystique_out,
                  NULL,
                  NULL);
        mystique->svga.dac_hwcursor_draw = tvp3026_hwcursor_draw;
        mystique->svga.ramdac            = device_add(&tvp3026_ramdac_device);
        mystique->svga.clock_gen         = mystique->svga.ramdac;
        mystique->svga.getclock          = tvp3026_getclock;
        mystique->svga.conv_16to32       = tvp3026_conv_16to32;
        if (mystique->type == MGA_2164W)
            mystique->svga.decode_mask = 0xffffff;

        tvp3026_gpio(mystique_tvp3026_gpio_read, mystique_tvp3026_gpio_write, mystique, mystique->svga.ramdac);
    } else {
        video_inform_card(&mystique->svga.timing, ((mystique->type == MGA_G200) && mystique->is_agp) ? &timing_matrox_mystique_agp : &timing_matrox_mystique, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
        svga_init(info, &mystique->svga, mystique, mystique->vram_size << 20,
                  mystique_recalctimings,
                  mystique_in, mystique_out,
                  (mystique->type == MGA_G200) ? mystique_g200_hwcursor_draw : mystique_hwcursor_draw,
                  (mystique->type == MGA_G200) ? mystique_g200_overlay_draw : NULL);
        mystique->svga.clock_gen = mystique;
        mystique->svga.getclock  = mystique_getclock;
        if (mystique->type >= MGA_G100)
            mystique->svga.decode_mask = 0xffffff;
    }

    if (vgacore_legacy_forced()) {
        mystique->svga.read   = mystique_readb;
        mystique->svga.readw  = mystique_readw;
        mystique->svga.readl  = mystique_readl;
        mystique->svga.write  = mystique_writeb;
        mystique->svga.writew = mystique_writew;
        mystique->svga.writel = mystique_writel;
        mem_mapping_set_handler(&mystique->svga.mapping,
                                mystique->svga.read, mystique->svga.readw, mystique->svga.readl,
                                mystique->svga.write, mystique->svga.writew, mystique->svga.writel);
    }

    io_sethandler(0x03a0, 0x0040, mystique_in, NULL, NULL, mystique_out, NULL, NULL, mystique);
    mem_mapping_add(&mystique->ctrl_mapping, 0, 0,
                    mystique_ctrl_read_b, NULL, mystique_ctrl_read_l,
                    mystique_ctrl_write_b, NULL, mystique_ctrl_write_l,
                    NULL, 0, mystique);
    mem_mapping_disable(&mystique->ctrl_mapping);

    mem_mapping_add(&mystique->lfb_mapping, 0, 0,
                    mystique_readb_linear, mystique_readw_linear, mystique_readl_linear,
                    mystique_writeb_linear, mystique_writew_linear, mystique_writel_linear,
                    NULL, 0, &mystique->svga);
    mem_mapping_disable(&mystique->lfb_mapping);

    mem_mapping_add(&mystique->iload_mapping, 0, 0,
                    mystique_iload_read_b, NULL, mystique_iload_read_l,
                    mystique_iload_write_b, NULL, mystique_iload_write_l,
                    NULL, 0, mystique);
    mem_mapping_disable(&mystique->iload_mapping);

    /* Beige: an on-board AGP chip (MiTAC 6110Zu's G200) sits behind the AGP bridge too. */
    if (info->flags & DEVICE_AGP)
        pci_add_card(PCI_ADD_AGP, mystique_pci_read, mystique_pci_write, mystique, &mystique->pci_slot);
    else if (romfn == NULL)
        pci_add_card(PCI_ADD_VIDEO, mystique_pci_read, mystique_pci_write, mystique, &mystique->pci_slot);
    else
        pci_add_card(PCI_ADD_NORMAL, mystique_pci_read, mystique_pci_write, mystique, &mystique->pci_slot);
    mystique->pci_regs[0x06] = 0x80;
    mystique->pci_regs[0x07] = 0 << 1;
    if (romfn != NULL) {
        mystique->pci_regs[0x2c] = mystique->bios_rom.rom[0x7ff8];
        mystique->pci_regs[0x2d] = mystique->bios_rom.rom[0x7ff9];
        mystique->pci_regs[0x2e] = mystique->bios_rom.rom[0x7ffa];
        mystique->pci_regs[0x2f] = mystique->bios_rom.rom[0x7ffb];

        /* Beige: the G200 AGP card's BIOS comes from a board whose system BIOS writes
           SUBSYSID itself (its 7FF8h is 0): the card gets Matrox's own ID for an
           "MGA-G200 AGP", FF00h:102Bh (as Matrox's INF names it). */
        if ((mystique->type == MGA_G200) && !mystique->pci_regs[0x2c] && !mystique->pci_regs[0x2d] &&
            !mystique->pci_regs[0x2e] && !mystique->pci_regs[0x2f]) {
            mystique->pci_regs[0x2c] = 0x2b;
            mystique->pci_regs[0x2d] = 0x10;
            mystique->pci_regs[0x2e] = 0x00;
            mystique->pci_regs[0x2f] = 0xff;
        }
    }

    mystique->svga.miscout    = 1;
    mystique->svga.adv_flags |= FLAG_PANNING_ATI;
    mystique->pci_regs[0x41]  = 0x01; /* vgaboot = 1 */
    mystique->pci_regs[0x43]  = mystique->has_rom ? 0x40 : 0x00; /* biosen = 1 (0 on-board) */

    if (mystique->type == MGA_G200) {
        /* Beige: G200 reset values. */
        mystique->pci_regs[0x51]   = 0xb0; /* OPTION2 */
        mystique->g200.memrdbk     = 0x108;
        mystique->g200.wvrtxsz     = 0x3f;
        mystique->g200.draw3d      = calloc(1, sizeof(g200_3d_t));
        mystique->g200.pool.helpers = -1;
        mystique->g200.unlocked     = device_get_config_int("unlocked_3d");
        mystique->g200.draw3d->read = mystique_g200_tex_read;
        mystique->dwgreg.alphactrl = 1;
        mystique->g200.xkeyopmode  = XKEYOPMODE_COLKEYEN0;
    }

    for (uint16_t c = 0; c < 256; c++) {
        dither5[c][0][0] = c >> 3;
        dither5[c][1][1] = (c + 2) >> 3;
        dither5[c][1][0] = (c + 4) >> 3;
        dither5[c][0][1] = (c + 6) >> 3;

        if (dither5[c][1][1] > 31)
            dither5[c][1][1] = 31;
        if (dither5[c][1][0] > 31)
            dither5[c][1][0] = 31;
        if (dither5[c][0][1] > 31)
            dither5[c][0][1] = 31;

        dither6[c][0][0] = c >> 2;
        dither6[c][1][1] = (c + 1) >> 2;
        dither6[c][1][0] = (c + 2) >> 2;
        dither6[c][0][1] = (c + 3) >> 2;

        if (dither6[c][1][1] > 63)
            dither6[c][1][1] = 63;
        if (dither6[c][1][0] > 63)
            dither6[c][1][0] = 63;
        if (dither6[c][0][1] > 63)
            dither6[c][0][1] = 63;
    }

    /* Beige: the 3D trapezoids on the host GPU (vid_mga_gpu.c), when asked for and Vulkan runs */
    if ((mystique->type != MGA_2064W) && device_get_config_int("gpu_raster")) {
        mystique->gpu_snap  = calloc(1, sizeof(mga_gpu_snap_t));
        mystique->gpu_spans = calloc(MGA_GPU_WALK_MAX, sizeof(mga_gpu_span_t));
        if (mystique->gpu_snap && mystique->gpu_spans)
            mystique->gpu = mga_gpu_init(&mystique->svga.vram, (mystique->vram_size << 20) + 4096, mystique->vram_size << 20,
                                         &mystique->svga, mga_gpu_replay, mystique, sizeof(mga_gpu_snap_t));
        if (!mystique->gpu) {
            free(mystique->gpu_snap);
            free(mystique->gpu_spans);
            mystique->gpu_snap  = NULL;
            mystique->gpu_spans = NULL;
        }
    }

    mystique->wake_fifo_thread    = thread_create_event();
    mystique->fifo_not_full_event = thread_create_event();
    mystique->thread_run          = 1;
    mystique->fifo_thread         = thread_create(mach64_fifo_thread, mystique);
    mystique->dma.lock            = thread_create_mutex();

    timer_add(&mystique->wake_timer, mystique_wake_timer, (void *) mystique, 0);
    timer_add(&mystique->softrap_pending_timer, mystique_softrap_pending_timer, (void *) mystique, 1);

    mystique->status = STATUS_ENDPRDMASTS;

    mystique->softrap_status_read = 1;

    mystique->svga.vsync_callback = mystique_vsync_callback;

    if (mystique->type != MGA_2064W && mystique->type != MGA_2164W)
        mystique->svga.conv_16to32    = mystique_conv_16to32;

    mystique->i2c     = i2c_gpio_init("i2c_mga");
    mystique->i2c_ddc = i2c_gpio_init("ddc_mga");
    mystique->ddc     = ddc_init(i2c_gpio_get_bus(mystique->i2c_ddc));

    mystique->dwgreg.plnwt = 0xffffffff;

    /* Beige: the display on the new VGA core, unless the old one is asked for */
    mystique->core = !vgacore_legacy_forced();
    if (mystique->core)
        mystique_core_init(mystique);

    /* Beige: the G100/G200 video-in port, CODEC interface and what plugs on them */
    if ((mystique->type == MGA_G100) || (mystique->type == MGA_G200)) {
        mga_vin_host_t host = { 0 };

        host.svga        = &mystique->svga;
        host.priv        = mystique;
        host.g200        = (mystique->type == MGA_G200);
        host.irq_update  = mystique_vin_irq_update;
        host.vram_access = mystique_vin_vram_access;
        host.board       = mystique->has_rom ? device_get_config_int("rrg") : MGA_RRG_NONE; /* on-board: no connectors */
        mystique->vin    = mga_vin_init(&host);
    }

    return mystique;
}

static void
mystique_close(void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    mystique->thread_run = 0;
    thread_set_event(mystique->wake_fifo_thread);
    thread_wait(mystique->fifo_thread);
    thread_destroy_event(mystique->wake_fifo_thread);
    thread_destroy_event(mystique->fifo_not_full_event);
    thread_close_mutex(mystique->dma.lock);

    if (mystique->gpu) { /* Beige: before svga_close, which frees VRAM (the lane may have moved it) */
        mga_gpu_close(mystique->gpu);
        mystique->gpu = NULL;
    }
    free(mystique->gpu_snap);
    free(mystique->gpu_spans);

    vgacore_close(&mystique->svga); /* Beige */
    svga_close(&mystique->svga);

    mga_vin_close(mystique->vin); /* Beige */
    ddc_close(mystique->ddc);
    i2c_gpio_close(mystique->i2c_ddc);
    i2c_gpio_close(mystique->i2c);

    mystique_g200_pool_close(mystique);
    free(mystique->g200.draw3d);
    free(mystique);
}

static int
millennium_available(void)
{
    return rom_present(ROM_MILLENNIUM);
}

static int
mystique_available(void)
{
    return rom_present(ROM_MYSTIQUE);
}

static int
mystique_220_available(void)
{
    return rom_present(ROM_MYSTIQUE_220);
}

static int
millennium_ii_available(void)
{
    return rom_present(ROM_MILLENNIUM_II);
}

static int
millennium_ii_agp_available(void)
{
    return rom_present(ROM_MILLENNIUM_II_AGP);
}

#ifdef USE_G100
static int
matrox_g100_available(void)
{
    return rom_present(ROM_G100);
}
#endif

static int
mga_g200_agp_available(void)
{
    return rom_present(ROM_G200_AGP);
}

static void
mystique_speed_changed(void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    svga_recalctimings(&mystique->svga);
}

static void
mystique_force_redraw(void *priv)
{
    mystique_t *mystique = (mystique_t *) priv;

    mystique->svga.fullchange = mystique->svga.monitor->mon_changeframecount;
    if (mystique->svga.vgacore)
        vgacore_invalidate(&mystique->svga);
}

static const device_config_t mystique_config[] = {
  // clang-format off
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
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

/* Beige: the Mystique's, with its 3D on the host GPU (the Millennium has no 3D) */
static const device_config_t mystique_3d_config[] = {
  // clang-format off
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
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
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
  // clang-format on
};

static const device_config_t millennium_ii_config[] = {
  // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "4 MB", .value =  4 },
            { .description =  "8 MB", .value =  8 },
            { .description = "16 MB", .value = 16 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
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
  // clang-format on
};

#ifdef USE_G100
static const device_config_t g100_config[] = {
  // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "2 MB", .value =  2 },
            { .description =  "4 MB", .value =  4 },
            { .description =  "8 MB", .value =  8 },
            { .description = "16 MB", .value = 16 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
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
    /* Beige: the Rainbow Runner G-series add-on on the video-in/CODEC connectors */
    {
        .name           = "rrg",
        .description    = "Video add-on",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MGA_RRG_NONE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",                          .value = MGA_RRG_NONE },
            { .description = "Matrox Rainbow Runner G-series", .value = MGA_RRG_RRG  },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_channels",
        .description    = "Rainbow Runner G: channel list (M3U)",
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
        .description    = "Rainbow Runner G: channel plan",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The board's own (NTSC cable, FI1236 MK2)",  .value = 0 },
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
        .name           = "tv_audio_out",
        .description    = "Rainbow Runner G: audio-out cable",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MGA_RRG_AOUT_LINE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "To the sound card's line input", .value = MGA_RRG_AOUT_LINE },
            { .description = "To the sound card's CD input",   .value = MGA_RRG_AOUT_CD   },
            { .description = "Straight to the host",           .value = MGA_RRG_AOUT_HOST },
            { .description = "None",                           .value = MGA_RRG_AOUT_NONE },
            { .description = ""                                                          }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};
#endif

/* Beige: the MGA-G200's boards came with 8 MB (16 MB with the memory module). */
static const device_config_t g200_config[] = {
  // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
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
    {
        .name           = "unlocked_3d",
        .description    = "Unlocked 3D speed (faster than a real card)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

/* Beige: the add-in G200 card, with the Rainbow Runner G connectors */
static const device_config_t g200_agp_config[] = {
  // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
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
    /* Beige: the Rainbow Runner G-series add-on on the video-in/CODEC connectors */
    {
        .name           = "rrg",
        .description    = "Video add-on",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MGA_RRG_NONE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",                          .value = MGA_RRG_NONE },
            { .description = "Matrox Rainbow Runner G-series", .value = MGA_RRG_RRG  },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_channels",
        .description    = "Rainbow Runner G: channel list (M3U)",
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
        .description    = "Rainbow Runner G: channel plan",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The board's own (NTSC cable, FI1236 MK2)",  .value = 0 },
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
        .name           = "tv_audio_out",
        .description    = "Rainbow Runner G: audio-out cable",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MGA_RRG_AOUT_LINE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "To the sound card's line input", .value = MGA_RRG_AOUT_LINE },
            { .description = "To the sound card's CD input",   .value = MGA_RRG_AOUT_CD   },
            { .description = "Straight to the host",           .value = MGA_RRG_AOUT_HOST },
            { .description = "None",                           .value = MGA_RRG_AOUT_NONE },
            { .description = ""                                                          }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "unlocked_3d",
        .description    = "Unlocked 3D speed (faster than a real card)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

/* Beige: the MGA-Athena boards' memory: 2 MB (banks 0 and 1), or 4 MB. */
static const device_config_t mga_athena_vlb_config[] = {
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
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "mapsel",
        .description    = "Memory address",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "AC000h", .value = 1 },
            { .description = "C8000h", .value = 2 },
            { .description = "CC000h", .value = 3 },
            { .description = "D0000h", .value = 4 },
            { .description = "D4000h", .value = 5 },
            { .description = "D8000h", .value = 6 },
            { .description = "DC000h", .value = 7 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static const device_config_t mga_athena_pci_config[] = {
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
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static int
mga_ultima_vlb_available(void)
{
    return rom_present(ROM_ULTIMA_VLB);
}

static int
mga_ultima_pci_available(void)
{
    return rom_present(ROM_ULTIMA_PCI);
}

/* Beige: Matrox Ultima PCI (513-01): MGA-Atlas, Cirrus CL-PX2085 MediaDAC (driven as the
   Bt485 it is compatible with), ICD2061A. */
const device_t mga_ultima_pci_device = {
    .name          = "Matrox Ultima PCI (MGA-Atlas)",
    .internal_name = "mga_ultima_pci",
    .flags         = DEVICE_PCI,
    .local         = MGA_ATLAS,
    .init          = mga_athena_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = mga_ultima_pci_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = mga_athena_pci_config
};

static int
mga_ultima_plus_pci_available(void)
{
    return rom_present(ROM_ULTIMA_PLUS_PCI);
}

/* Beige: Matrox Ultima Plus PCI (507-01): MGA-Athena, TI TVP3020 Viewpoint, ICD2061A. */
const device_t mga_ultima_plus_pci_device = {
    .name          = "Matrox Ultima Plus PCI (MGA-Athena)",
    .internal_name = "mga_ultima_plus_pci",
    .flags         = DEVICE_PCI,
    .local         = MGA_ATHENA | MGA_TVP3020,
    .init          = mga_athena_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = mga_ultima_plus_pci_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = mga_athena_pci_config
};

/* Beige: Matrox Ultima VLB (503-01): MGA-Athena, Bt485, ICD2061A. */
const device_t mga_ultima_vlb_device = {
    .name          = "Matrox Ultima VLB (MGA-Athena)",
    .internal_name = "mga_ultima_vlb",
    .flags         = DEVICE_VLB,
    .local         = MGA_ATHENA,
    .init          = mga_athena_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = mga_ultima_vlb_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = mga_athena_vlb_config
};

const device_t millennium_device = {
    .name          = "Matrox Millennium",
    .internal_name = "millennium",
    .flags         = DEVICE_PCI,
    .local         = MGA_2064W,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = millennium_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = mystique_config
};

const device_t mystique_device = {
    .name          = "Matrox Mystique",
    .internal_name = "mystique",
    .flags         = DEVICE_PCI,
    .local         = MGA_1064SG,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = mystique_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = mystique_3d_config
};

const device_t mystique_220_device = {
    .name          = "Matrox Mystique 220",
    .internal_name = "mystique_220",
    .flags         = DEVICE_PCI,
    .local         = MGA_1164SG,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = mystique_220_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = mystique_3d_config
};

const device_t millennium_ii_device = {
    .name          = "Matrox Millennium II",
    .internal_name = "millennium_ii",
    .flags         = DEVICE_PCI,
    .local         = MGA_2164W,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = millennium_ii_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = millennium_ii_config
};

const device_t millennium_ii_agp_device = {
    .name          = "Matrox Millennium II AGP",
    .internal_name = "millennium_ii_agp",
    .flags         = DEVICE_AGP,
    .local         = MGA_2164W,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = millennium_ii_agp_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = millennium_ii_config
};

#ifdef USE_G100
const device_t productiva_g100_device = {
    .name          = "Matrox Productiva G100",
    .internal_name = "productiva_g100",
    .flags         = DEVICE_AGP,
    .local         = MGA_G100,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = matrox_g100_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = g100_config
};
#endif

/* Beige: MGA-G200 AGP, with the VGA BIOS of the MiTAC 6110Zu's on-board G200 (no retail
   Millennium G200 / Mystique G200 BIOS in the ROM set). */
const device_t mga_g200_agp_device = {
    .name          = "Matrox MGA-G200 AGP",
    .internal_name = "mga_g200_agp",
    .flags         = DEVICE_AGP,
    .local         = MGA_G200,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = mga_g200_agp_available,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = g200_agp_config
};

/* Beige: an on-board MGA-G200 on the AGP whose VGA BIOS is in the system BIOS
   (MiTAC/Trigon 6110Zu). */
const device_t mga_g200_onboard_device = {
    .name          = "Matrox MGA-G200 (On-Board)",
    .internal_name = "mga_g200_onboard",
    .flags         = DEVICE_AGP,
    .local         = MGA_G200 | MGA_ONBOARD,
    .init          = mystique_init,
    .close         = mystique_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = mystique_speed_changed,
    .force_redraw  = mystique_force_redraw,
    .config        = g200_config
};
