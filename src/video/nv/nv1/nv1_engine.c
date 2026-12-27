/*
 * Beige: NVIDIA NV1 / SGS-Thomson STG2000 -- the engine: PFIFO (USER space,
 * CACHE0/CACHE1, RAMHT, RAMRO, RAMFC) and PGRAPH (object switch, the 2D
 * classes, the per-pixel stage).
 *
 * Sources:
 *  - envytools (MIT): docs/hw/fifo/nv1-pfifo.rst, rnndb/fifo/nv1_pfifo.xml
 *    (register layout, RAMRO entry and reasons), docs/hw/graph/nv1/pgraph.rst
 *    and rop.rst (object options, CTX_SWITCH, ACCESS, interrupts, colour
 *    formats), and nvhw/pgraph.c's NV1 per-pixel model (nv01_pgraph_rop()
 *    and its helpers, ported below: operation translation, ROP, pattern,
 *    colour key, plane mask, blending, R5G5B5 dithering).
 *  - XFree86 3.3.6's NV1 driver: nv1setup.c (RAMHT hash, object contexts),
 *    nvuser.h (the classes' methods), nv1accel.c (how they are driven).
 *  - Beige's NV3 PFIFO (nv3_pfifo.c), NV1's descendant: Gray-coded CACHE1,
 *    the runout rules, the software-method hand-off.
 *
 * Simplified: the XY logic. Coordinates are taken relative to CANVAS_MIN and
 * clipped to the canvas and (with the object's CLIP option) the user clip
 * rectangle; the vertex RAMs and XY_* registers are not modelled. Not done:
 * IFM/ITM (DMA), the textured quads, NOTIFY's DMA write (the interrupt is
 * raised; NVRM does the rest).
 */
#include <stdarg.h>
#define HAVE_STDARG_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>

#include "cpu.h"

#include "nv1.h"

extern uint64_t nv_gpu_now_us(void); /* nv_gpu_vk.c */

#define PF(a) nv1->r_pmc[(a) >> 2]
#define PG(a) nv1->r_pgraph[((a) -0x400000) >> 2]

/* PFIFO (absolute offsets in BAR0) */
#define PFIFO_INTR          0x2100
#define PFIFO_CONFIG        0x2200
#define PFIFO_RUNOUT_STATUS 0x2400
#define PFIFO_RUNOUT_PUT    0x2410
#define PFIFO_RUNOUT_GET    0x2420
#define PFIFO_CACHES        0x2500
#define PFIFO_DEVICE        0x2800
#define C0_PUSH0            0x3000
#define C0_PUSH1            0x3010
#define C0_STATUS           0x3020
#define C0_PUT              0x3030
#define C0_PULL0            0x3040
#define C0_PULL1            0x3050
#define C0_GET              0x3070
#define C0_CTX              0x3080
#define C0_ADDR             0x3100
#define C0_DATA             0x3104
#define C1_PUSH0            0x3200
#define C1_PUSH1            0x3210
#define C1_STATUS           0x3220
#define C1_PUT              0x3230
#define C1_PULL0            0x3240
#define C1_PULL1            0x3250
#define C1_GET              0x3270
#define C1_CTX(i)           (0x3280 + (i) *0x10)
#define C1_ADDR(i)          (0x3300 + (i) *8)
#define C1_DATA(i)          (0x3304 + (i) *8)

#define PULL0_ACCESS        0x001
#define PULL0_HASH_FAILED   0x010
#define PULL0_DEVICE_SW     0x100

#define PFIFO_INTR_CACHE_ERROR 0x001
#define PFIFO_INTR_RUNOUT      0x010
#define PFIFO_INTR_RUNOUT_OVER 0x100

enum {
    RO_ILLEGAL_ACCESS = 0,
    RO_NO_CACHE       = 1,
    RO_CACHE_RAN_OUT  = 2,
    RO_FREE_OVERRUN   = 3,
    RO_CAUGHT_LYING   = 4,
    RO_RESERVED       = 5
};

/* PGRAPH */
#define PGRAPH_DEBUG_A      0x400080
#define PGRAPH_INTR         0x400100
#define PGRAPH_INVALID      0x400104
#define PGRAPH_CTX_SWITCH   0x400180
#define PGRAPH_CTX_CONTROL  0x400190
#define PGRAPH_UCLIP_XMIN   0x400460
#define PGRAPH_UCLIP_XMAX   0x400464
#define PGRAPH_UCLIP_YMIN   0x400468
#define PGRAPH_UCLIP_YMAX   0x40046c
#define PGRAPH_PAT_RGB(i)   (0x400600 + (i) *8)
#define PGRAPH_PAT_A(i)     (0x400604 + (i) *8)
#define PGRAPH_PAT_BITMAP(i) (0x400610 + (i) *4)
#define PGRAPH_PAT_SHAPE    0x400618
#define PGRAPH_BITMAP_COLOR(i) (0x40061c + (i) *4)
#define PGRAPH_ROP          0x400624
#define PGRAPH_PLANE        0x400628
#define PGRAPH_CHROMA       0x40062c
#define PGRAPH_BETA         0x400630
#define PGRAPH_CANVAS_CFG   0x400634
#define PGRAPH_SRC_COLOR    0x400654
#define PGRAPH_CANVAS_MIN   0x400688
#define PGRAPH_CANVAS_MAX   0x40068c
#define PGRAPH_CLIPRECT_MIN(i) (0x400690 + (i) *8)
#define PGRAPH_CLIPRECT_MAX(i) (0x400694 + (i) *8)
#define PGRAPH_CLIPRECT_CFG 0x4006a0
#define PGRAPH_ACCESS       0x4006a4
#define PGRAPH_TRAP_ADDR    0x4006a8
#define PGRAPH_TRAP_DATA    0x4006ac
#define PGRAPH_STATUS       0x4006b0

#define PGRAPH_INTR_INVALID  0x00000001
#define PGRAPH_INTR_CTXSW    0x00000010
#define PGRAPH_INTR_NOTIFY   0x10000000

/* Classes (envytools: the 5-bit id; the RAMHT context has 40h + id). */
enum {
    CLS_BETA = 0x01, CLS_ROP, CLS_CHROMA, CLS_PLANE, CLS_CLIP, CLS_PATTERN,
    CLS_POINT = 0x08, CLS_LINE, CLS_LIN, CLS_TRI, CLS_RECT, CLS_TEXLIN, CLS_TEXQUAD,
    CLS_BLIT = 0x10, CLS_IFC, CLS_BITMAP, CLS_IFM, CLS_ITM,
    CLS_TEXLINBETA = 0x1d, CLS_TEXQUADBETA
};

static void nv1_pull(nv1_t *nv1);
static void nv1_op_done(nv1_t *nv1);

static void
nv1_eng_log(nv1_t *nv1, const char *fmt, ...)
{
    va_list ap;
    if (nv1->eng.mlog_left <= 0)
        return;
    nv1->eng.mlog_left--;
    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------------ */
/* PFIFO                                                                    */
/* ------------------------------------------------------------------------ */

/* PRAM CONFIG_0 (602200h) sizes RAMHT; RAMFC and RAMRO are half of it
   (envytools nv1-pfifo). */
static uint32_t
nv1_ramht_size(const nv1_t *nv1)
{
    return 0x1000u << (nv1->r_pfb[(0x602200 - 0x600000) >> 2] & 3);
}

static uint32_t
nv1_gray2bin(uint32_t g)
{
    g ^= g >> 4;
    g ^= g >> 2;
    g ^= g >> 1;
    return g;
}

/* CACHE1's PUT/GET: a 5-bit Gray code in bits 6:2, which is also the entry's
   index (32 entries; envytools: "indexed in Gray code"). */
static uint32_t
c1_slot(uint32_t ptr)
{
    return (ptr >> 2) & 0x1f;
}

static uint32_t
c1_next(uint32_t ptr)
{
    uint32_t b = (nv1_gray2bin((ptr >> 2) & 0x1f) + 1) & 0x1f;
    return (b ^ (b >> 1)) << 2;
}

static uint32_t
c1_queued(nv1_t *nv1)
{
    return (nv1_gray2bin(c1_slot(PF(C1_PUT))) - nv1_gray2bin(c1_slot(PF(C1_GET)))) & 0x1f;
}

/* Free bytes: 31 entries at most (one stays empty). */
static uint32_t
c1_free(nv1_t *nv1)
{
    return (31 - c1_queued(nv1)) << 2;
}

static uint32_t
ramro_mask(nv1_t *nv1)
{
    return (nv1_ramht_size(nv1) >> 1) - 8;
}

static void
nv1_runout(nv1_t *nv1, uint32_t off, uint32_t data, int reason, int read)
{
    uint32_t entry = (off & 0x7ffffc) | ((uint32_t) reason << 28) | (read ? (1u << 23) : 0);
    uint32_t put   = PF(PFIFO_RUNOUT_PUT) & ramro_mask(nv1);

    nv1_eng_log(nv1, "NV1: runout %d %s %06X = %08X\n", reason, read ? "read" : "write", off, data);
    nv1->r_ramro[put >> 2]       = entry;
    nv1->r_ramro[(put + 4) >> 2] = data;
    put                          = (put + 8) & ramro_mask(nv1);
    PF(PFIFO_RUNOUT_PUT)         = put;
    nv1_raise(nv1, PFIFO_INTR, (put == (PF(PFIFO_RUNOUT_GET) & ramro_mask(nv1))) ? PFIFO_INTR_RUNOUT_OVER : PFIFO_INTR_RUNOUT);
}

/* CACHE1 changes hands: the eight subchannel contexts go to the old
   channel's RAMFC slot (20h bytes) and come from the new one's. */
static void
nv1_chsw(nv1_t *nv1, uint32_t chid)
{
    uint32_t old = PF(C1_PUSH1) & 0x7f;
    uint32_t lim = (nv1_ramht_size(nv1) >> 1) / 4;
    for (int i = 0; i < 8; i++) {
        uint32_t o = old * 8 + i, n = (chid & 0x7f) * 8 + i;
        if (o < lim)
            nv1->r_ramfc[o] = PF(C1_CTX(i));
        PF(C1_CTX(i)) = (n < lim) ? nv1->r_ramfc[n] : 0;
    }
    PF(C1_PUSH1) = chid & 0x7f;
}

uint32_t
nv1_user_read(nv1_t *nv1, uint32_t addr)
{
    uint32_t off = addr - 0x800000;
    switch (off & 0x1ffc) {
        case 0x10: /* FREE */
            return ((off >> 16) & 0x7f) == (PF(C1_PUSH1) & 0x7f) || (PF(C1_GET) == PF(C1_PUT)) ? c1_free(nv1) : 0;
        case 0x14:
        case 0x18:
        case 0x1c:
            return 0;
        default:
            nv1_runout(nv1, off, 0, RO_ILLEGAL_ACCESS, 1);
            return 0;
    }
}

void
nv1_user_write(nv1_t *nv1, uint32_t addr, uint32_t val)
{
    uint32_t off   = addr - 0x800000;
    uint32_t mthd  = off & 0x1ffc;
    uint32_t chid  = (off >> 16) & 0x7f;
    uint32_t subch = (off >> 13) & 7;
    int      no_cache = 0, reason = -1;

    if (!(PF(C1_PUSH0) & 1))
        no_cache = 1;
    if (chid != (PF(C1_PUSH1) & 0x7f)) {
        if (!(PF(PFIFO_CACHES) & 1) || (PF(C1_GET) != PF(C1_PUT)))
            no_cache = 1;
        else if (PF(C1_PUSH0) & 1)
            nv1_chsw(nv1, chid);
    }
    if (mthd == 0x10)
        reason = RO_ILLEGAL_ACCESS;
    else if (mthd > 0 && mthd < 0x100)
        reason = RO_RESERVED;
    else if (no_cache)
        reason = RO_NO_CACHE;
    else if ((PF(PFIFO_RUNOUT_GET) & ramro_mask(nv1)) != (PF(PFIFO_RUNOUT_PUT) & ramro_mask(nv1)))
        reason = RO_CACHE_RAN_OUT;
    else if (!c1_free(nv1))
        reason = RO_FREE_OVERRUN;
    if (reason >= 0) {
        nv1_runout(nv1, off, val, reason, 0);
        return;
    }

    uint32_t slot      = c1_slot(PF(C1_PUT));
    PF(C1_ADDR(slot))  = (subch << 13) | mthd;
    PF(C1_DATA(slot))  = val;
    PF(C1_PUT)         = c1_next(PF(C1_PUT));
    nv1_pull(nv1);
}

/* RAMHT (XFree86's nv1setup.c): 256 rows of 2 << PRAM size entries, each
   {handle, context}; the row is the handle's bytes XORed, XOR the channel. */
static int
nv1_ramht_find(nv1_t *nv1, uint32_t handle, uint32_t chid, uint32_t *ctx)
{
    uint32_t cols = nv1_ramht_size(nv1) / (256 * 8);
    uint32_t row  = ((handle ^ (handle >> 8) ^ (handle >> 16) ^ (handle >> 24)) & 0xff) ^ (chid & 0x7f);
    for (uint32_t c = 0; c < cols; c++) {
        uint32_t e = (row * cols + c) * 2;
        if (e + 1 >= sizeof(nv1->r_ramht) / 4)
            break;
        if (nv1->r_ramht[e] == handle) {
            *ctx = nv1->r_ramht[e + 1];
            return 1;
        }
    }
    return 0;
}

static int
nv1_hw_class(uint32_t ctx)
{
    uint32_t dev = (ctx >> 16) & 0x7f;
    switch (dev) {
        case 0x41 ... 0x46:
        case 0x48 ... 0x4e:
        case 0x50 ... 0x54:
        case 0x5d:
        case 0x5e:
            return dev - 0x40;
        default:
            return -1;
    }
}

static int  nv1_pgraph_submit(nv1_t *nv1, uint32_t ctx, uint32_t chid, uint32_t subch, uint32_t mthd, uint32_t data);

/* One cache's puller step: 1 if it took the entry, 0 if it stopped. */
static int
nv1_pull_one(nv1_t *nv1, int cache1)
{
    uint32_t pull0 = cache1 ? C1_PULL0 : C0_PULL0;
    uint32_t addr, data, chid, subch, mthd, ctx;

    if (!(PF(pull0) & PULL0_ACCESS))
        return 0;
    if (cache1) {
        if (PF(C1_PUT) == PF(C1_GET))
            return 0;
        uint32_t slot = c1_slot(PF(C1_GET));
        addr          = PF(C1_ADDR(slot));
        data          = PF(C1_DATA(slot));
        chid          = PF(C1_PUSH1) & 0x7f;
    } else {
        if (((PF(C0_PUT) ^ PF(C0_GET)) & 4) == 0)
            return 0;
        addr = PF(C0_ADDR);
        data = PF(C0_DATA);
        chid = PF(C0_PUSH1) & 0x7f;
    }
    subch = (addr >> 13) & 7;
    mthd  = addr & 0x1ffc;

    if (!mthd) {
        if (!nv1_ramht_find(nv1, data, chid, &ctx)) {
            nv1_eng_log(nv1, "NV1: hash miss %08X chid %d subch %d\n", data, chid, subch);
            PF(pull0) = (PF(pull0) & ~PULL0_ACCESS) | PULL0_HASH_FAILED;
            /* NVRM takes the subchannel from PULL1 (it then writes that
               subchannel's CTX and PULL1 itself). */
            PF(cache1 ? C1_PULL1 : C0_PULL1) = (PF(cache1 ? C1_PULL1 : C0_PULL1) & ~7u) | subch;
            nv1_raise(nv1, PFIFO_INTR, PFIFO_INTR_CACHE_ERROR);
            return 0;
        }
        if (cache1) {
            PF(C1_CTX(subch)) = ctx;
            PF(C1_PULL1)      = (PF(C1_PULL1) & 0x10) | subch | 0x100;
            PF(C1_GET)        = c1_next(PF(C1_GET));
        } else {
            PF(C0_CTX)   = ctx;
            PF(C0_PULL1) = 0x100;
            PF(C0_GET)   = PF(C0_PUT);
        }
        PF(pull0) &= ~(PULL0_HASH_FAILED | PULL0_DEVICE_SW);
        return 1;
    }

    ctx = cache1 ? PF(C1_CTX(subch)) : PF(C0_CTX);
    if (nv1_hw_class(ctx) < 0) {
        /* A software object: NVRM handles the method from the cache. */
        PF(pull0) = (PF(pull0) & ~PULL0_ACCESS) | PULL0_DEVICE_SW;
        PF(cache1 ? C1_PULL1 : C0_PULL1) = (PF(cache1 ? C1_PULL1 : C0_PULL1) & ~7u) | subch;
        nv1_raise(nv1, PFIFO_INTR, PFIFO_INTR_CACHE_ERROR);
        return 0;
    }
    PF(pull0) &= ~(PULL0_HASH_FAILED | PULL0_DEVICE_SW);
    if (!(PG(PGRAPH_ACCESS) & 1))
        return 0; /* PGRAPH not taking methods: wait */
    if (!nv1_pgraph_submit(nv1, ctx, chid, subch, mthd, data))
        return 0; /* trapped (context switch): the entry stays */
    if (cache1) {
        PF(C1_PULL1) = (PF(C1_PULL1) & 0x10) | subch;
        PF(C1_GET)   = c1_next(PF(C1_GET));
    } else
        PF(C0_GET) = PF(C0_PUT);
    return 1;
}

static void
nv1_pull(nv1_t *nv1)
{
    int n = 0;
    while (nv1_pull_one(nv1, 0) && ++n < 64)
        ;
    n = 0;
    while (nv1_pull_one(nv1, 1) && ++n < 64)
        ;
}

int
nv1_pfifo_read(nv1_t *nv1, uint32_t addr, uint32_t *val)
{
    uint32_t put, get;
    switch (addr) {
        case C1_STATUS:
            put  = PF(C1_PUT);
            get  = PF(C1_GET);
            *val = (put == get) ? 0x10 : ((c1_next(put) == get) ? 0x100 : 0);
            return 1;
        case C0_STATUS:
            *val = ((PF(C0_PUT) ^ PF(C0_GET)) & 4) ? 0x100 : 0x10;
            return 1;
        case PFIFO_RUNOUT_STATUS:
            put  = PF(PFIFO_RUNOUT_PUT) & ramro_mask(nv1);
            get  = PF(PFIFO_RUNOUT_GET) & ramro_mask(nv1);
            *val = (put == get) ? 0x10 : (0x01 | ((((put + 8) & ramro_mask(nv1)) == get) ? 0x100 : 0));
            return 1;
        case PFIFO_DEVICE:
            {
                uint32_t cc = PG(PGRAPH_CTX_CONTROL);
                int      sa = (cc >> 28 & 1) && (!(cc >> 16 & 1) || !(cc & 0x01000100));
                *val        = ((PG(PGRAPH_CTX_SWITCH) >> 16) & 0x7f) | (sa << 24) | ((PG(PGRAPH_ACCESS) & 1) << 28);
                return 1;
            }
        default:
            return 0;
    }
}

int
nv1_pfifo_write(nv1_t *nv1, uint32_t addr, uint32_t val)
{
    switch (addr) {
        case C1_STATUS:
        case C0_STATUS:
        case PFIFO_RUNOUT_STATUS:
        case PFIFO_DEVICE:
            return 1;
        default:
            break;
    }
    PF(addr) = val;
    switch (addr) {
        case C1_PULL0:
        case C1_GET:
        case C1_PUT:
        case C0_PULL0:
        case C0_PUT:
        case C0_GET:
        case PFIFO_CACHES:
            nv1_pull(nv1);
            break;
        default:
            break;
    }
    return 1;
}

/* ------------------------------------------------------------------------ */
/* PGRAPH per-pixel stage (envytools nvhw/pgraph.c, NV1 paths)              */
/* ------------------------------------------------------------------------ */

enum { MODE_Y8, MODE_RGB5, MODE_RGB10, MODE_Y16 };

typedef struct {
    uint32_t r, g, b, a;
    uint8_t  i;
    int      mode;
} nv1_color_t;

static inline uint32_t
extr(uint32_t v, int pos, int len)
{
    return (v >> pos) & ((len >= 32) ? 0xffffffffu : ((1u << len) - 1));
}

static uint32_t
opts(nv1_t *nv1)
{
    return PG(PGRAPH_CTX_SWITCH) & 0xffff;
}

static nv1_color_t
nv1_expand_color(nv1_t *nv1, uint32_t color)
{
    uint32_t    o   = opts(nv1);
    int         fmt = extr(o, 9, 4) % 5;
    int         rep = extr(PG(PGRAPH_CANVAS_CFG), 20, 1);
    nv1_color_t c;
    switch (fmt) {
        case 0:
            {
                int f  = rep ? 0x21 : 0x20;
                c.a    = extr(color, 15, 1) * 0xff;
                c.r    = extr(color, 10, 5) * f;
                c.g    = extr(color, 5, 5) * f;
                c.b    = extr(color, 0, 5) * f;
                c.mode = MODE_RGB5;
                break;
            }
        default:
        case 1:
            {
                int f  = rep ? 0x101 : 0x100;
                c.a    = extr(color, 24, 8);
                c.r    = extr(color, 16, 8) * f >> 6;
                c.g    = extr(color, 8, 8) * f >> 6;
                c.b    = extr(color, 0, 8) * f >> 6;
                c.mode = MODE_RGB10;
                break;
            }
        case 2:
            c.a    = extr(color, 30, 2) * 0x55;
            c.r    = extr(color, 20, 10);
            c.g    = extr(color, 10, 10);
            c.b    = extr(color, 0, 10);
            c.mode = MODE_RGB10;
            break;
        case 3:
            {
                int f  = rep ? 0x101 : 0x100;
                c.a    = extr(color, 8, 8);
                c.r = c.g = c.b = extr(color, 0, 8) * f >> 6;
                c.mode = MODE_Y8;
                break;
            }
        case 4:
            c.a    = extr(color, 16, 16) >> 8;
            c.r = c.g = c.b = extr(color, 0, 16) >> 6;
            c.mode = MODE_Y16;
            break;
    }
    c.i = color & 0xff;
    if (!extr(o, 13, 1))
        c.a = 0xff;
    return c;
}

static uint32_t
to_a1r10g10b10(nv1_color_t c)
{
    return (!!c.a) << 30 | c.r << 20 | c.g << 10 | c.b;
}

static int
nv1_cpp(nv1_t *nv1)
{
    switch (extr(nv1->r_pfb[0x200 >> 2], 8, 2)) {
        case 2:
            return 2;
        case 3:
            return 4;
        default:
            return 1;
    }
}

static int
nv1_canvas_width(nv1_t *nv1)
{
    static const int w[8] = { 576, 640, 800, 1024, 1152, 1280, 1600, 1856 };
    return w[extr(nv1->r_pfb[0x200 >> 2], 4, 3)];
}

static uint32_t
nv1_pixel_addr(nv1_t *nv1, int x, int y, int buf)
{
    uint32_t addr = (y * nv1_canvas_width(nv1) + x) * nv1_cpp(nv1);
    uint32_t mem  = nv1->vram_size;
    if (extr(nv1->r_pfb[0x200 >> 2], 12, 1)) {
        addr &= mem / 2 - 1;
        addr += (buf & 1) * mem / 2;
    } else
        addr &= mem - 1;
    return addr;
}

static uint32_t
fb_read(nv1_t *nv1, uint32_t a)
{
    uint8_t *v = nv1->svga.vram;
    switch (nv1_cpp(nv1)) {
        case 1:
            return v[a];
        case 2:
            return v[a] | (v[a + 1] << 8);
        default:
            return v[a] | (v[a + 1] << 8) | (v[a + 2] << 16) | ((uint32_t) v[a + 3] << 24);
    }
}

static void
fb_write(nv1_t *nv1, uint32_t a, uint32_t p)
{
    uint8_t *v = nv1->svga.vram;
    switch (nv1_cpp(nv1)) {
        case 1:
            v[a] = p;
            break;
        case 2:
            v[a]     = p;
            v[a + 1] = p >> 8;
            break;
        default:
            v[a]     = p;
            v[a + 1] = p >> 8;
            v[a + 2] = p >> 16;
            v[a + 3] = p >> 24;
            break;
    }
    nv1->svga.changedvram[a >> 12] = nv1->svga.monitor->mon_changeframecount;
}

static int
dither_10to5(int val, int x, int y, int isg)
{
    static const int tab1[4][4] = {
        { 0, 1, 1, 0 },
        { 0, 0, 1, 0 },
        { 0, 0, 1, 1 },
        { 1, 1, 1, 1 },
    };
    int step = extr(val, 2, 3);
    val >>= 5;
    int w  = (x ^ y) >> 1 & 1;
    int z  = tab1[y >> 2 & 3][x >> 2 & 3] ^ isg;
    if (step & 1)
        z ^= w;
    int tx = x & 1, ty = y & 1, d;
    switch (step) {
        case 1:
            d = !tx && !ty && z;
            break;
        case 2:
            d = !(tx ^ ty) && (tx ^ z);
            break;
        case 3:
            d = !(tx ^ ty) && (!tx || z);
            break;
        case 4:
            d = !(tx ^ ty);
            break;
        case 5:
            d = !(tx ^ ty) || (tx && !ty && z);
            break;
        case 6:
            d = !(tx ^ ty) || (ty ^ z);
            break;
        case 7:
            d = tx || !ty || z;
            break;
        default:
            d = 0;
            break;
    }
    if (val < 0x1f)
        val += d;
    return val;
}

static uint32_t
state_downconvert(int mode, uint32_t val)
{
    if (mode == MODE_Y8)
        return extr(val, 2, 8);
    if (mode == MODE_RGB5 || mode == MODE_Y16)
        return extr(val, 25, 5) << 10 | extr(val, 15, 5) << 5 | extr(val, 5, 5);
    return extr(val, 0, 30);
}

static void
pattern_pixel(nv1_t *nv1, int x, int y, int mode, uint32_t *pat, uint8_t *pa)
{
    int bidx;
    switch (PG(PGRAPH_PAT_SHAPE) & 3) {
        case 0:
            bidx = (x & 7) | (y & 7) << 3;
            break;
        case 1:
            bidx = x & 0x3f;
            break;
        case 2:
            bidx = y & 0x3f;
            break;
        default:
            bidx = (y & 0x3f) | (x & 0x3c);
            break;
    }
    int bit = extr(PG(PGRAPH_PAT_BITMAP(bidx >> 5)), bidx & 0x1f, 1);
    *pat    = state_downconvert(mode, PG(PGRAPH_PAT_RGB(bit)));
    *pa     = PG(PGRAPH_PAT_A(bit)) & 0xff;
}

static uint8_t
xlat_rop(int op, uint8_t rop)
{
    int     sw[3];
    uint8_t res = 0;
    if (op == 0x17)
        return 0xcc;
    if (op < 8) {
        sw[0] = op & 1, sw[1] = op >> 1 & 1, sw[2] = op >> 2 & 1;
    } else if (op < 0x10) {
        sw[0] = (op & 1) + 1, sw[1] = (op >> 1 & 1) + 1, sw[2] = (op >> 2 & 1) + 1;
    } else {
        static const int t[6][3] = { { 0, 1, 2 }, { 1, 0, 2 }, { 0, 2, 1 }, { 2, 0, 1 }, { 1, 2, 0 }, { 2, 1, 0 } };
        int              k       = (op >= 0x10 && op <= 0x15) ? op - 0x10 : 0;
        sw[0] = t[k][0], sw[1] = t[k][1], sw[2] = t[k][2];
    }
    if (op == 0) {
        if (rop & 0x01)
            res |= 0x11;
        if (rop & 0x16)
            res |= 0x44;
        if (rop & 0x68)
            res |= 0x22;
        if (rop & 0x80)
            res |= 0x88;
    } else if (op == 0xf) {
        if (rop & 0x01)
            res |= 0x03;
        if (rop & 0x16)
            res |= 0x0c;
        if (rop & 0x68)
            res |= 0x30;
        if (rop & 0x80)
            res |= 0xc0;
    } else {
        for (int i = 0; i < 8; i++) {
            int s = (i >> sw[2] & 1) << 2 | (i >> sw[1] & 1) << 1 | (i >> sw[0] & 1);
            if (rop >> s & 1)
                res |= 1 << i;
        }
    }
    return res;
}

/* ROP3 bit by bit, done 32 bits at once: each result bit is the ROP's bit
   indexed by P S D. */
static uint32_t
do_rop(uint8_t rop, uint32_t d, uint32_t s, uint32_t p)
{
    uint32_t res = 0;
    for (int i = 0; i < 8; i++) {
        if (!(rop >> i & 1))
            continue;
        uint32_t m = ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
        res |= m;
    }
    return res;
}

static uint32_t
blend_factor(uint32_t alpha, uint32_t beta)
{
    if (beta == 0xff)
        return alpha;
    if (alpha == 0xff)
        return beta;
    return ((alpha >> 4) * beta) >> 4;
}

static uint32_t
do_blend(uint8_t f, uint32_t dst, uint32_t src)
{
    if (f == 0xff)
        return src;
    if (!f)
        return dst;
#define B1(sh) ((((extr(dst, sh, 10) >> 2) * (0xff - f) + (extr(src, sh, 10) >> 2) * f) >> 6) & 0x3ff)
    return B1(20) << 20 | B1(10) << 10 | B1(0);
#undef B1
}

static uint32_t
up5(int rep, uint32_t p)
{
    int f = rep ? 0x21 : 0x20;
    return (extr(p, 10, 5) * f) << 20 | (extr(p, 5, 5) * f) << 10 | (extr(p, 0, 5) * f);
}

/* One pixel through the ROP stage (nv01_pgraph_rop()); returns the new
   framebuffer value, or the old one if discarded. */
static uint32_t
nv1_rop(nv1_t *nv1, int x, int y, uint32_t pixel, nv1_color_t s)
{
    uint32_t cc     = PG(PGRAPH_CANVAS_CFG);
    int      bypass = cc & 1, expand_y8 = extr(cc, 12, 1), dither = extr(cc, 16, 1), rep = extr(cc, 20, 1);
    int      cpp    = nv1_cpp(nv1);
    uint32_t o      = opts(nv1);
    int      op     = o & 0x1f;
    int      blend  = op >= 0x18;
    int      mode;
    uint32_t mask, src, dst, res, pat;
    uint8_t  pa;

    if (cpp == 1 || (s.mode == MODE_Y8 && !expand_y8 && !blend))
        mode = MODE_Y8;
    else if (s.mode == MODE_RGB5 && cpp == 2)
        mode = MODE_RGB5;
    else if (cpp == 2 && blend && !dither)
        mode = MODE_RGB5;
    else
        mode = MODE_RGB10;

    if (mode == MODE_Y8) {
        mask = 0xff;
        src  = s.i;
        dst  = pixel & mask;
    } else if (mode == MODE_RGB5) {
        mask = 0x7fff;
        src  = extr(s.r, 5, 5) << 10 | extr(s.g, 5, 5) << 5 | extr(s.b, 5, 5);
        dst  = pixel & mask;
    } else {
        mask = 0x3fffffff;
        src  = s.r << 20 | s.g << 10 | s.b;
        dst  = (cpp == 2) ? up5(rep, pixel) : (pixel & mask);
    }
    if (!s.a)
        return pixel;
    pattern_pixel(nv1, x, y, mode, &pat, &pa);
    if (((op >= 9 && op < 0x16) || op >= 0x1b) && !pa)
        return pixel;
    if (!blend) {
        uint8_t rop = xlat_rop(op, PG(PGRAPH_ROP) & 0xff);
        if (rop == 0xaa && extr(PG(PGRAPH_DEBUG_A), 20, 1) && !(o & 0x40))
            return pixel;
        res = do_rop(rop, dst, src, pat) & mask;
        if (extr(o, 5, 1)) {
            uint32_t chr = state_downconvert(mode, PG(PGRAPH_CHROMA));
            if (chr == res && extr(PG(PGRAPH_CHROMA), 30, 1))
                return pixel;
        }
        if (extr(o, 6, 1)) {
            uint32_t pm = state_downconvert(mode, PG(PGRAPH_PLANE));
            if (!extr(PG(PGRAPH_PLANE), 30, 1) && extr(PG(PGRAPH_DEBUG_A), 28, 1))
                return pixel;
            res = (pm & res) | (~pm & dst);
        }
    } else {
        uint8_t  beta = extr(PG(PGRAPH_BETA), 23, 8);
        uint8_t  f;
        uint32_t other;
        switch (op) {
            case 0x18:
                f     = (s.a == 0xff) ? 0xff : (s.a >> 4) * (s.a >> 4);
                other = dst;
                break;
            case 0x19:
                if (!beta)
                    return pixel;
                f     = blend_factor(s.a, beta);
                other = dst;
                break;
            case 0x1a:
                if (beta == 0xff)
                    return pixel;
                f     = blend_factor(s.a, 0xff - beta);
                other = dst;
                break;
            case 0x1b:
                f     = beta;
                other = pat;
                break;
            default:
                f     = 0xff - beta;
                other = pat;
                break;
        }
        if (mode == MODE_RGB5) {
            src   = extr(src, 10, 5) << 25 | extr(src, 5, 5) << 15 | extr(src, 0, 5) << 5;
            other = extr(other, 10, 5) << 25 | extr(other, 5, 5) << 15 | extr(other, 0, 5) << 5;
        }
        res = do_blend(f, other, src);
    }
    if (cpp == 2 && (mode == MODE_RGB10 || blend)) {
        if (dither)
            res = dither_10to5(extr(res, 22, 8) << 2, x, y, 0) << 10 | dither_10to5(extr(res, 12, 8) << 2, x, y, 1) << 5
                | dither_10to5(extr(res, 2, 8) << 2, x, y, 0);
        else
            res = extr(res, 25, 5) << 10 | extr(res, 15, 5) << 5 | extr(res, 5, 5);
    }
    if (cpp == 2)
        return bypass << 15 | res;
    if (cpp == 4)
        return (uint32_t) bypass << 31 | res;
    return res;
}

static int
cliprect_pass(nv1_t *nv1, int buf, int x, int y)
{
    uint32_t cfg = PG(PGRAPH_CLIPRECT_CFG);
    int      n   = cfg & 3, cov = 0;
    if (buf == 1 && extr(PG(PGRAPH_CANVAS_CFG), 4, 1))
        return 1;
    if (!n)
        return 1;
    for (int i = 0; i < ((n >= 2) ? 2 : 1); i++) {
        uint32_t mn = PG(PGRAPH_CLIPRECT_MIN(i)), mx = PG(PGRAPH_CLIPRECT_MAX(i));
        if (x >= (int) extr(mn, 0, 12) && y >= (int) extr(mn, 16, 12) && x < (int) extr(mx, 0, 12) && y < (int) extr(mx, 16, 12))
            cov = 1;
    }
    return (cfg & 0x10) ? !cov : cov;
}

/* The clip bounds a pixel must be in (absolute; max exclusive). */
static void
clip_bounds(nv1_t *nv1, int *x0, int *y0, int *x1, int *y1)
{
    uint32_t mn = PG(PGRAPH_CANVAS_MIN), mx = PG(PGRAPH_CANVAS_MAX);
    *x0 = (int16_t) (mn & 0xffff);
    *y0 = (int16_t) (mn >> 16);
    *x1 = (int) extr(mx, 0, 12) + 1;
    *y1 = (int) extr(mx, 16, 12) + 1;
    if (opts(nv1) & 0x80) {
        int ux0 = (int32_t) (PG(PGRAPH_UCLIP_XMIN) << 14) >> 14, ux1 = (int32_t) (PG(PGRAPH_UCLIP_XMAX) << 14) >> 14;
        int uy0 = (int32_t) (PG(PGRAPH_UCLIP_YMIN) << 14) >> 14, uy1 = (int32_t) (PG(PGRAPH_UCLIP_YMAX) << 14) >> 14;
        if (ux0 > *x0)
            *x0 = ux0;
        if (uy0 > *y0)
            *y0 = uy0;
        if (ux1 < *x1)
            *x1 = ux1;
        if (uy1 < *y1)
            *y1 = uy1;
    }
    if (*x0 < 0)
        *x0 = 0;
    if (*y0 < 0)
        *y0 = 0;
    if (*x1 > 0x1000)
        *x1 = 0x1000;
    if (*y1 > 0x1000)
        *y1 = 0x1000;
}

/* Draw one pixel (absolute coordinates) of source colour s, to the buffers
   the object selects. */
static void
nv1_put(nv1_t *nv1, int x, int y, nv1_color_t s)
{
    int cfg = extr(opts(nv1), 9, 4);
    int db  = extr(nv1->r_pfb[0x200 >> 2], 12, 1);
    int bufs;
    if (!db)
        bufs = 1;
    else if (cfg == 15)
        return;
    else
        bufs = (cfg >= 10) ? 3 : ((cfg >= 5) ? 2 : 1);
    for (int b = 0; b < 2; b++) {
        if (!(bufs >> b & 1))
            continue;
        if (!cliprect_pass(nv1, b, x, y))
            continue;
        uint32_t a = nv1_pixel_addr(nv1, x, y, b);
        uint32_t p = fb_read(nv1, a);
        uint32_t r = nv1_rop(nv1, x, y, p, s);
        if (r != p)
            fb_write(nv1, a, r);
    }
}

/* ------------------------------------------------------------------------ */
/* The GPU lane's batch                                                     */
/* ------------------------------------------------------------------------ */

/* With the "Draw 3D on the host GPU" option the triangles (TRI) and the
   texel cells of TEXLIN/TEXQUAD are not drawn pixel by pixel as their
   methods arrive: their coverage is found as now (nv1_triangle(),
   nv1_texel(), in doubles) and the pixels go into a batch as spans, each
   with its primitive's colour and the PGRAPH state nv1_put() reads. A flush
   draws the batch on the host GPU (nv1_gpu.c: the per-pixel stage ported
   to a compute kernel), or on the CPU by replaying the spans through
   nv1_put() with that state put back -- the same calls in the same order
   as drawing them at once. Everything else (RECT, LINE, BLIT, IFC, BITMAP,
   IFM, ITM) flushes first and draws on the CPU, and so does every VRAM
   access from outside the engine that meets the batch's rows
   (nv1_batch_touch()), a mode change and every vertical sync.

   The kernel gives each pixel to one invocation, so a batch may not have
   two pixels on one VRAM address: all its states share one PFB layout (a
   new one flushes first), and a pixel past its canvas row or VRAM (they
   wrap: nv1_pixel_addr()) leaves the whole batch to the CPU.
   NV1_GPU_VERIFY=1 draws every GPU batch on the CPU too, from the same
   VRAM, and logs any byte that differs (the CPU's are kept). */
/* Which path draws a batch. A GPU batch is a round trip (upload, kernel, wait,
   download) costing tens of microseconds whatever its size, and NASCAR's batches
   are mostly small: there the CPU's replay is several times quicker. So each
   batch goes where batches of its size (log2 of its pixel count) have been
   cheaper, as measured on this host: both paths are timed, the first few batches
   of a size class try each, and later the slower path gets a batch now and then
   (nv1_path_retry()) so the times follow the host. Both paths write the same
   bytes. */
#define NV1_PATH_BUCKETS 24
#define NV1_PATH_RETRY   64
typedef struct {
    double   us[2]; /* average host time: [0] CPU, [1] GPU */
    uint32_t n[2];
    uint32_t since;
    uint64_t chose[2];
} nv1_path_t;

typedef struct nv1_batch_t {
    struct nv1_gpu_t *gpu;
    nv1_gpu_state_t  *st;
    nv1_gpu_prim_t   *pr;
    nv1_gpu_span_t   *sp;
    int               nst, npr, nsp;
    int               open; /* a primitive is being batched: cur_prim */
    int               cur_prim;
    nv1_color_t       cur_c;
    uint32_t          cfg0; /* the batch's PFB layout */
    int               serial; /* its pixels alias: drawn on the CPU */
    int               ylo, yhi;
    int               verify;
    uint8_t          *vbuf;
    uint64_t          flushes, gpu_flushes, cpu_flushes, alias, v_bad;
    int               logs;
    uint32_t          npx;  /* pixels in the batch */
    int               path; /* NV1_GPU_PATH: 0 auto, 1 always the GPU, 2 always the CPU */
    nv1_path_t        pb[NV1_PATH_BUCKETS];
    uint64_t          auto_cpu;
} nv1_batch_t;

static void
nv1_batch_state(nv1_t *nv1, nv1_gpu_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->opts       = PG(PGRAPH_CTX_SWITCH);
    s->cfg0       = nv1->r_pfb[0x200 >> 2];
    s->canvas_cfg = PG(PGRAPH_CANVAS_CFG);
    s->pat_shape  = PG(PGRAPH_PAT_SHAPE);
    for (int i = 0; i < 2; i++) {
        s->pat_bitmap[i] = PG(PGRAPH_PAT_BITMAP(i));
        s->pat_rgb[i]    = PG(PGRAPH_PAT_RGB(i));
        s->pat_a[i]      = PG(PGRAPH_PAT_A(i));
        s->clip_min[i]   = PG(PGRAPH_CLIPRECT_MIN(i));
        s->clip_max[i]   = PG(PGRAPH_CLIPRECT_MAX(i));
    }
    s->rop       = PG(PGRAPH_ROP);
    s->rop8      = xlat_rop(opts(nv1) & 0x1f, PG(PGRAPH_ROP) & 0xff);
    s->debug_a   = PG(PGRAPH_DEBUG_A);
    s->chroma    = PG(PGRAPH_CHROMA);
    s->plane     = PG(PGRAPH_PLANE);
    s->clip_cfg  = PG(PGRAPH_CLIPRECT_CFG);
    s->vram_size = nv1->vram_size;
}

/* The registers nv1_put() reads, from a state record (and back) */
static void
nv1_batch_apply(nv1_t *nv1, const nv1_gpu_state_t *s)
{
    PG(PGRAPH_CTX_SWITCH)     = s->opts;
    nv1->r_pfb[0x200 >> 2]    = s->cfg0;
    PG(PGRAPH_CANVAS_CFG)     = s->canvas_cfg;
    PG(PGRAPH_PAT_SHAPE)      = s->pat_shape;
    for (int i = 0; i < 2; i++) {
        PG(PGRAPH_PAT_BITMAP(i))  = s->pat_bitmap[i];
        PG(PGRAPH_PAT_RGB(i))     = s->pat_rgb[i];
        PG(PGRAPH_PAT_A(i))       = s->pat_a[i];
        PG(PGRAPH_CLIPRECT_MIN(i)) = s->clip_min[i];
        PG(PGRAPH_CLIPRECT_MAX(i)) = s->clip_max[i];
    }
    PG(PGRAPH_ROP)          = s->rop;
    PG(PGRAPH_DEBUG_A)      = s->debug_a;
    PG(PGRAPH_CHROMA)       = s->chroma;
    PG(PGRAPH_PLANE)        = s->plane;
    PG(PGRAPH_CLIPRECT_CFG) = s->clip_cfg;
}

/* The VRAM bytes the batch can reach: its rows in each buffer. */
static int
nv1_batch_ranges(nv1_t *nv1, const nv1_batch_t *b, uint32_t *lo, uint32_t *hi)
{
    static const int w[8] = { 576, 640, 800, 1024, 1152, 1280, 1600, 1856 };
    int      cpp  = (extr(b->cfg0, 8, 2) == 2) ? 2 : ((extr(b->cfg0, 8, 2) == 3) ? 4 : 1);
    uint32_t rowb = (uint32_t) w[extr(b->cfg0, 4, 3)] * cpp;
    int      db   = extr(b->cfg0, 12, 1);
    uint32_t lim  = db ? nv1->vram_size / 2 : nv1->vram_size;
    uint32_t a = (uint32_t) b->ylo * rowb, e = (uint32_t) (b->yhi + 1) * rowb;
    if (e > lim)
        e = lim;
    if (a >= e)
        return 0;
    lo[0] = a;
    hi[0] = e;
    if (!db)
        return 1;
    lo[1] = a + lim;
    hi[1] = e + lim;
    return 2;
}

/* The spans through nv1_put(), in order, each with its state. */
static void
nv1_batch_replay(nv1_t *nv1, nv1_batch_t *b)
{
    nv1_gpu_state_t save;
    uint32_t        beta = PG(PGRAPH_BETA);
    int             cur  = -1;
    nv1_batch_state(nv1, &save);
    for (int i = 0; i < b->nsp; i++) {
        const nv1_gpu_span_t *sp = &b->sp[i];
        const nv1_gpu_prim_t *p  = &b->pr[sp->prim];
        nv1_color_t           c;
        if ((int) p->state != cur) {
            cur = p->state;
            nv1_batch_apply(nv1, &b->st[cur]);
        }
        PG(PGRAPH_BETA) = p->beta;
        c.r = p->r, c.g = p->g, c.b = p->b, c.a = p->a, c.i = p->i, c.mode = p->mode;
        for (int x = sp->x0; x < sp->x1; x++)
            nv1_put(nv1, x, sp->y, c);
    }
    nv1_batch_apply(nv1, &save);
    PG(PGRAPH_BETA) = beta;
}

static int
nv1_path_bucket(uint32_t npx)
{
    int k = 0;
    while ((npx >>= 1) && (k < NV1_PATH_BUCKETS - 1))
        k++;
    return k;
}

static uint32_t
nv1_path_retry(const nv1_path_t *pt, int fast)
{
    double r = (pt->us[fast] > 0.0) ? (100.0 * pt->us[!fast] / pt->us[fast]) : NV1_PATH_RETRY;

    if (r < NV1_PATH_RETRY)
        return NV1_PATH_RETRY;
    return (r > 1048576.0) ? 1048576 : (uint32_t) r;
}

/* 1: draw this batch on the GPU */
static int
nv1_path_gpu(nv1_batch_t *b, int k)
{
    nv1_path_t *pt = &b->pb[k];
    int         fast;

    if (b->path)
        return b->path == 1;
    for (int p = 1; p >= 0; p--)
        if (pt->n[p] < 4)
            return p;
    fast = pt->us[1] < pt->us[0];
    /* Retry the slower path about once per 100 times its extra cost, so
       keeping the times current costs about 1%: a lone GPU batch took ~1 ms
       against 5-40 us on the CPU at NASCAR's sizes, and a retry every 64th
       batch had cost 6% of the run. */
    if (++pt->since >= nv1_path_retry(pt, fast)) {
        pt->since = 0;
        return !fast;
    }
    return fast;
}

static void
nv1_path_record(nv1_batch_t *b, int k, int gpu, uint64_t us)
{
    nv1_path_t *pt = &b->pb[k];

    if (pt->n[gpu] < 4)
        pt->us[gpu] = (pt->us[gpu] * pt->n[gpu] + (double) us) / (pt->n[gpu] + 1);
    else
        pt->us[gpu] = pt->us[gpu] * 0.875 + (double) us * 0.125;
    if (pt->n[gpu] < 0xffffffffu)
        pt->n[gpu]++;
    pt->chose[gpu]++;
}

static void
nv1_batch_reset(nv1_batch_t *b)
{
    b->npx = 0;
    b->nst = b->npr = b->nsp = 0;
    b->open = b->serial = 0;
    b->ylo = 0x7fffffff;
    b->yhi = -1;
}

void
nv1_batch_flush(nv1_t *nv1)
{
    nv1_batch_t *b = nv1->batch;
    uint32_t     lo[2], hi[2];
    int          nr, k, why = -1, ok = 0;
    uint64_t     t0;

    if (!b)
        return;
    if (!b->nsp) {
        nv1_batch_reset(b);
        return;
    }
    b->flushes++;
    nr = nv1_batch_ranges(nv1, b, lo, hi);
    k  = nv1_path_bucket(b->npx);
    if (b->gpu && nr && !b->serial && !nv1_path_gpu(b, k)) {
        /* cheaper on the CPU at this size */
        t0 = nv_gpu_now_us();
        nv1_batch_replay(nv1, b);
        nv1_path_record(b, k, 0, nv_gpu_now_us() - t0);
        b->auto_cpu++;
        b->cpu_flushes++;
        nv1_batch_reset(b);
        return;
    }
    if (b->gpu && nr && !b->serial) {
        t0 = nv_gpu_now_us();
        ok = nv1_gpu_draw(b->gpu, b->st, b->nst, b->pr, b->npr, b->sp, b->nsp, nv1->svga.vram,
                          b->verify ? b->vbuf : nv1->svga.vram, lo, hi, nr, &why);
        if (ok && b->verify) {
            uint64_t bad = 0;
            uint32_t first = 0;
            nv1_batch_replay(nv1, b);
            for (int r = 0; r < nr; r++)
                for (uint32_t a = lo[r]; a < hi[r]; a++)
                    if (b->vbuf[a] != nv1->svga.vram[a]) {
                        if (!bad)
                            first = a;
                        bad++;
                    }
            if (bad) {
                b->v_bad++;
                pclog("NV1 GPU verify: flush %llu: %llu bytes differ (first at %06X: GPU %02X, CPU %02X), %d spans, %d prims\n",
                      (unsigned long long) b->flushes, (unsigned long long) bad, first, b->vbuf[first], nv1->svga.vram[first],
                      b->nsp, b->npr);
            } else if (!(b->gpu_flushes % 1000))
                pclog("NV1 GPU verify: %llu GPU flushes compared, %llu differed\n", (unsigned long long) b->gpu_flushes + 1,
                      (unsigned long long) b->v_bad);
        } else if (ok) {
            for (int r = 0; r < nr; r++)
                for (uint32_t pg = lo[r] >> 12; pg <= ((hi[r] - 1) >> 12); pg++)
                    nv1->svga.changedvram[pg] = nv1->svga.monitor->mon_changeframecount;
            nv1_path_record(b, k, 1, nv_gpu_now_us() - t0);
        }
    }
    if (ok)
        b->gpu_flushes++;
    else {
        if (b->gpu) {
            if (b->serial)
                b->alias++;
            if (b->logs < 20) {
                b->logs++;
                pclog("NV1 GPU: batch of %d spans drawn on the CPU: %s\n", b->nsp,
                      b->serial ? "its pixels alias (past the canvas row or VRAM)" : (!nr ? "no rows" : "the GPU could not draw it"));
            }
        }
        b->cpu_flushes++;
        nv1_batch_replay(nv1, b);
    }
    nv1_batch_reset(b);
}

/* A primitive of colour c starts: its state and colour recorded. */
static void
nv1_batch_begin(nv1_t *nv1, nv1_color_t c)
{
    nv1_batch_t    *b = nv1->batch;
    nv1_gpu_state_t s;

    nv1_batch_state(nv1, &s);
    if ((b->nsp && (s.cfg0 != b->cfg0)) || (b->npr >= NV1_GPU_PRIMS))
        nv1_batch_flush(nv1);
    if (!b->nst || memcmp(&b->st[b->nst - 1], &s, sizeof(s))) {
        if (b->nst >= NV1_GPU_STATES)
            nv1_batch_flush(nv1);
        b->st[b->nst++] = s;
    }
    if (!b->nsp)
        b->cfg0 = s.cfg0;
    nv1_gpu_prim_t *p = &b->pr[b->npr];
    p->state = b->nst - 1;
    p->r = c.r, p->g = c.g, p->b = c.b, p->a = c.a, p->i = c.i, p->mode = c.mode;
    p->beta     = PG(PGRAPH_BETA);
    b->cur_prim = b->npr++;
    b->cur_c    = c;
    b->open     = 1;
}

static void
nv1_batch_end(nv1_t *nv1)
{
    if (nv1->batch)
        nv1->batch->open = 0;
}

/* Before the engine draws on the CPU: the batch first. */
static inline void
nv1_batch_sync(nv1_t *nv1)
{
    if (nv1->batch && nv1->batch->nsp)
        nv1_batch_flush(nv1);
}

/* Draw (or batch) one pixel of the open primitive. */
static void
nv1_emit(nv1_t *nv1, int x, int y, nv1_color_t s)
{
    nv1_batch_t *b = nv1->batch;
    if (!b || !b->open) {
        nv1_put(nv1, x, y, s);
        return;
    }
    nv1_gpu_span_t *l = b->nsp ? &b->sp[b->nsp - 1] : NULL;
    if (l && (l->prim == b->cur_prim) && (l->y == y) && (l->x1 == x))
        l->x1++;
    else {
        if (b->nsp >= NV1_GPU_SPANS) {
            nv1_batch_flush(nv1);
            nv1_batch_begin(nv1, b->cur_c);
        }
        l       = &b->sp[b->nsp++];
        l->y    = y;
        l->x0   = x;
        l->x1   = x + 1;
        l->prim = b->cur_prim;
    }
    /* two of the batch's pixels on one address? */
    {
        int      w   = nv1_canvas_width(nv1);
        uint32_t lim = extr(b->cfg0, 12, 1) ? nv1->vram_size / 2 : nv1->vram_size;
        if ((x >= w) || ((uint64_t) ((uint64_t) y * w + x + 1) * nv1_cpp(nv1) > lim))
            b->serial = 1;
    }
    b->npx++;
    if (y < b->ylo)
        b->ylo = y;
    if (y > b->yhi)
        b->yhi = y;
}

void
nv1_batch_touch_slow(nv1_t *nv1, uint32_t a, uint32_t len)
{
    nv1_batch_t *b = nv1->batch;
    uint32_t     lo[2], hi[2];
    int          nr;

    if (!b->nsp)
        return;
    nr = nv1_batch_ranges(nv1, b, lo, hi);
    for (int i = 0; i < nr; i++) {
        if ((a < hi[i]) && ((a + len) > lo[i])) {
            nv1_batch_flush(nv1);
            return;
        }
    }
}

void
nv1_batch_init(nv1_t *nv1)
{
    nv1_batch_t *b = calloc(1, sizeof(nv1_batch_t));
    const char  *v = getenv("NV1_GPU_VERIFY");

    b->gpu = nv1_gpu_init(nv1->vram_size);
    if (!b->gpu) {
        pclog("NV1 GPU: Vulkan not available, drawing on the CPU\n");
        free(b);
        return;
    }
    b->st     = malloc(sizeof(nv1_gpu_state_t) * NV1_GPU_STATES);
    b->pr     = malloc(sizeof(nv1_gpu_prim_t) * NV1_GPU_PRIMS);
    b->sp     = malloc(sizeof(nv1_gpu_span_t) * NV1_GPU_SPANS);
    b->verify = v && (*v == '1');
    v         = getenv("NV1_GPU_PATH");
    b->path   = (v && !strcmp(v, "gpu")) ? 1 : ((v && !strcmp(v, "cpu")) ? 2 : 0);
    if (b->verify)
        b->path = 1; /* every batch through the GPU, and compared */
    if (b->path)
        pclog("NV1 GPU: every batch drawn on the %s (NV1_GPU_PATH)\n", (b->path == 1) ? "GPU" : "CPU");
    if (b->verify) {
        b->vbuf = malloc(nv1->vram_size);
        pclog("NV1 GPU: verifying every GPU batch against the CPU\n");
    }
    nv1_batch_reset(b);
    nv1->batch = b;
}

void
nv1_batch_close(nv1_t *nv1)
{
    nv1_batch_t *b = nv1->batch;
    if (!b)
        return;
    nv1_batch_flush(nv1);
    pclog("NV1 GPU: %llu batches, %llu on the GPU, %llu on the CPU (%llu with aliasing pixels)%s\n",
          (unsigned long long) b->flushes, (unsigned long long) b->gpu_flushes, (unsigned long long) b->cpu_flushes,
          (unsigned long long) b->alias, b->verify ? "" : "");
    if (b->verify)
        pclog("NV1 GPU verify: %llu GPU batches compared, %llu differed\n", (unsigned long long) b->gpu_flushes,
              (unsigned long long) b->v_bad);
    pclog("NV1 GPU: %llu batches left to the CPU as quicker there\n", (unsigned long long) b->auto_cpu);
    for (int i = 0; i < NV1_PATH_BUCKETS; i++) {
        const nv1_path_t *pt = &b->pb[i];
        if (pt->chose[0] || pt->chose[1])
            pclog("NV1 GPU:   %u-%u pixels: CPU %llu batches (%.1f us), GPU %llu (%.1f us)\n", 1u << i, (2u << i) - 1,
                  (unsigned long long) pt->chose[0], pt->us[0], (unsigned long long) pt->chose[1], pt->us[1]);
    }
    nv1_gpu_close(b->gpu);
    free(b->st);
    free(b->pr);
    free(b->sp);
    free(b->vbuf);
    free(b);
    nv1->batch = NULL;
}

static void
canvas_origin(nv1_t *nv1, int *ox, int *oy)
{
    uint32_t mn = PG(PGRAPH_CANVAS_MIN);
    *ox         = (int16_t) (mn & 0xffff);
    *oy         = (int16_t) (mn >> 16);
}

/* A filled rectangle, relative coordinates, right/bottom exclusive. */
static void
nv1_fill(nv1_t *nv1, int x, int y, int w, int h, nv1_color_t s)
{
    nv1_batch_sync(nv1); /* drawn on the CPU: the batch first */
    int ox, oy, cx0, cy0, cx1, cy1;
    canvas_origin(nv1, &ox, &oy);
    clip_bounds(nv1, &cx0, &cy0, &cx1, &cy1);
    int x0 = x + ox, y0 = y + oy, x1 = x0 + w, y1 = y0 + h;
    if (x0 < cx0)
        x0 = cx0;
    if (y0 < cy0)
        y0 = cy0;
    if (x1 > cx1)
        x1 = cx1;
    if (y1 > cy1)
        y1 = cy1;
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++)
            nv1_put(nv1, xx, yy, s);
}

static int
in_clip(nv1_t *nv1, int x, int y)
{
    int cx0, cy0, cx1, cy1;
    clip_bounds(nv1, &cx0, &cy0, &cx1, &cy1);
    return x >= cx0 && y >= cy0 && x < cx1 && y < cy1;
}

static void
nv1_line(nv1_t *nv1, int x0, int y0, int x1, int y1, int last, nv1_color_t s)
{
    nv1_batch_sync(nv1); /* drawn on the CPU: the batch first */
    int ox, oy;
    canvas_origin(nv1, &ox, &oy);
    x0 += ox, y0 += oy, x1 += ox, y1 += oy;
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = (x0 < x1) ? 1 : -1, sy = (y0 < y1) ? 1 : -1, err = dx + dy;
    for (int n = 0; n < 0x2000; n++) {
        int end = (x0 == x1 && y0 == y1);
        if ((!end || last) && in_clip(nv1, x0, y0))
            nv1_put(nv1, x0, y0, s);
        if (end)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void
nv1_triangle(nv1_t *nv1, const uint32_t *v, nv1_color_t s)
{
    int x[3], y[3], ox, oy;
    canvas_origin(nv1, &ox, &oy);
    for (int i = 0; i < 3; i++) {
        x[i] = (int16_t) (v[i] & 0xffff) + ox;
        y[i] = (int16_t) (v[i] >> 16) + oy;
    }
    int miny = y[0], maxy = y[0];
    for (int i = 1; i < 3; i++) {
        if (y[i] < miny)
            miny = y[i];
        if (y[i] > maxy)
            maxy = y[i];
    }
    if (nv1->batch)
        nv1_batch_begin(nv1, s);
    for (int yy = miny; yy < maxy; yy++) {
        double xs[3];
        int    n = 0;
        for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            if ((y[i] <= yy && y[j] > yy) || (y[j] <= yy && y[i] > yy))
                xs[n++] = x[i] + (double) (yy + 0.5 - y[i]) * (x[j] - x[i]) / (double) (y[j] - y[i]);
        }
        if (n < 2)
            continue;
        double a = xs[0] < xs[1] ? xs[0] : xs[1], b = xs[0] < xs[1] ? xs[1] : xs[0];
        for (int xx = (int) (a + 0.5); xx < (int) (b + 0.5); xx++)
            if (in_clip(nv1, xx, yy))
                nv1_emit(nv1, xx, yy, s);
    }
    nv1_batch_end(nv1);
}

/* BLIT: source and destination relative, copied in the order that keeps an
   overlapping copy right. The source is read as framebuffer pixels (no
   conversion: a blit works on direct colour, envytools rop.rst). */
static void
nv1_blit(nv1_t *nv1)
{
    nv1_batch_sync(nv1); /* drawn on the CPU: the batch first */
    int      ox, oy;
    uint32_t in = nv1->eng.blit_in, out = nv1->eng.blit_out, sz = PG(PGRAPH_SRC_COLOR);
    canvas_origin(nv1, &ox, &oy);
    int sx = (int16_t) (in & 0xffff) + ox, sy = (int16_t) (in >> 16) + oy;
    int dx = (int16_t) (out & 0xffff) + ox, dy = (int16_t) (out >> 16) + oy;
    int w = sz & 0xffff, h = sz >> 16;
    int cpp = nv1_cpp(nv1);
    int sbuf = extr(opts(nv1), 13, 1);
    int ystart = 0, yend = h, ystep = 1, xstart = 0, xend = w, xstep = 1;
    if (dy > sy) {
        ystart = h - 1, yend = -1, ystep = -1;
    }
    if (dy == sy && dx > sx) {
        xstart = w - 1, xend = -1, xstep = -1;
    }
    for (int j = ystart; j != yend; j += ystep)
        for (int i = xstart; i != xend; i += xstep) {
            int px = dx + i, py = dy + j;
            if (!in_clip(nv1, px, py) || sx + i < 0 || sy + j < 0)
                continue;
            uint32_t    sp = fb_read(nv1, nv1_pixel_addr(nv1, sx + i, sy + j, sbuf));
            nv1_color_t c;
            c.a = 0xff;
            c.i = sp & 0xff;
            if (cpp == 1) {
                c.r = c.g = c.b = 0;
                c.mode          = MODE_Y8;
            } else if (cpp == 2) {
                int f  = extr(PG(PGRAPH_CANVAS_CFG), 20, 1) ? 0x21 : 0x20;
                c.r    = extr(sp, 10, 5) * f;
                c.g    = extr(sp, 5, 5) * f;
                c.b    = extr(sp, 0, 5) * f;
                c.mode = MODE_RGB5;
            } else {
                c.r    = extr(sp, 20, 10);
                c.g    = extr(sp, 10, 10);
                c.b    = extr(sp, 0, 10);
                c.mode = MODE_RGB10;
            }
            nv1_put(nv1, px, py, c);
        }
}

/* IFC/BITMAP: the next pixel of an upload, drawn at point. The image
   (size_out) comes in vertical stripes as wide as size_in: all the rows of
   the first size_in.w columns, then all the rows of the next ones, every
   row size_in.w pixels long (padding past size_out's width is not drawn).
   Inferred from NVDISP.DRV's glyphs: an 11-wide "W" with size_in 8 comes as
   13 rows of columns 0-7, then 13 rows of columns 8-10, a byte a row; and
   XFree86's size_in = width rounded up to 32 is the one-stripe case. */
static void
nv1_upload_pixel(nv1_t *nv1, nv1_color_t c, int draw)
{
    nv1_batch_sync(nv1); /* drawn on the CPU: the batch first */
    int      ox, oy;
    uint32_t sw = nv1->eng.size_in & 0xffff;
    uint32_t wout = nv1->eng.size_out & 0xffff, hout = nv1->eng.size_out >> 16;
    canvas_origin(nv1, &ox, &oy);
    if (!sw || !wout || !hout)
        return;
    uint32_t nstripes = (wout + sw - 1) / sw;
    uint32_t total    = nstripes * sw * hout;
    uint32_t p        = nv1->eng.pix;
    if (p >= total)
        return;
    nv1->eng.pix++;
    if (nv1->eng.pix == total)
        nv1->eng.upload_done = 1;
    uint32_t stripe = p / (sw * hout), in = p % (sw * hout);
    uint32_t py = in / sw, px = stripe * sw + in % sw;
    if (!draw || px >= wout)
        return;
    int x = (int16_t) (nv1->eng.point & 0xffff) + ox + px, y = (int16_t) (nv1->eng.point >> 16) + oy + py;
    if (in_clip(nv1, x, y))
        nv1_put(nv1, x, y, c);
}

/* TEXLIN/TEXQUAD: forward texture mapping (envytools rnndb nv1_3d.xml:
   SUBDIVIDE gives 2^S_LOG2 x 2^T_LOG2 texels, the corners are VTX_POS,
   the texels come through COLOR "T-first"). Each texel fills its cell of the
   quad: bilinear between the four corners for TEXLIN, a biquadratic Bezier
   patch on the nine control points for TEXQUAD (the patch form is a guess).
   Corner order inferred from NVDISP.DRV's icons: vertex 1 is vertex 0 moved
   along S, vertex 2 along T. Sub-pixel FRACT (12.4) is added. */
static void
tex_point(nv1_t *nv1, int quad, double u, double v, double *x, double *y)
{
    int    ox, oy;
    double px[9], py[9];
    canvas_origin(nv1, &ox, &oy);
    for (int i = 0; i < (quad ? 9 : 4); i++) {
        px[i] = (int16_t) (nv1->eng.vtx[i] & 0xffff) + ox + ((nv1->eng.vtx_fract[i] & 0xf) / 16.0);
        py[i] = (int16_t) (nv1->eng.vtx[i] >> 16) + oy + (((nv1->eng.vtx_fract[i] >> 16) & 0xf) / 16.0);
    }
    if (!quad) {
        *x = (1 - u) * (1 - v) * px[0] + u * (1 - v) * px[1] + (1 - u) * v * px[2] + u * v * px[3];
        *y = (1 - u) * (1 - v) * py[0] + u * (1 - v) * py[1] + (1 - u) * v * py[2] + u * v * py[3];
        return;
    }
    /* Control points with S fastest, index = t * 3 + s, as TEXLIN's corners
       (v1 = v0 moved along S): NASCAR Racing's TEXQUAD track surfaces only
       join up in this order. The biquadratic patch form is still inferred. */
    double bu[3] = { (1 - u) * (1 - u), 2 * u * (1 - u), u * u };
    double bv[3] = { (1 - v) * (1 - v), 2 * v * (1 - v), v * v };
    *x = *y = 0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            *x += bu[i] * bv[j] * px[j * 3 + i];
            *y += bu[i] * bv[j] * py[j * 3 + i];
        }
}

/* The blend factor of a BETA class texel: the vertex betas interpolated
   like the positions, 1.15 -> the 8 bits PGRAPH_BETA keeps (bits 30:23). */
static uint32_t
tex_beta(nv1_t *nv1, int quad, double u, double v)
{
    double b[9], r = 0;
    for (int i = 0; i < (quad ? 9 : 4); i++)
        b[i] = (nv1->eng.vtx_beta[i] & 0x8000) ? 0 : (nv1->eng.vtx_beta[i] & 0x7fff) / 32768.0;
    if (!quad)
        r = (1 - u) * (1 - v) * b[0] + u * (1 - v) * b[1] + (1 - u) * v * b[2] + u * v * b[3];
    else {
        double bu[3] = { (1 - u) * (1 - u), 2 * u * (1 - u), u * u };
        double bv[3] = { (1 - v) * (1 - v), 2 * v * (1 - v), v * v };
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                r += bu[i] * bv[j] * b[j * 3 + i];
    }
    int f = (int) (r * 256.0);
    if (f > 0xff)
        f = 0xff;
    if (f < 0)
        f = 0;
    return (uint32_t) f << 23;
}

static double
cross2(double ax, double ay, double bx, double by, double cx, double cy)
{
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static void
nv1_texel(nv1_t *nv1, int quad, uint32_t data)
{
    uint32_t sub = nv1->eng.subdivide;
    int      sl = sub & 0xf, tl = (sub >> 4) & 0xf;
    if (sl < 1 || sl > 10 || tl < 1 || tl > 10)
        return;
    uint32_t ns = 1u << sl, nt = 1u << tl;
    uint32_t p  = nv1->eng.pix;
    if (p >= ns * nt)
        return;
    nv1->eng.pix++;
    uint32_t    s = p / nt, t = p % nt;
    nv1_color_t c = nv1_expand_color(nv1, data);
    double      cx[4], cy[4];
    tex_point(nv1, quad, (double) s / ns, (double) t / nt, &cx[0], &cy[0]);
    tex_point(nv1, quad, (double) (s + 1) / ns, (double) t / nt, &cx[1], &cy[1]);
    tex_point(nv1, quad, (double) (s + 1) / ns, (double) (t + 1) / nt, &cx[2], &cy[2]);
    tex_point(nv1, quad, (double) s / ns, (double) (t + 1) / nt, &cx[3], &cy[3]);
    double minx = cx[0], maxx = cx[0], miny = cy[0], maxy = cy[0];
    for (int i = 1; i < 4; i++) {
        if (cx[i] < minx) minx = cx[i];
        if (cx[i] > maxx) maxx = cx[i];
        if (cy[i] < miny) miny = cy[i];
        if (cy[i] > maxy) maxy = cy[i];
    }
    double   orient   = cross2(cx[0], cy[0], cx[1], cy[1], cx[2], cy[2]);
    uint32_t old_beta = PG(PGRAPH_BETA);
    if (nv1->eng.beta_class)
        PG(PGRAPH_BETA) = tex_beta(nv1, quad, (s + 0.5) / ns, (t + 0.5) / nt);
    if (nv1->batch)
        nv1_batch_begin(nv1, c);
    for (int yy = (int) (miny - 0.5); yy <= (int) (maxy + 0.5); yy++)
        for (int xx = (int) (minx - 0.5); xx <= (int) (maxx + 0.5); xx++) {
            double fx = xx + 0.5, fy = yy + 0.5;
            int    in = 1;
            for (int k = 0; k < 4 && in; k++) {
                double cr = cross2(cx[k], cy[k], cx[(k + 1) & 3], cy[(k + 1) & 3], fx, fy);
                /* Top-left style rule: a centre on an edge belongs to one cell. */
                if ((orient >= 0) ? (cr < 0 || (cr == 0 && k >= 2)) : (cr > 0 || (cr == 0 && k >= 2)))
                    in = 0;
            }
            if (in && in_clip(nv1, xx, yy))
                nv1_emit(nv1, xx, yy, c);
        }
    nv1_batch_end(nv1);
    PG(PGRAPH_BETA) = old_beta;
    if (nv1->eng.pix == ns * nt)
        nv1_op_done(nv1);
}

/* ------------------------------------------------------------------------ */
/* DMA objects and notifications                                            */
/* ------------------------------------------------------------------------ */

#define PGRAPH_DMA    0x400680
#define PGRAPH_NOTIFY 0x400684

static uint32_t
ramin_rd(nv1_t *nv1, uint32_t addr)
{
    uint32_t v = nv1_ramin_to_vram(nv1, addr) & ~3u;
    nv1_batch_touch(nv1, v, 4);
    return *(uint32_t *) &nv1->svga.vram[v];
}

/* A DMA object (rnndb nv1_pdma, the words PDMA loads): FLAGS (11:0 the byte
   offset into the first page, bit 16 PRESENT), LIMIT, then one entry per
   4 KB page (bit 0 PRESENT, bit 1 WRITE_OK, 31:12 the address). The
   instance is its RAMIN address >> 4 (nv1ref.h's GR_INSTANCE_ID). 1 and the
   physical address if the byte is reachable: nothing is while BUS_MASTER in
   the PCI command is clear, the chip generates no PCI accesses then
   (STG2000 data sheet, configuration register 04h). */
static int
dma_xlat(nv1_t *nv1, uint32_t inst, uint32_t off, int write, uint32_t *phys)
{
    uint32_t base  = (inst & 0xffff) << 4;
    uint32_t flags = ramin_rd(nv1, base);
    uint32_t limit = ramin_rd(nv1, base + 4);
    if (!nv1_bus_master(nv1) || !(flags & 0x10000) || off > limit)
        return 0;
    off += flags & 0xfff;
    uint32_t pte = ramin_rd(nv1, base + 8 + (off >> 12) * 4);
    if (!(pte & 1) || (write && !(pte & 2)))
        return 0;
    *phys = (pte & ~0xfffu) | (off & 0xfff);
    return 1;
}

static void
dma_wr8(nv1_t *nv1, uint32_t inst, uint32_t off, uint8_t v)
{
    uint32_t p;
    if (dma_xlat(nv1, inst, off, 1, &p))
        mem_writeb_phys(p, v);
}

static uint8_t
dma_rd8(nv1_t *nv1, uint32_t inst, uint32_t off)
{
    uint32_t p;
    return dma_xlat(nv1, inst, off, 0, &p) ? mem_readb_phys(p) : 0;
}

static void
dma_wr32(nv1_t *nv1, uint32_t inst, uint32_t off, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        dma_wr8(nv1, inst, off + i, v >> (i * 8));
}

/* An operation finished: a pending notification (NOTIFY bit 16, armed by
   the NOTIFY method) is written to the notify DMA object -- 16 bytes, the
   last word (status) 0 = done -- and the NOTIFY interrupt raised (inferred:
   NVRM arms it with NOTIFY = 11101h, the image DMA object, and NVDISP waits
   on memory). */
static void
nv1_op_done(nv1_t *nv1)
{
    uint32_t n = PG(PGRAPH_NOTIFY);
    if (!(n & 0x10000))
        return;
    PG(PGRAPH_NOTIFY) = n & ~0x10000u;
    nv1_eng_log(nv1, "NV1: notify written to instance %04X\n", n & 0xffff);
    /* Instance 0 is no DMA object: NVRM clears NOTIFY in its handler and
       writes the notifier itself then (seen: later notifications come with
       instance 0). */
    if (n & 0xffff)
        for (int i = 0; i < 16; i += 4)
            dma_wr32(nv1, n & 0xffff, i, 0);
    nv1_raise(nv1, PGRAPH_INTR, PGRAPH_INTR_NOTIFY);
}

/* IFM: a rectangle from the image DMA object to the framebuffer, rows pitch
   bytes apart (0: packed), in the object's colour format (envytools rnndb
   nv1_ifm.xml; the per-pixel source format is inferred from IFC/ITM). */
static void
nv1_ifm(nv1_t *nv1, uint32_t offset)
{
    nv1_batch_sync(nv1); /* drawn on the CPU: the batch first */
    int      ox, oy;
    uint32_t inst = PG(PGRAPH_DMA) & 0xffff;
    int      fmt  = extr(opts(nv1), 9, 4) % 5;
    int      bpp  = (fmt == 0 || fmt == 4) ? 2 : ((fmt == 3) ? 1 : 4);
    canvas_origin(nv1, &ox, &oy);
    int      x0 = (int16_t) (nv1->eng.itm_point & 0xffff) + ox, y0 = (int16_t) (nv1->eng.itm_point >> 16) + oy;
    int      w = nv1->eng.itm_size & 0xffff, h = nv1->eng.itm_size >> 16;
    uint32_t pitch = nv1->eng.itm_pitch ? nv1->eng.itm_pitch : (uint32_t) (w * bpp);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            uint32_t a = offset + j * pitch + i * bpp, p = 0;
            for (int b = 0; b < bpp; b++)
                p |= (uint32_t) dma_rd8(nv1, inst, a + b) << (8 * b);
            if (fmt == 3)
                p |= 0xff00;
            int x = x0 + i, y = y0 + j;
            if (in_clip(nv1, x, y))
                nv1_put(nv1, x, y, nv1_expand_color(nv1, p));
        }
}

/* ITM: a framebuffer rectangle to the image DMA object, rows pitch bytes
   apart (0: packed). */
static void
nv1_itm(nv1_t *nv1, uint32_t offset)
{
    nv1_batch_sync(nv1); /* drawn on the CPU: the batch first */
    int      ox, oy;
    uint32_t inst = PG(PGRAPH_DMA) & 0xffff;
    int      cpp  = nv1_cpp(nv1);
    canvas_origin(nv1, &ox, &oy);
    int x0 = (int16_t) (nv1->eng.itm_point & 0xffff) + ox, y0 = (int16_t) (nv1->eng.itm_point >> 16) + oy;
    int w = nv1->eng.itm_size & 0xffff, h = nv1->eng.itm_size >> 16;
    uint32_t pitch = nv1->eng.itm_pitch ? nv1->eng.itm_pitch : (uint32_t) (w * cpp);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            uint32_t p = fb_read(nv1, nv1_pixel_addr(nv1, (x0 + i) & 0xfff, (y0 + j) & 0xfff, 0));
            /* At 32 bpp the framebuffer is D1X1R10G10B10; NVDISP.DRV saves
               screen areas with ITM and restores them with an A8R8G8B8 IFC,
               so ITM must convert to the object's format (inferred, envytools
               leaves ITM undocumented). */
            if (cpp == 4) {
                switch (extr(opts(nv1), 9, 4) % 5) {
                    case 0:
                        p = (p >> 31) << 15 | extr(p, 25, 5) << 10 | extr(p, 15, 5) << 5 | extr(p, 5, 5);
                        break;
                    case 2:
                        break;
                    default:
                        p = (p >> 31) * 0xff000000 | extr(p, 22, 8) << 16 | extr(p, 12, 8) << 8 | extr(p, 2, 8);
                        break;
                }
            }
            for (int b = 0; b < cpp; b++)
                dma_wr8(nv1, inst, offset + j * pitch + i * cpp + b, p >> (8 * b));
        }
}

/* ------------------------------------------------------------------------ */
/* PGRAPH methods                                                           */
/* ------------------------------------------------------------------------ */

static void
nv1_pgraph_trap(nv1_t *nv1, uint32_t chid, uint32_t subch, uint32_t mthd, uint32_t data, uint32_t intr)
{
    PG(PGRAPH_TRAP_ADDR) = mthd | (subch << 13) | (chid << 16);
    PG(PGRAPH_TRAP_DATA) = data;
    PG(PGRAPH_ACCESS) &= ~0x101; /* halts FIFO and HOST access */
    nv1_raise(nv1, PGRAPH_INTR, intr);
}

static void
nv1_invalid(nv1_t *nv1, uint32_t chid, uint32_t subch, uint32_t mthd, uint32_t data, uint32_t bits)
{
    PG(PGRAPH_INVALID) |= bits;
    nv1_pgraph_trap(nv1, chid, subch, mthd, data, PGRAPH_INTR_INVALID);
}

static void
nv1_set_clip(nv1_t *nv1, int is_size, uint32_t val)
{
    int ox, oy;
    canvas_origin(nv1, &ox, &oy);
    if (!is_size) {
        int x = (int16_t) (val & 0xffff) + ox, y = (int16_t) (val >> 16) + oy;
        PG(PGRAPH_UCLIP_XMIN) = x & 0x3ffff;
        PG(PGRAPH_UCLIP_YMIN) = y & 0x3ffff;
        PG(PGRAPH_UCLIP_XMAX) = x & 0x3ffff;
        PG(PGRAPH_UCLIP_YMAX) = y & 0x3ffff;
    } else {
        int x = ((int32_t) (PG(PGRAPH_UCLIP_XMIN) << 14) >> 14) + (val & 0xffff);
        int y = ((int32_t) (PG(PGRAPH_UCLIP_YMIN) << 14) >> 14) + (val >> 16);
        PG(PGRAPH_UCLIP_XMAX) = x & 0x3ffff;
        PG(PGRAPH_UCLIP_YMAX) = y & 0x3ffff;
    }
}

/* The method itself, the right object being active. */
static void
nv1_pgraph_method(nv1_t *nv1, int cls, uint32_t chid, uint32_t subch, uint32_t mthd, uint32_t data)
{
    nv1_color_t c;
    uint32_t    o = opts(nv1);

    PG(PGRAPH_TRAP_ADDR) = mthd | (subch << 13) | (chid << 16);
    PG(PGRAPH_TRAP_DATA) = data;
    nv1_eng_log(nv1, "NV1: mthd cls %02X subch %d %04X = %08X (opts %04X)\n", cls, subch, mthd, data, o);

    if (mthd == 0x104) {
        /* NOTIFY arms a notification for the end of the next operation
           (envytools pgraph.rst: INVALID_NOTIFY without NOTIFY_VALID,
           DOUBLE_NOTIFY when one is already pending). */
        if (!(o & 0x100))
            nv1_invalid(nv1, chid, subch, mthd, data, 0x100);
        else if (PG(PGRAPH_NOTIFY) & 0x10000)
            nv1_invalid(nv1, chid, subch, mthd, data, 0x1000);
        else
            PG(PGRAPH_NOTIFY) |= 0x10000;
        return;
    }
    /* Methods the class does not implement in hardware -- the patch methods
       (SetImageOutput 200h and the like), anything else below 300h -- trap
       INVALID_METHOD for NVRM, which does them in software (it connects
       the patches that way; with them dropped, every drawing object's patch
       stayed incomplete and NVRM kept the objects in software). */
    if (mthd < 0x300) {
        nv1_invalid(nv1, chid, subch, mthd, data, 0x1);
        return;
    }

    switch (cls) {
        case CLS_BETA:
            if (mthd == 0x300)
                PG(PGRAPH_BETA) = (data & 0x80000000) ? 0 : (data & 0x7f800000);
            return;
        case CLS_ROP:
            if (mthd == 0x300)
                PG(PGRAPH_ROP) = data & 0xff;
            return;
        case CLS_CHROMA:
            if (mthd == 0x304)
                PG(PGRAPH_CHROMA) = to_a1r10g10b10(nv1_expand_color(nv1, data));
            return;
        case CLS_PLANE:
            if (mthd == 0x304)
                PG(PGRAPH_PLANE) = to_a1r10g10b10(nv1_expand_color(nv1, data));
            return;
        case CLS_CLIP:
            if (mthd == 0x300 || mthd == 0x304)
                nv1_set_clip(nv1, mthd == 0x304, data);
            return;
        case CLS_PATTERN:
            switch (mthd) {
                case 0x308:
                    PG(PGRAPH_PAT_SHAPE) = data & 3;
                    return;
                case 0x310:
                case 0x314:
                    c                                = nv1_expand_color(nv1, data);
                    PG(PGRAPH_PAT_RGB((mthd - 0x310) / 4)) = c.r << 20 | c.g << 10 | c.b;
                    PG(PGRAPH_PAT_A((mthd - 0x310) / 4))   = c.a;
                    return;
                case 0x318:
                case 0x31c:
                    {
                        uint32_t v = data;
                        if (o & 0x4000) {
                            v = 0;
                            for (int b = 0; b < 32; b++)
                                if (data >> b & 1)
                                    v |= 1u << (b ^ 7);
                        }
                        PG(PGRAPH_PAT_BITMAP((mthd - 0x318) / 4)) = v;
                        return;
                    }
                default:
                    return;
            }
        case CLS_POINT:
        case CLS_LINE:
        case CLS_LIN:
        case CLS_TRI:
        case CLS_RECT:
            if (mthd == 0x304) {
                PG(PGRAPH_SRC_COLOR) = data;
                return;
            }
            c = nv1_expand_color(nv1, PG(PGRAPH_SRC_COLOR));
            if (cls == CLS_RECT && mthd >= 0x400 && mthd < 0x480) {
                if (!(mthd & 4))
                    nv1->eng.rect_xy = data;
                else {
                    nv1_fill(nv1, (int16_t) (nv1->eng.rect_xy & 0xffff), (int16_t) (nv1->eng.rect_xy >> 16), data & 0xffff, data >> 16, c);
                    nv1_op_done(nv1);
                }
                return;
            }
            if (cls == CLS_POINT && mthd >= 0x400 && mthd < 0x480) {
                nv1_fill(nv1, (int16_t) (data & 0xffff), (int16_t) (data >> 16), 1, 1, c);
                nv1_op_done(nv1);
                return;
            }
            if ((cls == CLS_LINE || cls == CLS_LIN) && mthd >= 0x400 && mthd < 0x480) {
                if (!(mthd & 4))
                    nv1->eng.line_xy = data;
                else {
                    nv1_line(nv1, (int16_t) (nv1->eng.line_xy & 0xffff), (int16_t) (nv1->eng.line_xy >> 16),
                             (int16_t) (data & 0xffff), (int16_t) (data >> 16), cls == CLS_LINE, c);
                    nv1_op_done(nv1);
                }
                return;
            }
            if ((cls == CLS_LINE || cls == CLS_LIN) && mthd >= 0x500 && mthd < 0x580) {
                if (nv1->eng.poly_have)
                    nv1_line(nv1, (int16_t) (nv1->eng.poly_xy & 0xffff), (int16_t) (nv1->eng.poly_xy >> 16),
                             (int16_t) (data & 0xffff), (int16_t) (data >> 16), cls == CLS_LINE, c);
                nv1->eng.poly_xy   = data;
                nv1->eng.poly_have = 1;
                return;
            }
            if (cls == CLS_TRI) {
                /* envytools rnndb nv1_solid.xml: TRIANGLE 310h, TRIANGLE32
                   320h, TRIMESH 400h (a strip: each vertex makes a triangle
                   with the previous two), TRIMESH32 480h, CTRIANGLE 500h and
                   CTRIMESH 580h (colour, then the vertices). */
                uint32_t v = data;
                int      have = 0;
                if (mthd >= 0x310 && mthd <= 0x318) {
                    nv1->eng.tri[(mthd - 0x310) / 4] = data;
                    nv1->eng.tri_n                   = (mthd - 0x310) / 4 + 1;
                    if (mthd == 0x318) {
                        nv1_triangle(nv1, nv1->eng.tri, c);
                        nv1_op_done(nv1);
                    }
                    return;
                }
                if (mthd >= 0x320 && mthd < 0x338) {
                    int i                  = (mthd - 0x320) / 4;
                    nv1->eng.tri32[i]      = (int32_t) data;
                    if (i & 1)
                        nv1->eng.tri[i / 2] = ((uint32_t) (nv1->eng.tri32[i] & 0xffff) << 16) | (nv1->eng.tri32[i - 1] & 0xffff);
                    nv1->eng.tri_n = i / 2 + 1;
                    if (i == 5) {
                        nv1_triangle(nv1, nv1->eng.tri, c);
                        nv1_op_done(nv1);
                    }
                    return;
                }
                if (mthd >= 0x400 && mthd < 0x480)
                    have = 1;
                else if (mthd >= 0x480 && mthd < 0x500) {
                    int i = (mthd >> 2) & 1;
                    nv1->eng.tri32[i] = (int32_t) data;
                    if (!i)
                        return;
                    v    = ((uint32_t) (nv1->eng.tri32[1] & 0xffff) << 16) | (nv1->eng.tri32[0] & 0xffff);
                    have = 1;
                } else if (mthd >= 0x500 && mthd < 0x580) {
                    int i = (mthd >> 2) & 3;
                    if (!i) {
                        nv1->eng.tri_color = data;
                        nv1->eng.tri_n     = 0;
                        return;
                    }
                    nv1->eng.tri[i - 1] = data;
                    nv1->eng.tri_n      = i;
                    if (i == 3) {
                        nv1_triangle(nv1, nv1->eng.tri, nv1_expand_color(nv1, nv1->eng.tri_color));
                        nv1_op_done(nv1);
                    }
                    return;
                } else if (mthd >= 0x580 && mthd < 0x600) {
                    if (!(mthd & 4)) {
                        nv1->eng.tri_color = data;
                        return;
                    }
                    c    = nv1_expand_color(nv1, nv1->eng.tri_color);
                    have = 1;
                }
                if (have) {
                    if (nv1->eng.tri_n < 3)
                        nv1->eng.tri[nv1->eng.tri_n++] = v;
                    else {
                        nv1->eng.tri[0] = nv1->eng.tri[1];
                        nv1->eng.tri[1] = nv1->eng.tri[2];
                        nv1->eng.tri[2] = v;
                    }
                    if (nv1->eng.tri_n == 3) {
                        nv1_triangle(nv1, nv1->eng.tri, c);
                        nv1_op_done(nv1);
                    }
                    return;
                }
            }
            break;
        case CLS_BLIT:
            switch (mthd) {
                case 0x300:
                    nv1->eng.blit_in = data;
                    return;
                case 0x304:
                    nv1->eng.blit_out = data;
                    return;
                case 0x308:
                    PG(PGRAPH_SRC_COLOR) = data;
                    nv1_blit(nv1);
                    nv1_op_done(nv1);
                    return;
                default:
                    break;
            }
            break;
        case CLS_IFC:
            switch (mthd) {
                case 0x300:
                    return; /* COLOR_FORMAT: the object's option rules */
                case 0x304:
                    nv1->eng.point = data;
                    nv1->eng.pix   = 0;
                    return;
                case 0x308:
                    nv1->eng.size_out = data;
                    nv1->eng.pix      = 0;
                    return;
                case 0x30c:
                    nv1->eng.size_in = data;
                    nv1->eng.pix     = 0;
                    return;
                default:
                    if (mthd >= 0x400 && mthd < 0x480) {
                        /* Pixels per word by the source format: A1R5G5B5
                           and A8Y8 2 or 4... as 16- and 8-bit units. */
                        int fmt = extr(o, 9, 4) % 5;
                        if (fmt == 0 || fmt == 4) {
                            nv1_upload_pixel(nv1, nv1_expand_color(nv1, data & 0xffff), 1);
                            nv1_upload_pixel(nv1, nv1_expand_color(nv1, data >> 16), 1);
                        } else if (fmt == 3) {
                            for (int b = 0; b < 4; b++)
                                nv1_upload_pixel(nv1, nv1_expand_color(nv1, ((data >> (8 * b)) & 0xff) | 0xff00), 1);
                        } else
                            nv1_upload_pixel(nv1, nv1_expand_color(nv1, data), 1);
                        if (nv1->eng.upload_done) {
                            nv1->eng.upload_done = 0;
                            nv1_op_done(nv1);
                        }
                        return;
                    }
                    break;
            }
            break;
        case CLS_BITMAP:
            switch (mthd) {
                case 0x308:
                case 0x30c:
                    nv1->eng.color[(mthd - 0x308) / 4] = data;
                    PG(PGRAPH_BITMAP_COLOR((mthd - 0x308) / 4)) = data;
                    return;
                case 0x310:
                    nv1->eng.point = data;
                    nv1->eng.pix   = 0;
                    return;
                case 0x314:
                    nv1->eng.size_out = data;
                    nv1->eng.pix      = 0;
                    return;
                case 0x318:
                    nv1->eng.size_in = data;
                    nv1->eng.pix     = 0;
                    return;
                default:
                    if (mthd >= 0x400 && mthd < 0x480) {
                        nv1_color_t c0 = nv1_expand_color(nv1, nv1->eng.color[0]);
                        nv1_color_t c1 = nv1_expand_color(nv1, nv1->eng.color[1]);
                        uint32_t    v  = data;
                        if (o & 0x4000) {
                            v = 0;
                            for (int b = 0; b < 32; b++)
                                if (data >> b & 1)
                                    v |= 1u << (b ^ 7);
                        }
                        for (int b = 0; b < 32; b++)
                            nv1_upload_pixel(nv1, (v >> b & 1) ? c1 : c0, 1);
                        if (nv1->eng.upload_done) {
                            nv1->eng.upload_done = 0;
                            nv1_op_done(nv1);
                        }
                        return;
                    }
                    break;
            }
            break;
        case CLS_TEXLIN:
        case CLS_TEXQUAD:
        case CLS_TEXLINBETA:
        case CLS_TEXQUADBETA:
            {
                int quad = (cls == CLS_TEXQUAD || cls == CLS_TEXQUADBETA);
                nv1->eng.beta_class = (cls == CLS_TEXLINBETA || cls == CLS_TEXQUADBETA);
                int nv   = quad ? 9 : 4;
                if (mthd == 0x304) {
                    nv1->eng.subdivide = data;
                    nv1->eng.pix       = 0;
                    return;
                }
                if (mthd >= 0x310 && mthd < 0x310 + 4 * (uint32_t) nv) {
                    nv1->eng.vtx[(mthd - 0x310) / 4] = data;
                    nv1->eng.pix                     = 0;
                    return;
                }
                if (mthd >= 0x350 && mthd < 0x350 + 4 * (uint32_t) nv) {
                    nv1->eng.vtx_fract[(mthd - 0x350) / 4] = data;
                    return;
                }
                if (mthd >= 0x380 && mthd < 0x394) {
                    /* VTX_BETA: two 16-bit (1.15) vertex betas per word. */
                    int k                          = (mthd - 0x380) / 4;
                    nv1->eng.vtx_beta[2 * k]     = data & 0xffff;
                    nv1->eng.vtx_beta[2 * k + 1] = data >> 16;
                    return;
                }
                if (mthd >= 0x400 && mthd < 0x480) {
                    /* Texels per word by the source format, as for IFC:
                       driver 4.02.101 sends 16 bpp icons as A1R5G5B5 pairs. */
                    int fmt = extr(opts(nv1), 9, 4) % 5;
                    if (fmt == 0 || fmt == 4) {
                        nv1_texel(nv1, quad, data & 0xffff);
                        nv1_texel(nv1, quad, data >> 16);
                    } else if (fmt == 3) {
                        for (int b = 0; b < 4; b++)
                            nv1_texel(nv1, quad, ((data >> (8 * b)) & 0xff) | 0xff00);
                    } else
                        nv1_texel(nv1, quad, data);
                    return;
                }
                break;
            }
        case CLS_IFM:
        case CLS_ITM:
            switch (mthd) {
                case 0x308:
                    nv1->eng.itm_point = data;
                    return;
                case 0x30c:
                    nv1->eng.itm_size = data;
                    return;
                case 0x310:
                    nv1->eng.itm_pitch = data;
                    return;
                case 0x314:
                    if (cls == CLS_IFM)
                        nv1_ifm(nv1, data);
                    else
                        nv1_itm(nv1, data);
                    nv1_op_done(nv1);
                    return;
                default:
                    break;
            }
            break;
        default:
            break;
    }
    if (nv1->eng.unknown_logs < 40) {
        nv1->eng.unknown_logs++;
        pclog("NV1: unhandled method cls %02X %04X = %08X\n", cls, mthd, data);
    }
    nv1_invalid(nv1, chid, subch, mthd, data, 0x1);
}

/* The direct class windows (envytools mmio.rst: UBETA 410000h ... UBLIT
   500000h ... UTEXQUADBETA 5E0000h, one 64 KiB window per class): offset 0
   (OBJECT) loads the object (its options into CTX_SWITCH), methods from 300h
   run at once, bypassing PFIFO. NVRM.VXD 4.02.101 uses UBLIT when a client
   starts double buffering (C0054D09h, from C00511ABh): OBJECT 807F0007h |
   0A00h (BUF1) | 2000h (source buffer 1 when set), then a full-screen copy,
   which puts the desktop into buffer 1 before the first flip. Lower offsets
   are ignored here (no traps from direct access; not seen used). */
void
nv1_pgraph_direct(nv1_t *nv1, uint32_t addr, uint32_t val)
{
    int      cls  = ((addr >> 16) - 0x40) & 0x1f;
    uint32_t mthd = addr & 0xfffc;
    if (!mthd) {
        PG(PGRAPH_CTX_SWITCH) = val;
        return;
    }
    if (mthd < 0x300)
        return;
    nv1_pgraph_method(nv1, cls, (PG(PGRAPH_CTX_SWITCH) >> 16) & 0x7f, 0, mthd, val);
}

/* A method from a cache. The object is switched first if it is not the
   active one; a different channel (or none valid) traps for NVRM's context
   switch, and the method stays queued. 1 if it was taken. */
static int
nv1_pgraph_submit(nv1_t *nv1, uint32_t ctx, uint32_t chid, uint32_t subch, uint32_t mthd, uint32_t data)
{
    int      cls    = nv1_hw_class(ctx);
    uint32_t want   = (ctx & 0xffff) | (chid << 16);
    uint32_t cur    = PG(PGRAPH_CTX_SWITCH) & 0x7fffff;
    uint32_t access = PG(PGRAPH_ACCESS);

    if (cur != want || ((access >> 12) & 0x1f) != (uint32_t) cls) {
        uint32_t cc = PG(PGRAPH_CTX_CONTROL);
        if (!(cc & 0x10000) || ((cur >> 16) & 0x7f) != chid || ((cur ^ want) & 0x8000)) {
            nv1_eng_log(nv1, "NV1: context switch trap chid %d (ctx %08X, current %08X)\n", chid, ctx, cur);
            /* The new object and channel go into CTX_SWITCH, with
               SWITCHING_BUSY: NVRM's handler reads CTX_SWITCH to learn the
               channel to load (inferred from NVRM.VXD: it reloaded the old
               channel for ever when CTX_SWITCH kept it). The method stays
               queued and runs once FIFO access is back. */
            PG(PGRAPH_TRAP_ADDR)   = mthd | (subch << 13) | (chid << 16);
            PG(PGRAPH_TRAP_DATA)   = data;
            PG(PGRAPH_CTX_SWITCH)  = want;
            PG(PGRAPH_CTX_CONTROL) |= 0x01000000;
            PG(PGRAPH_ACCESS)      = (access & ~0x1f101) | ((uint32_t) cls << 12);
            nv1_raise(nv1, PGRAPH_INTR, PGRAPH_INTR_CTXSW);
            return 0;
        }
        /* Volatile reset: a new object starts with clean drawing state. */
        PG(PGRAPH_CTX_SWITCH) = want | 0x80000000;
        PG(PGRAPH_ACCESS)     = (access & ~0x1f000) | ((uint32_t) cls << 12);
        nv1->eng.pix          = 0;
        nv1->eng.poly_have    = 0;
    }
    nv1_pgraph_method(nv1, cls, chid, subch, mthd, data);
    return 1;
}

int
nv1_pgraph_read(nv1_t *nv1, uint32_t addr, uint32_t *val)
{
    switch (addr) {
        case PGRAPH_STATUS:
            *val = 0;
            return 1;
        case PGRAPH_ACCESS:
            *val = (PG(addr) & 0x1f111) | 0x0f000000;
            return 1;
        case PGRAPH_CTX_CONTROL:
            {
                uint32_t cc = PG(addr) & ~0x100000;
                int      sa = (cc >> 28 & 1) && (!(cc >> 16 & 1) || !(cc & 0x01000100));
                *val        = cc | (sa << 20);
                return 1;
            }
        default:
            return 0;
    }
}

int
nv1_pgraph_write(nv1_t *nv1, uint32_t addr, uint32_t val)
{
    switch (addr) {
        case PGRAPH_ACCESS:
            {
                /* Bits 24-27 gate the FIFO, DMA, HOST and OBJECT fields. */
                uint32_t v = PG(addr);
                if (val & 0x01000000)
                    v = (v & ~0x001) | (val & 0x001);
                if (val & 0x02000000)
                    v = (v & ~0x010) | (val & 0x010);
                if (val & 0x04000000)
                    v = (v & ~0x100) | (val & 0x100);
                if (val & 0x08000000)
                    v = (v & ~0x1f000) | (val & 0x1f000);
                PG(addr) = v;
                nv1_pull(nv1);
                return 1;
            }
        case PGRAPH_DEBUG_A:
            PG(addr) = val & ~1u; /* bit 0 resets the engine, reads 0 */
            return 1;
        case PGRAPH_CTX_SWITCH:
            PG(addr) = val;
            PG(PGRAPH_CTX_CONTROL) &= ~0x01000000;
            nv1_pull(nv1);
            return 1;
        case PGRAPH_CTX_CONTROL:
            PG(addr) = val & ~0x100000;
            nv1_pull(nv1);
            return 1;
        case PGRAPH_INVALID:
            PG(addr) &= ~val;
            if (!PG(addr))
                *(&PG(PGRAPH_INTR)) &= ~PGRAPH_INTR_INVALID;
            return 1;
        case PGRAPH_STATUS:
        case PGRAPH_TRAP_ADDR:
        case PGRAPH_TRAP_DATA:
            return 1;
        default:
            return 0;
    }
}

void
nv1_engine_reset(nv1_t *nv1)
{
    memset(&nv1->eng, 0, sizeof(nv1->eng));
    PF(C1_PUT) = PF(C1_GET) = 0;
    PF(C0_PUT) = PF(C0_GET) = 0;
    PG(PGRAPH_ACCESS)  = 0x111; /* nv1ref.h: FIFO, DMA, FLOWTHRU enabled at reset */
}

void
nv1_engine_dump(nv1_t *nv1)
{
    pclog("NV1: PFIFO CACHE1 push0 %X chid %d put %02X get %02X pull0 %03X pull1 %03X caches %X runout %X/%X; CACHE0 put %X get %X pull0 %X\n",
          PF(C1_PUSH0), PF(C1_PUSH1), PF(C1_PUT), PF(C1_GET), PF(C1_PULL0), PF(C1_PULL1), PF(PFIFO_CACHES),
          PF(PFIFO_RUNOUT_PUT), PF(PFIFO_RUNOUT_GET), PF(C0_PUT), PF(C0_GET), PF(C0_PULL0));
    pclog("NV1: PGRAPH ctx_switch %08X ctx_control %08X access %08X intr %08X/%08X canvas %08X-%08X rop %02X\n",
          PG(PGRAPH_CTX_SWITCH), PG(PGRAPH_CTX_CONTROL), PG(PGRAPH_ACCESS), PG(PGRAPH_INTR), PG(0x400140),
          PG(PGRAPH_CANVAS_MIN), PG(PGRAPH_CANVAS_MAX), PG(PGRAPH_ROP));
    for (int i = 0; i < 8; i++)
        pclog("NV1:   subch %d ctx %08X\n", i, PF(C1_CTX(i)));
}
