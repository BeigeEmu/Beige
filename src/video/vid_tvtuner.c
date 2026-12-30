/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A TV card's tuner: the PLL synthesiser the driver programs over
 *          I2C (Philips TSA5523M data sheet, 1996; the Philips FI12xx/FM12xx
 *          and Temic modules carry the same kind of synthesiser).
 *
 *          Write: [divider byte 1, divider byte 2] [control byte] [ports
 *          byte]; a first byte with bit 7 set is the control byte, so
 *          partial programming works. The divider counts steps of
 *          4 MHz x 8 / reference ratio: 50 kHz (RSB 0), 31.25 kHz (RSA 0,
 *          RSB 1) or 62.5 kHz (both 1). The oscillator runs above the
 *          picture carrier by the module's IF: 38.9 MHz on the PAL modules,
 *          45.75 MHz on the NTSC ones; an FM module in its radio band
 *          (50 kHz steps, as the drivers program it) by 10.7 MHz.
 *
 *          Read: the status byte -- POR (set from power-on until a read
 *          ends), FL (locked, once programmed), the I/O ports I2-I0 (0; on
 *          the FM12x6 in the radio band I1, bit 4, is the stereo detector) and
 *          the AFC ADC A2-A0: 2 on frequency, 1/3 a little low/high, 0/4
 *          far off, as the IF's AFC voltage reads. In the FM band with port
 *          P0 clear (ports byte A4h rather than A5h) the ADC reads the field
 *          strength instead (86Box PR 9482/9548, from 3dfx's VPXTuner.dll).
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/i2c.h>
#include <beige/plat_unused.h>
#include <beige/vid_tv.h>

typedef struct tuner_info_t {
    const char *name;
    int         if_khz;  /* picture IF */
    int         has_fm;
} tuner_info_t;

static const tuner_info_t tuner_info[TUNER_COUNT] = {
    [TUNER_TEMIC_4002FH5]    = { "Temic 4002 FH5 (PAL B/G)",          38900, 0 },
    [TUNER_PHILIPS_FI1216]   = { "Philips FI1216 (PAL B/G)",          38900, 0 },
    [TUNER_PHILIPS_FI1216MK2] = { "Philips FI1216 MK2 (PAL B/G)",     38900, 0 },
    [TUNER_PHILIPS_FM1216]   = { "Philips FM1216 (PAL B/G, FM)",      38900, 1 },
    [TUNER_PHILIPS_FI1236]   = { "Philips FI1236 (NTSC M)",           45750, 0 },
    [TUNER_PHILIPS_FM1236]   = { "Philips FM1236 (NTSC M, FM)",       45750, 1 },
    [TUNER_PINNACLE_TSA5523] = { "Pinnacle TSA5523M tuner (PAL, FM)", 38900, 1 },
    [TUNER_SAMSUNG_TCPN2121] = { "Samsung TCPN 2121P30A (NTSC M)",    45750, 0 },
    [TUNER_ALPS_TSBH1]       = { "Alps TSBH1 (NTSC M)",               45750, 0 },
};

#define FM_IF_KHZ 10700

struct tvtuner_t {
    void   *i2c;
    uint8_t addr;
    int     type;

    int     if_khz; /* picture IF */

    uint16_t divider;
    uint8_t  control;
    uint8_t  ports;
    int      programmed;
    int      por;

    int     pos;  /* byte of the current write: 0 first, 1 DB2, 2 CB, 3 PB */
    int     rw;
    int     afc;  /* the ADC code */
    int     strength; /* the ADC in the FM band with P0 clear: field strength, 0-4 */
    int     locked;
    int     afc_idle; /* the ADC code with no station (0) */
    int     stereo;   /* FM: a stereo pilot (status bit 4 on the FM12x6) */

    uint16_t retuned_from; /* the divider when the current write began */
    void   (*retune)(void *priv); /* the owner's, after a write that moved the divider */
    void    *retune_priv;
};

/* BEIGE_TV_LOG=1 in the environment logs the TV board's parts. */
static void
tvtuner_log(const char *fmt, ...)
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

/* The step, in 1/1000 kHz. */
static int
tvtuner_step_hz(const tvtuner_t *t)
{
    if (!(t->control & 0x02))
        return 50000;
    return (t->control & 0x04) ? 62500 : 31250;
}

int
tvtuner_band(const tvtuner_t *t)
{
    /* the radio band: an FM module at 50 kHz steps; the FM1236 also with
       port P2 set on the low band (3dfx's VPXTuner.dll tunes FM with CB CEh,
       PB ACh: 62.5 kHz steps, P7/P5 the low band, P3 and P2) */
    if (tuner_info[t->type].has_fm && t->programmed && !(t->control & 0x02))
        return TV_BAND_FM;
    if ((t->type == TUNER_PHILIPS_FM1236) && t->programmed && ((t->ports & 0xb4) == 0xa4))
        return TV_BAND_FM;
    return TV_BAND_TV;
}

/* From 86Box: the TSBH1 selects its band with ports P3-P0, as S3 Live's RFMTUNER.INI programs them: 01h the low band
   (cable channels 2-6, 95-99, 14 and 15), 02h the middle one (16-22, 7-13, 23-47), 08h the high one (48 and up).
   Outside the band it is set to it receives nothing. */
static int
tvtuner_alps_band_ok(const tvtuner_t *t, int khz)
{
    switch (t->ports & 0x0f) {
        case 0x01:
            return khz < 135000;
        case 0x02:
            return (khz >= 130000) && (khz < 370000);
        case 0x08:
            return khz >= 360000;
        default:
            return 0;
    }
}

int
tvtuner_freq(const tvtuner_t *t)
{
    int64_t osc;

    if (!t->programmed)
        return 0;
    osc = ((int64_t) t->divider * tvtuner_step_hz(t)) / 1000; /* kHz */
    if (tvtuner_band(t) == TV_BAND_FM)
        return (int) (osc - FM_IF_KHZ);
    if ((t->type == TUNER_ALPS_TSBH1) && !tvtuner_alps_band_ok(t, (int) (osc - t->if_khz)))
        return 0;
    return (int) (osc - t->if_khz);
}

void
tvtuner_set_if(tvtuner_t *t, int khz)
{
    if (t)
        t->if_khz = khz;
}

/* The AFC code with no station is the board's: with no IF the TDA9887's
   acquisition help holds its VCO at the AFC window's border (data sheet,
   table 7 note 1: AFCWIN = 1), so the AFC current sits at one end of its
   range, and which ADC code that reads depends on how the board wires the
   AFC pin to the PLL's ADC. */
void
tvtuner_set_afc_idle(tvtuner_t *t, int code)
{
    /* Oak's TV application takes a channel as found unless the code is 4
       or more (bit 2 set), so its cards read 4, as does the FlyVideo 3000;
       every other card's software is served by 0. */
    if (t) {
        t->afc_idle = code & 7;
        if (!t->locked)
            t->afc = t->afc_idle;
    }
}

/* The status byte's ADC (bits 2:0) reads the IF's AFC: 2 on the carrier
   (within +-40 kHz), 3 when the tuner sits 40-125 kHz below it, 4 further
   below, 1 when 40-125 kHz above, 0 further above -- and with no carrier
   in the lock window the board's idle code (0 unless set, above). That is the sense TelSignal's software for the
   FM1216 boards (PlayTV Pro) is written for: GRAPPLER.DLL's TV scan climbs
   to a station by stepping the divider down on 0/1 and up on 3, gives up
   on 4 and accepts 2; PIXELFM's seek tables want 3-3-2 / 3-2-1 going up
   and 1-2-3 going down. Pinnacle's and Hauppauge's scans only look for 2
   (or the decoder's lock) on the channel's own frequency. */
void
tvtuner_set_afc(tvtuner_t *t, int off_khz, int locked)
{
    t->locked = locked;
    /* Field strength (FM band, P0 clear), the levels 86Box gives its FM
       receiver: 4 within 50 kHz of the station, 3 within 100 kHz (the FM lock
       window), else 0. 3dfx's VPXTuner.dll and AVerMedia's averapi.dll read
       it with ports A4h; PCTV Radio keeps P0 set (A5h) and reads the AFC. */
    if (!locked)
        t->strength = 0;
    else
        t->strength = (abs(off_khz) <= 50) ? 4 : 3;
    if (!locked)
        t->afc = t->afc_idle;
    else if (off_khz < -125)
        t->afc = 4;
    else if (off_khz < -40)
        t->afc = 3;
    else if (off_khz <= 40)
        t->afc = 2;
    else if (off_khz <= 125)
        t->afc = 1;
    else
        t->afc = 0;
}

/* The Philips FM1216/FM1236 (MK2) wire their FM stereo detector to the
   synthesiser's input port I1: status bit 4 set on a stereo station (Linux
   tuner-simple's TUNER_STEREO). Prolink's PIXELFM 4.10 seek only takes a
   station whose reading has it set (0x409d62: bit 4, then the ADC). */
void
tvtuner_set_stereo(tvtuner_t *t, int stereo)
{
    if (t)
        t->stereo = !!stereo;
}

/* Forced mono in the radio band: ports byte bits 1:0 = 10 (P1 set, P0
   clear). Prolink's PIXELFM 4.10 writes A5h with its Stereo/Mono button on
   stereo and A6h on mono (the LG/Philips FM1216 of the PV-BT878P+ rev. 2E)
   [I: which of the two bits the module's decoder takes is not known]. */
int
tvtuner_fm_mono(const tvtuner_t *t)
{
    return t && (tvtuner_band(t) == TV_BAND_FM) && ((t->ports & 0x03) == 0x02);
}

/* The FM12x6's radio output is stereo (its decoder drives I1); the
   TSA5523M module and the TV-only modules have none. */
int
tvtuner_fm_stereo_out(const tvtuner_t *t)
{
    return t && (tvtuner_band(t) == TV_BAND_FM) && tuner_info[t->type].has_fm
           && (t->type != TUNER_PINNACLE_TSA5523) && !tvtuner_fm_mono(t);
}

void
tvtuner_set_retune_hook(tvtuner_t *t, void (*fn)(void *priv), void *priv)
{
    t->retune      = fn;
    t->retune_priv = priv;
}

int
tvtuner_has_fm(int type)
{
    return (type >= 0) && (type < TUNER_COUNT) && tuner_info[type].has_fm;
}

const char *
tvtuner_name(int type)
{
    return ((type >= 0) && (type < TUNER_COUNT)) ? tuner_info[type].name : "?";
}

static uint8_t
tvtuner_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    tvtuner_t *t = (tvtuner_t *) priv;

    t->rw           = read;
    t->pos          = 0;
    t->retuned_from = t->divider;
    return 1;
}

static uint8_t
tvtuner_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    tvtuner_t *t = (tvtuner_t *) priv;
    uint8_t    ret = 0;

    if (t->por)
        ret |= 0x80;
    if (t->programmed)
        ret |= 0x40; /* FL: the loop locks */
    if ((tvtuner_band(t) == TV_BAND_FM) && t->stereo && tuner_info[t->type].has_fm && (t->type != TUNER_PINNACLE_TSA5523))
        ret |= 0x10; /* the FM12x6's stereo detector on input I1 */
    if ((tvtuner_band(t) == TV_BAND_FM) && !(t->ports & 0x01))
        ret |= t->strength & 0x07; /* FM, P0 clear: the field strength */
    else
        ret |= t->afc & 0x07;
    return ret;
}

static uint8_t
tvtuner_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    tvtuner_t *t = (tvtuner_t *) priv;

    switch (t->pos) {
        case 0:
            if (data & 0x80) {
                t->control = data;
                t->pos     = 3;
                return 1;
            }
            t->divider = (t->divider & 0x00ff) | ((uint16_t) (data & 0x7f) << 8);
            t->pos     = 1;
            break;
        case 1:
            t->divider    = (t->divider & 0x7f00) | data;
            t->programmed = 1;
            t->pos        = 2;
            break;
        case 2:
            t->control = data;
            t->pos     = 3;
            break;
        case 3:
            t->ports = data;
            t->pos   = 4;
            tvtuner_log("Tuner: divider %04X control %02X ports %02X -> %i kHz (%s)\n",
                        t->divider, t->control, t->ports, tvtuner_freq(t),
                        (tvtuner_band(t) == TV_BAND_FM) ? "FM" : "TV");
            break;
        case 4:
            /* CB PB DB1 DB2: the dividers after the control bytes (the
               WinTV-Celebrity's DLL sends them so when tuning down) */
            t->divider = (t->divider & 0x00ff) | ((uint16_t) (data & 0x7f) << 8);
            t->pos     = 5;
            break;
        case 5:
            t->divider    = (t->divider & 0x7f00) | data;
            t->programmed = 1;
            t->pos        = 6;
            tvtuner_log("Tuner: divider %04X (after CB/PB) -> %i kHz\n", t->divider, tvtuner_freq(t));
            break;
        default:
            break;
    }
    return 1;
}

static void
tvtuner_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    tvtuner_t *t = (tvtuner_t *) priv;

    if (t->rw)
        t->por = 0; /* the end of a read sequence clears POR */
    else if (t->retune && (t->divider != t->retuned_from))
        t->retune(t->retune_priv); /* the PLL and AFC follow at once, not a field later */
    t->pos = 0;
}

void
tvtuner_reset(tvtuner_t *t)
{
    t->divider    = 0;
    t->control    = 0;
    t->ports      = 0xb0; /* P4, P5, P7 high */
    t->programmed = 0;
    t->por        = 1;
    t->pos        = 0;
    t->afc        = t->afc_idle;
    t->locked     = 0;
    t->stereo     = 0;
}

tvtuner_t *
tvtuner_init(void *i2c, uint8_t addr, int type)
{
    tvtuner_t *t = calloc(1, sizeof(tvtuner_t));

    t->i2c  = i2c;
    t->addr = addr;
    t->type = type;
    t->if_khz = tuner_info[type].if_khz;
    tvtuner_reset(t);
    i2c_sethandler(i2c, addr, 1, tvtuner_start, tvtuner_read, tvtuner_write, tvtuner_stop, t);
    return t;
}

void
tvtuner_close(tvtuner_t *t)
{
    if (!t)
        return;
    i2c_removehandler(t->i2c, t->addr, 1, tvtuner_start, tvtuner_read, tvtuner_write, tvtuner_stop, t);
    free(t);
}
