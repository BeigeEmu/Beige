/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Micronas MSP 34xx multistandard sound processor on a TV card's
 *          I2C bus (80h): the MSP 3400C of the Hauppauge WinTV-PCI and the
 *          MSP 3451G of the Pinnacle PCTV Pro and the MSP 3410D of the
 *          ATI All-in-Wonder 128 Pro, from the MSP 3405D, MSP 3410D and
 *          MSP 34x5G data sheets (the 3400C is their common ancestor and
 *          speaks the same protocol, without the 34x5G's automatic modes).
 *
 *          Subaddresses: 00h CONTROL (bit 15 resets), 10h/11h demodulator
 *          write/read, 12h/13h DSP write/read; registers 16 bits, MSB first,
 *          a read telegram being <80 11|13 aa aa <81 dd dd>.
 *
 *          What it detects comes from the board: whether the tuned channel
 *          has a sound carrier, stereo or two languages, and its standard.
 *          The readbacks the drivers look at follow: STANDARD RESULT (7Eh)
 *          and STATUS (200h) on the 34x5G, the NICAM mode bits (23h) on the
 *          MSP 3415D (the Voodoo3 3500 TV's PAL boards), the stereo
 *          detection (18h), the
 *          quasi-peak (19h/1Ah) and DC level (1Bh) readouts the older
 *          chips' carrier scans read, and the version words (1Eh/1Fh).
 *          The sound itself is not processed here: the board reads the
 *          volume, source and matrix (msp34xx_output()) and mixes the
 *          channel's audio by them.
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
#include <beige/i2c.h>
#include <beige/plat_unused.h>
#include <beige/vid_tv.h>

/* Version words: 1Eh = hardware letter << 8 | family/revision, 1Fh = product
   << 8 | ROM. MSP 3400C-B4 (rev C = 3; no ROM offset before the 34x0D) and
   MSP 3451G-A2 (rev G = 7; ROM code + 40h, as the 34x5G data sheet has it).
   MSP 3405D-B3 (34x5D data sheet 7.5.4-7.5.7: hardware B3 = 02h, major
   revision 04h, product 05h, ROM 23h with its 20h offset). MSP 3440G-A4 (the
   Rainbow Runner G's marking; product 40 = 28h, inferred from the 3451G's
   scheme). MSP 3410D-B4: hardware version B (2), major revision 04h (the
   fourth generation), product 0Ah, ROM version 24h (the B4 imprint + 20h:
   MSP 3410D data sheet, 7.6.4-7.6.7). MSP 3415D-B3: the 3405D's words with
   product 0Fh (34x5D data sheet, 7.5.6); 3dfx's MSPAPI.DLL runs its PAL
   sound set-up (autodetect, NICAM) only for this product code. */
static const uint16_t msp_rev1[MSP_COUNT] = { 0x0203, 0x0107, 0x0204, 0x0107, 0x0204, 0x0204 };
static const uint16_t msp_rev2[MSP_COUNT] = { 0x0004, 0x3342, 0x0523, 0x2844, 0x0a24, 0x0f23 };
static const char    *msp_names[MSP_COUNT] = { "MSP 3400C", "MSP 3451G", "MSP 3405D", "MSP 3440G", "MSP 3410D", "MSP 3415D" };

struct msp34xx_t {
    void   *i2c;
    uint8_t addr;
    int     type;

    uint16_t control;
    uint16_t dsp[256];
    uint16_t dem[0x400];

    /* the telegram in progress */
    int      rw;
    int      pos;
    uint8_t  sub;
    uint16_t reg;
    uint16_t data;
    uint16_t rd_sub; /* the last read telegram's subaddress/register */
    uint16_t rd_reg;

    /* what the tuner delivers */
    int carrier;
    int stereo;
    int bilingual;
    int std;
};

/* BEIGE_TV_LOG=1 in the environment logs the TV board's parts. */
static void
msp34xx_log(const char *fmt, ...)
{
    static int on = -1;
    va_list    ap;

    if (on < 0)
        on = getenv("BEIGE_TV_LOG") != NULL;
    if (on) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

/* The chips with the short-programming register (20h) and its autodetect
   result (7Eh): the 34x5D and 34x5G, the 34x0G, and the 34x0D from version
   B3 on (MSP 3410D data sheet, appendix A). */
static int
msp_is_g(const msp34xx_t *m)
{
    return (m->type == MSP_3451G) || (m->type == MSP_3405D) || (m->type == MSP_3440G) || (m->type == MSP_3410D)
           || (m->type == MSP_3415D);
}

/* NICAM, on the MSP 3415D alone: a station with stereo or two-language
   sound sends it as NICAM beside its FM carrier (which keeps the mono mix or
   the first language), as the B/G, I and D/K NICAM countries' do; a mono
   station has the FM carrier only. */
static int
msp_nicam(const msp34xx_t *m)
{
    return (m->type == MSP_3415D) && m->carrier && (m->stereo || m->bilingual) && (m->std != 0x0002) && (m->std != 0x0040);
}

/* The standard the autodetection finds (34x5D table 6-13). */
static uint16_t
msp_detected_std(const msp34xx_t *m)
{
    if (msp_nicam(m)) {
        if (m->std == 0x0003)
            return 0x0008; /* B/G-FM-NICAM */
        if ((m->std == 0x0004) || (m->std == 0x0005))
            return 0x000b; /* D/K-NICAM */
    }
    return (uint16_t) m->std;
}

static void
msp_chip_reset(msp34xx_t *m)
{
    memset(m->dsp, 0, sizeof(m->dsp));
    memset(m->dem, 0, sizeof(m->dem));
}

static uint16_t
msp_read_dem(const msp34xx_t *m, uint16_t reg)
{
    switch (reg) {
        case 0x007e: /* STANDARD RESULT */
            if (!msp_is_g(m))
                return 0;
            {
                const uint16_t sel = m->dem[0x020];

                if (!m->carrier)
                    return 0x0000;
                if (sel == 0x0001)
                    return msp_detected_std(m);
                return sel;
            }
        case 0x0200: /* STATUS */
            {
                uint16_t ret = 0;

                if (!m->carrier)
                    ret |= 0x0006; /* neither carrier */
                else if (!m->stereo && !m->bilingual)
                    ret |= 0x0004; /* no secondary carrier */
                if (m->carrier && m->stereo)
                    ret |= 0x0040;
                if (m->carrier && m->bilingual)
                    ret |= 0x0100;
                return ret;
            }
        case 0x0023: /* C_AD_BITS: S (synchronised) and the mode C4-C1 */
            {
                const uint16_t sel = m->dem[0x020];

                /* decoding only in a NICAM standard: set by hand, or by the
                   autodetection that found one */
                if (!msp_nicam(m) || !(((sel == 0x0001) && (msp_detected_std(m) >= 0x0008)) || ((sel >= 0x0008) && (sel <= 0x000b))))
                    return 0;
                /* 1000 stereo, 1010 two languages; FM1 carries the same */
                return m->bilingual ? 0x0015 : 0x0011;
            }
        case 0x0057: /* ERROR_RATE */
            return msp_nicam(m) ? 0x0000 : 0x07ff;
        default:
            /* the demodulator's write registers are not readable */
            return 0;
    }
}

static uint16_t
msp_read_dsp(const msp34xx_t *m, uint16_t reg)
{
    switch (reg & 0xff) {
        case 0x18: /* stereo detection, high part: + stereo, - bilingual */
            if (!m->carrier || msp_nicam(m))
                return 0x0000; /* a NICAM station's FM carrier is mono */
            if (m->stereo)
                return 0x4000;
            if (m->bilingual)
                return 0xc000;
            return 0x0000;
        case 0x19: /* quasi-peak readouts */
        case 0x1a:
            return m->carrier ? 0x1800 : 0x0000;
        case 0x1b: /* DC level FM1: a carrier scan's measure */
            return m->carrier ? 0x2000 : 0x0010;
        case 0x1c: /* DC level FM2 */
            return (m->carrier && (m->stereo || m->bilingual)) ? 0x1000 : 0x0010;
        case 0x1e:
            return msp_rev1[m->type];
        case 0x1f:
            return msp_rev2[m->type];
        default:
            return m->dsp[reg & 0xff];
    }
}

static void
msp_write_reg(msp34xx_t *m)
{
    switch (m->sub) {
        case 0x00:
            msp34xx_log("MSP: control = %04X\n", m->data);
            m->control = m->data;
            if (m->data & 0x8000) {
                msp_chip_reset(m);
                msp34xx_log("MSP: reset\n");
            }
            break;
        case 0x10:
            m->dem[m->reg & 0x3ff] = m->data;
            msp34xx_log("MSP: demod %04X = %04X\n", m->reg, m->data);
            break;
        case 0x12:
            m->dsp[m->reg & 0xff] = m->data;
            msp34xx_log("MSP: DSP %04X = %04X\n", m->reg, m->data);
            break;
        default:
            break;
    }
}

static uint8_t
msp_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    msp34xx_t *m = (msp34xx_t *) priv;

    m->rw  = read;
    m->pos = 0;
    if (read) {
        if (m->rd_sub == 0x00)
            m->data = m->control;
        else if (m->rd_sub == 0x11)
            m->data = msp_read_dem(m, m->rd_reg);
        else
            m->data = msp_read_dsp(m, m->rd_reg);
        msp34xx_log("MSP: read %02X:%04X = %04X\n", m->rd_sub, m->rd_reg, m->data);
    }
    return 1;
}

static uint8_t
msp_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    msp34xx_t *m   = (msp34xx_t *) priv;
    uint8_t    ret = (m->pos & 1) ? (m->data & 0xff) : (m->data >> 8);

    m->pos++;
    return ret;
}

static uint8_t
msp_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    msp34xx_t *m = (msp34xx_t *) priv;

    if (m->pos < 0) {
        /* A write telegram is complete and the master goes on with no STOP or
           START: the interface starts over and takes this byte for a device
           address. Pinnacle's PCTV driver sends the reset, the reset's release
           and its first DSP write as one such run. */
        if (data != (uint8_t) (m->addr << 1))
            return 0;
        m->pos = 0;
        return 1;
    }
    if (m->pos == 0) {
        m->sub = data;
        m->reg = 0;
        m->pos = 1;
        if (data == 0x00)
            m->rd_sub = 0x00;
        return ((data == 0x00) || ((data >= 0x10) && (data <= 0x13))) ? 1 : 0;
    }

    if ((m->sub == 0x00) || (m->sub == 0x10) || (m->sub == 0x12)) {
        /* control: 2 data bytes; others: 2 register bytes, then 2 data bytes */
        const int first_data = (m->sub == 0x00) ? 1 : 3;

        if (m->pos < first_data)
            m->reg = (m->reg << 8) | data;
        else if (m->pos == first_data)
            m->data = (uint16_t) data << 8;
        else if (m->pos == (first_data + 1)) {
            m->data |= data;
            msp_write_reg(m);
            m->pos = -1;
            return 1;
        }
    } else {
        /* a read telegram: the register to read after the repeated start */
        if (m->pos <= 2)
            m->reg = (m->reg << 8) | data;
        if (m->pos == 2) {
            m->rd_sub = m->sub;
            m->rd_reg = m->reg;
        }
    }
    m->pos++;
    return 1;
}

static void
msp_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    msp34xx_t *m = (msp34xx_t *) priv;

    m->pos = 0;
}

void
msp34xx_set_signal(msp34xx_t *m, int carrier, int stereo, int bilingual, int std)
{
    if (!m)
        return;
    m->carrier   = carrier;
    m->stereo    = carrier && stereo;
    m->bilingual = carrier && bilingual;
    m->std       = std;
}

static double
msp_volume_gain(uint16_t reg)
{
    const int v = reg >> 8;

    if (v == 0x00 || v == 0xff)
        return 0.0; /* mute */
    return pow(10.0, (v - 0x73) / 20.0); /* 73h = 0 dB, 1 dB steps */
}

double
msp34xx_output(const msp34xx_t *m, int *src, int *matrix)
{
    uint16_t sel;
    uint16_t vol;
    int      s;
    int      mx;

    if (!m)
        return 0.0;

    if (m->control & 0x8000)
        return 0.0; /* held in reset */

    /* the loudspeaker output, or SCART1's where the loudspeaker is off */
    sel = m->dsp[0x08];
    vol = m->dsp[0x00];
    if (!(vol >> 8) && (m->dsp[0x07] >> 8)) {
        sel = m->dsp[0x0a];
        vol = m->dsp[0x07];
    }

    s = (sel >> 8) == 2 ? MSP_SRC_SCART : MSP_SRC_TUNER;
    switch (sel & 0xff) {
        case 0x10:
            mx = MSP_MATRIX_B;
            break;
        case 0x20:
            mx = MSP_MATRIX_STEREO;
            break;
        case 0x30:
            mx = MSP_MATRIX_MONO;
            break;
        default:
            mx = MSP_MATRIX_A;
            break;
    }
    /* a NICAM station's FM carrier has the mono mix (the first language) alone */
    if (msp_nicam(m) && ((sel >> 8) == 0))
        mx = MSP_MATRIX_A;
    if (src)
        *src = s;
    if (matrix)
        *matrix = mx;
    return msp_volume_gain(vol);
}

void
msp34xx_reset(msp34xx_t *m)
{
    m->control = 0;
    m->pos     = 0;
    m->rd_sub  = 0x13;
    m->rd_reg  = 0;
    msp_chip_reset(m);
}

msp34xx_t *
msp34xx_init(void *i2c, uint8_t addr, int type)
{
    msp34xx_t *m = calloc(1, sizeof(msp34xx_t));

    m->i2c  = i2c;
    m->addr = addr;
    m->type = type;
    msp34xx_reset(m);
    i2c_sethandler(i2c, addr, 1, msp_start, msp_read, msp_write, msp_stop, m);
    pclog("TV card: %s at I2C %02Xh\n", msp_names[type], addr << 1);
    return m;
}

void
msp34xx_close(msp34xx_t *m)
{
    if (!m)
        return;
    i2c_removehandler(m->i2c, m->addr, 1, msp_start, msp_read, msp_write, msp_stop, m);
    free(m);
}
