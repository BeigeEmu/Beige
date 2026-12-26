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
 *          cache of the 82810-DC100 (its local memory: 82810 GMCH datasheet
 *          290656-002, 3.6-3.7) is there once DRT bit 0 says it is
 *          populated: GTT entries of type 01 (PRM 4) and the "back door"
 *          A0000h window (GR10 = 17h, GR11 the 64 KB page: PRM 9.3.11-12)
 *          reach it. The 815's local memory (a GPA card) is not emulated:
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
#include <beige/vid_vga_core.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_i81x.h>
#include <beige/debug_cmd.h>

#define I81X_GA_SIZE    0x04000000 /* the graphics address space: 64 MB */
#define I81X_GTT_N      (I81X_GA_SIZE >> 12)
#define I81X_MMIO_SIZE  0x00080000
#define I81X_LM_SIZE    0x00400000 /* the display cache: 4 MB (290656 3.6.1) */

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
    mem_mapping_t lm_mapping; /* Beige: the A0000h window on the display cache */
    uint8_t      *lm;         /* the 82810-DC100's 4 MB display cache, else NULL */
    mem_mapping_t reg_mapping; /* Beige: the A0000h window on the registers */
    int           lm_window;   /* what A0000h shows: 0 the VGA buffer, 1 the display cache, 2 the registers */

    uint32_t gtt[I81X_GTT_N];
    uint8_t *gtt_ram; /* the enabled table in guest RAM (NULL: only the copy above) */
    uint32_t pgtbl_ctl;
    uint32_t pgtbl_er;
    uint32_t fence[8];
    int8_t   fence_blk[I81X_GA_SIZE >> 19]; /* each 512 KB: its fence, or -1 */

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
    uint16_t isr; /* the interrupt status (the non-persistent sources) */

    /* The instruction parser (PRM 10, 11). */
    int      ip_busy;      /* running a ring now (no re-entry) */
    int      ring_wait[2]; /* WAIT_FOR_EVENT: 1 VBLANK, 2 flip, 4 scan lines */
    int      ip_halt;      /* a breakpoint holds the parser until IIR bit 0 clears */
    /* Beige: the batch buffers each ring is in, innermost last, so that the
       parser can stop inside one (a wait, the engine busy) and go on later. */
    struct {
        uint32_t addr; /* the next instruction's address */
        uint32_t stop; /* the address after the last QWord */
    } bst[2][8];
    int        bdepth[2];
    /* Beige: 3D drawing takes emulated time. The parser charges each 3D
       instruction's engine time and, with enough of it, waits for ip_timer
       before the next instruction. */
    int        timing;    /* the "timing_3d" option */
    double     clk_ns;    /* the graphics core's clock period */
    double     busy_ns;   /* time owed */
    int        ip_paused; /* waiting for ip_timer */
    pc_timer_t ip_timer;
    int      arb_off;
    int      flip_pending;
    uint32_t flip_base;
    uint32_t flip_pitch;
    uint32_t scan_lines;   /* LOAD_SCAN_LINES: start 31:16, end 15:0 */
    int      scan_incl;
    uint32_t dest_buf;
    uint32_t z_buf;
    uint32_t ovl_addr;

    /* The BLT engine (PRM 12): the setup registers and the last BR set. */
    uint32_t br[32];
    uint32_t blt_count;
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

    uint32_t ovl[0x60]; /* 30000h-3017Fh: OV0ADD, DOV0STA, GAMC5-0, the active overlay registers at 30100h */
    /* The overlay (PRM 15): an update waiting for VBLANK (1 by OV0ADD, 2 by
       an OVERLAY_FLIP packet), the buffer and field shown, the gamma curve. */
    int      ovl_pending;
    int      ovl_bf;
    uint8_t  ovl_gamma[3][256];
    uint8_t  ovl_lbuf[6][4096]; /* source lines: Y/RGB 2, U 2, V 2 */

    uint32_t start_act; /* the extended start address, latched at VSYNC */

    int     core;   /* Beige: on the new VGA core (vid_vga_core.c) */
    uint8_t cr_idx; /* the core: the CRTC's and the graphics controller's index registers, all eight bits */
    uint8_t gr_idx;

    /* The 8 extended palette locations (PIXCONF bit 8): 4-7 the cursor's. */
    uint8_t  ext_pal[8][3];
    int      ext_pal_idx;

    uint8_t *vram_own;   /* svga's own buffer, used while nothing is stolen */
    uint8_t *shadow;     /* the hi-res display's view of the graphics space */
    uint8_t *shadow_chg; /* its changedvram */
    void   (*render_hi)(svga_t *svga);
    int      gui;
    int      ext_vga; /* a PIXCONF depth from the VGA buffer, the GUI mode off (i81x_ext_vga) */

    void *i2c;
    void *ddc;

    void *r3d; /* the 3D engine */
    int   blt_after_3d; /* trace: 2D instructions since the first 3D one */
} i81x_t;

static i81x_t *i81x_active;

static void i81x_irq_event(i81x_t *dev, uint16_t bit);
static void i81x_irq_latch(i81x_t *dev, uint16_t bit);
static void i81x_status_clear(i81x_t *dev, uint16_t bit);
static void i81x_run_rings(i81x_t *dev);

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
i81x_phys_ptr(UNUSED(i81x_t *dev), uint32_t phys)
{
    if (phys < (mem_size << 10))
        return ram + phys;
    return NULL;
}

/* The VGA buffer is the stolen block itself, in guest RAM (unified memory:
   Intel's drivers keep their status page and more in it, by physical
   address, while the A0000h window and the GTT reach the same bytes). Without
   one, svga's own buffer stands in. */
static void
i81x_stolen_map(i81x_t *dev)
{
    svga_t *svga = &dev->svga;

    if (dev->stolen_size && ((dev->stolen_base + dev->stolen_size) <= (mem_size << 10))) {
        svga->vram     = ram + dev->stolen_base;
        svga->vram_max = dev->stolen_size;
    } else {
        svga->vram     = dev->vram_own;
        svga->vram_max = 1 << 20;
    }
    svga->vram_mask = svga->vram_max - 1;
    if (!dev->gui && !dev->ext_vga)
        svga->vram_display_mask = svga->vram_mask;
    svga->fullchange = svga->monitor->mon_changeframecount;
    if (dev->core && svga->vgacore) {
        /* The VGA buffer moved (or changed size): the core's paths and
           every line again. */
        vgacore_path_changed(svga);
        vgacore_invalidate(svga);
        svga_recalctimings(svga);
    }
}

/* The fences (PRM 16.1.1): the 512 KB blocks each valid one covers. */
static void
i81x_fence_update(i81x_t *dev)
{
    memset(dev->fence_blk, -1, sizeof(dev->fence_blk));
    for (int i = 0; i < 8; i++) {
        const uint32_t f = dev->fence[i];
        const int      sz = (f >> 8) & 7;
        const int      pt = (f >> 4) & 7;
        uint32_t       start, blocks;

        if (!(f & 1) || (sz == 7) || (pt > 5))
            continue;
        blocks = 1u << sz;
        start  = ((f >> 19) & 0x7f) & ~(blocks - 1);
        for (uint32_t b = start; (b < (start + blocks)) && (b < (I81X_GA_SIZE >> 19)); b++)
            dev->fence_blk[b] = i;
    }
}

/* A linear graphics address to its tiled one, inside a fence (the memory
   hub's translation for every client: host, blitter, render, map and
   display). A tile is 2 KB, 128 bytes by 16 lines: X-major walks its lines,
   Y-major its 16-byte columns. *run: the bytes contiguous from ga on. */
static inline uint32_t
i81x_tile(const i81x_t *dev, uint32_t ga, uint32_t *run)
{
    const int f = dev->fence_blk[(ga >> 19) & ((I81X_GA_SIZE >> 19) - 1)];
    uint32_t  fv, start, pitch, off, y, x, tile, tx, ty;

    if (f < 0) {
        *run = 0x1000 - (ga & 0xfff);
        return ga;
    }
    fv    = dev->fence[f];
    start = ga & ~((0x80000u << ((fv >> 8) & 7)) - 1);
    pitch = 128u << ((fv >> 4) & 7);
    off   = ga - start;
    y     = off >> (7 + ((fv >> 4) & 7));
    x     = off & (pitch - 1);
    tile  = ((y >> 4) << ((fv >> 4) & 7)) + (x >> 7);
    tx    = x & 127;
    ty    = y & 15;
    if (fv & 0x1000) {
        *run = 16 - (tx & 15);
        return start + (tile << 11) + ((tx >> 4) << 8) + (ty << 4) + (tx & 15);
    }
    *run = 128 - tx;
    return start + (tile << 11) + (ty << 7) + tx;
}

/* A page's GTT entry, from the table in guest memory (PRM 4). The manual wants
   entries written through the alias at MMIO 10000h, which also clears the
   chip's caches of them, but
   Intel's Windows 95 driver writes its hardware cursor's page straight into the
   table; the chip then fetches it from there at its next miss. The caches
   themselves are not modelled: every access sees the table as it is. */
static inline uint32_t
i81x_pte(const i81x_t *dev, uint32_t i)
{
    i &= I81X_GTT_N - 1;
    return dev->gtt_ram ? ((const uint32_t *) dev->gtt_ram)[i] : dev->gtt[i];
}

/* A graphics address through the fences and the GTT; NULL for an invalid
   entry (T1T0 00 or V clear: the real chip raises a page table error) or
   local memory (01). *run (if given): the bytes contiguous from there. */
static uint8_t *
i81x_ga_span(i81x_t *dev, uint32_t ga, uint32_t *run)
{
    uint32_t       r;
    const uint32_t t   = i81x_tile(dev, ga & (I81X_GA_SIZE - 1), &r);
    const uint32_t pte = i81x_pte(dev, t >> 12);
    uint8_t       *p;

    if (run)
        *run = r;
    if (!(pte & 1) || (((pte >> 1) & 3) == 2))
        return NULL;
    if (((pte >> 1) & 3) == 1) {
        /* T1T0 01: local memory, the display cache (PRM 4, the PTE), only
           while it is populated (DRT bit 0); else the chip reports "access
           to local memory when not present" (PRM 18, page table errors). */
        if ((dev->lm == NULL) || !(dev->drt & 0x01))
            return NULL;
        return dev->lm + ((pte & (I81X_LM_SIZE - 0x1000)) | (t & 0xfff));
    }
    p = i81x_phys_ptr(dev, pte & 0x3ffff000);
    return p ? (p + (t & 0xfff)) : NULL;
}

static inline uint8_t *
i81x_ga_ptr(i81x_t *dev, uint32_t ga)
{
    return i81x_ga_span(dev, ga, NULL);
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
    dev->gtt_ram = ((dev->pgtbl_ctl & 1) && i81x_phys_ptr(dev, base + (I81X_GTT_N << 2) - 1)) ? i81x_phys_ptr(dev, base) : NULL;
}

/* I81X_WATCH=<graphics address>: log every write that reaches its two bytes. */
static uint32_t i81x_watch = 0xffffffff;
static int      i81x_watch_n;

static void
i81x_watch_hit(const char *who, uint32_t ga, uint32_t len, uint32_t val, uint32_t blt)
{
    if ((i81x_watch != 0xffffffff) && (ga <= (i81x_watch + 1)) && ((ga + len) > i81x_watch) && (i81x_watch_n++ < 2000))
        pclog("i81x watch: %s %08X+%u = %08X at %04X:%08X, 2D #%u\n", who, ga, len, val, CS, cpu_state.pc, blt);
}

uint8_t *
i81x_ga_map(void *priv, uint32_t ga, uint32_t *run)
{
    return i81x_ga_span((i81x_t *) priv, ga, run);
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

    i81x_3d_dirty(((i81x_t *) priv)->r3d, ga, ga + 1);
    i81x_watch_hit("wb", ga, 1, val, ((i81x_t *) priv)->blt_count);
    if (p)
        *p = val;
}

uint32_t
i81x_ga_readl(void *priv, uint32_t ga)
{
    uint32_t       run;
    const uint8_t *p = i81x_ga_span((i81x_t *) priv, ga, &run);

    if (run >= 4)
        return p ? *(const uint32_t *) p : 0xffffffff;
    return i81x_ga_readb(priv, ga) | (i81x_ga_readb(priv, ga + 1) << 8) | (i81x_ga_readb(priv, ga + 2) << 16) |
           ((uint32_t) i81x_ga_readb(priv, ga + 3) << 24);
}

void
i81x_ga_writel(void *priv, uint32_t ga, uint32_t val)
{
    uint32_t run;
    uint8_t *p = i81x_ga_span((i81x_t *) priv, ga, &run);

    i81x_3d_dirty(((i81x_t *) priv)->r3d, ga, ga + 4);
    i81x_watch_hit("wl", ga, 4, val, ((i81x_t *) priv)->blt_count);
    if (run >= 4) {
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

/* CPU access through the aperture waits for 3D work on the same bytes. */
static uint8_t
i81x_ap_readb(uint32_t addr, void *priv)
{
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    i81x_3d_touch(dev->r3d, ga, 1);
    return i81x_ga_readb(dev, ga);
}

static uint16_t
i81x_ap_readw(uint32_t addr, void *priv)
{
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    i81x_3d_touch(dev->r3d, ga, 2);
    return i81x_ga_readb(dev, ga) | (i81x_ga_readb(dev, ga + 1) << 8);
}

static uint32_t
i81x_ap_readl(uint32_t addr, void *priv)
{
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    i81x_3d_touch(dev->r3d, ga, 4);
    return i81x_ga_readl(dev, ga);
}

static int i81x_trace;   /* I81X_TRACE set: debug logging */
static int i81x_trace2d; /* I81X_TRACE2D set: every 2D instruction */
static int i81x_ap_dbg;
static int i81x_3d_seen; /* trace: a 3D instruction has run */
static int i81x_ap3d_n;
static void
i81x_ap_trace(uint32_t addr, uint32_t val, int w)
{
    if (i81x_trace && i81x_3d_seen && ((addr & 0x03ffffff) < 0x0012c000)) {
        i81x_ap3d_n++;
        if ((i81x_ap3d_n <= 200) || !(i81x_ap3d_n % 20000))
            pclog("i81x: ap3d #%d w%d %08X = %08X at %04X:%08X\n", i81x_ap3d_n, w, addr, val, CS, cpu_state.pc);
    }
    if (i81x_trace && (i81x_ap_dbg < 3000) && ((addr & 0x03ffffff) < 0x00200000)) {
        i81x_ap_dbg++;
        if ((i81x_ap_dbg % 10) == 0)
            pclog("i81x: ap w%d %08X = %08X at %04X:%08X\n", w, addr, val, CS, cpu_state.pc);
    }
}

static void
i81x_ap_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i81x_ap_trace(addr, val, 1);
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    i81x_3d_touch(dev->r3d, ga, 1);
    i81x_ga_writeb(dev, ga, val);
}

static void
i81x_ap_writew(uint32_t addr, uint16_t val, void *priv)
{
    i81x_ap_trace(addr, val, 2);
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    i81x_3d_touch(dev->r3d, ga, 2);
    i81x_ga_writeb(dev, ga, val & 0xff);
    i81x_ga_writeb(dev, ga + 1, val >> 8);
}

static void
i81x_ap_writel(uint32_t addr, uint32_t val, void *priv)
{
    i81x_ap_trace(addr, val, 4);
    i81x_t        *dev = (i81x_t *) priv;
    const uint32_t ga  = i81x_ap_addr(dev, addr);

    i81x_3d_touch(dev->r3d, ga, 4);
    i81x_ga_writel(dev, ga, val);
}

/* ------------------------------------------------------------------- VGA */

/* The display cache through A0000h-AFFFFh (PRM 9.3.11, Table 9 note 3: the
   BIOS's "back door", GR10 = 17h): paging (GR10 bit 0) with packed or
   linear mode (bit 2 or 1), the VGA buffer selected (bit 3 clear) and Page
   to Local Memory (bit 4); GR11 bits 6:0 are address bits 22:16. */
static uint32_t
i81x_lm_addr(const i81x_t *dev, uint32_t addr)
{
    return (((dev->svga.gdcreg[0x11] & 0x7f) << 16) | (addr & 0xffff)) & (I81X_LM_SIZE - 1);
}

static uint8_t
i81x_lm_readb(uint32_t addr, void *priv)
{
    const i81x_t *dev = (i81x_t *) priv;

    /* No cache fitted: nothing drives the local memory data lines. */
    if (dev->lm == NULL)
        return 0xff;
    return dev->lm[i81x_lm_addr(dev, addr)];
}

static uint16_t
i81x_lm_readw(uint32_t addr, void *priv)
{
    return i81x_lm_readb(addr, priv) | (i81x_lm_readb(addr + 1, priv) << 8);
}

static uint32_t
i81x_lm_readl(uint32_t addr, void *priv)
{
    return i81x_lm_readw(addr, priv) | (i81x_lm_readw(addr + 2, priv) << 16);
}

static void
i81x_lm_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    if (dev->lm != NULL)
        dev->lm[i81x_lm_addr(dev, addr)] = val;
}

static void
i81x_lm_writew(uint32_t addr, uint16_t val, void *priv)
{
    i81x_lm_writeb(addr, val & 0xff, priv);
    i81x_lm_writeb(addr + 1, val >> 8, priv);
}

static void
i81x_lm_writel(uint32_t addr, uint32_t val, void *priv)
{
    i81x_lm_writew(addr, val & 0xffff, priv);
    i81x_lm_writew(addr + 2, val >> 16, priv);
}

static uint8_t  i81x_mmio_readb(uint32_t addr, void *priv);
static uint16_t i81x_mmio_readw(uint32_t addr, void *priv);
static uint32_t i81x_mmio_readl(uint32_t addr, void *priv);
static void     i81x_mmio_writeb(uint32_t addr, uint8_t val, void *priv);
static void     i81x_mmio_writew(uint32_t addr, uint16_t val, void *priv);
static void     i81x_mmio_writel(uint32_t addr, uint32_t val, void *priv);

/* The memory-mapped registers through A0000h-AFFFFh (PRM 9.3.11 and 9.3.12):
   paging (GR10 bit 0) with Memory Map selected (bit 3); GR11 picks the 64 KB
   page. Intel's Windows 95 retail driver reaches every register this way
   (GR10 = 09h). */
static uint32_t
i81x_reg_addr(const i81x_t *dev, uint32_t addr)
{
    return ((dev->svga.gdcreg[0x11] << 16) | (addr & 0xffff)) & (I81X_MMIO_SIZE - 1);
}

static uint8_t
i81x_reg_readb(uint32_t addr, void *priv)
{
    return i81x_mmio_readb(i81x_reg_addr((i81x_t *) priv, addr), priv);
}

static uint16_t
i81x_reg_readw(uint32_t addr, void *priv)
{
    return i81x_mmio_readw(i81x_reg_addr((i81x_t *) priv, addr), priv);
}

static uint32_t
i81x_reg_readl(uint32_t addr, void *priv)
{
    return i81x_mmio_readl(i81x_reg_addr((i81x_t *) priv, addr), priv);
}

static void
i81x_reg_writeb(uint32_t addr, uint8_t val, void *priv)
{
    i81x_mmio_writeb(i81x_reg_addr((i81x_t *) priv, addr), val, priv);
}

static void
i81x_reg_writew(uint32_t addr, uint16_t val, void *priv)
{
    i81x_mmio_writew(i81x_reg_addr((i81x_t *) priv, addr), val, priv);
}

static void
i81x_reg_writel(uint32_t addr, uint32_t val, void *priv)
{
    i81x_mmio_writel(i81x_reg_addr((i81x_t *) priv, addr), val, priv);
}

static void i81x_update_mappings(i81x_t *dev);

/* What the window shows. The registers: GR10 bits 0 and 3. The display cache:
   DRT bit 0 set and GR10 mapping local memory.
   It opens whether or not a cache is fitted: the BIOS sets DP, then writes
   and reads the cache through it (290676 3.7), and on a board without one
   (the 82810E's is optional, 290676 1.5) that test must fail rather than
   reach the VGA buffer behind the window. */
static void
i81x_lm_window_update(i81x_t *dev)
{
    const uint8_t gr10 = dev->svga.gdcreg[0x10];
    const int     lm   = (dev->drt & 0x01) && ((gr10 & 0x19) == 0x11) && (gr10 & 0x06);
    const int     on   = ((gr10 & 0x09) == 0x09) ? 2 : lm;

    if (on != dev->lm_window) {
        dev->lm_window = on;
        i81x_update_mappings(dev);
    }
}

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

    i81x_lm_window_update(dev);
}

/* ------------------------------------------------- the new VGA core: ports */

/* The GR index's 10h and up: GR10 (the window's mapping) and GR11 (its page)
   rebank; GR14-1Fh are kept. */
static void
i81x_gr_ext(i81x_t *dev, uint8_t idx, uint8_t val)
{
    svga_t *svga = &dev->svga;

    switch (idx) {
        case 0x10:
            if (dev->core && ((svga->gdcreg[0x10] ^ val) & 0x04)) {
                /* Bit 2, packed: chain 4 by itself (the timing hook's). */
                vgacore_catch_up(svga);
                svga->gdcreg[0x10] = val & 0x1f;
                i81x_recalc_banking(dev);
                svga_recalctimings(svga);
                return;
            }
            svga->gdcreg[0x10] = val & 0x1f;
            i81x_recalc_banking(dev);
            return;
        case 0x11:
            svga->gdcreg[0x11] = val;
            i81x_recalc_banking(dev);
            return;
        case 0x14 ... 0x1f:
            svga->gdcreg[idx] = val;
            return;
        default:
            return;
    }
}

/* The CRTC's registers past 18h, with the old code's masks (PRM 9.6). */
static void
i81x_core_crtc_ext(i81x_t *dev, uint8_t val)
{
    svga_t       *svga = &dev->svga;
    const uint8_t idx  = dev->cr_idx;
    uint8_t       v;

    switch (idx) {
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
        case 0x41:
            v = val & 0x0f;
            break;
        case 0x35:
        case 0x39:
            v = val & 0x01;
            break;
        case 0x40:
            v = val & 0xbf;
            break;
        case 0x42:
        case 0x70:
        case 0x82:
            v = val;
            break;
        case 0x80:
            v = val & 0x03;
            break;
        default:
            return;
    }
    if (svga->crtc[idx] == v)
        return;
    vgacore_catch_up(svga);
    svga->crtc[idx] = v;
    svga_recalctimings(svga);
}

/* The ports on the new core: the VGA's go to the core, which decodes 3Bxh/3Dxh
   by the Misc Output register itself; the card keeps the index registers'
   eight bits (the CRTC's past 18h, GR10h and up), CR80 bit 1's attribute data
   at 3C1h and the extended palette. */
static void
i81x_core_out(i81x_t *dev, uint16_t addr, uint8_t val)
{
    svga_t        *svga = &dev->svga;
    const uint16_t crt  = (svga->miscout & 1) ? 0x3d0 : 0x3b0;

    switch (addr) {
        case 0x3c0:
            /* CR80 bit 1: 3C0h is the attribute index alone, no flip-flop
               (PRM 9.6.39). */
            if (svga->crtc[0x80] & 0x02) {
                svga->attrff = 0;
                vgacore_out(0x3c0, val, svga);
                svga->attrff = 0;
                return;
            }
            break;
        case 0x3c1:
            /* CR80 bit 1: 3C1h the attribute data; clear, a strict VGA, where
               3C1h is read only (PRM 9.6.39). */
            if (svga->crtc[0x80] & 0x02) {
                svga->attrff = 1;
                vgacore_out(0x3c0, val, svga);
                svga->attrff = 0;
            }
            return;
        case 0x3c8:
        case 0x3c9:
            /* PIXCONF bit 8: the 8 extended palette locations (the cursor's
               colours). */
            if (dev->pixconf & 0x100) {
                if (addr == 0x3c8)
                    dev->ext_pal_idx = (val & 7) * 3;
                else {
                    dev->ext_pal[(dev->ext_pal_idx / 3) & 7][dev->ext_pal_idx % 3] = val;
                    dev->ext_pal_idx = (dev->ext_pal_idx + 1) % 24;
                }
                return;
            }
            break;
        case 0x3ce:
            dev->gr_idx = val;
            break;
        case 0x3cf:
            if (dev->gr_idx >= 0x10) {
                i81x_gr_ext(dev, dev->gr_idx, val);
                return;
            }
            /* GR00-08 change nothing of the window (GR10/GR11 do). */
            vgacore_out(addr, val, svga);
            return;
        case 0x3c5:
            vgacore_out(addr, val, svga);
            if (svga->seqaddr == 0x04)
                i81x_recalc_banking(dev);
            return;
        default:
            break;
    }

    if (addr == (crt + 4))
        dev->cr_idx = val;
    else if ((addr == (crt + 5)) && (dev->cr_idx > 0x18)) {
        i81x_core_crtc_ext(dev, val);
        return;
    } else if ((addr == (crt + 5)) && (dev->cr_idx == 0x13) && (svga->crtc[0x13] != val)) {
        /* The GUI mode's pitch is the timing hook's: taken again. */
        vgacore_out(addr, val, svga);
        svga_recalctimings(svga);
        return;
    }
    vgacore_out(addr, val, svga);
}

static uint8_t
i81x_core_in(i81x_t *dev, uint16_t addr)
{
    svga_t        *svga = &dev->svga;
    const uint16_t crt  = (svga->miscout & 1) ? 0x3d0 : 0x3b0;
    uint8_t        ret;

    switch (addr) {
        case 0x3c9:
            if (dev->pixconf & 0x100) {
                ret = dev->ext_pal[(dev->ext_pal_idx / 3) & 7][dev->ext_pal_idx % 3];
                dev->ext_pal_idx = (dev->ext_pal_idx + 1) % 24;
                return ret;
            }
            break;
        /* PIXCONF bit 11, extended status read (PRM 20.3.1): DACMASK the red and DACWX the green value held for
           the next palette write; DACSTATE the internal state machines in bits 7:2, which are not documented and
           read 0 here. */
        case 0x3c6:
            if (dev->pixconf & 0x800)
                return svga->dac_r;
            break;
        case 0x3c8:
            if (dev->pixconf & 0x800)
                return svga->dac_g;
            break;
        case 0x3ce:
            return dev->gr_idx;
        case 0x3cf:
            if (dev->gr_idx >= 0x10)
                return ((dev->gr_idx == 0x10) || (dev->gr_idx == 0x11) || (dev->gr_idx >= 0x14)) ? svga->gdcreg[dev->gr_idx] : 0x00;
            break;
        default:
            break;
    }

    if (addr == (crt + 4))
        return dev->cr_idx;
    if ((addr == (crt + 5)) && (dev->cr_idx > 0x18) && (dev->cr_idx != 0x22) && (dev->cr_idx != 0x24)) {
        switch (dev->cr_idx) {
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
                return svga->crtc[dev->cr_idx];
            default:
                return 0x00;
        }
    }
    return vgacore_in(addr, svga);
}

static void
i81x_out(uint16_t addr, uint8_t val, void *priv)
{
    i81x_t  *dev  = (i81x_t *) priv;
    svga_t  *svga = &dev->svga;
    uint8_t  old;

    if (dev->core) {
        i81x_core_out(dev, addr, val);
        return;
    }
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
            if (i81x_trace && (svga->seqaddr <= 4))
                pclog("i81x: SR%02X = %02X at %04X:%08X\n", svga->seqaddr, val, CS, cpu_state.pc);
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

    if (dev->core)
        return i81x_core_in(dev, addr);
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
            if (svga->crtcreg <= 0x18) {
                ret = svga->crtc[svga->crtcreg];
                break;
            }
            if (svga->crtcreg == 0x22) {
                /* CR22: the read latch of the plane GR04 selects. */
                ret = svga->latch.b[svga->gdcreg[4] & 3];
                break;
            }
            if (svga->crtcreg == 0x24) {
                /* CR24: the attribute controller's flip-flop (bit 7). */
                ret = svga->attrff << 7;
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

/* ------------------------------------------------------------- overlay */

/* The active overlay registers, by their offset in the register image. */
#define OVL(o) (dev->ovl[0x40 + ((o) >> 2)])

/* Gamma (PRM 15.3): breakpoints 8, 16, 32, 64, 128 and 192 from GAMC0-5,
   0 and 256 fixed, linear between them as the hardware computes it. */
static void
i81x_ovl_gamma(i81x_t *dev)
{
    static const int x0[8] = { 0, 8, 16, 32, 64, 128, 192, 256 };
    static const int sh[7] = { 4, 4, 3, 2, 1, 1, 1 };

    for (int c = 0; c < 3; c++) {
        int a[8];

        a[0] = 0;
        a[7] = 256;
        for (int i = 0; i < 6; i++)
            a[i + 1] = (dev->ovl[9 - i] >> (c << 3)) & 0xff; /* GAMC0 at 30024h ... GAMC5 at 30010h */
        for (int x = 0; x < 256; x++) {
            int seg = 0;
            int v;

            while ((seg < 6) && (x >= x0[seg + 1]))
                seg++;
            v = a[seg] + (((a[seg + 1] - a[seg]) * ((x - x0[seg]) << sh[seg])) >> 7);
            dev->ovl_gamma[2 - c][x] = (v < 0) ? 0 : ((v > 255) ? 255 : v);
        }
    }
}

/* The register image at the update address, latched at VBLANK: a physical
   address (PRM 15.1; Intel's driver gives one in system memory), while the
   buffer pointers are graphics addresses. */
static void
i81x_ovl_load(i81x_t *dev)
{
    for (int i = 0; i < 0x20; i++)
        dev->ovl[0x40 + i] = mem_readl_phys(dev->ovl_addr + (i << 2));
    if (!(OVL(0x68) & 0x10))
        dev->ovl_bf = (OVL(0x68) >> 1) & 3;
    if (i81x_trace)
        pclog("i81x: overlay update from %08X: cmd %08X buf %08X stride %08X win %08X/%08X src %08X/%08X scale %08X/%08X\n",
              dev->ovl_addr, OVL(0x68), OVL(0x00), OVL(0x18), OVL(0x2c), OVL(0x30), OVL(0x34), OVL(0x3c), OVL(0x40),
              OVL(0x44));
}

/* Bytes of the graphics address space, through the fences and the GTT. */
static void
i81x_ga_copy(i81x_t *dev, uint32_t ga, uint8_t *dst, uint32_t len)
{
    while (len) {
        uint32_t       run;
        const uint8_t *p = i81x_ga_span(dev, ga & (I81X_GA_SIZE - 1), &run);
        const uint32_t n = MIN(len, run);

        if (p)
            memcpy(dst, p, n);
        else
            memset(dst, 0, n);
        ga += n;
        dst += n;
        len -= n;
    }
}

static inline int
i81x_sext13(uint32_t v)
{
    return (int) ((v & 0x1fff) ^ 0x1000) - 0x1000;
}

/* A step (source pixels per output pixel, in 1/4096): 0 with the filter
   off (1:1). */
static inline uint32_t
i81x_ovl_step(int filter, uint32_t integer, uint32_t fract)
{
    const uint32_t st = (integer << 12) | fract;

    return (!filter || !st) ? 4096 : st;
}

/* A component of a source line at x (1/4096), linear (filters 2 and 6) or
   the nearest. bpc: bytes between components, off: the first one's. */
static inline int
i81x_ovl_comp(const uint8_t *l, int n, int bpc, int off, uint32_t x, int lin)
{
    int i = (int) (x >> 12);

    if (i >= n)
        i = n - 1;
    if (lin && ((i + 1) < n)) {
        const int f = (x >> 4) & 0xff;

        return (l[i * bpc + off] * (256 - f) + l[(i + 1) * bpc + off] * f) >> 8;
    }
    return l[i * bpc + off];
}

/* The overlay over display line y (PRM 15.4), drawn into the line already
   rendered, out[0..w-1]; pd is the primary's first byte in the shadow, for
   the destination key, at sbpp bits a pixel; dispend the display's lines. */
static void
i81x_ovl_line(i81x_t *dev, int y, uint32_t *out, int w, int dispend, int sbpp, const uint8_t *pd)
{
    const uint32_t cmd = OVL(0x68);
    const int      wx  = OVL(0x2c) & 0x7ff;
    const int      wy  = (OVL(0x2c) >> 16) & 0x7ff;
    const int      ww  = OVL(0x30) & 0x7ff;
    const int      wh  = (OVL(0x30) >> 16) & 0x7ff;
    const int      fmt = (cmd >> 10) & 0xf;
    const int      packed422 = (fmt == 8);
    const int      planar    = (fmt == 0xc) || (fmt == 0xe);
    const int      rgb       = (fmt == 2) || (fmt == 3);
    const int      buf       = (dev->ovl_bf >> 1) & 1;
    const int      fld       = dev->ovl_bf & 1;
    const int      fieldm    = (cmd >> 5) & 1;
    const int      vfil      = (cmd >> 25) & 7;
    const int      hfil      = (cmd >> 19) & 7;
    const int      vlin      = (vfil == 2) || (vfil == 6);
    const int      hlin      = (hfil == 2) || (hfil == 6);
    const int      hmir      = (cmd >> 17) & 1;
    const uint32_t ysc       = OVL(0x40);
    const uint32_t uvsc      = OVL(0x44);
    const uint32_t vstep     = i81x_ovl_step(vfil, ysc & 3, (ysc >> 20) & 0xfff);
    const uint32_t hstep     = i81x_ovl_step(hfil, (ysc >> 15) & 3, (ysc >> 3) & 0xfff);
    const uint32_t uvvstep   = i81x_ovl_step((cmd >> 28) & 7, uvsc & 3, (uvsc >> 20) & 0xfff);
    const uint32_t uvhstep   = i81x_ovl_step((cmd >> 22) & 7, (ysc >> 15) & 3, (uvsc >> 3) & 0xfff);
    const int      bpp       = (sbpp + 7) >> 3;
    const uint32_t dkm       = OVL(0x54);
    const uint32_t skm       = OVL(0x60);
    const int      dk_en     = (dkm >> 31) & 1;
    const int      aw_x      = OVL(0x70) & 0x7ff;
    const int      aw_y      = (OVL(0x70) >> 16) & 0x7ff;
    const int      aw_w      = OVL(0x74) & 0x7ff;
    const int      aw_h      = (OVL(0x74) >> 16) & 0x7ff;
    const int      in_aw     = (y >= aw_y) && (y < (aw_y + aw_h));
    const int      contrast  = (OVL(0x48) >> 8) & 0x1ff;
    const int      bright    = (int8_t) (OVL(0x48) & 0xff);
    const int      sat       = OVL(0x4c) & 0x3ff;
    const int      yadj      = (cmd >> 16) & 1;
    const int      order     = (cmd >> 14) & 3;
    int            ys        = i81x_sext13(OVL(0x18));
    int            uvs       = i81x_sext13(OVL(0x18) >> 16);
    uint32_t       yb        = OVL(buf ? 0x04 : 0x00) & 0x3ffffff;
    uint32_t       ub        = OVL(buf ? 0x10 : 0x08) & 0x3ffffff;
    uint32_t       vb        = OVL(buf ? 0x14 : 0x0c) & 0x3ffffff;
    const int      yw        = MIN((int) (OVL(0x34) & 0x7ff), 4096);
    const int      uvw       = MIN((int) ((OVL(0x34) >> 16) & 0x7ff), 4096);
    const int      yh        = MAX((int) (OVL(0x3c) & 0x7ff), 1);
    const int      uvh       = MAX((int) ((OVL(0x3c) >> 16) & 0x3ff), 1);
    const uint32_t vph       = OVL(0x1c);
    const uint32_t uvph      = OVL(0x20);
    const uint32_t initph    = OVL(0x28);
    const int      vsel      = ((cmd >> 6) & 1) ? (fieldm ? fld : buf) : 0;
    int64_t        sy, suv;
    int            l0, l1, u0, u1, fy, fuv, npx, nuv;
    int            x1;

    if (!(cmd & 1) || !dev->gui || (y < wy) || (y >= (wy + wh)) || !ww || (y >= dispend) || !(packed422 || planar || rgb))
        return;
    x1 = MIN(wx + ww, w);
    if (wx >= x1)
        return;

    if (fieldm && fld) {
        yb += ys;
        ub += uvs;
        vb += uvs;
    }
    if (fieldm) {
        ys <<= 1;
        uvs <<= 1;
    }
    if (hmir) {
        yb -= yw - 1;
        ub -= uvw - 1;
        vb -= uvw - 1;
    }

    /* The source lines: Y (or RGB/packed) and, planar, U and V. */
    sy = (int64_t) (y - wy) * vstep + ((vsel ? (vph >> 20) : (vph >> 4)) & 0xfff) - ((initph & (vsel ? 0x10 : 0x20)) ? 4096 : 0);
    if (sy < 0)
        sy = 0;
    l0 = MIN((int) (sy >> 12), yh - 1);
    l1 = MIN(l0 + 1, yh - 1);
    fy = vlin ? (int) ((sy >> 4) & 0xff) : 0;
    i81x_ga_copy(dev, yb + l0 * ys, dev->ovl_lbuf[0], yw);
    if (fy)
        i81x_ga_copy(dev, yb + l1 * ys, dev->ovl_lbuf[1], yw);
    suv = 0;
    u0 = u1 = fuv = 0;
    nuv = uvw;
    if (planar) {
        suv = (int64_t) (y - wy) * uvvstep + ((vsel ? (uvph >> 20) : (uvph >> 4)) & 0xfff) - ((initph & (vsel ? 0x02 : 0x04)) ? 4096 : 0);
        if (suv < 0)
            suv = 0;
        u0  = MIN((int) (suv >> 12), uvh - 1);
        u1  = MIN(u0 + 1, uvh - 1);
        fuv = vlin ? (int) ((suv >> 4) & 0xff) : 0;
        i81x_ga_copy(dev, ub + u0 * uvs, dev->ovl_lbuf[2], uvw);
        i81x_ga_copy(dev, vb + u0 * uvs, dev->ovl_lbuf[4], uvw);
        if (fuv) {
            i81x_ga_copy(dev, ub + u1 * uvs, dev->ovl_lbuf[3], uvw);
            i81x_ga_copy(dev, vb + u1 * uvs, dev->ovl_lbuf[5], uvw);
        }
    }
    npx = rgb ? (yw >> 1) : (packed422 ? (yw >> 1) : yw);
    if (npx < 1)
        return;


    for (int x = MAX(wx, 0); x < x1; x++) {
        const uint32_t sx = (uint32_t) (x - wx) * hstep + ((OVL(0x24) >> 4) & 0xfff);
        int            c[3]; /* R, G, B (or Y, U, V before conversion) */
        int            key[3];
        int            show = 1;
        int            blend = 0;
        uint32_t       px;
        int            yy, uu, vv;

        /* The source pixel. */
        if (rgb) {
            uint32_t xi = MIN(sx >> 12, (uint32_t) npx - 1);
            uint32_t v;

            if (hmir)
                xi = npx - 1 - xi;
            v = dev->ovl_lbuf[0][xi * 2] | (dev->ovl_lbuf[0][xi * 2 + 1] << 8);
            if (fmt == 2) {
                c[0] = ((v >> 10) & 0x1f) << 3;
                c[1] = ((v >> 5) & 0x1f) << 3;
                c[2] = (v & 0x1f) << 3;
                c[0] |= c[0] >> 5;
                c[1] |= c[1] >> 5;
                c[2] |= c[2] >> 5;
            } else {
                c[0] = ((v >> 11) & 0x1f) << 3;
                c[1] = ((v >> 5) & 0x3f) << 2;
                c[2] = (v & 0x1f) << 3;
                c[0] |= c[0] >> 5;
                c[1] |= c[1] >> 6;
                c[2] |= c[2] >> 5;
            }
            key[0] = c[0];
            key[1] = c[1];
            key[2] = c[2];
        } else {
            uint32_t sxy = sx;
            uint32_t sxu = (uint32_t) (x - wx) * uvhstep + ((OVL(0x24) >> 20) & 0xfff);

            if (hmir) {
                sxy = ((uint32_t) (npx - 1) << 12) - MIN(sx, (uint32_t) (npx - 1) << 12);
                sxu = ((uint32_t) (MAX(nuv, 1) - 1) << 12) - MIN(sxu, (uint32_t) (MAX(nuv, 1) - 1) << 12);
            }
            if (packed422) {
                /* Bytes of a pair by byte order: normal YUYV, UV swap YVYU, Y swap UYVY, both VYUY. */
                static const int yo[4] = { 0, 0, 1, 1 };
                static const int uo[4] = { 1, 3, 0, 2 };
                static const int vo[4] = { 3, 1, 2, 0 };
                const int        np    = npx >> 1;
                const uint32_t   pr    = MIN(sxy >> 13, (uint32_t) MAX(np - 1, 0));

                yy = i81x_ovl_comp(dev->ovl_lbuf[0], npx, 2, yo[order], sxy, hlin);
                if (yo[order] == 1)
                    yy = i81x_ovl_comp(dev->ovl_lbuf[0] + 1, npx, 2, 0, sxy, hlin);
                uu = dev->ovl_lbuf[0][pr * 4 + uo[order]];
                vv = dev->ovl_lbuf[0][pr * 4 + vo[order]];
                if (fy) {
                    const int y2 = i81x_ovl_comp(dev->ovl_lbuf[1] + yo[order], npx, 2, 0, sxy, hlin);

                    yy = (yy * (256 - fy) + y2 * fy) >> 8;
                    uu = (uu * (256 - fy) + dev->ovl_lbuf[1][pr * 4 + uo[order]] * fy) >> 8;
                    vv = (vv * (256 - fy) + dev->ovl_lbuf[1][pr * 4 + vo[order]] * fy) >> 8;
                }
            } else {
                yy = i81x_ovl_comp(dev->ovl_lbuf[0], npx, 1, 0, sxy, hlin);
                uu = i81x_ovl_comp(dev->ovl_lbuf[2], MAX(nuv, 1), 1, 0, sxu, hlin);
                vv = i81x_ovl_comp(dev->ovl_lbuf[4], MAX(nuv, 1), 1, 0, sxu, hlin);
                if (fy)
                    yy = (yy * (256 - fy) + i81x_ovl_comp(dev->ovl_lbuf[1], npx, 1, 0, sxy, hlin) * fy) >> 8;
                if (fuv) {
                    uu = (uu * (256 - fuv) + i81x_ovl_comp(dev->ovl_lbuf[3], MAX(nuv, 1), 1, 0, sxu, hlin) * fuv) >> 8;
                    vv = (vv * (256 - fuv) + i81x_ovl_comp(dev->ovl_lbuf[5], MAX(nuv, 1), 1, 0, sxu, hlin) * fuv) >> 8;
                }
            }
            /* The source key compares YUV before the conversion (taken as
               Cr, Y, Cb in bits 23:16, 15:8, 7:0). */
            key[0] = vv;
            key[1] = yy;
            key[2] = uu;
            /* Contrast (3.6) and brightness on Y, saturation (3.7) on UV,
               then the conversion: Y 16-235 / UV +-112 with Y adjust, full
               range without (BT.601). */
            {
                int yv = yadj ? (yy - 16) : yy;
                int cb = ((uu - 128) * sat) >> 7;
                int cr = ((vv - 128) * sat) >> 7;

                yv = ((yv * contrast) >> 6) + bright;
                if (yadj) {
                    c[0] = (298 * yv + 409 * cr + 128) >> 8;
                    c[1] = (298 * yv - 100 * cb - 208 * cr + 128) >> 8;
                    c[2] = (298 * yv + 516 * cb + 128) >> 8;
                } else {
                    c[0] = (256 * yv + 359 * cr + 128) >> 8;
                    c[1] = (256 * yv - 88 * cb - 183 * cr + 128) >> 8;
                    c[2] = (256 * yv + 454 * cb + 128) >> 8;
                }
                for (int i = 0; i < 3; i++)
                    c[i] = (c[i] < 0) ? 0 : ((c[i] > 255) ? 255 : c[i]);
            }
        }
        for (int i = 0; i < 3; i++)
            c[i] = dev->ovl_gamma[i][c[i]];

        /* The destination key: the primary pixel as RGB 888 (a 15/16-bit
           one's channels in their top bits; Intel's driver keys 565 with
           080008h, mask 070307h) or the index at 8 bpp, the mask's set bits
           left out. */
        if (dk_en) {
            uint32_t prim = 0;

            for (int b = 0; b < bpp; b++)
                prim |= (uint32_t) pd[x * bpp + b] << (b << 3);
            if (sbpp == 15)
                prim = (((prim >> 10) & 0x1f) << 19) | (((prim >> 5) & 0x1f) << 11) | ((prim & 0x1f) << 3);
            else if (sbpp == 16)
                prim = (((prim >> 11) & 0x1f) << 19) | (((prim >> 5) & 0x3f) << 10) | ((prim & 0x1f) << 3);
            if (((prim ^ OVL(0x50)) & ~dkm & 0xffffff) != 0) {
                show = 0;
                if ((dkm & 0x40000000) && in_aw && (x >= aw_x) && (x < (aw_x + aw_w)))
                    blend = 1;
            }
        }
        /* The source key: inside the range on every enabled channel shows
           the primary. */
        if (show && (skm & 0x07000000)) {
            int in = 1;

            for (int i = 0; i < 3; i++) {
                if (skm & (0x04000000 >> i)) {
                    const int lo = (OVL(0x5c) >> (16 - (i << 3))) & 0xff;
                    const int hi = (OVL(0x58) >> (16 - (i << 3))) & 0xff;

                    if ((key[i] < lo) || (key[i] > hi))
                        in = 0;
                }
            }
            if (in)
                show = 0;
            else if ((skm & 0x80000000) && in_aw && (x >= aw_x) && (x < (aw_x + aw_w)))
                blend = 1;
        }
        if (show && (dkm & 0x20000000) && in_aw && (x >= aw_x) && (x < (aw_x + aw_w)))
            blend = 1;
        if (!show && !blend)
            continue;

        px = (c[0] << 16) | (c[1] << 8) | c[2];
        if (blend) {
            /* pixel = alpha * primary + (1 - alpha) * overlay, alpha the
               constant's top 4 bits (FFh as 1). */
            uint32_t prim = out[x];
            uint32_t mix  = 0;

            /* The mix goes through the palette after the blending (PIXCONF bit 26), so graphics that would go
               through it too (bit 27) are taken as they are in memory. */
            if (dev->core && (dev->pixconf & 0x04000000) && (dev->pixconf & 0x08000000) && (sbpp > 8)) {
                const uint16_t v = pd[x * bpp] | (pd[x * bpp + 1] << 8);

                prim = (sbpp == 15) ? video_15to32[v] : ((sbpp == 16) ? video_16to32[v] : (v | (pd[x * bpp + 2] << 16)));
            }

            for (int i = 0; i < 3; i++) {
                const int ca = (skm >> (16 - (i << 3))) & 0xff;
                const int a  = (ca == 0xff) ? 16 : (ca >> 4);
                const int p  = (prim >> (16 - (i << 3))) & 0xff;

                mix |= (uint32_t) ((a * p + (16 - a) * c[i]) >> 4) << (16 - (i << 3));
            }
            px = mix;
        }
        /* PIXCONF bit 26: the overlay goes through the palette, after its own gamma and the blending (PRM 20.3.1). */
        if (dev->core && (dev->pixconf & 0x04000000))
            px = (dev->svga.pallook[(px >> 16) & 0xff] & 0xff0000) | (dev->svga.pallook[(px >> 8) & 0xff] & 0x00ff00) |
                 (dev->svga.pallook[px & 0xff] & 0x0000ff);
        out[x] = px;
    }
}

/* The extended colour modes without the GUI mode: PIXCONF bits 19:16 choose a
   packed depth while bit 0 is clear. So the video BIOS sets every one of its
   banked modes (seen in MSI's MS-6178 BIOS, whose modes Intel's Windows 95
   retail driver uses): packed pixels in the VGA buffer, no GTT. Its pitch is
   the VGA's: CR41:CR13 counts two addresses, of 8 bytes here (the BIOS works
   out its lines as CR13 x 16 bytes and its start as CR0C:CR0D x 8; x 2 in
   word mode, CR17 bit 6 clear, x 4 in doubleword mode, CR14 bit 6). Text (GR06 bit 0 clear) stays the VGA's:
   inferred. */
static int
i81x_ext_vga(const i81x_t *dev)
{
    return !(dev->pixconf & 0x01) && (dev->pixconf & 0x000f0000) && (dev->svga.gdcreg[0x06] & 0x01);
}

static int
i81x_ext_vga_shift(const i81x_t *dev)
{
    if (dev->svga.crtc[0x14] & 0x40)
        return 6;
    return (dev->svga.crtc[0x17] & 0x40) ? 4 : 5;
}

/* Where the frame shown starts, in bytes: start_act counts doublewords in the
   GUI mode, the VGA's addresses in the extended colour modes without it. */
static uint32_t
i81x_disp_start(const i81x_t *dev)
{
    return dev->ext_vga ? (dev->start_act << (i81x_ext_vga_shift(dev) - 3)) : dev->start_act;
}

/* The bytes the display reads at ga: through the GTT, or the VGA buffer. */
static const uint8_t *
i81x_disp_span(i81x_t *dev, uint32_t ga, uint32_t *run)
{
    if (dev->ext_vga) {
        ga &= dev->svga.vram_mask;
        *run = dev->svga.vram_max - ga;
        return dev->svga.vram + ga;
    }
    return i81x_ga_span(dev, ga, run);
}

/* 8 bpp in the GUI mode: linear bytes through the palette. svga's indexed
   renderer, even with force_old_addr, applies CR17 bits 0 and 1 (address
   bits 15 and 16 from the scan line, the CGA/Hercules compatibility), which
   Intel's driver leaves clear: rows whose address had either bit set showed
   the bytes 32, 64 or 96 KB lower. */
static void
i81x_render_8bpp_gui(svga_t *svga)
{
    uint32_t *p;

    if ((svga->displine + svga->y_add) < 0)
        return;
    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;
    for (int x = 0; x <= svga->hdisp; x++)
        p[x] = svga->map8[svga->vram[(svga->memaddr + x) & svga->vram_display_mask] & svga->dac_mask];
    svga->memaddr = (svga->memaddr + svga->hdisp + 1) & svga->vram_display_mask;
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
    static int     dbg_n;

    if (i81x_trace && (svga->displine == 100) && ((dbg_n++ % 120) == 0))
        pclog("i81x: render line 100: memaddr %08X ga %08X bytes %u pte %08X bpp %d hdisp %d rowoffset %X render_hi %p\n",
              svga->memaddr, ga, bytes, i81x_pte(dev, ga >> 12), svga->bpp, svga->hdisp, svga->rowoffset,
              (void *) dev->render_hi);

    while (left) {
        uint32_t       run;
        const uint8_t *p = i81x_disp_span(dev, ga, &run);
        const uint32_t n = MIN(MIN(left, run), I81X_GA_SIZE - ga);

        if (p)
            memcpy(dev->shadow + ga, p, n);
        else
            memset(dev->shadow + ga, 0, n);
        ga = (ga + n) & (I81X_GA_SIZE - 1);
        left -= n;
    }

    if (i81x_trace && ((svga->displine == 100) || (svga->displine == 500)) && i81x_3d_trace_window(dev->r3d)) {
        const uint32_t g = svga->memaddr & (I81X_GA_SIZE - 1);

        pclog("i81x: disp line %d memaddr %08X px200 %04X render %p hi %p start_act %08X\n", svga->displine, svga->memaddr,
              dev->shadow[g + 400] | (dev->shadow[g + 401] << 8), (void *) svga->render, (void *) dev->render_hi, dev->start_act);
    }
    svga->vram        = dev->shadow;
    svga->changedvram = dev->shadow_chg;
    svga->fullchange  = 2;
    {
        const uint32_t ga0 = svga->memaddr;

        dev->render_hi(svga);
        if (OVL(0x68) & 1)
            i81x_ovl_line(dev, svga->displine, &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add],
                          svga->hdisp, svga->dispend, svga->bpp, dev->shadow + (ga0 & (I81X_GA_SIZE - 1)));
    }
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

    dev->gui     = !!(dev->pixconf & 0x01);
    dev->ext_vga = i81x_ext_vga(dev);
    if (dev->ext_vga)
        svga->rowoffset <<= i81x_ext_vga_shift(dev) - 3;
    if (dev->gui || dev->ext_vga) {
        svga->memaddr_latch = i81x_disp_start(dev) >> 2;
        svga->vram_display_mask = I81X_GA_SIZE - 1;
        switch ((dev->pixconf >> 16) & 0x0f) {
            default:
            case 0x2:
                svga->bpp      = 8;
                dev->render_hi = i81x_render_8bpp_gui;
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
        /* The GUI mode reads the frame buffer linearly: CR14/CR17's VGA
           word and doubleword addressing do not apply. */
        svga->force_old_addr = 1;
        if (svga->interlace) {
            svga->dispend >>= 1;
            svga->vtotal >>= 1;
            svga->vsyncstart >>= 1;
            svga->vblankstart >>= 1;
        }
    } else {
        svga->vram_display_mask = svga->vram_mask;
        svga->force_old_addr    = 0;
    }

    /* PIXCONF bit 15: the 8-bit DAC. */
    svga_set_ramdac_type(svga, (dev->pixconf & 0x8000) ? RAMDAC_8BIT : RAMDAC_6BIT);
}

static void     i81x_core_show(i81x_t *dev, int pitch);
static uint32_t i81x_core_frame_bytes(const i81x_t *dev);

/* A start address taken at VSYNC applies to the frame starting now: svga
   loaded the frame's address from the latch before calling us, which
   would show a flip one frame late, while the driver, told the flip is
   done, already draws into the buffer still on screen. */
static void
i81x_start_now(svga_t *svga)
{
    svga->memaddr = svga->memaddr_backup = svga->memaddr_latch + svga->hblank_sub;
    if (svga->interlace && svga->oddeven)
        svga->memaddr = svga->memaddr_backup = svga->memaddr + (svga->rowoffset << 1);
    if (!(svga->adv_flags & FLAG_NO_SHIFT3)) {
        svga->memaddr        = svga->memaddr << 2;
        svga->memaddr_backup = svga->memaddr_backup << 2;
    }
}

/* At VSYNC: the double-buffered start address (CR40 bit 7), DPLYBASE and
   the cursor registers take their staged values. */
static void
i81x_vsync(svga_t *svga)
{
    i81x_t *dev = (i81x_t *) svga->priv;
    static int vdbg;

    if (i81x_trace && ((vdbg++ % 300) == 0))
        pclog("i81x: vsync: vtotal %d dispend %d vblank %d vsync %d htotal %d hdisp %d render %p wrapper %p gui %d dpms %d override %d crtc17 %02X\n",
              svga->vtotal, svga->dispend, svga->vblankstart, svga->vsyncstart, svga->htotal, svga->hdisp, (void *) svga->render,
              (void *) i81x_render_gui, dev->gui, svga->dpms, svga->override, svga->crtc[0x17]);

    if (svga->crtc[0x40] & 0x80) {
        dev->start_act = ((svga->crtc[0x42] << 24) | ((svga->crtc[0x40] & 0x3f) << 18) | (svga->crtc[0x0c] << 10) |
                          (svga->crtc[0x0d] << 2));
        svga->crtc[0x40] &= ~0x80;
        if (dev->core)
            i81x_core_show(dev, -1);
        else if (dev->gui || dev->ext_vga) {
            svga->memaddr_latch = i81x_disp_start(dev) >> 2;
            i81x_start_now(svga);
        }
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

    /* An overlay update takes effect (IIR bit 9 shows Overlay 0 Flip
       Occurred# for a flip packet's), and the overlay's source must hold
       what 3D drew. */
    if (dev->ovl_pending) {
        const int pkt = (dev->ovl_pending == 2);

        dev->ovl_pending = 0;
        i81x_ovl_load(dev);
        if (pkt) {
            dev->isr &= ~0x0200;
            i81x_irq_latch(dev, 0x0200);
        }
    }
    if (OVL(0x68) & 1)
        i81x_3d_sync(dev->r3d);

    /* A FRONT_BUFFER_INFO flip takes the new base now (IIR bit 11 shows
       Flip-Occurred#: the pending status clears). */
    if (dev->flip_pending) {
        dev->flip_pending = 0;
        dev->start_act    = dev->flip_base;
        if (dev->core)
            i81x_core_show(dev, dev->flip_pitch);
        else if (dev->flip_pitch) {
            /* QWords; CR13/CR41 count in 8 bytes too in hi-res modes. */
            svga->rowoffset = dev->flip_pitch;
        }
        if (dev->gui && !dev->core) {
            svga->memaddr_latch = i81x_disp_start(dev) >> 2;
            i81x_start_now(svga);
        }
        if (i81x_trace && i81x_3d_trace_window(dev->r3d))
            pclog("i81x: flip applied %08X\n", dev->start_act);
        /* The flip's status clears, which is the interrupt event. */
        dev->isr &= ~0x0800;
        i81x_irq_latch(dev, 0x0800);
        for (int r = 0; r < 2; r++)
            dev->ring_wait[r] &= ~2;
    }

    /* The frame starting shows what 3D drew so far: the batch goes, and
       GPU work on the displayed bytes is waited for. */
    {
        const uint32_t lo = dev->start_act & (I81X_GA_SIZE - 1);
        const uint32_t hi = !dev->gui ? lo :
                            dev->core ? (lo + i81x_core_frame_bytes(dev)) :
                                        (lo + ((uint32_t) svga->rowoffset << 3) * (uint32_t) svga->dispend);

        i81x_3d_vblank(dev->r3d, lo, hi);
    }

    /* DPLYSTAS bit 9: VSYNC status, if enabled (bit 25); the display event
       (IIR bit 6) on any enabled status. */
    if (dev->dplystas & (1 << 25))
        dev->dplystas |= (1 << 9);
    if ((dev->dplystas & 0xffff) & ((dev->dplystas >> 16) & 0xffff))
        i81x_irq_event(dev, 0x0040);

    /* VBLANK (IIR bit 7), and the rings waiting for it. */
    i81x_irq_event(dev, 0x0080);
    i81x_status_clear(dev, 0x0080);
    for (int r = 0; r < 2; r++)
        dev->ring_wait[r] &= ~(1 | 4);
    i81x_run_rings(dev);
}

/* svga calls this for the line it has just drawn and passes that line's
   place in the target buffer, overscan (y_add) included: the cursor's row
   comes from the display line itself. Taking the passed value as the
   display line counted y_add twice, so with an overscan border each cursor
   row went into a line further down, which that line's own drawing then
   painted over: with Intel's driver (hardware cursor) the pointer never
   showed, though the mouse moved it. */
static void
i81x_hwcursor_draw(svga_t *svga, UNUSED(int displine))
{
    i81x_t        *dev  = (i81x_t *) svga->priv;
    const int      size = svga->hwcursor_latch.cur_xsize;
    const int      mode = dev->curcntr_act & 7;
    const int      row  = svga->displine - svga->hwcursor_latch.y;
    /* 64x64: a row in 16 bytes, its two planes 8 bytes each. 32x32: two rows
       in 16 bytes, the two rows' plane 0 (4 bytes each), then their plane 1. */
    const uint32_t offs   = (size == 32) ? (((row >> 1) << 4) + ((row & 1) << 2)) : (row << 4);
    const uint32_t plane1 = 8;
    const uint8_t *src;
    uint32_t      *p;
    uint32_t       col[4];
    int            x;

    if ((row < 0) || (row >= size))
        return;
    src = i81x_phys_ptr(dev, svga->hwcursor_latch.addr + offs);
    if (src == NULL)
        return;

    for (int i = 0; i < 4; i++)
        col[i] = (dev->ext_pal[4 + i][0] << 16) | (dev->ext_pal[4 + i][1] << 8) | dev->ext_pal[4 + i][2];
    if (!(dev->pixconf & 0x8000)) {
        for (int i = 0; i < 4; i++)
            col[i] = ((col[i] & 0x3f3f3f) << 2) | ((col[i] >> 4) & 0x030303);
    }

    p = &svga->monitor->target_buffer->line[(svga->displine + svga->y_add) & 2047][svga->x_add];
    for (x = 0; x < size; x++) {
        const int byte = x >> 3;
        const int bit  = 7 - (x & 7);
        const int a    = (src[byte] >> bit) & 1;               /* plane 0 */
        const int b    = (src[byte + plane1] >> bit) & 1;      /* plane 1 */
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

/* -------------------------------------------- the new VGA core: the display */

/* The display line the beam is on, and (vbl) whether it is past the display. */
static int
i81x_line(i81x_t *dev, int *vbl)
{
    svga_t *svga = &dev->svga;

    if (dev->core) {
        const vgacore_t *c = (const vgacore_t *) svga->vgacore;
        int              hc;
        int              vc;

        vgacore_beam(svga, &hc, &vc);
        if (vbl)
            *vbl = (vc >= c->vdispend);
        return vc;
    }
    if (vbl)
        *vbl = (svga->displine >= svga->dispend);
    return svga->displine;
}

static double
i81x_core_clock(svga_t *svga, int sel)
{
    return (double) i81x_getclock(sel, svga->priv);
}

/* The frame shown from the frame starting now (called from the VSYNC
   callback, after the core latched the frame's start): start_act, and a
   flip's pitch in QWords (pitch > 0; the next recalc takes CR13/CR41's again,
   as on the old code). */
static void
i81x_core_show(i81x_t *dev, int pitch)
{
    vgacore_t *c = (vgacore_t *) dev->svga.vgacore;

    if (!dev->gui && !dev->ext_vga)
        return;
    c->ext.fb_start = i81x_disp_start(dev) & (I81X_GA_SIZE - 1);
    c->fb_latch     = c->ext.fb_start;
    if (pitch > 0)
        c->ext.fb_step = (uint32_t) pitch << 3;
}

/* The bytes the GUI frame takes, for the 3D engine's sync. */
static uint32_t
i81x_core_frame_bytes(const i81x_t *dev)
{
    const vgacore_t *c = (const vgacore_t *) dev->svga.vgacore;

    return c->ext.fb_step * (uint32_t) c->vdispend;
}

/* The core's timing hook: CR80 bit 0's extended CRTC registers (CR30-33 the
   vertical counts' bits 11:8, CR35 the total's bit 8, CR39 the blanking end's
   bit 6, CR70 bit 7 interlace), CR41 the offset's bits 11:8 whatever CR80
   says (PRM 9.6.36); in the GUI mode (PIXCONF bit 0) the frame buffer in the
   graphics address space from the start the VSYNC took, PIXCONF 19:16 the
   depth. */
static void
i81x_core_timing(svga_t *svga)
{
    i81x_t        *dev  = (i81x_t *) svga->priv;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    const uint8_t *cr   = svga->crtc;
    const int      ext  = cr[0x80] & 0x01;
    const int      vmul = (cr[0x17] & 0x04) ? 2 : 1;
    int            ilace = 0;

    /* GR10 bit 2: packed, chain 4 by itself (the card is VGACORE_PACKED_C4). */
    c->ext.chain4 = !!(svga->gdcreg[0x10] & 0x04);
    c->ext.row_hi = (cr[0x41] & 0x0f) << 8;

    /* CR82 (PRM 9.6.41; in full as the 69000's FR19): bits 5:0 the cursor's blink period in VSYNCs over 2, less
       1, half of it on; bits 7:6 the characters' duty: 0 the cursor's period, half on; else twice that period,
       25%, 50% or 75% on. Blinking in graphics stays at 32 VSYNCs (FR19's note). */
    c->ext.blink_half   = (cr[0x82] & 0x3f) + 1;
    c->ext.blink_chr    = c->ext.blink_half * ((cr[0x82] & 0xc0) ? 4 : 2);
    c->ext.blink_chr_on = c->ext.blink_half * ((cr[0x82] & 0xc0) ? (cr[0x82] >> 6) : 1);

    if (ext) {
        c->vtotal          = ((cr[0x06] | ((cr[0x30] & 0x0f) << 8)) + 2) * vmul;
        c->vdispend        = ((cr[0x12] | ((cr[0x31] & 0x0f) << 8)) + 1) * vmul;
        c->vsync_start     = (cr[0x10] | ((cr[0x32] & 0x0f) << 8)) * vmul;
        c->vblank_start    = (cr[0x15] | ((cr[0x33] & 0x0f) << 8)) * vmul;
        c->htotal          = (cr[0x00] | ((cr[0x35] & 0x01) << 8)) + 5;
        c->hblank_end      = (cr[0x03] & 0x1f) | ((cr[0x05] & 0x80) >> 2) | ((cr[0x39] & 0x01) << 6);
        c->hblank_end_mask = 0x7f;
        ilace              = !!(cr[0x70] & 0x80);
        /* Blanking never covers the display, as on the old code (the HiQV's
           extended modes, the i740's: CR02 = CR01 with CR39 clear). */
        c->ext.spare_disp = 1;
    }
    c->ext.ilace = ilace;

    dev->gui     = !!(dev->pixconf & 0x01);
    dev->ext_vga = i81x_ext_vga(dev);
    if (dev->gui || dev->ext_vga) {
        int bpp;

        switch ((dev->pixconf >> 16) & 0x0f) {
            case 0x4:
                bpp = 15;
                break;
            case 0x5:
                bpp = 16;
                break;
            case 0x6:
                bpp = 24;
                break;
            case 0x7:
                bpp = 32;
                break;
            default:
                bpp = 8;
                break;
        }
        /* The frame buffer read linearly through the GTT (gathered a line at
           a time into the shadow, the core's fb_mem) from the start the
           VSYNC took, CR13 and CR41 the pitch in QWords; the attribute
           controller is not in the path. */
        c->ext.fb       = 1;
        c->ext.fb_start = i81x_disp_start(dev) & (I81X_GA_SIZE - 1);
        c->ext.fb_step  = ((uint32_t) cr[0x13] | (uint32_t) c->ext.row_hi) << (dev->ext_vga ? i81x_ext_vga_shift(dev) : 3);
        c->ext.fb_mask  = (I81X_GA_SIZE >> 2) - 1;
        c->ext.pix8     = 3;
        c->ext.hicolor  = (bpp > 8) ? bpp : 0;
        /* PIXCONF bit 27: 16 and 24 bpp go through the palette (PRM 20.3.1);
           how a 5/6-bit field indexes it is not documented (inferred:
           widened by its top bits, the drivers load ramps). */
        c->ext.hicolor_lut = ((bpp > 8) && (dev->pixconf & 0x08000000)) ? 2 : 0;
        c->dots         = 8;
        svga->bpp       = bpp;
        if (ilace) {
            /* The registers count the frame's lines (the old code's reading):
               a field is half of them, the ends the frame's lines after the
               starts. */
            int vbe = (c->vblank_start & ~0xff) | cr[0x16];
            int vse = (c->vsync_start & ~0x0f) | (cr[0x11] & 0x0f);

            if (vbe <= c->vblank_start)
                vbe += 0x100;
            if (vse <= c->vsync_start)
                vse += 0x10;
            c->vtotal >>= 1;
            c->vdispend >>= 1;
            c->vsync_start >>= 1;
            c->vblank_start >>= 1;
            c->vblank_end = (vbe >> 1) & 0xff;
            c->vsync_end  = (vse >> 1) & 0x0f;
        }
    } else
        svga->bpp = 8;
}

/* Dot d of the display line, or NULL. */
static uint32_t *
i81x_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* The cursor's row r (0 is its first) over pixels p[0..w-1], as
   i81x_hwcursor_draw(). */
static void
i81x_cursor_row(i81x_t *dev, uint32_t *p, int r, int x0, int w)
{
    const int      mode = dev->curcntr_act & 7;
    const int      size = (mode == 1) ? 32 : 64;
    /* 64x64: a row in 16 bytes, its two planes 8 bytes each. 32x32: two rows
       in 16 bytes, the two rows' plane 0 (4 bytes each), then their plane 1. */
    const uint32_t offs = (size == 32) ? (((r >> 1) << 4) + ((r & 1) << 2)) : (r << 4);
    const uint8_t *src  = i81x_phys_ptr(dev, (dev->curbase_act & 0x1fffff00) + offs);
    uint32_t       col[4];

    if (src == NULL)
        return;
    for (int i = 0; i < 4; i++) {
        col[i] = (dev->ext_pal[4 + i][0] << 16) | (dev->ext_pal[4 + i][1] << 8) | dev->ext_pal[4 + i][2];
        if (!(dev->pixconf & 0x8000))
            col[i] = ((col[i] & 0x3f3f3f) << 2) | ((col[i] >> 4) & 0x030303);
    }
    for (int x = 0; x < size; x++) {
        const int byte = x >> 3;
        const int bit  = 7 - (x & 7);
        const int a    = (src[byte] >> bit) & 1;     /* plane 0 */
        const int b    = (src[byte + 8] >> bit) & 1; /* plane 1 */
        const int px   = x0 + x;

        if ((px < 0) || (px >= w))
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

/* The core's pointer hook. As a display line starts (draw 0), in the GUI mode,
   its bytes are gathered through the fences and the GTT into the shadow the
   core reads (fb_mem), as the old code does before drawing each line; once
   it is drawn (draw 1), the overlay and then the cursor over it. */
static int
i81x_core_pointer(svga_t *svga, int line, int draw)
{
    static uint32_t  buf[VGACORE_LINE_MAX];
    i81x_t          *dev = (i81x_t *) svga->priv;
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        mode = dev->curcntr_act & 7;
    const int        size = (mode == 1) ? 32 : 64;
    int              cx   = dev->curpos_act & 0x7ff;
    int              cy   = (dev->curpos_act >> 16) & 0x7ff;
    int              r;
    int              cursor;
    int              video;

    if (dev->curpos_act & 0x8000)
        cx = -cx;
    if (dev->curpos_act & 0x80000000)
        cy = -cy;
    r      = line - cy;
    cursor = mode && (dev->pixconf & 0x1000) && (r >= 0) && (r < size);
    video  = c->ext.fb && (OVL(0x68) & 1);

    if (!draw && c->ext.fb) {
        const uint32_t bytes = (uint32_t) (c->hdispend * c->dots) * ((svga->bpp + 7) >> 3) + 64;
        uint32_t       ga    = (c->ma_line << 2) & (I81X_GA_SIZE - 1);
        uint32_t       left  = bytes;

        while (left) {
            uint32_t       run;
            const uint8_t *p = i81x_disp_span(dev, ga, &run);
            const uint32_t n = MIN(MIN(left, run), I81X_GA_SIZE - ga);

            if (p)
                memcpy(dev->shadow + ga, p, n);
            else
                memset(dev->shadow + ga, 0, n);
            ga = (ga + n) & (I81X_GA_SIZE - 1);
            left -= n;
        }
    }
    if (draw && (cursor || video)) {
        int w = c->hdispend * c->dots * c->dot_div;

        if (w > VGACORE_LINE_MAX)
            w = VGACORE_LINE_MAX;
        for (int x = 0; x < w; x++) {
            const uint32_t *o = i81x_core_dot(svga, x);

            buf[x] = o ? *o : 0;
        }
        if (video) {
            const uint32_t ga0 = (c->fb_latch + (uint32_t) (c->dscan ? (line >> 1) : line) * c->ext.fb_step) & (I81X_GA_SIZE - 1);

            i81x_ovl_line(dev, line, buf, w, c->vdispend, svga->bpp, dev->shadow + ga0);
        }
        if (cursor)
            i81x_cursor_row(dev, buf, r, cx, w);
        for (int x = 0; x < w; x++) {
            uint32_t *o = i81x_core_dot(svga, x);

            if (o)
                *o = buf[x] & 0xffffff;
        }
    }
    return cursor || video;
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

/* The hardware status page (PRM 16.1.6): DWord 0 the interrupt status, 1 and
   2 the rings' heads, 4-1023 STORE_DWORD_INDEX's. A physical page. */
static void
i81x_hws_write(i81x_t *dev, int dw, uint32_t val)
{
    uint8_t *p = i81x_phys_ptr(dev, (dev->hws_pga & 0x1ffff000) + (dw << 2));

    if (p)
        *(uint32_t *) p = val;
}

/* An interrupt event (IIR bit): latched unless masked (IMR), its status
   reported to the status page unless HWSTAM masks it. */
static void
i81x_irq_latch(i81x_t *dev, uint16_t bit)
{
    if (!(dev->imr & bit))
        dev->iir |= bit;
    if (!(dev->hwstam & bit))
        i81x_hws_write(dev, 0, dev->isr);
    i81x_update_irq(dev);
}

static void
i81x_irq_event(i81x_t *dev, uint16_t bit)
{
    dev->isr |= bit;
    i81x_irq_latch(dev, bit);
}

/* A status bit falling: the status page sees it too, unless HWSTAM masks it
   (PRM 11.2.8: setting and clearing the flip flag both write the page). */
static void
i81x_status_clear(i81x_t *dev, uint16_t bit)
{
    dev->isr &= ~bit;
    if (!(dev->hwstam & bit))
        i81x_hws_write(dev, 0, dev->isr);
}

/* --------------------------------------------------------------- BLT engine */

/* ROP3: the bit-wise function of pattern, source and destination its code
   names (Windows' raster operations). */
static uint32_t
i81x_rop3(uint8_t rop, uint32_t p, uint32_t s, uint32_t d)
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

static uint32_t
i81x_px_read(i81x_t *dev, uint32_t ga, int bpp)
{
    switch (bpp) {
        case 1:
            return i81x_ga_readb(dev, ga);
        case 2:
            return i81x_ga_readb(dev, ga) | (i81x_ga_readb(dev, ga + 1) << 8);
        default:
            return i81x_ga_readb(dev, ga) | (i81x_ga_readb(dev, ga + 1) << 8) | (i81x_ga_readb(dev, ga + 2) << 16);
    }
}

static void
i81x_px_write(i81x_t *dev, uint32_t ga, int bpp, uint32_t val)
{
    for (int i = 0; i < bpp; i++)
        i81x_ga_writeb(dev, ga + i, val >> (i << 3));
}

/* One BLT. Its operands as the opcode gives them (PRM 12.2, 12.3). */
typedef struct i81x_blt_t {
    uint8_t  rop;
    int      bpp;       /* bytes per pixel: 1, 2, 3 */
    int32_t  dpitch;
    int32_t  spitch;
    uint32_t dst;       /* the first byte written (the left edge, or the right with xdir) */
    uint32_t src;
    int      w;         /* pixels */
    int      h;
    int      xdir;      /* right to left */
    int      src_kind;  /* 0 none, 1 colour, 2 mono */
    int      pat_kind;  /* 0 solid, 1 colour (memory), 2 mono */
    uint32_t pat_addr;
    uint32_t pat_mono[2];
    int      pat_valign;
    uint32_t pat_bg;
    uint32_t pat_fg;
    int      pat_trans;
    uint32_t src_bg;
    uint32_t src_fg;
    int      src_trans;
    int      src_bit;   /* the first source bit within a byte */
    int      src_line_bits; /* 0: word-aligned lines; else bits a source line takes (continuous) */
    int      src_byte_packed;
    const uint32_t *imm; /* immediate mono source */
    int      imm_n;
    int      dst_trans; /* BR00 bits 10:8 */
    uint32_t trans_col;
    int      clip;      /* clip by the setup rectangle */
    uint32_t clip_y1;
    uint32_t clip_y2;
    int      clip_x1;
    int      clip_x2;
    uint32_t line0;     /* clipping: the first line's address and X */
    int      x0;
} i81x_blt_t;

static int
i81x_mono_bit(i81x_t *dev, const i81x_blt_t *b, int y, int x)
{
    uint32_t bit;
    uint32_t byte;

    if (b->src_line_bits)
        bit = (uint32_t) y * b->src_line_bits + b->src_bit + x;
    else {
        /* Word-aligned lines (byte-aligned with byte packing). */
        const int align = b->src_byte_packed ? 8 : 16;
        const int line  = ((b->src_bit + b->w + align - 1) / align) * align;

        bit = (uint32_t) y * line + b->src_bit + x;
    }
    byte = bit >> 3;
    if (b->imm) {
        if ((int) (byte >> 2) >= b->imm_n)
            return 0;
        return (b->imm[byte >> 2] >> (((byte & 3) << 3) + (7 - (bit & 7)))) & 1;
    }
    return (i81x_ga_readb(dev, b->src + byte) >> (7 - (bit & 7))) & 1;
}

static void
i81x_blt_run(i81x_t *dev, const i81x_blt_t *b)
{
    const uint32_t mask = (b->bpp == 1) ? 0xff : ((b->bpp == 2) ? 0xffff : 0xffffff);
    uint8_t        cpat[8][8][4];

    if ((b->w <= 0) || (b->h <= 0))
        return;

    /* A solid mono pattern is all 0s: with its transparency on, nothing is
       written (PRM 12.3, bits 31 and 28 of the control word). */
    if (!b->pat_kind && b->pat_trans)
        return;

    /* A solid fill (PATCOPY of the solid colour, BLACKNESS, WHITENESS): by
       contiguous spans, the destination unread. */
    if (!b->src_kind && !b->pat_kind && !b->clip && !(b->dst_trans & 1) && !b->xdir &&
        ((b->rop == 0xf0) || (b->rop == 0x00) || (b->rop == 0xff))) {
        const uint32_t col   = ((b->rop == 0xf0) ? b->pat_bg : ((b->rop == 0xff) ? 0xffffff : 0)) & mask;
        const uint32_t bytes = (uint32_t) b->w * b->bpp;

        for (int y = 0; y < b->h; y++) {
            uint32_t ga = b->dst + y * b->dpitch;
            uint32_t i  = 0;

            while (i < bytes) {
                uint32_t       run;
                uint8_t       *p = i81x_ga_span(dev, ga & (I81X_GA_SIZE - 1), &run);
                const uint32_t n = MIN(run, bytes - i);

                i81x_3d_dirty(dev->r3d, ga & (I81X_GA_SIZE - 1), (ga & (I81X_GA_SIZE - 1)) + n);
                i81x_watch_hit("fill", ga & (I81X_GA_SIZE - 1), n, col, dev->blt_count);
                if (p) {
                    if (b->bpp == 2) {
                        for (uint32_t k = 0; k < n; k++)
                            p[k] = col >> (((i + k) & 1) << 3);
                    } else if (b->bpp == 1)
                        memset(p, col, n);
                    else {
                        for (uint32_t k = 0; k < n; k++)
                            p[k] = col >> (((i + k) % 3) << 3);
                    }
                }
                i += n;
                ga += n;
            }
        }
        return;
    }

    /* A colour pattern: 8x8 pixels, the rows one after the other. At 24 bpp
       too: the PRM has rows of 24 bytes (BR07) and of 32 (BR15, figure 17),
       and Intel's Windows 9x and Windows 2000 drivers write 24. */
    if (b->pat_kind == 1) {
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 8; x++) {
                for (int i = 0; i < 4; i++)
                    cpat[y][x][i] = (i < b->bpp) ? i81x_ga_readb(dev, (b->pat_addr & ~0x3f) + (y * 8 + x) * b->bpp + i) : 0;
            }
        }
    }

    for (int y = 0; y < b->h; y++) {
        const uint32_t dline = b->dst + y * b->dpitch;
        /* "The pattern direction follows the destination operand" (PRM 12.3): a negative pitch, bottom to
           top, takes the pattern's rows backwards. */
        const int      prow  = (b->pat_valign + ((b->dpitch < 0) ? -y : y)) & 7;

        if (b->clip && b->clip_y2 >= b->clip_y1) {
            const uint32_t laddr = b->line0 + y * b->dpitch;

            if ((laddr < b->clip_y1) || (laddr > b->clip_y2))
                continue;
        }

        for (int i = 0; i < b->w; i++) {
            const int      x  = b->xdir ? (b->w - 1 - i) : i;
            const uint32_t da = b->xdir ? (dline - i * b->bpp) : (dline + i * b->bpp);
            const int      px = (int) (da / b->bpp) & 7;
            uint32_t       p  = b->pat_bg;
            uint32_t       s  = 0;
            uint32_t       d;
            uint32_t       r;
            int            write = 1;

            if (b->clip) {
                const int cx = b->x0 + i;

                if ((cx < b->clip_x1) || (cx > b->clip_x2))
                    continue;
            }

            switch (b->pat_kind) {
                case 1:
                    p = cpat[prow][px][0] | (cpat[prow][px][1] << 8) | (cpat[prow][px][2] << 16);
                    break;
                case 2: {
                    const uint8_t row = b->pat_mono[prow >> 2] >> ((prow & 3) << 3);
                    const int     on  = (row >> (7 - px)) & 1;

                    p = on ? b->pat_fg : b->pat_bg;
                    if (!on && b->pat_trans)
                        write = 0;
                    break;
                }
                default:
                    break;
            }

            if (b->src_kind == 1) {
                const uint32_t sa = b->xdir ? (b->src + y * b->spitch - i * b->bpp) : (b->src + y * b->spitch + i * b->bpp);

                s = i81x_px_read(dev, sa, b->bpp);
            } else if (b->src_kind == 2) {
                const int on = i81x_mono_bit(dev, b, y, x);

                s = on ? b->src_fg : b->src_bg;
                if (!on && b->src_trans)
                    write = 0;
            }

            if (!write)
                continue;

            d = i81x_px_read(dev, da, b->bpp);
            r = i81x_rop3(b->rop, p, s, d) & mask;

            /* Destination transparency (BR00 10:8): the source expansion
               background colour against the result or the destination. */
            switch (b->dst_trans & 7) {
                case 1:
                    if ((r & mask) == (b->trans_col & mask))
                        continue;
                    break;
                case 3:
                    if ((d & mask) == (b->trans_col & mask))
                        continue;
                    break;
                case 5:
                    if ((r & mask) != (b->trans_col & mask))
                        continue;
                    break;
                case 7:
                    if ((d & mask) != (b->trans_col & mask))
                        continue;
                    break;
                default:
                    break;
            }

            i81x_px_write(dev, da, b->bpp, r);
        }
    }
}

/* The blitter's colour depth: the instruction's (bits 25:24) with bit 26,
   "must be one", set. Without it BLTCNTL's colour expansion mode (7000Ch bits
   5:4), which the driver sets for the display mode. That bit 26 chooses
   between the two is inferred: the manual calls the pair "dynamic color
   enable" and "dynamic color depth" in 6.3.1, and OpenGL in Intel's
   NT 4 driver sends its clears without it. */
static int
i81x_depth(const i81x_t *dev, uint32_t ctl)
{
    switch ((ctl & 0x04000000) ? ((ctl >> 24) & 3) : ((dev->bltcntl >> 4) & 3)) {
        case 0:
            return 1;
        case 1:
            return 2;
        default:
            return 3;
    }
}

static int32_t
i81x_pitch(uint32_t v)
{
    /* 14-bit signed pitches (13:0 implemented; 15:14 the sign). */
    return (int32_t) (int16_t) (v & 0xffff);
}

/* A 2D instruction (client 2): its header and data DWords. */
static void
i81x_2d(i81x_t *dev, const uint32_t *c, int n)
{
    const uint32_t h  = c[0];
    const int      op = (h >> 22) & 0x7f;
    uint32_t      *br = dev->br;
    i81x_blt_t     b;

    i81x_3d_sync(dev->r3d); /* the blitter sees what 3D drew */
    memset(&b, 0, sizeof(b));
    br[0] = h;
    dev->blt_count++;
    if ((i81x_trace && ((dev->blt_count < 400) || ((dev->blt_after_3d > 0) && (dev->blt_after_3d++ < 400)))) || i81x_trace2d)
        pclog("i81x: 2D %02X n%d %08X %08X %08X %08X %08X %08X\n", op, n, (n > 1) ? c[1] : 0, (n > 2) ? c[2] : 0,
              (n > 3) ? c[3] : 0, (n > 4) ? c[4] : 0, (n > 5) ? c[5] : 0, (n > 6) ? c[6] : 0);

    switch (op) {
        case 0x00: /* SETUP_BLT */
        case 0x10: /* SETUP_MONO_PATTERN_SL_BLT */
            if (n < ((op == 0x10) ? 9 : 8))
                return;
            br[1] = c[1];  /* control, ROP, pitch */
            br[2] = c[2];  /* clip Y1 */
            br[3] = c[3];  /* clip Y2 */
            br[4] = c[4];  /* clip X2:X1 */
            br[5] = c[5];  /* background */
            br[6] = c[6];  /* foreground */
            br[30] = op;   /* the setup kind */
            if (op == 0x10) {
                br[20] = c[7]; /* the mono pattern: this setup has no BR07 */
                br[21] = c[8];
            } else
                br[7] = c[7]; /* colour pattern address */
            return;

        case 0x20: /* PIXEL_BLT */
        case 0x21: /* SCANLINE_BLT */
        case 0x22: /* TEXT_BLT */
        case 0x30: /* TEXT_IMMEDIATE_BLT */
            b.rop       = (br[1] >> 16) & 0xff;
            b.bpp       = i81x_depth(dev, br[1]);
            b.dpitch    = br[1] & 0x3fff;
            b.clip      = 1;
            b.clip_y1   = br[2] & 0x3ffffff;
            b.clip_y2   = br[3] & 0x3ffffff;
            b.clip_x1   = br[4] & 0xfff;
            b.clip_x2   = (br[4] >> 16) & 0xfff;
            b.pat_bg    = br[5];
            b.pat_fg    = br[6];
            if (op == 0x20) {
                /* One pixel of the setup's background (the solid pattern). */
                b.x0   = (h >> 6) & 0xfff;
                b.line0 = c[1] & 0x3ffffff;
                b.dst  = b.line0 + b.x0 * b.bpp;
                b.w    = 1;
                b.h    = 1;
                b.rop  = 0xf0;
            } else if (op == 0x21) {
                const int x1 = c[1] & 0xfff;
                const int x2 = (c[1] >> 16) & 0xfff;

                b.x0         = x1;
                b.line0      = c[2] & 0x3ffffff;
                b.dst        = b.line0 + x1 * b.bpp;
                b.w          = x2 - x1 + 1;
                b.h          = 1;
                b.pat_valign = (h >> 5) & 7;
                if (br[30] == 0x10) {
                    b.pat_kind    = (br[1] & 0x80000000) ? 0 : 2;
                    b.pat_trans   = !!(br[1] & 0x10000000);
                    b.pat_mono[0] = br[20];
                    b.pat_mono[1] = br[21];
                } else {
                    b.pat_kind = 1;
                    b.pat_addr = br[7] & 0x3ffffc0;
                }
            } else {
                /* Text: a mono source copy with the setup's colours. */
                const int x1 = c[1] & 0xfff;
                const int x2 = (c[1] >> 16) & 0xfff;

                b.x0              = x1;
                b.line0           = c[2] & 0x3ffffff;
                b.dst             = b.line0 + x1 * b.bpp;
                b.w               = x2 - x1 + 1;
                b.h               = (b.dpitch ? (int) (((c[3] & 0x3ffffff) - (c[2] & 0x3ffffff)) / b.dpitch) : 0) + 1;
                b.src_kind        = 2;
                b.src_bg          = br[5];
                b.src_fg          = br[6];
                b.src_trans       = !!(br[1] & 0x20000000);
                b.src_byte_packed = !!(h & 0x10000);
                b.src_line_bits   = b.src_byte_packed ? (((b.w + 7) >> 3) << 3) : b.w;
                b.rop             = 0xcc;
                if (op == 0x22)
                    b.src = c[5] & 0x3ffffff;
                else {
                    b.imm   = &c[4];
                    b.imm_n = n - 4;
                }
            }
            break;

        case 0x40: /* COLOR_BLT */
        case 0x41: /* PAT_BLT */
        case 0x42: /* MONO_PAT_BLT */
        case 0x43: /* SRC_COPY_BLT */
        case 0x44: /* MONO_SRC_COPY_BLT */
        case 0x45: /* FULL_BLT */
        case 0x46: /* FULL_MONO_SRC_BLT */
        case 0x47: /* FULL_MONO_PATTERN_BLT */
        case 0x48: /* FULL_MONO_PATTERN_MONO_SRC_BLT */
        case 0x61: /* MONO_SRC_COPY_IMMEDIATE_BLT */
            if (n < 4)
                return;
            br[13] = c[1];
            br[14] = c[2];
            br[9]  = c[3];
            b.rop        = (c[1] >> 16) & 0xff;
            b.bpp        = i81x_depth(dev, c[1]);
            b.dpitch     = i81x_pitch(c[1]);
            b.h          = (c[2] >> 16) & 0x1fff;
            b.w          = (c[2] & 0x1fff) / b.bpp;
            b.dst        = c[3] & 0x3ffffff;
            b.xdir       = !!(c[1] & 0x40000000) && ((op == 0x43) || (op == 0x45) || (op == 0x47));
            b.pat_valign = (h >> 5) & 7;
            b.dst_trans  = (h >> 8) & 7;
            b.src_bit    = (h >> 17) & 7;
            b.src_byte_packed = !!(h & 0x10000);
            switch (op) {
                case 0x40:
                    if (n >= 5)
                        b.pat_bg = c[4];
                    break;
                case 0x41:
                    if (n >= 5) {
                        b.pat_kind = 1;
                        b.pat_addr = c[4] & 0x3ffffc0;
                    }
                    break;
                case 0x42:
                    if (n >= 8) {
                        b.pat_kind    = 2;
                        b.pat_trans   = !!(c[1] & 0x10000000);
                        b.pat_bg      = c[4];
                        b.pat_fg      = c[5];
                        b.pat_mono[0] = c[6];
                        b.pat_mono[1] = c[7];
                    }
                    break;
                case 0x43:
                    if (n >= 6) {
                        b.src_kind = 1;
                        b.spitch   = i81x_pitch(c[4]);
                        b.src      = c[5] & 0x3ffffff;
                    }
                    break;
                case 0x44:
                    if (n >= 8) {
                        b.src_kind  = 2;
                        b.src_trans = !!(c[1] & 0x20000000);
                        b.src       = c[5] & 0x3ffffff;
                        b.src_bg    = c[6];
                        b.src_fg    = c[7];
                    }
                    break;
                case 0x61:
                    if (n >= 6) {
                        b.src_kind  = 2;
                        b.src_trans = !!(c[1] & 0x20000000);
                        b.src_bg    = c[4];
                        b.src_fg    = c[5];
                        b.imm       = &c[6];
                        b.imm_n     = n - 6;
                    }
                    break;
                case 0x45:
                    if (n >= 8) {
                        b.src_kind  = 1;
                        b.spitch    = i81x_pitch(c[4]);
                        b.src       = c[5] & 0x3ffffff;
                        b.trans_col = c[6];
                        b.pat_kind  = 1;
                        b.pat_addr  = c[7] & 0x3ffffc0;
                    }
                    break;
                case 0x46:
                    if (n >= 9) {
                        b.src_kind  = 2;
                        b.src_trans = !!(c[1] & 0x20000000);
                        b.src       = c[5] & 0x3ffffff;
                        b.src_bg    = c[6];
                        b.src_fg    = c[7];
                        b.pat_kind  = 1;
                        b.pat_addr  = c[8] & 0x3ffffc0;
                    }
                    break;
                case 0x47:
                    if (n >= 11) {
                        b.src_kind    = 1;
                        b.spitch      = i81x_pitch(c[4]);
                        b.src         = c[5] & 0x3ffffff;
                        b.trans_col   = c[6];
                        b.pat_kind    = (c[1] & 0x80000000) ? 0 : 2;
                        b.pat_trans   = !!(c[1] & 0x10000000);
                        b.pat_bg      = c[7];
                        b.pat_fg      = c[8];
                        b.pat_mono[0] = c[9];
                        b.pat_mono[1] = c[10];
                    }
                    break;
                case 0x48:
                    if (n >= 12) {
                        b.src_kind    = 2;
                        b.src_trans   = !!(c[1] & 0x20000000);
                        b.src         = c[5] & 0x3ffffff;
                        b.src_bg      = c[6];
                        b.src_fg      = c[7];
                        b.pat_kind    = (c[1] & 0x80000000) ? 0 : 2;
                        b.pat_trans   = !!(c[1] & 0x10000000);
                        b.pat_bg      = c[8];
                        b.pat_fg      = c[9];
                        b.pat_mono[0] = c[10];
                        b.pat_mono[1] = c[11];
                    }
                    break;
                default:
                    break;
            }
            if (b.trans_col == 0)
                b.trans_col = b.src_bg;
            /* Right to left, the addresses are of the first byte written:
               the last byte of the rightmost pixel (PRM 12.3.10, 12.3.13).
               The pixels start bpp - 1 bytes before it. */
            if (b.xdir) {
                b.dst -= b.bpp - 1;
                if (b.src_kind == 1)
                    b.src -= b.bpp - 1;
            }
            break;

        default:
            i81x_log("i81x: 2D opcode %02X ignored\n", op);
            return;
    }

    if (i81x_trace && i81x_3d_seen && (b.dst < 0x0012c000)) {
        static int b0_n;

        if (b0_n++ < 400)
            pclog("i81x: 2D->buf0 %02X rop %02X %dx%d dst %08X pitch %d src %08X spitch %d kind %d/%d col %08X\n", op, b.rop,
                  b.w, b.h, b.dst, b.dpitch, b.src, b.spitch, b.src_kind, b.pat_kind, b.pat_bg);
    }
    if (i81x_trace && (((int64_t) b.w * b.h) > 100000)) {
        static int big_n;

        if (big_n++ < 3000)
            pclog("i81x: big 2D %02X rop %02X %dx%d dst %08X pitch %d src %08X spitch %d kind %d/%d col %08X\n", op, b.rop, b.w,
                  b.h, b.dst, b.dpitch, b.src, b.spitch, b.src_kind, b.pat_kind, b.pat_bg);
    }
    i81x_blt_run(dev, &b);
}

/* ------------------------------------------------------- instruction parser */

/* A command stream address: one in the aperture as the CPU sees it, else a
   graphics address; both through the GTT. */
static uint32_t
i81x_cmd_ga(i81x_t *dev, uint32_t addr)
{
    const uint32_t base = dev->aperture_mapping.base;
    const uint32_t size = dev->aperture_mapping.size;

    if (base && (addr >= base) && (addr < (base + size)))
        return addr - base;
    return addr & (I81X_GA_SIZE - 1);
}

#define I81X_MAX_CMD 0x10000

/* The length in DWords of the instruction whose header is h (PRM 10.5). */
static int
i81x_cmd_len(uint32_t h)
{
    switch (h >> 29) {
        case 0: {
            const int op = (h >> 23) & 0x3f;

            return (op < 0x10) ? 1 : ((h & 0x3f) + 2);
        }
        case 2: {
            const int op = (h >> 22) & 0x7f;

            if ((op == 0x30) || (op == 0x61))
                return (h & 0xffff) + 2;
            return (h & 0x1f) + 2;
        }
        case 3: {
            const int op = (h >> 24) & 0x1f;

            if (op <= 0x1c)
                return 1;
            if (op == 0x1f)
                return (h & 0x3ffff) + 2;
            return (h & 0xffff) + 2;
        }
        default:
            return 1;
    }
}

static void i81x_run_rings(i81x_t *dev);

/* One instruction from ring r (batch: from a batch buffer). Returns 0 to stop
   the stream (a wait, a breakpoint), 1 to go on; bb_start and bb_end take a
   batch buffer to start. */
static int
i81x_exec(i81x_t *dev, int r, int batch, const uint32_t *c, int n, uint32_t *bb_start, uint32_t *bb_end)
{
    const uint32_t h = c[0];

    dev->ipehr = h;

    switch (h >> 29) {
        case 0:
            switch ((h >> 23) & 0x3f) {
                case 0x00: /* NOP_IDENTIFICATION */
                    if (h & 0x400000)
                        dev->nopid = h & 0x3fffff;
                    break;
                case 0x01: /* BREAKPOINT_INTERRUPT */
                    i81x_irq_event(dev, 0x0001);
                    if (!(dev->imr & 0x0001)) {
                        dev->ip_halt = 1;
                        return 0;
                    }
                    break;
                case 0x02: /* USER_INTERRUPT */
                    if (!(dev->iir & 0x0002))
                        i81x_irq_event(dev, 0x0002);
                    break;
                case 0x03: /* WAIT_FOR_EVENT */
                    if (h & 0x08) {
                        dev->ring_wait[r] |= 1;
                        return 0;
                    }
                    if ((h & 0x04) && dev->flip_pending) {
                        dev->ring_wait[r] |= 2;
                        return 0;
                    }
                    if (h & 0x02) {
                        const int line = i81x_line(dev, NULL);
                        const int in   = (line >= (int) (dev->scan_lines >> 16)) && (line <= (int) (dev->scan_lines & 0xffff));

                        if (dev->scan_incl ? in : !in) {
                            dev->ring_wait[r] |= 4;
                            return 0;
                        }
                    }
                    break;
                case 0x04: /* FLUSH */
                    /* The engines run at once: nothing to wait for. The sync
                       flushes (INSTPM 5, 6) toggle IIR's Sync Status bit. */
                    if (dev->instpm & 0x60) {
                        dev->instpm &= ~0x60;
                        dev->isr ^= 0x1000;
                        i81x_irq_latch(dev, 0x1000);
                    }
                    break;
                case 0x07: /* REPORT_HEAD */
                    i81x_hws_write(dev, 1 + r, dev->ring[r][1]);
                    break;
                case 0x08: /* ARB_ON_OFF */
                    dev->arb_off = !(h & 1);
                    break;
                case 0x11: /* OVERLAY_FLIP: the update at the next VBLANK */
                    if (n >= 2) {
                        dev->ovl_addr    = c[1] & 0x1ffffff8;
                        dev->ovl_pending = 2;
                        dev->isr |= 0x0200;
                        if (!(dev->hwstam & 0x0200))
                            i81x_hws_write(dev, 0, dev->isr);
                        if (i81x_trace)
                            pclog("i81x: overlay flip %08X\n", dev->ovl_addr);
                    }
                    break;
                case 0x12: /* LOAD_SCAN_LINES_INCL */
                case 0x13: /* LOAD_SCAN_LINES_EXCL */
                    if (n >= 2) {
                        dev->scan_lines = c[1];
                        dev->scan_incl  = (((h >> 23) & 0x3f) == 0x12);
                    }
                    break;
                case 0x14: /* FRONT_BUFFER_INFO: a flip at the next VSYNC */
                    if (n >= 2) {
                        if (i81x_trace && (dev->flip_base != (c[1] & 0x3fffff8)))
                            pclog("i81x: flip to %08X pitch %03X\n", c[1] & 0x3fffff8, (h >> 8) & 0xfff);
                        dev->flip_base    = c[1] & 0x3fffff8;
                        dev->flip_pitch   = (h >> 8) & 0xfff;
                        dev->flip_pending = 1;
                        i81x_3d_flip(dev->r3d);
                        dev->isr |= 0x0800;
                        if (!(dev->hwstam & 0x0800))
                            i81x_hws_write(dev, 0, dev->isr);
                    }
                    break;
                case 0x05: /* CONTEXT_SEL */
                    i81x_3d_context(dev->r3d, h);
                    break;
                case 0x15: /* DEST_BUFFER_INFO */
                    if (i81x_trace && (n >= 2) && (dev->dest_buf != c[1]))
                        pclog("i81x: dest %08X\n", c[1]);
                    if (n >= 2)
                        dev->dest_buf = c[1];
                    i81x_3d_buffers(dev->r3d, dev->dest_buf, dev->z_buf);
                    break;
                case 0x16: /* Z_BUFFER_INFO */
                    if (i81x_trace && (n >= 2) && (dev->z_buf != c[1]))
                        pclog("i81x: z %08X\n", c[1]);
                    if (n >= 2)
                        dev->z_buf = c[1];
                    i81x_3d_buffers(dev->r3d, dev->dest_buf, dev->z_buf);
                    break;
                case 0x20: /* STORE_DWORD_IMM: a physical address */
                    if (n >= 3) {
                        uint8_t *p = i81x_phys_ptr(dev, c[1] & ~3);

                        if (p)
                            *(uint32_t *) p = c[2];
                    }
                    break;
                case 0x21: /* STORE_DWORD_INDEX */
                    if (n >= 3)
                        i81x_hws_write(dev, (c[1] >> 2) & 0x3ff, c[2]);
                    break;
                case 0x30: /* BATCH_BUFFER */
                    if ((n >= 3) && bb_start) {
                        *bb_start = c[1] & ~7;
                        *bb_end   = c[2] & ~7;
                    }
                    break;
                default:
                    break;
            }
            break;
        case 2:
            if (!(dev->instpm & 0x08))
                i81x_2d(dev, c, n);
            break;
        case 3:
            /* 3D and stretch BLT (GFXBLOCK motion compensation: not yet). */
            i81x_3d_cmd(dev->r3d, c, n);
            {
                const double clk = (double) n + i81x_3d_take_clocks(dev->r3d); /* a clock a DWord read, and the drawing */

                if (dev->timing)
                    dev->busy_ns += clk * dev->clk_ns;
            }
            i81x_3d_seen = 1;
            if (!dev->blt_after_3d)
                dev->blt_after_3d = 1;
            break;
        default:
            /* An invalid instruction: the parser stops, with an error. */
            dev->ipeir = (batch ? 4 : 0) | r;
            dev->eir |= 0x0001;
            i81x_irq_event(dev, 0x8000);
            dev->ip_halt = 1;
            return 0;
    }
    (void) batch;
    return 1;
}

/* Beige: the time owed is paid in steps of at least this much. */
#define I81X_BUSY_STEP_NS 20000.0

static void
i81x_ip_pause(i81x_t *dev)
{
    dev->ip_paused = 1;
    timer_on_auto(&dev->ip_timer, dev->busy_ns / 1000.0);
    dev->busy_ns = 0.0;
}

/* Whether the parser must wait: the engines still busy with what it ran. */
static int
i81x_ip_hold(i81x_t *dev)
{
    if (dev->ip_paused)
        return 1;
    if (dev->busy_ns < I81X_BUSY_STEP_NS)
        return 0;
    i81x_ip_pause(dev);
    return 1;
}

static void
i81x_ip_timer(void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    dev->ip_paused = 0;
    i81x_run_rings(dev);
}

/* A batch buffer, start to end inclusive (end is the last QWord's address),
   entered by ring r. */
static void
i81x_batch_push(i81x_t *dev, int r, uint32_t start, uint32_t end)
{
    const uint32_t addr = i81x_cmd_ga(dev, start);
    const uint32_t stop = i81x_cmd_ga(dev, end) + 8;

    if ((stop <= addr) || ((stop - addr) > 0x80000) || (dev->bdepth[r] >= 8))
        return;
    dev->bst[r][dev->bdepth[r]].addr = addr;
    dev->bst[r][dev->bdepth[r]].stop = stop;
    dev->bdepth[r]++;
}

/* Ring r's batch buffers, until none is left (1) or the parser stops (0).
   A batch started by a batch's last instruction replaces it (a chain), one
   started earlier runs first (PRM 10.4.5, 11.2.17). */
static int
i81x_run_batches(i81x_t *dev, int r, int *guard)
{
    static uint32_t c[I81X_MAX_CMD];

    while (dev->bdepth[r] > 0) {
        const int i  = dev->bdepth[r] - 1;
        uint32_t  ns = 0;
        uint32_t  ne = 0;
        uint32_t  h;
        int       len;
        int       go;

        if (dev->bst[r][i].addr >= dev->bst[r][i].stop) {
            dev->bdepth[r]--;
            continue;
        }
        if (i81x_ip_hold(dev) || ((*guard)++ >= 0x100000))
            return 0;
        h   = i81x_ga_readl(dev, dev->bst[r][i].addr);
        len = i81x_cmd_len(h);
        if ((len <= 0) || (len > I81X_MAX_CMD)) {
            dev->bdepth[r]--;
            continue;
        }
        for (int k = 0; k < len; k++)
            c[k] = i81x_ga_readl(dev, dev->bst[r][i].addr + (k << 2));
        dev->bst[r][i].addr += len << 2;
        go = i81x_exec(dev, r, 1, c, len, &ns, &ne);
        if (ns) {
            if (dev->bst[r][i].addr >= dev->bst[r][i].stop)
                dev->bdepth[r]--;
            i81x_batch_push(dev, r, ns, ne);
        }
        if (!go || dev->ip_halt)
            return 0;
    }
    return 1;
}

/* Ring r (0 low priority, 1 interrupt): head to tail (PRM 10.4.4). */
static void
i81x_run_ring(i81x_t *dev, int r)
{
    static uint32_t c[I81X_MAX_CMD];
    uint32_t       *rg    = dev->ring[r];
    const uint32_t  start = rg[2] & 0x03fff000;
    const uint32_t  len   = (rg[3] & 0x001ff000) + 0x1000;
    int             guard = 0;

    if (!(rg[3] & 1) || dev->ip_halt || dev->ring_wait[r] || dev->ip_paused)
        return;

    if (i81x_run_batches(dev, r, &guard)) {
        while (((rg[1] & 0x1ffffc) != (rg[0] & 0x1ffff8)) && (guard++ < 0x100000)) {
            uint32_t       head = rg[1] & 0x1ffffc;
            const uint32_t h    = i81x_ga_readl(dev, i81x_cmd_ga(dev, start) + head);
            int            n    = i81x_cmd_len(h);
            uint32_t       bs   = 0;
            uint32_t       be   = 0;
            int            go;

            if (i81x_ip_hold(dev))
                break;
            if ((n <= 0) || (n > I81X_MAX_CMD))
                n = 1;
            for (int i = 0; i < n; i++)
                c[i] = i81x_ga_readl(dev, i81x_cmd_ga(dev, start) + ((head + (i << 2)) % len));

            head += n << 2;
            if (head >= len) {
                head -= len;
                rg[1] = (rg[1] & 0xffe00000) + 0x00200000; /* the wrap count */
            }
            rg[1] = (rg[1] & 0xffe00000) | head;

            go = i81x_exec(dev, r, 0, c, n, &bs, &be);
            if (bs) {
                i81x_batch_push(dev, r, bs, be);
                if (!i81x_run_batches(dev, r, &guard))
                    break;
            }
            if (!go || dev->ip_halt)
                break;
        }
    }

    /* Automatic head reporting (bits 2:1) at every pass. */
    if ((rg[3] & 0x06) == 0x02 || (rg[3] & 0x06) == 0x06)
        i81x_hws_write(dev, 1 + r, rg[1]);
}

static void
i81x_run_rings(i81x_t *dev)
{
    if (dev->ip_busy)
        return;
    dev->ip_busy = 1;
    i81x_run_ring(dev, 1);
    i81x_run_ring(dev, 0);
    i81x_run_ring(dev, 1);
    /* What is still owed holds the next instructions. */
    if (!dev->ip_paused && (dev->busy_ns > 0.0))
        i81x_ip_pause(dev);
    dev->ip_busy = 0;
}

static uint32_t
i81x_mmio_readl_int(i81x_t *dev, uint32_t addr)
{
    uint32_t ret = 0x00000000;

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
            ret = dev->ring[((addr - 0x02030) >> 4) & 1][(addr >> 2) & 3];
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
            /* INSTDONE: every unit done (the engines run at once); bits 1:0
               the rings empty or disabled. */
            ret = 0xfffffffc;
            for (int r = 0; r < 2; r++) {
                if (!(dev->ring[r][3] & 1) || ((dev->ring[r][1] & 0x1ffffc) == (dev->ring[r][0] & 0x1ffff8)))
                    ret |= 1 << r;
            }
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
            ret = dev->isr;
            break;
        case 0x020c4:
            ret = 0; /* INSTPS: the parser idle */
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
            ret = i81x_pte(dev, (addr - 0x10000) >> 2);
            break;
        case 0x30008: /* DOV0STA */
            {
                int vbl;
                const int line = i81x_line(dev, &vbl);

                ret = (dev->ovl_pending ? 0x80000000 : 0) | ((uint32_t) dev->ovl_bf << 19) | (vbl ? 0x1000 : 0) |
                      (line & 0x7ff);
            }
            break;
        case 0x30000 ... 0x30007:
        case 0x3000c ... 0x3017f:
            ret = dev->ovl[(addr - 0x30000) >> 2];
            break;
        case 0x40000 ... 0x4007f:
            /* The BLT engine's registers, read-only (BR00 bit 31: busy). */
            ret = dev->br[((addr - 0x40000) >> 2) & 31] & ((addr == 0x40000) ? 0x7fffffff : 0xffffffff);
            break;
        case 0x60000 ... 0x6003f:
            ret = dev->lcdtv[(addr >> 2) & 15];
            break;
        case 0x70000:
            ret = i81x_line(dev, NULL) & 0xfff;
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
            i81x_3d_sync(dev->r3d);
            i81x_3d_dirty(dev->r3d, 0, I81X_GA_SIZE);
            I81X_SET(dev->fence[(addr >> 2) & 7]);
            if (i81x_trace)
                pclog("i81x: fence %d = %08X\n", (addr >> 2) & 7, dev->fence[(addr >> 2) & 7]);
            i81x_fence_update(dev);
            break;
        case 0x02020:
            i81x_3d_sync(dev->r3d);
            i81x_3d_dirty(dev->r3d, 0, I81X_GA_SIZE);
            I81X_SET(dev->pgtbl_ctl);
            i81x_gtt_reload(dev);
            break;
        case 0x02030 ... 0x0204f:
            r = &dev->ring[((addr - 0x02030) >> 4) & 1][(addr >> 2) & 3];
            I81X_SET(*r);
            /* A ring turned off leaves its batch buffers. */
            if (((addr & 0xc) == 0xc) && !(*r & 1))
                dev->bdepth[((addr - 0x02030) >> 4) & 1] = 0;
            /* A tail written, or a ring turned on: the parser runs. */
            if (((addr & 0xc) == 0x0) || ((addr & 0xc) == 0xc))
                i81x_run_rings(dev);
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
            /* A breakpoint's halt ends with its IIR bit cleared. */
            if (dev->ip_halt && !(dev->iir & 0x0001)) {
                dev->ip_halt = 0;
                i81x_run_rings(dev);
            }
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
            /* Local memory (the display cache) control (290656 3.6): DRT
               bit 0 says it is populated. Without a cache (all but the
               82810-DC100) the BIOS's write-and-read test through the
               GR10 window reads FFh and fails, and it clears DP. */
            if (mask & 0x000000ff) {
                dev->drt = val & 0x01;
                i81x_lm_window_update(dev);
            }
            if (mask & 0x0000ff00)
                dev->dramcl = (val >> 8) & 0x1f;
            if (mask & 0x00ff0000)
                dev->dramch = (val >> 16) & 0x1f;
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

                i81x_3d_sync(dev->r3d);
                i81x_3d_dirty(dev->r3d, i << 12, (i + 1) << 12);
                dev->gtt[i] = i81x_pte(dev, i);
                I81X_SET(dev->gtt[i]);
                if (p)
                    *(uint32_t *) p = dev->gtt[i];
            }
            break;
        case 0x30000: /* OV0ADD: the update at the next VBLANK */
            I81X_SET(dev->ovl[0]);
            dev->ovl_addr    = dev->ovl[0] & 0x1ffffff8;
            dev->ovl_pending = 1;
            if (i81x_trace)
                pclog("i81x: OV0ADD %08X\n", dev->ovl_addr);
            break;
        case 0x30010 ... 0x30027: /* GAMC5-0 */
            I81X_SET(dev->ovl[(addr - 0x30000) >> 2]);
            i81x_ovl_gamma(dev);
            break;
        case 0x60000 ... 0x6003f:
            I81X_SET(dev->lcdtv[(addr >> 2) & 15]);
            break;
        case 0x70004:
            I81X_SET(dev->disp_slc);
            break;
        case 0x7000c:
            /* Bits 5:4, the colour expansion mode; bit 0 is the busy flag. */
            I81X_SET(dev->bltcntl);
            dev->bltcntl &= 0x30;
            break;
        case 0x70008:
            if (dev->core) {
                /* The GUI mode, its depth, the 8-bit DAC (bit 15). */
                vgacore_catch_up(svga);
                I81X_SET(dev->pixconf);
                vgacore_set_ramdac_type(svga, (dev->pixconf & 0x8000) ? RAMDAC_8BIT : RAMDAC_6BIT);
                vgacore_invalidate(svga);
                svga_recalctimings(svga);
                break;
            }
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
    /* Not aligned: the MS-6178 BIOS reads its mode number at 70015h so. */
    if ((addr < 0x1000) || (addr & 3))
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
    if ((addr < 0x1000) || (addr & 3)) {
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

    mem_mapping_disable(&dev->lm_mapping);
    mem_mapping_disable(&dev->reg_mapping);
    if (on && (cmd & PCI_COMMAND_MEM) && dev->lm_window) {
        /* The window takes A0000h-AFFFFh from the VGA. */
        mem_mapping_disable(&svga->mapping);
        mem_mapping_set_addr((dev->lm_window == 2) ? &dev->reg_mapping : &dev->lm_mapping, 0x000a0000, 0x00010000);
    }

    if (on && (cmd & PCI_COMMAND_MEM)) {
        if (!dev->lm_window)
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
    i81x_stolen_map(dev);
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
    dev->gtt_ram = NULL;
    memset(dev->fence, 0, sizeof(dev->fence));
    i81x_fence_update(dev);
    dev->pgtbl_ctl = 0;
    dev->dclk[0]   = dev->dclk[2] = dev->dclk[3] = 0x00030013;
    dev->dclk[1]   = 0x00100053;
    dev->dclk_ds   = 0x40404040;
    dev->pixconf   = 0;
    dev->ier = dev->iir = 0;
    dev->imr = dev->hwstam = 0xffff;
    dev->isr     = 0;
    dev->hws_pga = 0x1ffff000;
    memset(dev->ring, 0, sizeof(dev->ring));
    memset(dev->ring_wait, 0, sizeof(dev->ring_wait));
    dev->ip_halt = dev->flip_pending = 0;
    dev->bdepth[0] = dev->bdepth[1] = 0;
    memset(dev->ovl, 0, sizeof(dev->ovl));
    dev->ovl[4]      = 0xc0c0c0; /* GAMC5 */
    dev->ovl[5]      = 0x808080;
    dev->ovl[6]      = 0x404040;
    dev->ovl[7]      = 0x202020;
    dev->ovl[8]      = 0x101010;
    dev->ovl[9]      = 0x080808; /* GAMC0 */
    dev->ovl_pending = 0;
    dev->ovl_bf      = 0;
    i81x_ovl_gamma(dev);
    dev->busy_ns   = 0.0;
    dev->ip_paused = 0;
    timer_stop(&dev->ip_timer);
    dev->curcntr = dev->curcntr_act = 0;
    dev->bltcntl = 0;
    /* DRT, DRAMCL and DRAMCH defaults (290656 3.6.1-3: 00h, 17h, 08h). */
    dev->drt       = 0x00;
    dev->dramcl    = 0x17;
    dev->dramch    = 0x08;
    dev->lm_window = 0;
    dev->gpioa   = 0x1010;
    dev->gpiob   = 0x1010;

    dev->pci_regs[0x04] = 0x04;
    dev->pci_regs[0x13] = 0x00;
    dev->pci_regs[0x16] = dev->pci_regs[0x17] = 0x00;
    dev->pci_regs[0x40] = 0x00;
    dev->pci_regs[0xe0] = 0x00;
    i81x_update_mappings(dev);
}

/* debug_cmd "dev": "2d on|off" logs every 2D instruction, "ovl" the overlay's
   active registers, "frame" the next three 3D frames by primitive (needs
   I81X_TRACE). */
static void
i81x_debug_hook(const char *arg)
{
    i81x_t *dev = i81x_active;

    if (!dev)
        return;
    if (!strncmp(arg, "2d", 2))
        i81x_trace2d = (strstr(arg, "on") != NULL);
    else if (!strncmp(arg, "frame", 5))
        i81x_3d_trace_next(dev->r3d);
    else if (!strncmp(arg, "cur", 3)) {
        const uint8_t *src = i81x_phys_ptr(dev, dev->curbase_act & 0x1fffff00);

        pclog("i81x: cursor CURCNTR %08X/%08X CURBASE %08X/%08X CURPOS %08X/%08X PIXCONF %08X ena %d\n",
              dev->curcntr, dev->curcntr_act, dev->curbase, dev->curbase_act, dev->curpos, dev->curpos_act,
              dev->pixconf, dev->svga.hwcursor.ena);
        for (int i = 0; i < 8; i++)
            pclog("i81x: ext_pal[%d] %02X %02X %02X\n", i, dev->ext_pal[i][0], dev->ext_pal[i][1], dev->ext_pal[i][2]);
        if (src != NULL)
            for (int r = 0; r < 4; r++)
                pclog("i81x: cursor +%02X: %02X %02X %02X %02X %02X %02X %02X %02X  %02X %02X %02X %02X %02X %02X %02X %02X\n",
                      r * 16, src[r * 16], src[r * 16 + 1], src[r * 16 + 2], src[r * 16 + 3], src[r * 16 + 4],
                      src[r * 16 + 5], src[r * 16 + 6], src[r * 16 + 7], src[r * 16 + 8], src[r * 16 + 9],
                      src[r * 16 + 10], src[r * 16 + 11], src[r * 16 + 12], src[r * 16 + 13], src[r * 16 + 14],
                      src[r * 16 + 15]);
        else
            pclog("i81x: cursor memory not mapped\n");
    }
    else if (!strncmp(arg, "ovl", 3)) {
        pclog("i81x: overlay addr %08X pending %d buf/field %d\n", dev->ovl_addr, dev->ovl_pending, dev->ovl_bf);
        for (int i = 0; i < 0x20; i += 4)
            pclog("i81x: overlay +%02X: %08X %08X %08X %08X\n", i << 2, dev->ovl[0x40 + i], dev->ovl[0x41 + i],
                  dev->ovl[0x42 + i], dev->ovl[0x43 + i]);
    }
    pclog("i81x: dev %s\n", arg);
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

    video_inform_card(&dev->svga.timing, &timing_i81x, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    /* The VGA buffer: the stolen block, 1 MB at most. */
    dev->core = !vgacore_legacy_forced();
    svga_init(info, &dev->svga, dev, 1 << 20,
              dev->core ? NULL : i81x_recalctimings, i81x_in, i81x_out,
              dev->core ? NULL : i81x_hwcursor_draw, NULL);
    dev->svga.bpp            = 8;
    dev->svga.miscout        = 1;
    dev->svga.getclock       = i81x_getclock;
    dev->svga.vsync_callback = i81x_vsync;
    dev->svga.packed_chain4  = 1;

    i81x_trace      = (getenv("I81X_TRACE") != NULL);
    i81x_trace2d    = (getenv("I81X_TRACE2D") != NULL);
    if (getenv("I81X_WATCH"))
        i81x_watch = strtoul(getenv("I81X_WATCH"), NULL, 16);
    dev->r3d        = i81x_3d_init(dev, device_get_config_int("render_threads"), device_get_config_int("gpu_raster"));
    /* Beige: the graphics core's clock, taken as 133 MHz on the 815 and
       100 MHz on the 810 (the documents give none). */
    dev->timing = device_get_config_int("timing_3d");
    dev->clk_ns = (dev->chip == I81X_815) ? 7.5 : 10.0;
    timer_add(&dev->ip_timer, i81x_ip_timer, dev, 0);
    dev->vram_own   = dev->svga.vram;
    dev->shadow     = (uint8_t *) calloc(1, I81X_GA_SIZE + 0x1000);
    dev->shadow_chg = (uint8_t *) calloc(1, (I81X_GA_SIZE >> 12) + 2);
    if (dev->core) {
        /* The new VGA core: the GUI mode's frame buffer from the shadow, the
           cursor and the overlay through its pointer hook. No VGA retrace
           interrupt (the old code has none); chain 4 packs, as
           packed_chain4 has it on the old code. */
        vgacore_t *c;

        vgacore_init(&dev->svga, VGACORE_NO_IRQ | VGACORE_PACKED_C4);
        c              = (vgacore_t *) dev->svga.vgacore;
        c->clock_hz    = i81x_core_clock;
        c->timing_hook = i81x_core_timing;
        c->pointer     = i81x_core_pointer;
        c->fb_mem      = dev->shadow;
        c->card        = dev;
    }
    /* svga marks changedvram at the display address with the cursor on;
       in the GUI mode that is anywhere in the 64 MB graphics space. */
    free(dev->svga.changedvram);
    dev->svga.changedvram = (uint8_t *) calloc(1, (I81X_GA_SIZE >> 12) + 2);

    mem_mapping_add(&dev->aperture_mapping, 0, 0, i81x_ap_readb, i81x_ap_readw, i81x_ap_readl,
                    i81x_ap_writeb, i81x_ap_writew, i81x_ap_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio_mapping, 0, 0, i81x_mmio_readb, i81x_mmio_readw, i81x_mmio_readl,
                    i81x_mmio_writeb, i81x_mmio_writew, i81x_mmio_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->aperture_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->svga.mapping);

    if (dev->chip == I81X_810DC)
        dev->lm = (uint8_t *) calloc(1, I81X_LM_SIZE);
    mem_mapping_add(&dev->lm_mapping, 0, 0, i81x_lm_readb, i81x_lm_readw, i81x_lm_readl,
                    i81x_lm_writeb, i81x_lm_writew, i81x_lm_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->lm_mapping);
    mem_mapping_add(&dev->reg_mapping, 0, 0, i81x_reg_readb, i81x_reg_readw, i81x_reg_readl,
                    i81x_reg_writeb, i81x_reg_writew, i81x_reg_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->reg_mapping);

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
    debug_cmd_set_device_hook(i81x_debug_hook);
    i81x_reset(dev);

    return dev;
}

static void
i81x_close(void *priv)
{
    i81x_t *dev = (i81x_t *) priv;

    if (i81x_active == dev) {
        i81x_active = NULL;
        debug_cmd_set_device_hook(NULL);
    }
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    dev->svga.vram     = dev->vram_own;
    dev->svga.vram_max = 1 << 20;
    if (dev->core)
        vgacore_close(&dev->svga);
    svga_close(&dev->svga);
    free(dev->shadow);
    free(dev->shadow_chg);
    free(dev->lm);
    timer_stop(&dev->ip_timer);
    i81x_3d_close(dev->r3d);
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

    if (dev->core)
        vgacore_invalidate(&dev->svga);
    else
        dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

static const device_config_t i81x_config[] = {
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
            { .description = "3", .value = 3 },
            { .description = "4", .value = 4 },
            { .description = "6", .value = 6 },
            { .description = "8", .value = 8 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "timing_3d",
        .description    = "3D drawing takes emulated time",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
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
};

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
    .config        = i81x_config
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
    .config        = i81x_config
};

const device_t i810dc_gfx_device = {
    .name          = "Intel 82810-DC100 Graphics (Onboard)",
    .internal_name = "i810dc_gfx",
    .flags         = DEVICE_PCI,
    .local         = I81X_810DC,
    .init          = i81x_init,
    .close         = i81x_close,
    .reset         = i81x_reset,
    .available     = NULL,
    .speed_changed = i81x_speed_changed,
    .force_redraw  = i81x_force_redraw,
    .config        = i81x_config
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
    .config        = i81x_config
};
