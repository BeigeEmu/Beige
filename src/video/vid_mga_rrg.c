/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The MGA-G100/G200 video-in port and CODEC interface, and the
 *          Matrox Rainbow Runner G-series add-on that uses them.
 *
 *          The chip side is the same block on the MGA-G100 and MGA-G200:
 *            3E00h VINCTL0, 3E04h VINCTL1   window capture, VBI, pitch, bypass
 *            3E08h/3E0Ch VBIADDR0/1, 3E10h/3E14h VINADDR0/1
 *            3E18h VINNEXTWIN, 3E1Ch VINCTL (soft enable)
 *            3E30h VSTATUS, 3E34h VICLEAR, 3E38h VIEN
 *            3E40h CODECCTL, 3E44h CODECADDR, 3E48h CODECHOSTPTR,
 *            3E4Ch CODECHARDPTR, 3E50h CODECLCODE
 *          The grabber is field based and one-shot: a window programmed
 *          between two video-in vsyncs captures the field after the next
 *          vsync, as 4:2:2 straight to memory (vinbypass) or converted to
 *          RGB 565. The video interrupts (VSTATUS & VIEN) go to INTA.
 *          CODEC commands are qwords in the frame buffer, run when
 *          cmdexectrig is written; writes are words of address << 8 | data,
 *          reads are packed into the read data area; a stop command posts
 *          cmdcmplpen, a pause holds the rest until the next end of field.
 *          Where the command and read data areas sit is not known for
 *          certain: here they follow the compressed data area (codecstart + its
 *          size, then 512 bytes on) -- an inference, logged.
 *
 *          The Rainbow Runner G (763-04 rev A, photo in Info\Specs\Video\
 *          Video Capture\Boards\Matrox Rainbow Runner G): a Samsung KS0127
 *          decoder (SEC 913D) whose 4:2:2 output feeds the graphics chip's
 *          VIN port, a Zoran ZR36060 JPEG codec on its CODEC interface, a
 *          Micronas MSP 3440G sound processor, a Philips FI1236 MK2 tuner
 *          (FI1216 MK2 on PAL boards), crystals 24.576 MHz (decoder) and
 *          18.432 MHz (MSP). The decoder, tuner and MSP sit on one I2C bus
 *          (the Marvel/Linux project's description), the KS0127 at D8h
 *          (Linux's ks0127.c: D8h on the add-on, DAh on the Marvel's
 *          board); this model puts that bus on the DAC's MISC<1:0> pins
 *          (XGENIODATA bit 4 data, bit 5 clock), the pins Linux's matroxfb
 *          uses for the G200's TV encoder bus. Matrox's own drivers (display
 *          5.55, Video Tools 1.54) confirm it: they drive that bus, find the
 *          KS0127 at D8h, the MSP at 80h, the tuner at C2h, and the board's
 *          MGA-TVO (Maven) TV-out encoder at 36h, which MGAU.VXD needs to see
 *          before it calls the board a Rainbow Runner.
 *          The CODEC flip-flop (CODECCTL miscctl): bit 2 the ZR36060's
 *          RESET#, bit 3 its SLEEP# (Marvel/Linux's board notes, the only
 *          two it confirms). The ZR36060 answers its host interface (ADDR
 *          1/2 the 10-bit address, 3 the data, 0 the code FIFO) from a
 *          1 KB register file: device ID 33h, revision 01h, Load never
 *          busy; vid_zr36060.c compresses and decompresses (MJPEG capture
 *          and playback through the CODEC interface).
 *
 *          The KS0127 (data sheet "KS0127B", Info\Specs\Video\Video
 *          Capture\Samsung): registers 00h-3Fh, gamma tables beyond;
 *          STAT from the source (CHIPID 1 = KS0127, NOVID, FFRDET 60 Hz,
 *          PALDET, CDET/HLOCK/CLOCK on a signal), CMDE's low nibble 0 (a
 *          KS0127, not a 0127B), INSEL picking the socket (1 = AY1 the
 *          tuner, 2 = AY2 the composite socket, 8 the S-Video socket, as
 *          Matrox's RRCTRL.VXD sets them), HSCL/VSCL
 *          scaling the lines it sends, POWDN stopping them; VBICTL/VBIL
 *          (20h, 23h-26h) choose the VBI lines it sends -- the source's
 *          own (vid_vbi.c: captions, teletext) as raw 27 MHz samples or
 *          sliced bytes -- and CCDAT1/2 (21h/22h) hold the last caption
 *          pair.
 *
 *          BEIGE_TV_LOG=1 logs the board's parts, BEIGE_MGA_VIN_LOG=1 the
 *          port and CODEC interface.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/i2c.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vinput.h>
#include <beige/vid_vbi.h>
#include <beige/vid_tv.h>
#include <beige/vid_mga_rrg.h>
#include <beige/vid_zr36060.h>
#include <beige/sound.h>
#include <beige/plat_unused.h>

/* --- Logging ------------------------------------------------------------- */

static int
vin_log_on(void)
{
    static int on = -1;

    if (on < 0) {
        const char *e = getenv("BEIGE_MGA_VIN_LOG");
        on            = (e && (*e != '0')) ? 1 : 0;
    }
    return on;
}

static void
vin_log(const char *fmt, ...)
{
    va_list ap;

    if (vin_log_on()) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static void
rrg_log(const char *fmt, ...)
{
    static int on = -1;
    va_list    ap;

    if (on < 0)
        on = (getenv("BEIGE_TV_LOG") != NULL) || vin_log_on();
    if (on) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

/* --- Samsung KS0127 ------------------------------------------------------ */

#define KS_STAT   0x00
#define KS_CMDA   0x01
#define KS_CMDB   0x02
#define KS_CMDD   0x04 /* bits 4:3 INPSL: 1 = digital video on the EXV port */
#define KS_HAVB   0x05
#define KS_HAVE   0x06
#define KS_HXTRA  0x0c
#define KS_HSCLL  0x1a
#define KS_HSCLH  0x1b
#define KS_VSCLL  0x1c
#define KS_VSCLH  0x1d
#define KS_OFMTA  0x1e
#define KS_CMDE   0x3d
#define KS_VBICTL 0x20 /* VBCVBS, VYFMT[1:0], VBINSRT, ODDEN, EVENEN, ODDOS[1:0] */
#define KS_CCDAT1 0x21
#define KS_CCDAT2 0x22
#define KS_VBIL30 0x23 /* VBIL0-VBIL15, two bits a line, 23h-26h */

typedef struct ks0127_t {
    uint8_t regs[256];
    uint8_t index;
    int     pos;
    int     signal; /* the source the socket carries has sync */
    int     pal;
    uint8_t ccdat[2]; /* the last closed caption pair sliced, as CCDAT1/2 read */
} ks0127_t;

static void
ks0127_reset(ks0127_t *ks)
{
    memset(ks->regs, 0, sizeof(ks->regs));
    /* the data sheet's power-on values (Table 14) */
    ks->regs[KS_CMDA]  = 0x2c;
    ks->regs[KS_CMDB]  = 0x20;
    ks->regs[0x0b]     = 0x50; /* AGC */
    ks->regs[0x12]     = 0x08; /* CHROMA */
    ks->regs[0x19]     = 0x03; /* VERTIC */
    ks->regs[KS_VSCLL] = 0xfc;
    ks->regs[KS_VSCLH] = 0xff;
    ks->regs[0x2a]     = 0x33; /* UVOFFL */
    ks->regs[0x2d]     = 0x23; /* VAVB */
    ks->regs[0x2e]     = 0x82; /* VAVE */
    ks->regs[0x32]     = 0x10;
    ks->regs[0x33]     = 0x80;
    ks->regs[0x34]     = 0x80;
    ks->regs[0x35]     = 0x10;
    ks->regs[0x36]     = 0x80;
    ks->regs[0x37]     = 0x80;
    ks->regs[KS_CMDE]  = 0x00; /* CHIPREVID 0: KS0127 */
    ks->index          = 0;
    ks->pos            = 0;
    ks->ccdat[0] = ks->ccdat[1] = 0;
}

/* The VBIL processing code of a line of the field (1-based, the field's own
   numbering: line 273 of a 525-line frame is line 10 of the second field).
   VBIL1-VBIL15 are lines 10-24 (60 Hz) or 7-21 (50 Hz) of the second field;
   ODDOS moves the first field's by -1..+2 (1: none). VBIL0 is every other
   line. */
static int
ks0127_vbil(const ks0127_t *ks, int field, int line)
{
    int first = ks->pal ? 7 : 10;
    int n;

    if (field == 0)
        first += (ks->regs[KS_VBICTL] & 3) - 1;
    n = line - first + 1;
    if ((n < 1) || (n > 15))
        n = 0;
    return (ks->regs[KS_VBIL30 + (n >> 2)] >> ((n & 3) * 2)) & 3;
}

/* Whether the line is one of VBIL1-15's. */
static int
ks0127_vbil_in(const ks0127_t *ks, int field, int line)
{
    int first = ks->pal ? 7 : 10;

    if (field == 0)
        first += (ks->regs[KS_VBICTL] & 3) - 1;
    return (line >= first) && (line < first + 15);
}

/* VBI processing on for the field (ODDEN for the first, EVENEN the second). */
static int
ks0127_vbi_on(const ks0127_t *ks, int field)
{
    return !!(ks->regs[KS_VBICTL] & (field ? 0x04 : 0x08));
}

static uint8_t
ks0127_reg_read(const ks0127_t *ks, uint8_t reg)
{
    switch (reg) {
        case KS_STAT:
            {
                uint8_t s = 0x80; /* CHIPID: KS0127 */

                if (!ks->signal)
                    s |= 0x20; /* NOVID */
                else {
                    s |= 0x07; /* CDET, HLOCK, CLOCK */
                    if (ks->pal)
                        s |= 0x08; /* PALDET */
                }
                if (!ks->pal)
                    s |= 0x10; /* FFRDET: 60 Hz */
                return s;
            }
        case KS_CMDE:
            return ks->regs[KS_CMDE] & 0xf0; /* CHIPREVID 0 */
        case KS_CCDAT1:
        case KS_CCDAT2:
            return ks->ccdat[reg - KS_CCDAT1];
        default:
            return ks->regs[reg];
    }
}

static uint8_t
ks0127_i2c_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    ks0127_t *ks = (ks0127_t *) priv;

    if (!read)
        ks->pos = 0;
    return 1;
}

static uint8_t
ks0127_i2c_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    ks0127_t     *ks  = (ks0127_t *) priv;
    const uint8_t ret = ks0127_reg_read(ks, ks->index);

    rrg_log("KS0127: read %02X = %02X\n", ks->index, ret);
    ks->index++;
    return ret;
}

static uint8_t
ks0127_i2c_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    ks0127_t *ks = (ks0127_t *) priv;

    if (ks->pos++ == 0) {
        ks->index = data;
        return 1;
    }
    rrg_log("KS0127: %02X = %02X\n", ks->index, data);
    ks->regs[ks->index++] = data;
    return 1;
}

static void
ks0127_i2c_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    ks0127_t *ks = (ks0127_t *) priv;

    ks->pos = 0;
}

/* --- MGA-TVO (Maven) ------------------------------------------------------ */

/* The RR-G's TV-out encoder, at 1Bh on the same bus. Matrox's display driver
   (MGAU.VXD 5.55: its board probe at 36h then 34h) reads its version register
   B2h and, finding it, reports the board as a Rainbow Runner to RRAPI.DLL
   (ExtEscape 8009h bit 3); without it the Video Tools find no board at all.
   Its register reads are reversed, as Linux's matroxfb_maven has them: START,
   address with the read bit, the master then sends the register (the Maven
   ACKs it), reads the value and NACKs. Writes are plain: register, data...
   Only the register file is kept: nothing is encoded. */
#define MAVEN_VERSION 0x13 /* MGA-TVO-B; MGAU's tables know 11h, 13h and 14h */

typedef struct maven_t {
    uint8_t regs[256];
    uint8_t index;
    uint8_t pos;     /* bytes of a write transfer */
    uint8_t want_ix; /* a read transfer still waiting for its register */
} maven_t;

static void
maven_reset(maven_t *m)
{
    memset(m->regs, 0, sizeof(m->regs));
    m->regs[0xb2] = MAVEN_VERSION;
    m->index = m->pos = m->want_ix = 0;
}

static uint8_t
maven_i2c_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    maven_t *m = (maven_t *) priv;

    m->pos     = 0;
    m->want_ix = read;
    return 1;
}

static uint8_t
maven_i2c_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    maven_t *m = (maven_t *) priv;
    uint8_t  ret;

    if (m->want_ix)
        return 0xff; /* SDA left to the master's register byte */
    ret = (m->index == 0xb2) ? MAVEN_VERSION : m->regs[m->index];
    rrg_log("Maven: read %02X = %02X\n", m->index, ret);
    m->index++;
    return ret;
}

static uint8_t
maven_i2c_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    maven_t *m = (maven_t *) priv;

    if (m->want_ix) { /* the register of a reversed read */
        m->want_ix = 0;
        m->index   = data;
        return 1;
    }
    if (m->pos++ == 0) {
        m->index = data;
        return 1;
    }
    rrg_log("Maven: %02X = %02X\n", m->index, data);
    m->regs[m->index++] = data;
    return 1;
}

static void
maven_i2c_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    maven_t *m = (maven_t *) priv;

    m->pos = m->want_ix = 0;
}

/* The socket INSEL picks, as Matrox's RRCTRL.VXD sets it: 1 the tuner (AY1),
   2 the composite socket (AY2), 8 the S-Video socket; other composite codes
   are taken as the composite socket, 9-Fh as S-Video. */
static int
ks0127_input(const ks0127_t *ks)
{
    const int insel = ks->regs[KS_CMDB] & 0x0f;

    if (insel == 1)
        return TV_INPUT_TUNER;
    if (insel >= 8)
        return TV_INPUT_SVIDEO;
    return TV_INPUT_COMPOSITE;
}

static int
ks0127_powered(const ks0127_t *ks)
{
    return !(ks->regs[KS_CMDA] & 0x80);
}

/* Pixels a line carries: the 720 of the HAV window scaled by HSCL/2^15
   (0 = no scaling), even. */
static int
ks0127_out_width(const ks0127_t *ks)
{
    const int hscl = (ks->regs[KS_HSCLL] >> 1) | (ks->regs[KS_HSCLH] << 7);
    int       w    = 720;

    if (hscl)
        w = (720 * hscl + 16384) >> 15;
    if (w < 2)
        w = 2;
    return w & ~1;
}

/* Lines a field sends: the source's scaled by VSCL/2^14 (3FFFh and up: all). */
static int
ks0127_out_lines(const ks0127_t *ks, int lines)
{
    const int vscl = (ks->regs[KS_VSCLL] >> 2) | (ks->regs[KS_VSCLH] << 6);

    if ((vscl == 0) || (vscl >= 0x3fff))
        return lines;
    lines = (lines * vscl + 8192) >> 14;
    return (lines < 1) ? 1 : lines;
}

/* --- The port and the board ---------------------------------------------- */

#define VR_VINCTL0      0x00
#define VR_VINCTL1      0x04
#define VR_VBIADDR0     0x08
#define VR_VBIADDR1     0x0c
#define VR_VINADDR0     0x10
#define VR_VINADDR1     0x14
#define VR_VINNEXTWIN   0x18
#define VR_VINCTL       0x1c
#define VR_VSTATUS      0x30
#define VR_VICLEAR      0x34
#define VR_VIEN         0x38
#define VR_CODECCTL     0x40
#define VR_CODECADDR    0x44
#define VR_CODECHOSTPTR 0x48
#define VR_CODECHARDPTR 0x4c
#define VR_CODECLCODE   0x50

#define VS_VINVSYNCPEN  (1 << 0)
#define VS_CMDCMPLPEN   (1 << 1)
#define VS_BLVLPEN      (1 << 2)
#define VS_DCMPEOIPEN   (1 << 3)
#define VS_VINFIELDDETD (1 << 8)
#define VS_VINCAPD      (1 << 9)
#define VS_RAWVBICAPD   (1 << 10)
#define VS_SLCVBICAPD   (1 << 11)
#define VS_CODECSTALLED (1 << 12)

#define CC_CODECEN     (1 << 0)
#define CC_CMDEXECTRIG (1 << 2)
#define CC_DATAIN      (1 << 3)
#define CC_STOPCODEC   (1 << 5)
#define CC_TRANSEN     (1 << 6)

struct mga_vin_t {
    mga_vin_host_t host;

    uint32_t r[0x60 / 4]; /* 3E00h-3E5Fh as written */
    uint32_t vstatus;
    uint32_t vien;
    uint8_t  miscctl;     /* the board's CODEC flip-flop */
    int      armed[2];    /* a window triggered (VINNEXTWIN) since its last capture */
    int      cap_win;     /* the window capturing the field now arriving, -1 none */
    int      cmd_pause;   /* a paused command list: the qword to go on from, -1 none */
    int      cmd_rd;      /* read data area qword pointer */
    int      xfer_field;  /* compressed data of a field is being transferred */
    int      xfer_stopped; /* stopcodec: the field is over, no more until re-enabled */
    uint32_t xfer_acc;    /* decompression: the last bytes sent, for the FFD9 watch */
    uint32_t xfer_fields;

    /* the Rainbow Runner G */
    int            board;
    void          *i2c;    /* i2c_gpio on MISC<1:0> */
    ks0127_t       ks;
    maven_t        mav;
    zr36060_t     *zr;
    tvtuner_t     *tuner;
    msp34xx_t     *msp;
    tv_chanlist_t *chans;
    vinput_src_t  *snow;
    tv_chan_t     *tuned;
    vinput_t      *vin;
    pc_timer_t     timer;
    int            plan;
    uint8_t        misc_scl;
    uint8_t        misc_sda;

    /* the audio-out (the MSP's output), cabled to the sound card */
    int           aout;
    void         *snd;
    void         *ain; /* Beige: the signal for the sound card's ADC */
    vinput_src_t *asrc;
    uint64_t      a_pos;
    double        a_frac;
    int16_t      *a_buf;
    int           a_buf_len;
    int16_t       a_last[2];
};

static void
vin_irq(mga_vin_t *v)
{
    if (v->host.irq_update)
        v->host.irq_update(v->host.priv);
}

int
mga_vin_irq(const mga_vin_t *v)
{
    return v && ((v->vstatus & v->vien & 0x0f) != 0);
}

/* VRAM, as the port's memory requests reach it. */
static void
vin_vram_touch(mga_vin_t *v, uint32_t addr, uint32_t len, int write)
{
    svga_t  *svga = v->host.svga;
    uint32_t a;

    if (!len)
        return;
    for (a = addr & ~0xfffu; a < addr + len; a += 0x1000) {
        if (v->host.vram_access)
            v->host.vram_access(v->host.priv, a & svga->vram_mask, write);
        if (write)
            svga->changedvram[(a & svga->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
    }
}

static uint8_t
vin_vram_rb(mga_vin_t *v, uint32_t addr)
{
    return v->host.svga->vram[addr & v->host.svga->vram_mask];
}

static void
vin_vram_wb(mga_vin_t *v, uint32_t addr, uint8_t val)
{
    v->host.svga->vram[addr & v->host.svga->vram_mask] = val;
}

/* --- CODEC interface ----------------------------------------------------- */

static uint32_t
codec_bufsize(const mga_vin_t *v)
{
    return (v->r[VR_CODECADDR >> 2] & 1) ? 0x40000 : 0x20000;
}

static uint32_t
codec_cmd_base(const mga_vin_t *v)
{
    return (v->r[VR_CODECADDR >> 2] & 0x00fffc00) + codec_bufsize(v);
}

static uint8_t
codec_dev_read(mga_vin_t *v, int a)
{
    /* I33 mode puts out address bits 10:8. On the Rainbow Runner G the
       ZR36060 answers with bit 2 set and sees the low two inverted:
       Matrox's RRMJPEG.VXD sends every address as (~a & 7) -- 4 the data,
       5 and 6 the host address, 7 the code FIFO. */
    if ((v->board == MGA_RRG_RRG) && (a & 4))
        return zr36060_read(v->zr, ~a & 3);
    return 0xff;
}

static void
codec_dev_write(mga_vin_t *v, int a, uint8_t val)
{
    if ((v->board == MGA_RRG_RRG) && (a & 4))
        zr36060_write(v->zr, ~a & 3, val);
}

/* Runs the command list from qword 'q' to a stop or a pause. */
static void
codec_run(mga_vin_t *v, int q)
{
    const uint32_t base = codec_cmd_base(v);
    const uint32_t rd   = base + 0x200;
    int            n    = 0;

    vin_vram_touch(v, base, 0x400, 1);
    while ((q < 64) && (n++ < 64)) {
        uint8_t        cmdb[8];
        const uint32_t ca = base + q * 8;
        uint16_t       cmd;
        int            count;

        for (int i = 0; i < 8; i++)
            cmdb[i] = vin_vram_rb(v, ca + i);
        cmd   = cmdb[0] | (cmdb[1] << 8);
        count = cmd & 0xff;
        if (!count)
            count = 256;
        q++;
        vin_log("MGA CODEC: command %04X at +%03X\n", cmd, (q - 1) * 8);

        if (cmd & 0x8000) {
            /* read 'count' times from addr<13:10>, packed into qwords */
            const int a = (cmd >> 10) & 0x0f;
            int       b = 0;

            for (int i = 0; i < count; i++) {
                const uint8_t rv = codec_dev_read(v, a);

                vin_log("MGA CODEC: read addr %X = %02X -> read area +%03X\n", a, rv, v->cmd_rd * 8 + b);
                vin_vram_wb(v, rd + v->cmd_rd * 8 + b, rv);
                if (++b == 8) {
                    b = 0;
                    v->cmd_rd = (v->cmd_rd + 1) & 63;
                }
            }
            if (b)
                v->cmd_rd = (v->cmd_rd + 1) & 63;
        } else {
            /* words of (address << 8 | data), four a qword, from the next qword */
            for (int i = 0; i < count; i++) {
                const uint32_t wa = base + (q + (i >> 2)) * 8 + (i & 3) * 2;
                const uint16_t w  = vin_vram_rb(v, wa) | (vin_vram_rb(v, wa + 1) << 8);

                vin_log("MGA CODEC: write word %04X\n", w);
                codec_dev_write(v, (w >> 8) & 0x0f, w & 0xff);
            }
            q += (count + 3) >> 2;
        }

        if (cmd & 0x0200) { /* stop */
            v->cmd_pause = -1;
            v->vstatus |= VS_CMDCMPLPEN;
            vin_log("MGA CODEC: commands complete\n");
            vin_irq(v);
            return;
        }
        if (cmd & 0x0100) { /* pause until the end of the field */
            v->cmd_pause = q;
            return;
        }
    }
    v->cmd_pause = -1;
}

/* Compressed data, CODEC to frame buffer (codecdatain 1): the code FIFO's
   bytes go into the circular compressed data area at CODECHARDPTR, a dword
   at a time; passing CODECHOSTPTR sets blvlpen. The byte that empties the
   FIFO is the field's last (the CODEC's EOI/LCODE pin): CODECLCODE takes
   the pointer after it, a paused command list goes on, and with stopcodec
   the transfers end there. All of a field moves at once, when it is ready
   or when the transfers are enabled: nothing here takes bus time. */
static void
codec_xfer_in(mga_vin_t *v)
{
    const uint32_t ctl   = v->r[VR_CODECCTL >> 2];
    const uint32_t start = v->r[VR_CODECADDR >> 2] & 0x00fffc00;
    const uint32_t mask  = (codec_bufsize(v) >> 2) - 1;
    const int      fa    = (ctl >> 8) & 7;
    uint32_t       ptr   = v->r[VR_CODECHARDPTR >> 2] & mask;
    const uint32_t host  = v->r[VR_CODECHOSTPTR >> 2] & mask;
    int            n     = 0;
    int            lvl   = 0;

    if ((v->board != MGA_RRG_RRG) || !(ctl & CC_CODECEN) || !(ctl & CC_TRANSEN) || !(ctl & CC_DATAIN) || v->xfer_stopped)
        return;
    if (!zr36060_code_avail(v->zr))
        return;
    while (zr36060_code_avail(v->zr) > 0) {
        uint8_t b[4] = { 0xff, 0xff, 0xff, 0xff };

        for (int i = 0; (i < 4) && (zr36060_code_avail(v->zr) > 0); i++)
            b[i] = codec_dev_read(v, fa);
        vin_vram_touch(v, start + ptr * 4, 4, 1);
        for (int i = 0; i < 4; i++)
            vin_vram_wb(v, start + ptr * 4 + i, b[i]);
        ptr = (ptr + 1) & mask;
        n += 4;
        if (ptr == host)
            lvl = 1;
    }
    v->r[VR_CODECHARDPTR >> 2] = ptr;
    v->r[VR_CODECLCODE >> 2]   = ptr;
    v->xfer_fields++;
    if ((v->xfer_fields <= 4) || !(v->xfer_fields & 63))
        vin_log("MGA CODEC: field %u in, %i bytes, CODECHARDPTR %04X, CODECHOSTPTR %04X%s\n", v->xfer_fields, n, ptr, host,
                lvl ? ", level" : "");
    if (lvl)
        v->vstatus |= VS_BLVLPEN;
    if (ctl & CC_STOPCODEC)
        v->xfer_stopped = 1;
    /* the end of field: the command list goes on */
    if (v->cmd_pause >= 0)
        codec_run(v, v->cmd_pause);
    vin_irq(v);
}

/* Compressed data, frame buffer to CODEC (codecdatain 0): the dwords from
   CODECHARDPTR up to CODECHOSTPTR go to the CODEC's FIFO address, passing
   CODECHOSTPTR sets blvlpen (and nothing is sent beyond it: the chip would
   go on, and software is told to clear codectransen first). With stopcodec
   the interface watches for FFD9h, stops there and sets dcmpeoipen. */
static void
codec_xfer_out(mga_vin_t *v)
{
    const uint32_t ctl   = v->r[VR_CODECCTL >> 2];
    const uint32_t start = v->r[VR_CODECADDR >> 2] & 0x00fffc00;
    const uint32_t mask  = (codec_bufsize(v) >> 2) - 1;
    const int      fa    = (ctl >> 8) & 7;
    uint32_t       ptr   = v->r[VR_CODECHARDPTR >> 2] & mask;
    const uint32_t host  = v->r[VR_CODECHOSTPTR >> 2] & mask;
    int            n     = 0;
    int            eoi   = 0;

    if ((v->board != MGA_RRG_RRG) || !(ctl & CC_CODECEN) || !(ctl & CC_TRANSEN) || (ctl & CC_DATAIN) || v->xfer_stopped)
        return;
    if (ptr == host)
        return;
    vin_vram_touch(v, start, codec_bufsize(v), 0);
    while ((ptr != host) && !eoi) {
        for (int i = 0; i < 4; i++) {
            const uint8_t b = vin_vram_rb(v, start + ptr * 4 + i);

            codec_dev_write(v, fa, b);
            v->xfer_acc = (v->xfer_acc << 8) | b;
            if ((ctl & CC_STOPCODEC) && ((v->xfer_acc & 0xffff) == 0xffd9))
                eoi = 1;
        }
        ptr = (ptr + 1) & mask;
        n += 4;
    }
    v->r[VR_CODECHARDPTR >> 2] = ptr;
    if (ptr == host)
        v->vstatus |= VS_BLVLPEN;
    if (eoi) {
        v->xfer_stopped = 1;
        v->vstatus |= VS_DCMPEOIPEN;
        v->xfer_fields++;
    }
    if ((v->xfer_fields <= 4) || !(v->xfer_fields & 63) || !eoi)
        vin_log("MGA CODEC: %i bytes out, CODECHARDPTR %04X, CODECHOSTPTR %04X%s\n", n, ptr, host, eoi ? ", end of image" : "");
    vin_irq(v);
}

static void
codec_ctl_write(mga_vin_t *v, int byte)
{
    const uint32_t ctl = v->r[VR_CODECCTL >> 2];

    if (byte == 0) {
        if (!(ctl & CC_CODECEN)) {
            /* resets the engine, CODECHARDPTR, its interrupts and enables */
            v->r[VR_CODECHARDPTR >> 2] = 0;
            v->vstatus &= ~(VS_CMDCMPLPEN | VS_BLVLPEN | VS_DCMPEOIPEN);
            v->vien &= ~0x0e;
            v->cmd_pause    = -1;
            v->xfer_stopped = 0;
            v->xfer_acc     = 0;
            vin_irq(v);
            return;
        }
        /* a write of the control byte re-arms transfers that stopcodec ended */
        v->xfer_stopped = 0;
        if (ctl & CC_CMDEXECTRIG) {
            vin_log("MGA CODEC: execute, CODECADDR %08X (commands at %06X)\n", v->r[VR_CODECADDR >> 2], codec_cmd_base(v));
            v->cmd_rd = 0;
            codec_run(v, 0);
        }
        if (ctl & CC_TRANSEN) {
            if (ctl & CC_DATAIN)
                codec_xfer_in(v);
            else
                codec_xfer_out(v);
        }
    } else if ((byte == 3) && (ctl & CC_CODECEN)) {
        v->miscctl = ctl >> 24;
        if (v->board == MGA_RRG_RRG) {
            /* the flip-flop's outputs, as Matrox's RRMJPEG.VXD drives them: bit 2
               RESET# (07h -> 03h -> 07h pulses it), bit 3 SLEEP through an
               inverter (07h -> 0Fh -> 07h: the pulse the chip needs after
               power-up, registers written with it clear), bit 4 START
               (17h while recording) */
            zr36060_set_pins(v->zr, !!(v->miscctl & 0x04), !(v->miscctl & 0x08));
            zr36060_set_start(v->zr, !!(v->miscctl & 0x10));
        }
        vin_log("MGA CODEC: miscctl = %02X\n", v->miscctl);
    }
}

/* --- Video in ------------------------------------------------------------ */

static void
vin_soft_reset(mga_vin_t *v)
{
    v->r[VR_VINCTL0 >> 2]    = 0;
    v->r[VR_VINCTL1 >> 2]    = 0;
    v->r[VR_VINNEXTWIN >> 2] = 0;
    v->armed[0] = v->armed[1] = 0;
    v->cap_win  = -1;
    v->vstatus &= ~(VS_VINVSYNCPEN | VS_VINFIELDDETD | VS_VINCAPD | VS_RAWVBICAPD | VS_SLCVBICAPD);
    v->vien &= ~1;
}

static inline uint16_t
vin_rgb565(int y, int u, int v_)
{
    const int c = (y - 16) * 298;
    const int d = u - 128;
    const int e = v_ - 128;
    int       r = (c + 409 * e + 128) >> 8;
    int       g = (c - 100 * d - 208 * e + 128) >> 8;
    int       b = (c + 516 * d + 128) >> 8;

    r = (r < 0) ? 0 : ((r > 255) ? 255 : r);
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    b = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

/* The field that just ended went to window 'w'. */
static void
vin_capture(mga_vin_t *v, int w)
{
    const uint32_t ctl    = v->r[(VR_VINCTL0 >> 2) + w];
    /* the G200 has no colour space converter in the port: always 4:2:2 as it
       arrives (its VINCTLn has no vinbypass bit) */
    const int      bypass = v->host.g200 || !!(ctl & 0x8000);
    int            pitch  = ((ctl >> 3) & 0x1ff) * 4;
    const uint32_t base   = v->r[(VR_VINADDR0 >> 2) + w] & 0xfffff8;
    int            srcw   = vinput_width(v->vin);
    int            srcl   = vinput_field_lines(v->vin);
    int            width  = ks0127_out_width(&v->ks);
    int            lines  = ks0127_out_lines(&v->ks, srcl);
    const uint8_t *zf     = NULL;

    /* With the decoder taking digital video (CMDD INPSL 1: its EXV port,
       where the ZR36060's video bus arrives; RRCTRL.VXD writes CMDD 09h to
       play a file and 01h for live video) what it scales and sends on is
       the field the ZR36060 decompressed. */
    if ((v->board == MGA_RRG_RRG) && (((v->ks.regs[KS_CMDD] >> 3) & 3) == 1)) {
        zf = zr36060_field_out(v->zr, &srcw, &srcl);
        if (!zf)
            return;
    }
    if (!pitch)
        pitch = 2048;
    if (width > pitch)
        width = pitch;
    vin_vram_touch(v, base, (uint32_t) (lines * pitch * 2), 1);

    for (int l = 0; l < lines; l++) {
        /* without sync the decoder free-runs: what the tuner hears (snow) still comes out */
        const uint8_t *in = zf ? (zf + (size_t) ((l * srcl) / lines) * srcw * 2) : vinput_line(v->vin, (l * srcl) / lines);
        const uint32_t la = base + (uint32_t) (l * pitch * 2);

        for (int p = 0; p < width; p += 2) {
            const int sp = ((p * srcw) / width) & ~1;
            uint8_t   y0 = 16, u = 128, y1 = 16, vv = 128;

            if (in && (sp + 1 < srcw)) {
                y0 = in[sp * 2];
                u  = in[sp * 2 + 1];
                y1 = in[sp * 2 + 2];
                vv = in[sp * 2 + 3];
            }
            if (bypass) {
                vin_vram_wb(v, la + p * 2, y0);
                vin_vram_wb(v, la + p * 2 + 1, u);
                vin_vram_wb(v, la + p * 2 + 2, y1);
                vin_vram_wb(v, la + p * 2 + 3, vv);
            } else {
                const uint16_t c0 = vin_rgb565(y0, u, vv);
                const uint16_t c1 = vin_rgb565(y1, u, vv);

                vin_vram_wb(v, la + p * 2, c0 & 0xff);
                vin_vram_wb(v, la + p * 2 + 1, c0 >> 8);
                vin_vram_wb(v, la + p * 2 + 2, c1 & 0xff);
                vin_vram_wb(v, la + p * 2 + 3, c1 >> 8);
            }
        }
    }
    {
        static int nlog;

        if (!(nlog++ & 63))
            vin_log("MGA VIN: window %i, %ix%i %s at %06X, pitch %i\n", w, width, lines, bypass ? "YUV 4:2:2" : "RGB 565",
                    base, pitch);
    }
}

/* VBI capture (vbicap 01b raw, 11b sliced). The KS0127 sends VBI data on
   the lines its VBIL codes select (VBIL1-15: lines 10-24 of a 60 Hz field,
   7-21 of a 50 Hz one; ODDEN/EVENEN per field): with VBCVBS set the luma
   ADC's samples (27 MHz, in place of the Cb Y Cr Y stream: 1440 a line,
   codes 1-254), else the sliced bits on Y (VYFMT 3: a byte per CK2 clock,
   the first bit on Y7). The port stores what it gets at VBIADDRn: raw, each
   line padded to a qword (1440 bytes already is); sliced, the first 48 Y
   samples of each line. Matrox's RRVBI.VXD programs VBCVBS 1, VYFMT 3,
   VBINSRT 1 (VBICTL FDh), raw capture, and VBIL1-12 = 1 (lines 10-21) for
   closed captions: it slices line 21 itself. Before that (and while
   recording) it scans the raw lines for Macrovision's pseudo-syncs (three
   runs of 7 samples averaging 21 or less on the buffer's fourth line), so
   lines without data must be at blanking level. Levels (inferred from the
   data sheet's "half way level of horizontal sync, typically ADC code 36"):
   blanking 64, peak white 200. */
#define VIN_RAW_VBI_LINES 16
#define VIN_RAW_VBI_BYTES 1440
#define VIN_RAW_VBI_BLANK 0x40
#define VIN_RAW_VBI_WHITE 0xc8
#define VIN_SLC_VBI_BYTES 48
#define VIN_G200_EVEN_SKIP 0x604

static uint8_t
vin_bitrev(uint8_t b)
{
    b = (uint8_t) (((b & 0xf0) >> 4) | ((b & 0x0f) << 4));
    b = (uint8_t) (((b & 0xcc) >> 2) | ((b & 0x33) << 2));
    return (uint8_t) (((b & 0xaa) >> 1) | ((b & 0x55) << 1));
}

/* The VBI lines the decoder sends for the field that just ended, in order;
   returns how many. */
static int
vin_vbi_lines(const mga_vin_t *v, int field, int *lines)
{
    int n = 0;

    if (!ks0127_vbi_on(&v->ks, field) || !(v->ks.regs[KS_VBICTL] & 0x90))
        return 0;
    /* the VBIL1-15 window only: VBIL0 (all other lines) would take the
       whole field, active video included */
    for (int l = 1; (l < 30) && (n < 15); l++)
        if (ks0127_vbil_in(&v->ks, field, l) && ks0127_vbil(&v->ks, field, l))
            lines[n++] = l;
    return n;
}

static void
vin_raw_vbi(mga_vin_t *v, int w, int sliced)
{
    uint32_t            base  = v->r[(VR_VBIADDR0 >> 2) + w] & 0xfffff8;
    const int           field = (vinput_field(v->vin) != 0);
    const int           pal   = v->ks.pal;
    const int           raw   = !!(v->ks.regs[KS_VBICTL] & 0x80); /* VBCVBS */
    const vinput_vbi_t *d     = vinput_vbi(v->vin);
    const int           bpl   = sliced ? VIN_SLC_VBI_BYTES : VIN_RAW_VBI_BYTES;
    int                 lines[16];
    int                 n     = vin_vbi_lines(v, field, lines);
    static uint8_t      buf[VIN_RAW_VBI_BYTES];

    /* The G100's port stores the decoder's VBI lines from the second one on:
       Matrox's RRVBI.VXD has the first stored line as line 11 of a 60 Hz
       field on the G100 (MGAU chip code 4) and line 10 on the G200 (code 5),
       for the same VBIL1-12 window (lines 10-21), so it finds line 21 one
       row earlier on the G100. Inferred from the driver alone. */
    if (!v->host.g200 && (n > 0)) {
        for (int i = 1; i < n; i++)
            lines[i - 1] = lines[i];
        n--;
    }
    if (!n) {
        /* nothing selected: blank lines, so a Macrovision scan finds none */
        if (sliced)
            return;
        n = VIN_RAW_VBI_LINES;
        for (int i = 0; i < n; i++)
            lines[i] = 0;
    }
    /* The G200's port stores an even 60 Hz field's raw VBI 604h bytes on (one
       line and 100 samples): RRVBI.VXD reads that field (VSTATUS vinfielddetd
       set) from VBIADDR + 604h on the G200 (chip code 5) and from VBIADDR on
       the G100 and on later chips, odd fields from VBIADDR everywhere.
       Inferred from the driver alone; what the port stores there is not known
       (blanking here). */
    if (v->host.g200 && field && !pal && !sliced) {
        vin_vram_touch(v, base, VIN_G200_EVEN_SKIP, 1);
        for (uint32_t j = 0; j < VIN_G200_EVEN_SKIP; j++)
            vin_vram_wb(v, base + j, VIN_RAW_VBI_BLANK);
        base += VIN_G200_EVEN_SKIP;
    }
    vin_vram_touch(v, base, (uint32_t) (n * bpl), 1);
    for (int i = 0; i < n; i++) {
        const uint32_t la = base + (uint32_t) (i * bpl);

        if (!lines[i] || !v->ks.signal) {
            memset(buf, sliced ? 0x10 : VIN_RAW_VBI_BLANK, bpl);
        } else if (raw && !sliced) {
            /* the active line from 0H + 122 (60 Hz) or 132 (50 Hz) samples at 13.5 MHz */
            vinput_vbi_raw(v->vin, 0, lines[i], buf, bpl, 27.0e6, (pal ? 132.0 : 122.0) / 13.5, VIN_RAW_VBI_BLANK,
                           VIN_RAW_VBI_WHITE);
        } else {
            /* sliced: the line's bytes as the slicer sends them (first bit on Y7),
               10h (black) where it has none */
            const int code = ks0127_vbil(&v->ks, field, lines[i]);
            int       k    = 0;

            memset(buf, 0x10, bpl);
            if ((code == 1) && d->cc_line && (d->cc_line == lines[i])) {
                buf[k++] = vin_bitrev(d->cc[0]);
                buf[k++] = vin_bitrev(d->cc[1]);
            } else if ((code == 2) && pal) {
                for (int t = 0; t < d->ttx_n; t++) {
                    if (d->ttx_line[t] != lines[i])
                        continue;
                    buf[k++] = vin_bitrev(0x27);
                    for (int j = 0; (j < 42) && (k < bpl); j++)
                        buf[k++] = vin_bitrev(d->ttx[t][j]);
                    break;
                }
            }
            (void) k;
        }
        for (int j = 0; j < bpl; j++)
            vin_vram_wb(v, la + j, buf[j]);
    }
    {
        static int nlog;

        if (!(nlog++ & 63))
            vin_log("MGA VIN: window %i, %s VBI at %06X, %i lines from %i\n", w, sliced ? "sliced" : "raw", base, n, lines[0]);
    }
}

/* The KS0127's CCDAT1/CCDAT2: the pair sliced from a line with VBIL code 1
   in a field with VBI processing on (VBINSRT 1, VYFMT 3), b0 in bit 7. */
static void
ks0127_cc_update(mga_vin_t *v)
{
    const int           field = (vinput_field(v->vin) != 0);
    const vinput_vbi_t *d     = vinput_vbi(v->vin);

    if (!v->ks.signal || !d->cc_line || !ks0127_vbi_on(&v->ks, field) || (ks0127_vbil(&v->ks, field, d->cc_line) != 1))
        return;
    v->ks.ccdat[0] = vin_bitrev(d->cc[0]);
    v->ks.ccdat[1] = vin_bitrev(d->cc[1]);
}

/* What the tuner and sockets now deliver: the source on the decoder's
   socket, and what the MSP hears. */
static void
rrg_tv_update(mga_vin_t *v)
{
    const int     input = ks0127_input(&v->ks);
    tv_chan_t    *ch    = NULL;
    vinput_src_t *src   = NULL;
    int           off   = 0;

    if (!v->chans)
        return;

    if (input == TV_INPUT_TUNER) {
        const int band = tvtuner_band(v->tuner);

        ch = tv_chanlist_find(v->chans, band, tvtuner_freq(v->tuner), &off);
        tvtuner_set_afc(v->tuner, off, ch != NULL);
        src = (ch && (band != TV_BAND_FM)) ? tv_chan_source(v->chans, ch) : v->snow;
    } else {
        ch  = tv_chanlist_input(v->chans, input);
        src = ch ? tv_chan_source(v->chans, ch) : NULL;
    }
    if (ch != v->tuned) {
        if (ch)
            pclog("Rainbow Runner G: %s (%s)\n", ch->name, ch->url);
        v->tuned = ch;
    }
    vinput_set_source(v->vin, src);
    v->ks.signal = vinput_has_signal(v->vin);
    v->ks.pal    = vinput_is_pal(v->vin);

    if (v->msp) {
        tv_chan_t *tch       = NULL;
        int        stereo    = 0;
        int        bilingual = 0;
        int        std;
        const int  fm = (tvtuner_band(v->tuner) == TV_BAND_FM);

        tch = (input == TV_INPUT_TUNER) ? ch : tv_chanlist_find(v->chans, tvtuner_band(v->tuner), tvtuner_freq(v->tuner), &off);
        if (tch && tch->src)
            vinput_src_audio_info(tch->src, &stereo, &bilingual);
        switch (v->plan) {
            case TV_PLAN_PAL_I:
                std = 0x000a;
                break;
            case TV_PLAN_PAL_DK:
            case TV_PLAN_PAL_DK_CN:
                std = 0x0004;
                break;
            case TV_PLAN_NTSC_AIR:
            case TV_PLAN_NTSC_CABLE:
                std = 0x0020;
                break;
            default:
                std = 0x0003;
                break;
        }
        if (fm)
            std = 0x0040;
        msp34xx_set_signal(v->msp, tch != NULL, stereo, bilingual, std);
    }
}

/* A line of the decoder's output (scaled as the KS0127 scales it), for the
   ZR36060's video port. */
static const uint8_t *
rrg_zr_line(void *priv, int line)
{
    mga_vin_t     *v    = (mga_vin_t *) priv;
    const int      srcw = vinput_width(v->vin);
    const int      srcl = vinput_field_lines(v->vin);
    const int      w    = ks0127_out_width(&v->ks);
    const int      l    = ks0127_out_lines(&v->ks, srcl);
    const uint8_t *in   = vinput_line(v->vin, (line * srcl) / l);
    static uint8_t buf[1024 * 2];

    if (!in)
        return NULL;
    if (w == srcw)
        return in;
    for (int p = 0; (p < w) && (p < 1022); p += 2) {
        const int sp = ((p * srcw) / w) & ~1;

        buf[p * 2]     = in[sp * 2];
        buf[p * 2 + 1] = in[sp * 2 + 1];
        buf[p * 2 + 2] = in[sp * 2 + 2];
        buf[p * 2 + 3] = in[sp * 2 + 3];
    }
    return buf;
}

/* A video-in vsync: the field that was arriving has ended. */
static void
vin_timer(void *priv)
{
    mga_vin_t *v = (mga_vin_t *) priv;

    timer_on_auto(&v->timer, vinput_field_period(v->vin));

    if ((v->r[VR_VINCTL >> 2] & 1) && ks0127_powered(&v->ks)) {
        const int even = (vinput_field(v->vin) != 0);

        v->vstatus &= ~(VS_VINFIELDDETD | VS_VINCAPD | VS_RAWVBICAPD | VS_SLCVBICAPD);
        if (even)
            v->vstatus |= VS_VINFIELDDETD;
        if (v->cap_win >= 0) {
            const uint32_t ctl = v->r[(VR_VINCTL0 >> 2) + v->cap_win];

            if (((ctl >> 1) & 3) == 1) {
                vin_raw_vbi(v, v->cap_win, 0);
                v->vstatus |= VS_RAWVBICAPD;
            } else if (((ctl >> 1) & 3) == 3) {
                vin_raw_vbi(v, v->cap_win, 1);
                v->vstatus |= VS_SLCVBICAPD;
            }
            if (ctl & 1) {
                vin_capture(v, v->cap_win);
                v->vstatus |= VS_VINCAPD;
            }
        }
        v->vstatus |= VS_VINVSYNCPEN;
        vin_irq(v);
    }

    if (v->board == MGA_RRG_RRG) {
        /* the field that ended went through the ZR36060 too */
        if ((v->r[VR_VINCTL >> 2] & 1) && ks0127_powered(&v->ks))
            zr36060_field_in(v->zr, rrg_zr_line, v, ks0127_out_width(&v->ks),
                             ks0127_out_lines(&v->ks, vinput_field_lines(v->vin)), vinput_field(v->vin) != 0);
        codec_xfer_in(v);
    }

    if (ks0127_powered(&v->ks))
        ks0127_cc_update(v);
    vinput_next_field(v->vin);
    rrg_tv_update(v);

    /* the window chosen for the field now starting, if programmed */
    v->cap_win = -1;
    if (v->r[VR_VINCTL >> 2] & 1) {
        const int w = v->r[VR_VINNEXTWIN >> 2] & 1;

        if (v->armed[w] && (v->r[(VR_VINCTL0 >> 2) + w] & 7)) {
            v->cap_win  = w;
            v->armed[w] = 0;
        }
    }
}

/* --- Registers ----------------------------------------------------------- */

uint8_t
mga_vin_read(mga_vin_t *v, uint32_t addr)
{
    const int sh  = (addr & 3) * 8;
    uint32_t  val = 0;

    addr &= 0xff;
    if (addr >= 0x60)
        return 0x00;
    switch (addr & ~3) {
        case VR_VSTATUS:
            val = v->vstatus;
            if ((v->r[VR_CODECCTL >> 2] & CC_CODECEN) && !(v->r[VR_CODECCTL >> 2] & CC_TRANSEN))
                val |= VS_CODECSTALLED;
            break;
        case VR_VIEN:
            val = v->vien;
            break;
        case VR_CODECHARDPTR:
        case VR_CODECLCODE:
            val = v->r[addr >> 2] & 0xffff;
            break;
        default:
            val = v->r[addr >> 2]; /* write-only: what was written */
            break;
    }
    return (val >> sh) & 0xff;
}

void
mga_vin_write(mga_vin_t *v, uint32_t addr, uint8_t val)
{
    const int sh = (addr & 3) * 8;
    const int ri = (addr & 0xff) >> 2;

    addr &= 0xff;
    if (addr >= 0x60)
        return;
    switch (addr & ~3) {
        case VR_VSTATUS:
        case VR_CODECHARDPTR:
        case VR_CODECLCODE:
            return; /* read-only */
        case VR_VICLEAR:
            if (sh == 0) {
                v->vstatus &= ~(val & 0x0f);
                vin_irq(v);
            }
            return;
        case VR_VIEN:
            v->vien = (v->vien & ~(0xffu << sh)) | ((uint32_t) val << sh);
            v->vien &= 0x0f;
            vin_irq(v);
            return;
        default:
            break;
    }
    v->r[ri] = (v->r[ri] & ~(0xffu << sh)) | ((uint32_t) val << sh);
    if (vin_log_on() && ((sh == 0) || (addr >= 0x40)))
        vin_log("MGA VIN: write 3E%02X byte %i = %02X\n", addr & ~3, sh / 8, val);

    switch (addr & ~3) {
        case VR_VINCTL0:
        case VR_VINCTL1:
            /* Programming a window does not start a capture: the grabber is
               one-shot and a VINNEXTWIN write is its trigger
               (program the window, then write VINNEXTWIN). Arming here
               captured the field after Matrox's driver wrote VINCTL0 = 603h with
               VINADDR0/VBIADDR0 still 0: a 720x240 field over the top of the
               desktop when PC-VCR started. */
            if ((sh == 0) && !(val & 7))
                v->armed[ri] = 0;
            break;
        case VR_VINNEXTWIN:
            if (sh == 0)
                v->armed[val & 1] = 1;
            break;
        case VR_VINCTL:
            if ((sh == 0) && !(val & 1)) {
                vin_soft_reset(v);
                vin_irq(v);
            }
            break;
        case VR_CODECCTL:
            codec_ctl_write(v, sh / 8);
            break;
        case VR_CODECHOSTPTR:
            if (sh == 8)
                codec_xfer_out(v);
            break;
        default:
            break;
    }
}

/* --- The add-on's I2C bus ------------------------------------------------ */

int
mga_vin_has_misc_bus(const mga_vin_t *v)
{
    return v && v->i2c;
}

void
mga_vin_misc_set(mga_vin_t *v, uint8_t genioctrl, uint8_t geniodata)
{
    if (!v || !v->i2c)
        return;
    /* open drain: a pin is low while driven with a 0 */
    i2c_gpio_set(v->i2c, !(genioctrl & 0x20) || (geniodata & 0x20), !(genioctrl & 0x10) || (geniodata & 0x10));
}

uint8_t
mga_vin_misc_get(const mga_vin_t *v)
{
    uint8_t ret = 0;

    if (!v || !v->i2c)
        return 0x30;
    if (i2c_gpio_get_scl(v->i2c))
        ret |= 0x20;
    if (i2c_gpio_get_sda(v->i2c))
        ret |= 0x10;
    return ret;
}

/* --- Audio-out ----------------------------------------------------------- */

static vinput_src_t *
rrg_aout_route(mga_vin_t *v, double *gain, int *matrix)
{
    tv_chan_t *ch = NULL;
    int        sel;
    int        off;

    *gain = msp34xx_output(v->msp, &sel, matrix);
    if ((*gain <= 0.0) || !v->chans)
        return NULL;
    if (sel == MSP_SRC_SCART) {
        ch = tv_chanlist_input(v->chans, TV_INPUT_COMPOSITE);
        if (!ch)
            ch = tv_chanlist_input(v->chans, TV_INPUT_SVIDEO);
    } else
        ch = tv_chanlist_find(v->chans, tvtuner_band(v->tuner), tvtuner_freq(v->tuner), &off);
    return ch ? tv_chan_source(v->chans, ch) : NULL;
}

static void
rrg_aout_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    mga_vin_t    *v    = (mga_vin_t *) priv;
    const int     rate = (sound_sample_rate > 0) ? sound_sample_rate : 48000;
    const double  step = 48000.0 / (double) rate;
    double        gain;
    int           matrix;
    int           n;
    int           stereo;
    int           bilingual;
    int64_t       now;
    vinput_src_t *src = rrg_aout_route(v, &gain, &matrix);

    {
        static double        lg = -1.0;
        static int           lm = -1;
        static vinput_src_t *ls = NULL;

        if ((gain != lg) || (matrix != lm) || (src != ls))
            pclog("Rainbow Runner G: audio-out %s, gain %.3f, matrix %i\n", src ? "a source" : "nothing", gain, matrix);
        lg = gain;
        lm = matrix;
        ls = src;
    }

    if (src != v->asrc) {
        vinput_src_activate(src, 1);
        vinput_src_activate(v->asrc, 0);
        v->asrc = src;
    }
    if (!src)
        return;

    /* the sound follows the picture's clock; resynchronised when they part */
    now = (int64_t) (vinput_time_us(v->vin) * 48 / 1000);
    if (((int64_t) v->a_pos < now - 9600) || ((int64_t) v->a_pos > now + 9600))
        v->a_pos = (uint64_t) now;

    n = (int) (v->a_frac + (double) len * step);
    if (n + 1 > v->a_buf_len) {
        v->a_buf_len = n + 64;
        v->a_buf     = realloc(v->a_buf, (size_t) v->a_buf_len * 4);
    }
    v->a_buf[0] = v->a_last[0];
    v->a_buf[1] = v->a_last[1];
    if (n > 0) {
        vinput_src_audio(src, v->a_buf + 2, n, v->a_pos * 1000 / 48);
        v->a_pos += n;
    }

    vinput_src_audio_info(src, &stereo, &bilingual);
    for (int i = 0; i < len; i++) {
        const double pos = v->a_frac + (double) i * step;
        int          k   = (int) pos;
        const double f   = pos - (double) k;
        int          k1  = k + 1;
        double       l;
        double       r;
        double       out[2];

        if (k > n)
            k = n;
        if (k1 > n)
            k1 = n;
        l = v->a_buf[k * 2] * (1.0 - f) + v->a_buf[k1 * 2] * f;
        r = v->a_buf[k * 2 + 1] * (1.0 - f) + v->a_buf[k1 * 2 + 1] * f;
        switch (matrix) {
            case MSP_MATRIX_A:
                out[0] = out[1] = bilingual ? l : (l + r) * 0.5;
                break;
            case MSP_MATRIX_MONO:
                out[0] = out[1] = (l + r) * 0.5;
                break;
            case MSP_MATRIX_B:
                out[0] = out[1] = r;
                break;
            default:
                out[0] = l;
                out[1] = r;
                break;
        }
        out[0] *= gain;
        out[1] *= gain;
        if ((v->aout == MGA_RRG_AOUT_CD) || (v->aout == MGA_RRG_AOUT_LINE))
            sound_ain_write(v->ain, (v->aout == MGA_RRG_AOUT_CD) ? SOUND_AIN_CD : SOUND_AIN_LINE, out[0], out[1]);
        for (int c = 0; c < 2; c++) {
            if (v->aout == MGA_RRG_AOUT_CD)
                sound_cd_audio_filter_apply(c, &out[c]);
            else if (v->aout == MGA_RRG_AOUT_LINE)
                sound_line_in_filter_apply(c, &out[c]);
            if (out[c] > 32767.0)
                out[c] = 32767.0;
            else if (out[c] < -32768.0)
                out[c] = -32768.0;
            buffer[i * 2 + c] += (int32_t) out[c];
        }
    }
    sound_ain_commit(v->ain);
    v->a_frac    = v->a_frac + (double) len * step - (double) n;
    v->a_last[0] = v->a_buf[n * 2];
    v->a_last[1] = v->a_buf[n * 2 + 1];
}

/* --- Init ---------------------------------------------------------------- */

void
mga_vin_reset(mga_vin_t *v)
{
    if (!v)
        return;
    memset(v->r, 0, sizeof(v->r));
    v->r[VR_VINCTL >> 2] = 0x04; /* the reset value */
    v->vstatus           = 0;
    v->vien              = 0;
    v->miscctl           = 0;
    v->cmd_pause         = -1;
    v->cmd_rd            = 0;
    v->armed[0] = v->armed[1] = 0;
    v->cap_win  = -1;
    if (v->board == MGA_RRG_RRG) {
        ks0127_reset(&v->ks);
        maven_reset(&v->mav);
        zr36060_set_pins(v->zr, 1, 1);
        zr36060_set_pins(v->zr, 0, 1); /* the flip-flop powers up cleared: RESET# low */
        zr36060_set_start(v->zr, 0);
        if (v->tuner)
            tvtuner_reset(v->tuner);
        if (v->msp)
            msp34xx_reset(v->msp);
    }
}

mga_vin_t *
mga_vin_init(const mga_vin_host_t *host)
{
    mga_vin_t *v = calloc(1, sizeof(mga_vin_t));

    v->host  = *host;
    v->board = host->board;

    if (v->board == MGA_RRG_RRG) {
        const int plan = device_get_config_int("tv_plan");
        /* the board photographed is NTSC (FI1236 MK2): its own plan */
        const int p    = (plan > 0) ? (plan - 1) : TV_PLAN_NTSC_CABLE;
        const int pal  = (p != TV_PLAN_NTSC_AIR) && (p != TV_PLAN_NTSC_CABLE);
        void     *bus;

        v->plan  = p;
        v->i2c   = i2c_gpio_init("i2c_mga_rrg");
        bus      = i2c_gpio_get_bus(v->i2c);
        v->vin   = vinput_init_port(pal);
        v->snow  = vinput_src_open("snow:", pal);
        v->chans = tv_chanlist_load(device_get_config_string("tv_channels"), p, pal);
        i2c_sethandler(bus, 0x6c, 1, ks0127_i2c_start, ks0127_i2c_read, ks0127_i2c_write, ks0127_i2c_stop, &v->ks);
        i2c_sethandler(bus, 0x1b, 1, maven_i2c_start, maven_i2c_read, maven_i2c_write, maven_i2c_stop, &v->mav);
        v->tuner = tvtuner_init(bus, 0x61, pal ? TUNER_PHILIPS_FI1216MK2 : TUNER_PHILIPS_FI1236);
        v->msp   = msp34xx_init(bus, 0x40, MSP_3440G);
        v->zr    = zr36060_init();
        v->aout  = device_get_config_int("tv_audio_out");
        if (v->aout != MGA_RRG_AOUT_NONE) {
            v->snd = sound_source_add_stream(I_NORMAL, rrg_aout_get_buffer, v);
            v->ain = sound_ain_add(v, sound_source_get_rate(v->snd));
        }
        mga_vin_misc_set(v, 0, 0);
        timer_add(&v->timer, vin_timer, v, 0);
        timer_on_auto(&v->timer, vinput_field_period(v->vin));
        rrg_log("Rainbow Runner G: KS0127 at D8h, tuner %s at C2h, MSP 3440G at 80h on MISC<1:0>\n",
                tvtuner_name(pal ? TUNER_PHILIPS_FI1216MK2 : TUNER_PHILIPS_FI1236));
    }
    mga_vin_reset(v);
    return v;
}

void
mga_vin_close(mga_vin_t *v)
{
    if (!v)
        return;
    if (v->board == MGA_RRG_RRG) {
        void *bus = i2c_gpio_get_bus(v->i2c);

        timer_disable(&v->timer);
        if (v->snd)
            sound_source_remove(v->snd);
        sound_ain_remove(v->ain, v);
        vinput_src_activate(v->asrc, 0);
        free(v->a_buf);
        i2c_removehandler(bus, 0x6c, 1, ks0127_i2c_start, ks0127_i2c_read, ks0127_i2c_write, ks0127_i2c_stop, &v->ks);
        i2c_removehandler(bus, 0x1b, 1, maven_i2c_start, maven_i2c_read, maven_i2c_write, maven_i2c_stop, &v->mav);
        tvtuner_close(v->tuner);
        msp34xx_close(v->msp);
        zr36060_close(v->zr);
        vinput_set_source(v->vin, NULL);
        vinput_close(v->vin);
        tv_chanlist_close(v->chans);
        vinput_src_close(v->snow);
        i2c_gpio_close(v->i2c);
    }
    free(v);
}
