/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Micronas (ITT Intermetall) VPX 3225D video pixel decoder.
 *
 *          After the VPX 3225D/3224D preliminary data sheet (6251-432-2PD,
 *          Nov. 1998, C3/D4 silicon): its I2C registers (chip ID, the FP
 *          interface FPSTA/FPRD/FPWR/FPDAT) and the FP-RAM registers the
 *          capture drivers use -- standard and input select, the status
 *          (asr, vcnt, nlpf), the two capture windows, the control word's
 *          latches, the formatter. The picture is vid_vinput.c's source,
 *          cut and scaled as the active window says, with brightness,
 *          contrast and the chroma order applied. The VBI window's lines
 *          come out with no data in them; the analogue front end, filters
 *          and slicer are registers only.
 *
 *          The older VPX 3220A (Diamond DTV 1100, on the Stealth64 Video
 *          2001's LPB) is the same I2C/FP design with other addresses: no
 *          data sheet is on disk, so they are Linux's vpx3220.c -- part
 *          number 4680h, the FP interface at 26h (FPRD), 27h (FPWR), 28h
 *          (FPDAT) and 29h (FPSTA, bit 2 busy), and the status word in
 *          FP 0F3h (bit 5 no signal, 4:3 the standard).
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <wchar.h>
#include <beige/beige.h>
#include <beige/i2c.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>
#include <beige/vid_vpx3225.h>

/* BEIGE_VPX3225_LOG=1 logs the I2C and FP-RAM accesses. */
static int vpx3225_do_log = -1;

static void
vpx3225_log(const char *fmt, ...)
{
    va_list ap;

    if (vpx3225_do_log < 0) {
        const char *e  = getenv("BEIGE_VPX3225_LOG");
        vpx3225_do_log = (e && (*e == '1'));
    }
    if (vpx3225_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

/* I2C registers (table 6-1, 6-2). */
#define I2C_JEDEC   0x00
#define I2C_PARTLO  0x01
#define I2C_PARTHI  0x02
#define I2C_JEDEC2  0x03
#define I2C_FPSTA   0x35
#define I2C_FPRD    0x36
#define I2C_FPWR    0x37
#define I2C_FPDAT   0x38
#define I2C_LLC     0xaa /* bits 1:0 low power: outputs tri-stated */

/* FP-RAM registers (tables 6-4, 6-5). */
#define FP_GP_CTRL  0x012
#define FP_ASR      0x013
#define FP_VCNT     0x015
#define FP_SDT      0x020
#define FP_INSEL    0x021
#define FP_BAMPL    0x031
#define FP_SAMPL    0x074
#define FP_NLPF     0x0cb
#define FP_VERSION  0x0f0
#define FP_XLCK     0x0f7
#define FP_ADJUST   0x0f9
#define FP_VACT1    0x10f
#define FP_WIN1     0x120 /* vbegin, vlinesin, vlinesout, hbeg, hlen, npix, peaking, brightness, contrast */
#define FP_VACT2    0x11f
#define FP_WIN2     0x12a
#define FP_CONTROL  0x140
#define FP_INFO     0x141
#define FP_FORMAT   0x150

#define FP_SIZE     0x200

/* VPX 3220A (see the header). */
#define I2C3220_FPRD  0x26
#define I2C3220_FPWR  0x27
#define I2C3220_FPDAT 0x28
#define I2C3220_FPSTA 0x29
#define FP3220_STATUS 0x0f3

/* A window's load table, in FP-RAM order. */
enum {
    W_VBEG = 0,
    W_VLINEI,
    W_VLINEO,
    W_HBEG,
    W_HLEN,
    W_NPIX,
    W_PEAKING,
    W_BRIGHT,
    W_CONTRAST,
    W_REGS
};

/* The VBI window's load table, FP 134h-138h. */
enum {
    V_START_EVEN = 0,
    V_END_EVEN,
    V_START_ODD,
    V_END_ODD,
    V_CONTROL, /* bit 0 enabled, 1 sliced (0 raw), 2 VACT suppressed */
    V_REGS
};
#define FP_VBI       0x134
#define FP_SLSIZE    0x139
#define LINE_VBI     2 /* line[].w: a line of the VBI window */

struct vpx3225_t {
    void    *i2c;
    uint8_t  addr;
    int      chip; /* VPX_3225D, VPX_3220A */
    uint8_t  r_fprd, r_fpwr, r_fpdat, r_fpsta;
    uint8_t  regs[256];
    uint8_t  sub;
    uint8_t  sub_pending; /* the next written byte is the subaddress */
    uint8_t  byte;        /* byte of a 16-bit register (0 high, 1 low) */
    uint16_t word;        /* a 16-bit register's high byte, kept for the low */
    uint16_t fp[FP_SIZE];
    uint16_t fp_rd, fp_wr;
    uint16_t fp_data; /* the FP word being read */
    uint16_t win[2][W_REGS]; /* the latched windows */
    uint16_t vbi[V_REGS];    /* the latched VBI window */
    uint16_t win3220[6];     /* VPX 3220A: window 1 (088h-08Dh) as latched by 0F0h bit 5 */

    vinput_t *src;
    int       field; /* 0 odd, 1 even */
    int       nlines;
    struct {
        uint8_t  w;   /* window, or LINE_VBI */
        uint16_t src; /* field line (counted from the field's start) */
    } line[1024];
};

/* FP-RAM defaults at reset. Brightness: the data sheet gives 0, which in
   its binary offset format is -127, but the Thriller 3D's driver never
   writes it and expects a normal picture: no offset (127) is taken. */
static void
vpx3225_defaults(vpx3225_t *dev)
{
    static const struct {
        uint16_t addr, value;
    } defaults[] = {
        { FP_GP_CTRL, 0x200 }, /* dflw */
        { FP_INSEL, 0x024 },   /* cis 1, cbw normal */
        { 0x030, 2070 },       /* accref */
        { 0x039, 25 },         /* kilvl */
        { 0x03a, 5 },          /* kilhy */
        { 0x0f8, 0xd30 },      /* dvco -720 */
        { FP_WIN1 + W_VBEG, 12 },
        { FP_WIN1 + W_HLEN, 704 },
        { FP_WIN1 + W_NPIX, 704 },
        { FP_WIN1 + W_BRIGHT, 127 },
        { FP_WIN1 + W_CONTRAST, 32 },
        { FP_WIN2 + W_VBEG, 17 },
        { FP_WIN2 + W_VLINEI, 500 },
        { FP_WIN2 + W_VLINEO, 240 },
        { FP_WIN2 + W_HLEN, 640 },
        { FP_WIN2 + W_NPIX, 640 },
        { FP_WIN2 + W_BRIGHT, 127 },
        { FP_WIN2 + W_CONTRAST, 32 },
        { 0x134, 272 }, /* VBI window */
        { 0x135, 283 },
        { 0x136, 10 },
        { 0x137, 21 },
        { FP_FORMAT, 0x010 }, /* ancillary */
        { 0x151, 40 },        /* pval_start */
        { 0x152, 720 },       /* pval_stop */
        { 0x157, 3000 },      /* tdecframes */
    };

    memset(dev->fp, 0, sizeof(dev->fp));
    for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++)
        dev->fp[defaults[i].addr] = defaults[i].value;
    for (int w = 0; w < 2; w++)
        memcpy(dev->win[w], &dev->fp[w ? FP_WIN2 : FP_WIN1], sizeof(dev->win[w]));
}

/* Locked: a source with sync (snow -- a TV card's tuner off any station --
   or no source at all is none). */
static int
vpx3225_signal(const vpx3225_t *dev)
{
    return (dev->src != NULL) && vinput_has_signal(dev->src);
}

static int
vpx3225_pal(const vpx3225_t *dev)
{
    return dev->src ? vinput_is_pal(dev->src) : 0;
}

/* An FP-RAM word as the FP answers it. */
static uint16_t
vpx3225_fp_read(vpx3225_t *dev, uint16_t addr)
{
    addr &= FP_SIZE - 1;
    switch (addr) {
        case FP_ASR:
            /* Locked and interlaced with a source; else no signal and no
               vertical sync. */
            return vpx3225_signal(dev) ? 0x083 : 0x104;
        case FP_NLPF:
            return vpx3225_pal(dev) ? 312 : 262;
        case FP_SAMPL:
            return vpx3225_signal(dev) ? 768 : 0;
        case FP_BAMPL:
            return vpx3225_signal(dev) ? 0x200 : 0;
        case FP_VERSION:
            return 0x110; /* not documented: release 1, revision 10h */
        case FP_XLCK:
            return (dev->fp[FP_XLCK] && vpx3225_signal(dev)) ? 4095 : 0;
        case FP_ADJUST:
            return 0;
        case FP_VACT1:
        case FP_VACT2:
            return 0;
        case FP_INFO:
            return dev->fp[FP_CONTROL] & 0x004;
        case FP3220_STATUS:
            if (dev->chip != VPX_3220A)
                return dev->fp[addr];
            /* data sheet: 4:2 the standard found (000 PAL B/G, 001 NTSC M),
               5 no video, 9:6 the recognition score, 10 625 lines */
            return vpx3225_signal(dev) ? (vpx3225_pal(dev) ? 0x7c0 : 0x3c4) : 0x020;
        case 0x0f1:
            if (dev->chip != VPX_3220A)
                return dev->fp[addr];
            /* Info Word: 5:3 the active standard, 6 625 lines */
            return vpx3225_pal(dev) ? 0x040 : 0x008;
        default:
            return dev->fp[addr];
    }
}

static void
vpx3225_fp_write(vpx3225_t *dev, uint16_t addr, uint16_t value)
{
    addr &= FP_SIZE - 1;
    value &= 0x0fff;
    vpx3225_log("VPX3225: FP[%03X] = %03X\n", addr, value);
    if ((dev->chip == VPX_3220A) && (addr == 0x0f0)) {
        if (value & 0x020)
            memcpy(dev->win3220, &dev->fp[0x088], sizeof(dev->win3220));
        dev->fp[addr] = value & ~0x072; /* the latch bits clear themselves */
        return;
    }
    if ((dev->chip == VPX_3220A) && (addr == 0x0f2)) {
        /* TVstndWr: bit 4 (lattv) latches the standard and is "reset
           automatically" (data sheet); Cirrus's PX322X.DRV polls for it */
        dev->fp[addr] = value & ~0x010;
        return;
    }
    switch (addr) {
        case FP_SDT:
        case FP_INSEL:
            /* Bit 11 reads 1 once the FP has switched over (at once). */
            dev->fp[addr] = value | 0x800;
            break;
        case FP_CONTROL:
            if (value & 0x020)
                memcpy(dev->win[0], &dev->fp[FP_WIN1], sizeof(dev->win[0]));
            if (value & 0x040)
                memcpy(dev->win[1], &dev->fp[FP_WIN2], sizeof(dev->win[1]));
            /* The latch bits clear themselves. */
            dev->fp[addr] = value & ~0xc60;
            break;
        case FP_VBI + V_CONTROL:
            /* vbicontrol: vbilatch (bit 11) clears once the VBI window is
               taken over; drivers poll for it. */
            dev->fp[addr] = value & ~0x800;
            if (value & 0x800)
                memcpy(dev->vbi, &dev->fp[FP_VBI], sizeof(dev->vbi));
            break;
        case FP_ASR:
        case FP_NLPF:
        case FP_SAMPL:
        case FP_BAMPL:
        case FP_VERSION:
        case FP_ADJUST:
        case FP_INFO:
            break;
        default:
            dev->fp[addr] = value;
            break;
    }
}

static uint8_t
vpx3225_reg_read(vpx3225_t *dev, uint8_t reg)
{
    switch (reg) {
        case I2C_JEDEC:
            return 0xec; /* Intermetall */
        case I2C_PARTLO:
            return (dev->chip == VPX_3220A) ? 0x80 : 0x30; /* 4680h: VPX 3220A, 7230h: VPX 3225D */
        case I2C_PARTHI:
            return (dev->chip == VPX_3220A) ? 0x46 : 0x72;
        case I2C_JEDEC2:
            return (uint8_t) dev->field; /* ifield */
        default:
            if (reg == dev->r_fpsta) /* never busy; the 3220A's 7:3 read 1 */
                return (dev->chip == VPX_3220A) ? 0xf8 : 0x00;
            return dev->regs[reg];
    }
}

static uint8_t
vpx3225_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    vpx3225_t *dev = (vpx3225_t *) priv;

    dev->byte = 0;
    if (!read)
        dev->sub_pending = 1;
    else if (dev->sub == dev->r_fpdat)
        dev->fp_data = vpx3225_fp_read(dev, dev->fp_rd);
    return 1;
}

static uint8_t
vpx3225_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    vpx3225_t *dev = (vpx3225_t *) priv;
    uint8_t    ret;

    if (dev->sub == dev->r_fpdat) {
        /* High byte first; the address moves on after the low one. */
        if (!dev->byte)
            ret = dev->fp_data >> 8;
        else {
            ret = dev->fp_data & 0xff;
            vpx3225_log("VPX3225: FP[%03X] -> %03X\n", dev->fp_rd, dev->fp_data);
            dev->fp_rd   = (dev->fp_rd + 1) & (FP_SIZE - 1);
            dev->fp_data = vpx3225_fp_read(dev, dev->fp_rd);
        }
        dev->byte ^= 1;
        return ret;
    }
    ret = vpx3225_reg_read(dev, dev->sub);
    vpx3225_log("VPX3225: read(%02X) = %02X\n", dev->sub, ret);
    dev->sub++;
    return ret;
}

static uint8_t
vpx3225_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    vpx3225_t *dev = (vpx3225_t *) priv;

    if (dev->sub_pending) {
        dev->sub         = data;
        dev->sub_pending = 0;
        dev->byte        = 0;
        return 1;
    }
    if ((dev->sub == dev->r_fprd) || (dev->sub == dev->r_fpwr) || (dev->sub == dev->r_fpdat)) {
        /* 16-bit registers, high byte first. */
        if (!dev->byte) {
            dev->word = (uint16_t) (data << 8);
            dev->byte = 1;
            return 1;
        }
        dev->word |= data;
        dev->byte = 0;
        if (dev->sub == dev->r_fprd)
            dev->fp_rd = dev->word & (FP_SIZE - 1);
        else if (dev->sub == dev->r_fpwr)
            dev->fp_wr = dev->word & (FP_SIZE - 1);
        else {
            vpx3225_fp_write(dev, dev->fp_wr, dev->word);
            dev->fp_wr = (dev->fp_wr + 1) & (FP_SIZE - 1);
        }
        return 1;
    }
    vpx3225_log("VPX3225: write(%02X, %02X)\n", dev->sub, data);
    dev->regs[dev->sub] = data;
    dev->sub++;
    return 1;
}

static void
vpx3225_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    vpx3225_t *dev = (vpx3225_t *) priv;

    dev->sub_pending = 0;
    dev->byte        = 0;
}

/* The field's first line with picture: vid_vinput.c's line 0. */
static int
vpx3225_first_active(const vpx3225_t *dev)
{
    return vpx3225_pal(dev) ? 23 : 22;
}

/* The field's first line after the vertical sync interval (VREF), the
   smallest Vertical Begin the data sheet allows: 10 for 525-line
   standards, 7 for 625. */
static int
vpx3225_first_line(const vpx3225_t *dev)
{
    return vpx3225_pal(dev) ? 7 : 10;
}

int
vpx3225_line_row(vpx3225_t *dev, int line)
{
    if ((line < 0) || (line >= dev->nlines))
        return -1;
    return dev->line[line].src - vpx3225_first_line(dev);
}

/* The VBI window's lines come out ahead of the picture's with VACT active
   (2.13; unless vbicontrol bit 2 blanks them), so a capture port stores them
   too: 3dfx's VfW driver sets 16 (7-22) and starts the picture 16 lines into
   its buffer. The even field's are counted through the frame: 320 is line 7
   in PAL, 272 line 10 in NTSC (the data sheet's defaults). A window running
   into the picture ends at it (not documented: the data sheet asks for two
   lines between them). */
static void
vpx3225_layout_vbi(vpx3225_t *dev, int video, int total)
{
    int first = dev->field ? dev->vbi[V_START_EVEN] : dev->vbi[V_START_ODD];
    int last  = dev->field ? dev->vbi[V_END_EVEN] : dev->vbi[V_END_ODD];

    if ((dev->chip == VPX_3220A) || ((dev->vbi[V_CONTROL] & 5) != 1))
        return;
    if (dev->field) {
        const int odd = vpx3225_pal(dev) ? 313 : 262;

        first -= odd;
        last -= odd;
    }
    if (first < 3)
        first = 3;
    if (last > total)
        last = total;
    for (int l = first; (l <= last) && (l < video); l++) {
        dev->line[dev->nlines].w   = LINE_VBI;
        dev->line[dev->nlines].src = (uint16_t) l;
        dev->nlines++;
    }
}

/* Lays out the field's output lines: the VBI window's, then each enabled
   window's, in the order they come in the field. */
static void
vpx3225_layout(vpx3225_t *dev)
{
    int order[2] = { 0, 1 };
    int total    = vpx3225_pal(dev) ? 312 : 262;
    int video    = total + 1; /* the picture's first line */

    if ((dev->win[1][W_VBEG] & 0x1ff) < (dev->win[0][W_VBEG] & 0x1ff)) {
        order[0] = 1;
        order[1] = 0;
    }
    dev->nlines = 0;
    for (int k = 0; k < 2; k++) {
        const uint16_t *w     = dev->win[order[k]];
        const int       off   = (w[W_VLINEI] >> 10) & 3;

        if ((off != 3) && !((off == 2) && dev->field) && !((off == 1) && !dev->field) && (w[W_VLINEO] & 0x1ff)) {
            video = w[W_VBEG] & 0x1ff;
            break;
        }
    }
    vpx3225_layout_vbi(dev, video, total);
    for (int k = 0; k < 2; k++) {
        const uint16_t *w     = dev->win[order[k]];
        int             vbeg  = w[W_VBEG] & 0x1ff;
        int             vin   = w[W_VLINEI] & 0x1ff;
        int             vout  = w[W_VLINEO] & 0x1ff;
        int             flags = (w[W_VLINEI] >> 10) & 3;

        if ((flags == 3) || ((flags == 2) && dev->field) || ((flags == 1) && !dev->field))
            continue;
        if (vbeg + vin > total)
            vin = total - vbeg;
        if (vout > vin)
            vout = vin;
        for (int i = 0; (i < vout) && (dev->nlines < 1024); i++) {
            dev->line[dev->nlines].w   = (uint8_t) order[k];
            dev->line[dev->nlines].src = (uint16_t) (vbeg + (i * vin) / vout);
            dev->nlines++;
        }
    }
}

/* A VBI line as the port sends it: 570 pixels of raw samples, or the slicer's
   packet (64 pixels, or FP 139h's). The source's teletext and captions aren't
   put in: raw samples are blank and the packet's bytes 0, each nibble sent
   twice with the lowest bit inverted (2.13.2). What the chip fills an empty
   packet with isn't documented. */
static int
vpx3225_vbi_line(const vpx3225_t *dev, uint8_t *dst)
{
    int     n = 570;
    uint8_t v = 16;

    if (dev->vbi[V_CONTROL] & 2) {
        n = dev->fp[FP_SLSIZE] ? (dev->fp[FP_SLSIZE] & 0x7e) : 64;
        v = 0x01;
    }
    memset(dst, v, n * 2);
    return n * 2;
}

static inline uint8_t
vpx3225_clamp(int v, int lo, int hi)
{
    return (uint8_t) ((v < lo) ? lo : ((v > hi) ? hi : v));
}

int
vpx3225_line(vpx3225_t *dev, int line, uint8_t *dst)
{
    const uint16_t *w;
    const uint8_t  *src = NULL;
    int             npix, hbeg, hlen, swap_c, chroma_first, contrast, bright, lo, hi, a, width;

    if ((line < 0) || (line >= dev->nlines))
        return 0;
    if (dev->line[line].w == LINE_VBI)
        return vpx3225_vbi_line(dev, dst);
    w    = dev->win[dev->line[line].w];
    npix = w[W_NPIX] & 0x7fe;
    if (npix < 32)
        npix = 32;
    if (npix > 864)
        npix = 864;
    hbeg = w[W_HBEG] & 0x7ff;
    hlen = w[W_HLEN] & 0x7fe;
    if (hbeg >= npix)
        return 0;
    if (hbeg + hlen > npix)
        hlen = (npix - hbeg) & ~1;
    swap_c       = (w[W_PEAKING] & 0x100) != 0;
    /* On the 8-bit port (double clock, fig. 2-24) a pixel is its chroma
       sample, then its luma; the shuffler swaps the two. A line's first
       chroma sample is Cb (2.5). */
    chroma_first = !(dev->fp[FP_FORMAT] & 0x004);
    contrast     = (w[W_CONTRAST] & 0x400) ? 32 : (w[W_CONTRAST] & 0x3f);
    bright       = (w[W_CONTRAST] & 0x200) ? 0 : ((w[W_BRIGHT] & 0xff) - 127);
    lo           = (dev->fp[FP_FORMAT] & 0x100) ? 0 : 1;
    hi           = (dev->fp[FP_FORMAT] & 0x100) ? 255 : 254;

    if (dev->src) {
        a = dev->line[line].src - vpx3225_first_active(dev);
        if ((a >= 0) && (a < vinput_field_lines(dev->src)))
            src = vinput_line(dev->src, a);
    }
    width = dev->src ? vinput_width(dev->src) : 720;

    for (int p = 0; p < hlen; p += 2) {
        uint8_t y[2], cb = 128, cr = 128;
        for (int k = 0; k < 2; k++) {
            int x = ((hbeg + p + k) * width) / npix;
            if (x >= width)
                x = width - 1;
            if (src) {
                y[k] = src[x * 2];
                if (!k) {
                    int pair = (x & ~1) * 2;
                    cb       = src[pair + 1];
                    cr       = src[pair + 3];
                }
            } else
                y[k] = 16;
            y[k] = vpx3225_clamp(((y[k] * contrast) >> 5) + bright, lo, hi);
        }
        if (swap_c) {
            uint8_t t = cb;
            cb        = cr;
            cr        = t;
        }
        cb = vpx3225_clamp(cb, lo, hi);
        cr = vpx3225_clamp(cr, lo, hi);
        if (chroma_first) {
            *dst++ = cb;
            *dst++ = y[0];
            *dst++ = cr;
            *dst++ = y[1];
        } else {
            *dst++ = y[0];
            *dst++ = cb;
            *dst++ = y[1];
            *dst++ = cr;
        }
    }
    return hlen * 2;
}

/* The video port drives the picture unless the VPX is in a low power mode
   (I2C AAh bits 1:0 not 00: "outputs tri-stated", 2.17). 3dfx's FM radio
   (VPXVPEHW/VCAPDEV) steps AAh to 43h and leaves it there; its TV and
   recording paths end at 40h. OENA (F2h) is not taken into account: 3dfx's
   recording path clears it (09h -> 00h) and still records, so on the 3500 TV
   it is not what gates the VMI port. */
int
vpx3225_port_active(const vpx3225_t *dev)
{
    if (dev->chip == VPX_3220A)
        return 1;
    return !(dev->regs[I2C_LLC] & 0x03);
}

int
vpx3225_field_lines(vpx3225_t *dev)
{
    return dev->nlines;
}

int
vpx3225_field(const vpx3225_t *dev)
{
    return dev->field;
}

void
vpx3225_next_field(vpx3225_t *dev)
{
    if (dev->src) {
        vinput_next_field(dev->src);
        dev->field = vinput_field(dev->src);
    } else
        dev->field ^= 1;
    dev->fp[FP_VCNT] = (dev->fp[FP_VCNT] + 1) & 0xfff;
    vpx3225_layout(dev);
}

void
vpx3225_set_source(vpx3225_t *dev, vinput_t *src)
{
    if (dev)
        dev->src = src;
}

/* The VPX 3220A's window 1 (data sheet, July 1996, 3.3 and the FP register
   table: 088h vertical begin 8:0 -- a field line, 7 the first allowed --,
   089h lines in 8:0 with the field flag 11:10 (00 both fields, 10 odd only,
   01 even only, 11 disabled), 08Ah lines out 8:0 (no more than in: lines
   are dropped, nearest neighbour), 08Bh horizontal begin, 08Ch horizontal
   length, 08Dh the number of active pixels a line is scaled to). The
   window is cut from the scaled line: HLength pixels from HBegin. Values
   take effect when 0F0h bit 5 latches them. 0 when not a VPX 3220A or never
   latched. */
int
vpx3220_window(const vpx3225_t *dev, vpx_window_t *w)
{
    const uint16_t *r = dev ? dev->win3220 : NULL; /* 088h-08Dh as latched */

    if (!dev || (dev->chip != VPX_3220A) || !(r[5] & 0x7ff) || !(r[4] & 0x7ff))
        return 0;
    w->npix   = r[5] & 0x7ff;
    w->hbeg   = r[3] & 0x7ff;
    w->hlen   = r[4] & 0x7ff;
    w->lin    = r[1] & 0x1ff;
    w->lout   = r[2] & 0x1ff;
    w->fields = (r[1] >> 10) & 3;
    /* window lines above the first active one (negative: it begins inside
       the picture) */
    w->lead = vpx3225_first_active(dev) - (r[0] & 0x1ff);
    return 1;
}

/* FP 021h insel bits 1:0 (the luma input: 0 VIN3, 1 VIN2, 2 VIN1) and FP
   020h sdt bit 6 (S-VHS: chroma on CIN or VIN1). */
int
vpx3225_input(const vpx3225_t *dev, int *svhs)
{
    if (svhs)
        *svhs = dev ? !!(dev->fp[FP_SDT] & 0x040) : 0;
    return dev ? (dev->fp[FP_INSEL] & 3) : 0;
}

int
vpx3225_has_signal(const vpx3225_t *dev)
{
    return dev && dev->src && vinput_has_signal(dev->src);
}

vpx3225_t *
vpx3225_init(void *i2c, uint8_t addr, vinput_t *src)
{
    return vpx32xx_init(i2c, addr, src, VPX_3225D);
}

vpx3225_t *
vpx32xx_init(void *i2c, uint8_t addr, vinput_t *src, int chip)
{
    vpx3225_t *dev = (vpx3225_t *) calloc(1, sizeof(vpx3225_t));

    dev->i2c  = i2c;
    dev->addr = addr;
    dev->src  = src;
    dev->chip = chip;
    if (chip == VPX_3220A) {
        dev->r_fprd  = I2C3220_FPRD;
        dev->r_fpwr  = I2C3220_FPWR;
        dev->r_fpdat = I2C3220_FPDAT;
        dev->r_fpsta = I2C3220_FPSTA;
    } else {
        dev->r_fprd  = I2C_FPRD;
        dev->r_fpwr  = I2C_FPWR;
        dev->r_fpdat = I2C_FPDAT;
        dev->r_fpsta = I2C_FPSTA;
    }
    vpx3225_defaults(dev);
    vpx3225_layout(dev);
    i2c_sethandler(dev->i2c, dev->addr, 1, vpx3225_start, vpx3225_read, vpx3225_write, vpx3225_stop, dev);
    pclog("VPX%s: at I2C %02Xh, %s\n", (chip == VPX_3220A) ? "3220A" : "3225D", addr << 1, src ? (vinput_is_pal(src) ? "PAL source" : "NTSC source") : "no signal");

    return dev;
}

void
vpx3225_close(vpx3225_t *dev)
{
    if (!dev)
        return;
    i2c_removehandler(dev->i2c, dev->addr, 1, vpx3225_start, vpx3225_read, vpx3225_write, vpx3225_stop, dev);
    free(dev);
}
