/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA RIVA TNT / TNT2 -- PVIDEO, the video overlay.
 *
 *          The same unit as the RIVA 128's, at the same addresses with the
 *          same fields (nv3_pvideo.c, where the behaviour was worked out
 *          from that chip's resman): two YUY2/UYVY buffers handed over at
 *          vertical blank with an interrupt, scaled and filtered into a
 *          window, colour-keyed against the primary surface. The buffer
 *          start reaches the TNT2's 32 MB.
 *
 *          The GeForce 256 has a new unit at 008000h (envytools'
 *          nv10_pvideo.xml): two buffers, each with its own base, offset,
 *          pitch and format, source point and size, 12.20 steps,
 *          destination point and size and colour controls; BUFFER hands a
 *          buffer to the scanout, which takes it at vertical blank and
 *          raises that buffer's interrupt; STOP ends it. The meanings
 *          follow how XFree86's nv and nouveau program it.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *          Connor Hyde, <mario64crashed@gmail.com>
 *
 *          Copyright 2024-2025 starfrost
 *          Copyright 2026 Marcos Alves
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/nv/vid_nv4.h>

#define NV4_PVIDEO_INTR    0x680100 /* 0: a buffer was taken */
#define NV4_PVIDEO_INTR_EN 0x680140

/* 0x680200-0x6802FC, as indexes into pvideo_regs */
#define PV_SCALE   (0x200 >> 2) /* STEP_SIZE: Y 27:16, X 11:0; ((src - 1) << 11) / (dst - 1) */
#define PV_CTRL_Y  (0x204 >> 2) /* CONTROL_Y: 0 BLUR (vertical filter, else line replication), 4 LINE */
#define PV_CTRL_X  (0x208 >> 2) /* CONTROL_X: 0 WEIGHT, 4 SHARPENING, 8 SMOOTHING */
#define PV_START0  (0x20C >> 2) /* BUFFn_START */
#define PV_START1  (0x210 >> 2)
#define PV_PITCH0  (0x214 >> 2) /* BUFFn_PITCH: 13:4 */
#define PV_PITCH1  (0x218 >> 2)
#define PV_OFFS0   (0x21C >> 2) /* BUFFn_OFFSET: X 0 (first pixel of the word), Y 5:4 (off/quarter/half line) */
#define PV_OFFS1   (0x220 >> 2)
#define PV_STATUS  (0x224 >> 2) /* OE_STATE: 24 CURRENT_BUFFER, 16+4n BUFFn_IN_USE, 8+4n BUFFn_ERROR, 4n BUFFn_INTR_NOTIFY */
#define PV_READY   (0x228 >> 2) /* SU_STATE: 16+4n BUFFn_IN_USE, toggled by the driver when buffer n is ready */
#define PV_POINT   (0x230 >> 2) /* WINDOW_START: Y 26:16, X 10:0 */
#define PV_SIZE    (0x234 >> 2) /* WINDOW_SIZE: Y 26:16, X 10:0 */
#define PV_KEY     (0x240 >> 2) /* KEY: the bits of the desktop's pixel format */
#define PV_CONTROL (0x244 >> 2) /* OVERLAY: 0 VIDEO on, 4 KEY on, 8 FORMAT (1 YUY2, 0 CCIR = UYVY) */
#define PV_CSC_R   (0x280 >> 2) /* RED/GREEN/BLUE_CSC: 7:0 offsets, default 105/62/137 */
#define PV_CSC_G   (0x284 >> 2)
#define PV_CSC_B   (0x288 >> 2)
#define PV_CSC_ADJ (0x28C >> 2) /* CSC_ADJUST: B/G/R/L flags 0/4/8/12, 16 CHROMA (interpolate, else replicate) */

#define PV(r) (nv4->pvideo_regs[(r)])

/* GeForce 256: 008000h-008FFFh, as indexes into pvideo_nv10 */
#define NV10_PV_INTR      (0x100 >> 2) /* 0 buffer 0, 4 buffer 1: taken (write 1 to clear) */
#define NV10_PV_INTR_EN   (0x140 >> 2)
#define NV10_PV_BUFFER    (0x700 >> 2) /* 4n USE: set by the driver, cleared when the scanout takes buffer n */
#define NV10_PV_STOP      (0x704 >> 2) /* a write stops the overlay; 4: at the next vertical blank (else at once) */
#define NV10_PV_BASE      (0x900 >> 2) /* each [2]: 26:6 */
#define NV10_PV_LIMIT     (0x908 >> 2)
#define NV10_PV_LUMA      (0x910 >> 2) /* contrast 12:3 (1000h unity), brightness 25:16 */
#define NV10_PV_CHROMA    (0x918 >> 2) /* saturation x cos(hue) 15:0, x sin(hue) 31:16, 1000h unity */
#define NV10_PV_OFFSET    (0x920 >> 2) /* added to BASE */
#define NV10_PV_SIZE_IN   (0x928 >> 2) /* width 10:1, height 26:16 */
#define NV10_PV_POINT_IN  (0x930 >> 2) /* x 15:0, y 31:16, in sixteenths */
#define NV10_PV_DS_DX     (0x938 >> 2) /* source pixels per screen pixel, 12.20 */
#define NV10_PV_DT_DY     (0x940 >> 2)
#define NV10_PV_POINT_OUT (0x948 >> 2) /* x 11:0, y 27:16 */
#define NV10_PV_SIZE_OUT  (0x950 >> 2) /* width 11:0, height 27:16 */
#define NV10_PV_FORMAT    (0x958 >> 2) /* pitch 12:6, 16 YUY2 (else UYVY), 20 colour key, 24 BT.709 */
#define NV10_PV_KEY       (0xB00 >> 2)

#define PV10(r) (nv4->pvideo_nv10[(r)])

/* The lines the svga core runs the overlay on (latched at the next frame) */
static void
nv4_pvideo_update(nv4_t *nv4)
{
    svga_t *svga = &nv4->svga;

    if (nv4->chip == NV4_CHIP_NV10) {
        uint32_t b    = nv4->pvideo_shown;
        uint32_t pt   = PV10(NV10_PV_POINT_OUT + b);
        uint32_t size = PV10(NV10_PV_SIZE_OUT + b);

        svga->overlay.ena       = nv4->pvideo_nv10_on && (size & 0xFFF) && ((size >> 16) & 0xFFF);
        svga->overlay.x         = pt & 0xFFF;
        svga->overlay.y         = (pt >> 16) & 0xFFF;
        svga->overlay.cur_xsize = size & 0xFFF;
        svga->overlay.cur_ysize = (size >> 16) & 0xFFF;
        svga->overlay.xoff      = 0;
        svga->overlay.yoff      = 0;
        return;
    }

    svga->overlay.ena       = (PV(PV_CONTROL) & 1) && (PV(PV_SIZE) & 0x7FF) && ((PV(PV_SIZE) >> 16) & 0x7FF);
    svga->overlay.x         = PV(PV_POINT) & 0x7FF;
    svga->overlay.y         = (PV(PV_POINT) >> 16) & 0x7FF;
    svga->overlay.cur_xsize = PV(PV_SIZE) & 0x7FF;
    svga->overlay.cur_ysize = (PV(PV_SIZE) >> 16) & 0x7FF;
    svga->overlay.xoff      = 0;
    svga->overlay.yoff      = 0;
}

/* The colour conversion offsets have no reset value; start from the
   resman's defaults so an overlay set up without them still converts
   sensibly. The svga core's overlay follows the (now clear) registers. */
void
nv4_pvideo_reset(nv4_t *nv4)
{
    memset(nv4->pvideo_regs, 0, sizeof(nv4->pvideo_regs));
    nv4->pvideo_intr    = 0;
    nv4->pvideo_intr_en = 0;
    nv4->pvideo_shown   = 0;
    PV(PV_CSC_R)        = 105;
    PV(PV_CSC_G)        = 62;
    PV(PV_CSC_B)        = 137;
    PV(PV_CSC_ADJ)      = 0x10000;
    memset(nv4->pvideo_nv10, 0, sizeof(nv4->pvideo_nv10));
    nv4->pvideo_nv10_on = 0;
    for (int b = 0; b < 2; b++) {
        PV10(NV10_PV_LUMA + b)   = 0x1000;
        PV10(NV10_PV_CHROMA + b) = 0x1000;
    }
    nv4_pvideo_update(nv4);
}

uint32_t
nv4_pvideo_pending(nv4_t *nv4)
{
    if (nv4->chip == NV4_CHIP_NV10)
        return PV10(NV10_PV_INTR) & PV10(NV10_PV_INTR_EN);
    return nv4->pvideo_intr & nv4->pvideo_intr_en;
}

/* Hand the scanout a buffer the driver has made ready: buffer n is ready
   while bit 16+4n of SU_STATE equals that of OE_STATE. The other buffer
   than the one shown goes first. Taking a buffer toggles its bit 16+4n
   and its notify bit 4n in OE_STATE and raises the interrupt; the
   driver's handler compares the notify bit with RM_STATE, calls
   DirectDraw back and toggles RM_STATE. The driver also rewrites bit 24,
   so the buffer scanned out is kept apart, in pvideo_shown. One buffer
   per vertical retrace: taking it at once lets the handler's next
   submission raise the interrupt again before it returns, without end. */
/* GeForce 256: a stop asked for at vertical blank happens; then a buffer
   with its USE bit set is taken -- the one not shown first -- its bit
   cleared and its interrupt raised, one buffer per frame as on the TNT. */
static void
nv10_pvideo_vblank(nv4_t *nv4)
{
    uint32_t use  = PV10(NV10_PV_BUFFER);
    uint32_t next = nv4->pvideo_shown ^ 1;

    if ((PV10(NV10_PV_STOP) & 0x11) == 0x11) {
        PV10(NV10_PV_STOP) &= ~1;
        nv4->pvideo_nv10_on = 0;
        nv4_pvideo_update(nv4);
    }
    if (!(use & 0x11))
        return;
    if (!(use & (1u << (4 * next))))
        next ^= 1;
    PV10(NV10_PV_BUFFER) &= ~(1u << (4 * next));
    PV10(NV10_PV_INTR) |= 1u << (4 * next);
    nv4->pvideo_shown   = next;
    nv4->pvideo_nv10_on = 1;
    nv4_pvideo_update(nv4);
    nv4_pmc_update_irq(nv4);
}

void
nv4_pvideo_vblank(nv4_t *nv4)
{
    if (nv4->chip == NV4_CHIP_NV10) {
        nv10_pvideo_vblank(nv4);
        return;
    }

    uint32_t cur  = (PV(PV_STATUS) >> 24) & 1;
    uint32_t next = cur ^ 1;
    uint32_t bit  = 1u << (16 + 4 * next);

    if (!(PV(PV_CONTROL) & 1))
        return;
    if ((PV(PV_READY) ^ PV(PV_STATUS)) & bit) {
        /* the other buffer is not ready; the shown one may be (updated in place) */
        bit = 1u << (16 + 4 * cur);
        if ((PV(PV_READY) ^ PV(PV_STATUS)) & bit)
            return;
        next = cur;
    }
    PV(PV_STATUS)     = ((PV(PV_STATUS) & ~0x01000000) ^ bit ^ (1u << (4 * next))) | (next << 24);
    nv4->pvideo_shown = next;
    nv4->pvideo_intr |= 1;
    nv4_pmc_update_irq(nv4);
}

uint32_t
nv4_pvideo_read(nv4_t *nv4, uint32_t addr)
{
    if (addr < NV4_PVIDEO_START)
        return nv4->pvideo_nv10[(addr - NV10_PVIDEO_START) >> 2];
    switch (addr) {
        case NV4_PVIDEO_INTR:
            return nv4->pvideo_intr;
        case NV4_PVIDEO_INTR_EN:
            return nv4->pvideo_intr_en;
        default:
            if (addr >= 0x680200)
                return nv4->pvideo_regs[((addr - NV4_PVIDEO_START) >> 2) % (sizeof(nv4->pvideo_regs) / 4)];
            return 0;
    }
}

static void
nv10_pvideo_write(nv4_t *nv4, uint32_t addr, uint32_t val)
{
    uint32_t r = (addr - NV10_PVIDEO_START) >> 2;

    if (nv4->pvideo_nv10_log > 0) {
        nv4->pvideo_nv10_log--;
        pclog("nv10 pvideo: %06x = %08x (vblank %u)\n", addr, val, nv4->vblank_count);
    }
    switch (r) {
        case NV10_PV_INTR:
            PV10(r) &= ~val;
            nv4_pmc_update_irq(nv4);
            return;
        case NV10_PV_INTR_EN:
            PV10(r) = val & 0x11;
            nv4_pmc_update_irq(nv4);
            return;
        case NV10_PV_BUFFER:
            PV10(r) |= val & 0x11;
            return;
        case NV10_PV_STOP:
            /* Any write stops the overlay: NVIDIA's driver hides it with
               STOP = 0 alone and shows it with STOP = 0 then BUFFER;
               XFree86 and nouveau stop with 1. Bit 4 waits for the
               vertical blank; otherwise it stops at once, buffers not
               yet taken included. */
            if (val & 0x10) {
                PV10(r) = 0x11;
                return;
            }
            PV10(r)              = 0;
            PV10(NV10_PV_BUFFER) = 0;
            nv4->pvideo_nv10_on  = 0;
            nv4_pvideo_update(nv4);
            return;
        default:
            PV10(r) = val;
            nv4_pvideo_update(nv4);
            return;
    }
}

void
nv4_pvideo_write(nv4_t *nv4, uint32_t addr, uint32_t val)
{
    if (addr < NV4_PVIDEO_START) {
        nv10_pvideo_write(nv4, addr, val);
        return;
    }
    switch (addr) {
        case NV4_PVIDEO_INTR:
            nv4->pvideo_intr &= ~val;
            nv4_pmc_update_irq(nv4);
            return;
        case NV4_PVIDEO_INTR_EN:
            nv4->pvideo_intr_en = val & 1;
            nv4_pmc_update_irq(nv4);
            return;
        default:
            break;
    }
    if (addr < 0x680200)
        return;
    nv4->pvideo_regs[((addr - NV4_PVIDEO_START) >> 2) % (sizeof(nv4->pvideo_regs) / 4)] = val;
    nv4_pvideo_update(nv4);
}

static inline uint32_t
nv4_pvideo_clamp(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : (uint32_t) v);
}

/* The colour conversion. The CSC registers hold the constant terms,
   halved: with the coefficients below, BT.601's constants come out as
   R -2 x 105, G +2 x 62, B -2 x 137 -- the resman's defaults. The
   driver's brightness control adds an offset to red and blue and takes
   it from green, which darkens all three alike, as this does. The
   CSC_ADJUST coefficient flags are not documented and stay at 0. */
static inline uint32_t
nv4_pvideo_rgb(const nv4_t *nv4, int Y, int U, int V)
{
    int y = 298 * Y; /* 1.164 Y, in 1/256 */
    int r = (y + 384 * V) / 256 - 2 * (int) (PV(PV_CSC_R) & 0xFF);
    int g = (y - 96 * U - 192 * V) / 256 + 2 * (int) (PV(PV_CSC_G) & 0xFF);
    int b = (y + 512 * U) / 256 - 2 * (int) (PV(PV_CSC_B) & 0xFF);

    return (nv4_pvideo_clamp(r) << 16) | (nv4_pvideo_clamp(g) << 8) | nv4_pvideo_clamp(b);
}

/* One screen line of the overlay: 4:2:2 from the shown buffer, filtered
   in x, in y while CONTROL_Y BLUR is on (else lines are replicated),
   chroma interpolated while CSC_ADJUST CHROMA is on (else each pair's U
   and V are replicated), converted, drawn where the primary surface
   holds the key colour if keying is on. */
/* GeForce 256: Y offset by 16 and scaled by the contrast, the brightness
   added (taken as quarter steps: its 10 bits are signed and the drivers'
   range is -512..511); U and V rotated and scaled by the saturation x
   cos/sin(hue) pair; then BT.601 or BT.709. */
static inline uint32_t
nv10_pvideo_rgb(int Y, int U, int V, int contrast, int bright, int scos, int ssin, int bt709)
{
    int y  = (((Y - 16) * contrast) >> 12) + (bright >> 2);
    int u  = U - 128;
    int v  = V - 128;
    int cu = (u * scos - v * ssin) >> 12;
    int cv = (v * scos + u * ssin) >> 12;
    int r, g, b;

    y *= 298; /* 1.164, in 1/256 */
    if (bt709) {
        r = (y + 459 * cv) >> 8;
        g = (y - 55 * cu - 136 * cv) >> 8;
        b = (y + 541 * cu) >> 8;
    } else {
        r = (y + 409 * cv) >> 8;
        g = (y - 100 * cu - 208 * cv) >> 8;
        b = (y + 516 * cu) >> 8;
    }
    return (nv4_pvideo_clamp(r) << 16) | (nv4_pvideo_clamp(g) << 8) | nv4_pvideo_clamp(b);
}

/* One screen line of the GeForce 256's overlay: the shown buffer's
   4:2:2 source from POINT_IN on, stepped by DS_DX/DT_DY, filtered
   bilinearly (chroma interpolated between pairs' samples), clamped to
   SIZE_IN, converted, drawn where the primary surface holds the key
   colour if FORMAT asks for it. */
static void
nv10_pvideo_line(nv4_t *nv4, const nv4_ovl_line_t *l)
{
    svga_t  *svga   = &nv4->svga;
    uint32_t b      = nv4->pvideo_shown;
    uint32_t fmt    = PV10(NV10_PV_FORMAT + b);
    uint32_t start  = (PV10(NV10_PV_BASE + b) & 0x07FFFFC0) + PV10(NV10_PV_OFFSET + b);
    uint32_t pitch  = fmt & 0x1FC0;
    uint32_t sizein = PV10(NV10_PV_SIZE_IN + b);
    int      win    = sizein & 0x7FE;
    int      hin    = (sizein >> 16) & 0x7FF;
    uint32_t ptin   = PV10(NV10_PV_POINT_IN + b);
    uint32_t xstep  = PV10(NV10_PV_DS_DX + b) & 0xFFFFF8;
    uint32_t ystep  = PV10(NV10_PV_DT_DY + b) & 0xFFFFF0;
    uint32_t luma   = PV10(NV10_PV_LUMA + b);
    uint32_t chroma = PV10(NV10_PV_CHROMA + b);
    int      contr  = luma & 0x1FF8;
    int      bright = ((int32_t) (luma << 6)) >> 22; /* 25:16, signed */
    int      scos   = (int16_t) (chroma & 0xFFFC);
    int      ssin   = (int16_t) ((chroma >> 16) & 0xFFFC);
    int      bt709  = (fmt >> 24) & 1;
    int      yuy2   = (fmt >> 16) & 1;
    int      keyed  = (fmt >> 20) & 1;
    int      ox     = l->ox;
    int      line   = l->sy - l->oy;
    int      w      = l->w;
    uint32_t mask   = svga->vram_mask;
    int      bpp    = l->bpp;
    int      bytes  = (bpp + 7) >> 3;
    uint32_t kmask  = (bpp == 8) ? 0xFF : ((bpp == 15) ? 0x7FFF : ((bpp == 16) ? 0xFFFF : 0xFFFFFF));
    uint32_t key    = PV10(NV10_PV_KEY) & kmask;
    uint32_t fb     = l->fb;

    if ((line < 0) || !win || !hin || !pitch)
        return;
    if (!xstep)
        xstep = 0x100000;
    if (!ystep)
        ystep = 0x100000;
    if (ox + w > l->hdisp)
        w = l->hdisp - ox;

    /* source positions in 1/2^20 of a line or pixel; POINT_IN is in sixteenths */
    uint64_t  yf  = ((uint64_t) (ptin >> 16) << 16) + (uint64_t) line * ystep;
    int       y0  = (int) (yf >> 20);
    int       fy  = (int) ((yf >> 12) & 0xFF);
    uint64_t  xf0 = (uint64_t) (ptin & 0xFFFF) << 16;
    uint32_t *p   = l->p;

    if (y0 >= hin - 1) {
        y0 = hin - 1;
        fy = 0;
    }

    for (int x = (ox < 0) ? -ox : 0; x < w; x++) {
        int sx = ox + x;

        if (keyed) {
            uint32_t a = fb + (uint32_t) sx * bytes;
            uint32_t pix;

            if (bytes == 1)
                pix = svga->vram[a & mask];
            else if (bytes == 2)
                pix = *(uint16_t *) &svga->vram[a & mask & ~1];
            else
                pix = *(uint32_t *) &svga->vram[a & mask & ~3];
            if ((pix & kmask) != key)
                continue;
        }

        uint64_t xf = xf0 + (uint64_t) x * xstep;
        int      px = (int) (xf >> 20);
        int      fx = (int) ((xf >> 12) & 0xFF);
        int      c[2][3];

        if (px >= win - 1) {
            px = win - 1;
            fx = 0;
        }
        for (int l = 0; l < (fy ? 2 : 1); l++) {
            uint32_t row = start + (uint32_t) (y0 + l) * pitch;
            int      yv[2], uv[2], vv[2];

            for (int k = 0; k < 2; k++) {
                int            q = px + k;
                const uint8_t *m;

                if (q >= win)
                    q = win - 1;
                m = &svga->vram[(row + (uint32_t) (q & ~1) * 2) & mask & ~3];
                if (yuy2) {
                    yv[k] = m[(q & 1) ? 2 : 0];
                    uv[k] = m[1];
                    vv[k] = m[3];
                } else {
                    yv[k] = m[(q & 1) ? 3 : 1];
                    uv[k] = m[0];
                    vv[k] = m[2];
                }
            }
            c[l][0] = (yv[0] * (256 - fx) + yv[1] * fx) >> 8;
            c[l][1] = (uv[0] * (256 - fx) + uv[1] * fx) >> 8;
            c[l][2] = (vv[0] * (256 - fx) + vv[1] * fx) >> 8;
        }
        if (!fy)
            memcpy(c[1], c[0], sizeof(c[0]));
        int Y = (c[0][0] * (256 - fy) + c[1][0] * fy) >> 8;
        int U = (c[0][1] * (256 - fy) + c[1][1] * fy) >> 8;
        int V = (c[0][2] * (256 - fy) + c[1][2] * fy) >> 8;

        p[sx] = nv10_pvideo_rgb(Y, U, V, contr, bright, scos, ssin, bt709);
    }
}

/* For the "dev" debug command */
void
nv4_pvideo_dump(nv4_t *nv4)
{
    if (nv4->chip != NV4_CHIP_NV10) {
        pclog("nv4: pvideo overlay %08x point %08x size %08x scale %08x start %06x/%06x pitch %x/%x key %08x shown %u intr %x/%x\n",
              PV(PV_CONTROL), PV(PV_POINT), PV(PV_SIZE), PV(PV_SCALE), PV(PV_START0), PV(PV_START1),
              PV(PV_PITCH0), PV(PV_PITCH1), PV(PV_KEY), nv4->pvideo_shown, nv4->pvideo_intr, nv4->pvideo_intr_en);
        return;
    }
    pclog("nv10 pvideo: on %d shown %u buffer %x stop %x intr %x/%x key %08x\n", nv4->pvideo_nv10_on,
          nv4->pvideo_shown, PV10(NV10_PV_BUFFER), PV10(NV10_PV_STOP), PV10(NV10_PV_INTR), PV10(NV10_PV_INTR_EN),
          PV10(NV10_PV_KEY));
    for (int b = 0; b < 2; b++)
        pclog("nv10 pvideo %d: base %08x+%08x limit %08x fmt %08x in %08x@%08x step %06x/%06x out %08x@%08x luma %08x chroma %08x\n",
              b, PV10(NV10_PV_BASE + b), PV10(NV10_PV_OFFSET + b), PV10(NV10_PV_LIMIT + b), PV10(NV10_PV_FORMAT + b),
              PV10(NV10_PV_SIZE_IN + b), PV10(NV10_PV_POINT_IN + b), PV10(NV10_PV_DS_DX + b), PV10(NV10_PV_DT_DY + b),
              PV10(NV10_PV_SIZE_OUT + b), PV10(NV10_PV_POINT_OUT + b), PV10(NV10_PV_LUMA + b), PV10(NV10_PV_CHROMA + b));
}

/* One line of the overlay into l->p (the line's first display pixel), with
   the window and the primary surface as the frame being drawn shows them. */
void
nv4_pvideo_line(nv4_t *nv4, const nv4_ovl_line_t *l)
{
    svga_t *svga = &nv4->svga;

    if (nv4->chip == NV4_CHIP_NV10) {
        nv10_pvideo_line(nv4, l);
        return;
    }
    uint32_t buf    = nv4->pvideo_shown;
    uint32_t start  = PV(buf ? PV_START1 : PV_START0) & 0x1FFFFFC;
    uint32_t pitch  = PV(buf ? PV_PITCH1 : PV_PITCH0) & 0x3FF0;
    uint32_t offs   = PV(buf ? PV_OFFS1 : PV_OFFS0);
    uint32_t xstep  = PV(PV_SCALE) & 0xFFF;
    uint32_t ystep  = (PV(PV_SCALE) >> 16) & 0xFFF;
    int      yuy2   = (PV(PV_CONTROL) >> 8) & 1;
    int      keyed  = (PV(PV_CONTROL) >> 4) & 1;
    int      blur   = PV(PV_CTRL_Y) & 1;
    int      chroma = (PV(PV_CSC_ADJ) >> 16) & 1;
    int      ox     = l->ox;
    int      line   = l->sy - l->oy;
    int      w      = l->w;
    uint32_t mask   = svga->vram_mask;
    int      bpp    = l->bpp;
    int      bytes  = (bpp + 7) >> 3;
    uint32_t kmask  = (bpp == 8) ? 0xFF : ((bpp == 15) ? 0x7FFF : ((bpp == 16) ? 0xFFFF : 0xFFFFFF));
    uint32_t fb     = l->fb;

    if (line < 0)
        return;
    if (ox + w > l->hdisp)
        w = l->hdisp - ox;

    /* the odd field of an interlaced source starts a quarter or half line down ("bob") */
    uint32_t  yf   = (uint32_t) line * ystep + ((((offs >> 4) & 3) == 1) ? 512 : ((((offs >> 4) & 3) == 2) ? 1024 : 0));
    uint32_t  row0 = start + (yf >> 11) * pitch;
    int       fy   = blur ? ((yf >> 3) & 0xFF) : 0;
    uint32_t *p    = l->p;

    for (int x = (ox < 0) ? -ox : 0; x < w; x++) {
        int sx = ox + x;

        if (keyed) {
            uint32_t a = fb + (uint32_t) sx * bytes;
            uint32_t pix;

            if (bytes == 1)
                pix = svga->vram[a & mask];
            else if (bytes == 2)
                pix = *(uint16_t *) &svga->vram[a & mask & ~1];
            else
                pix = *(uint32_t *) &svga->vram[a & mask & ~3];
            if ((pix & kmask) != (PV(PV_KEY) & kmask))
                continue;
        }

        uint32_t xf = (uint32_t) x * xstep + ((offs & 1) << 11);
        uint32_t px = xf >> 11;
        int      fx = (xf >> 3) & 0xFF;
        int      c[2][3];

        /* Y of source pixels px and px+1 and U, V of their pairs, on two source lines */
        for (int l = 0; l < (fy ? 2 : 1); l++) {
            uint32_t row = row0 + (l ? pitch : 0);
            int      yv[2], uv[2], vv[2];

            for (int k = 0; k < 2; k++) {
                uint32_t       q = px + k;
                const uint8_t *m = &svga->vram[(row + (q & ~1u) * 2) & mask & ~3];

                if (yuy2) {
                    yv[k] = m[(q & 1) ? 2 : 0];
                    uv[k] = m[1];
                    vv[k] = m[3];
                } else {
                    yv[k] = m[(q & 1) ? 3 : 1];
                    uv[k] = m[0];
                    vv[k] = m[2];
                }
            }
            int fc  = chroma ? fx : 0;
            c[l][0] = (yv[0] * (256 - fx) + yv[1] * fx) >> 8;
            c[l][1] = (uv[0] * (256 - fc) + uv[1] * fc) >> 8;
            c[l][2] = (vv[0] * (256 - fc) + vv[1] * fc) >> 8;
        }
        if (!fy)
            memcpy(c[1], c[0], sizeof(c[0]));
        int Y = (c[0][0] * (256 - fy) + c[1][0] * fy) >> 8;
        int U = (c[0][1] * (256 - fy) + c[1][1] * fy) >> 8;
        int V = (c[0][2] * (256 - fy) + c[1][2] * fy) >> 8;

        p[sx] = nv4_pvideo_rgb(nv4, Y, U, V);
    }
}

/* The old core's overlay hook. */
void
nv4_pvideo_draw(svga_t *svga, int displine)
{
    nv4_t         *nv4 = (nv4_t *) svga->priv;
    nv4_ovl_line_t l;

    l.p     = &(svga->monitor->target_buffer->line[displine])[svga->x_add];
    l.sy    = displine - svga->y_add;
    l.ox    = svga->overlay_latch.x;
    l.oy    = svga->overlay_latch.y;
    l.w     = svga->overlay_latch.cur_xsize;
    l.hdisp = svga->hdisp;
    l.bpp   = svga->bpp;
    l.fb    = (svga->memaddr_latch << 2) + (uint32_t) l.sy * (svga->rowoffset << 3);
    nv4_pvideo_line(nv4, &l);
}
