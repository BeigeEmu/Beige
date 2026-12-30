/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Philips SAA7134HL PCI audio and video broadcast decoder, as the
 *          LifeView (Animation Technologies) FlyVideo 3000 TV card.
 *
 *          Sources: the SAA7134HL product specification (2002-12-17: PCI
 *          configuration, the EEPROM boot, the seven DMA channels with their
 *          two buffers and the MMU, the FIFO, the audio paths) -- it has no
 *          register map; the register map and the meaning of the registers
 *          from the Linux saa7134 driver (saa7134-reg.h and the way
 *          saa7134-core/-video/-alsa/-tvaudio/-i2c.c program them, read
 *          on the web), and where the decoder and scaler follow the
 *          SAA7114 (status byte 1Fh, task layout), its data sheet. What the
 *          Windows driver of the board (Philips' CAP7134.SYS 20.3.5.0, as
 *          LifeView ships it) does with it decided the rest; marked
 *          "inferred" where nothing documents it.
 *
 *          The registers: 1 KB of memory space (BAR0). Bytes 000h-0FFh the
 *          scaler (global 00h-3Fh, task A 40h-7Fh, task B 80h-BFh), 100h-11Fh
 *          the video decoder, 140h-176h the audio decoder, 180h-183h the
 *          I2C master, 1B0h-1B7h GPIO; dwords from 200h: the DMA channels
 *          (BA1, BA2, PITCH, CONTROL per channel 0-6), FIFO, MAIN_CTRL,
 *          interrupts; 300h-30Bh the output formats.
 *
 *          Video: each field of the video input (vid_vinput.c, chosen by
 *          ANALOG_IN_CTRL1's mode: tuner, two composite inputs, S-Video)
 *          goes through the decoder's brightness/contrast/saturation/hue,
 *          then each enabled task (REGION_ENABLE) cuts its window and scales
 *          it (prescaler and increments; V_FILTER bit 1 mirrors) into its
 *          output format (packed YUV 4:2:2, Y8, planar 4:2:2 / 4:2:0,
 *          RGB 555/565/24/32) and DMA channel 0 (task A) or 1 (task B; the
 *          planar U/V of task A on 4/5) writes it, line by line at PITCH,
 *          into BA1 (odd field) or BA2 (even field), through the page table
 *          when ME is set; BSWAP/WSWAP swap the bytes. Raw VBI (tasks' VBI
 *          regions, channels 2/3) is the field's VBI waveforms
 *          (vid_vbi.c: teletext, captions), 27 MHz samples from the region's
 *          V start. A field done raises RA0's report for the buffer IRQ1
 *          enables, and IRQ_STATUS byte 0 says which (bit 6 VBI, 5 task B,
 *          4 the buffer, 3:0 reports lost); the VBI regions raise one report a
 *          field between them (inferred: LifeView's driver gives both tasks
 *          the same VBI buffers, and two reports at once made it drop
 *          fields and mix teletext rows).
 *
 *          Audio: the decoder demodulates the tuner's sound when the main
 *          carrier programmed into CARRIER1 is the channel plan's (4.5, 5.5,
 *          6.0, 6.5 MHz, within 100 kHz); LEVEL_READOUT then reads high,
 *          IDENT_SIF reports the A2 pilot (stereo or dual) when CARRIER2 is
 *          the second carrier; FM_DEMATRIX picks the channels. The analog
 *          output (the board's audio-out, cabled to the sound card:
 *          `tv_audio_out`, as on the Bt848 boards) carries ANALOG_IO_SELECT
 *          bits 2:0's choice -- LINE1, LINE2 or the decoder -- unless
 *          AUDIO_MUTE_CTRL bit 6 mutes it; channel levels 163h/164h scale it.
 *          (Inferred: Linux mutes with BFh and unmutes with BBh, calling bit 2
 *          the analog mute and bit 6 I2S's, but LifeView's Windows driver
 *          writes 04h all the time it plays TV through the audio cable and
 *          never sets bit 6: so bit 6 is taken as the analog output's.)
 *          DMA channel 6 captures the decoder (AUDIO_FORMAT_CTRL bits 7:6 =
 *          3) or the ADC on LINE1/LINE2 (ANALOG_IO_SELECT bit 3): 8/16-bit,
 *          signed or not, mono or stereo, blocks of NUM_SAMPLES + 1 bytes
 *          alternately at BA1 and BA2, RA3's report and IRQ_STATUS bit 28 for
 *          the buffer just filled. 32 kHz from the decoder; the ADC at
 *          SIF_SAMPLE_FREQ's rate (1: 32, 2: 44.1, 3: 48 kHz; inferred).
 *
 *          The FlyVideo 3000 (Linux's SAA7134_BOARD_FLYVIDEO3000, subsystem
 *          5168:0138; LifeView's INF: tuner FI1216 MK2 at C2h): the boot
 *          EEPROM at A0h, the tuner at C2h (vid_tvtuner.c), video inputs 1
 *          tuner, 0 composite, 3 (Windows: 2) the second composite, 6/8
 *          S-Video; LINE2 comes from a switch on GPIO 15:13 (0 the tuner's
 *          mono sound, 4000h the audio-in jack, 2000h the tuner's FM
 *          output; 8000h with the decoder's TV sound -- taken as the
 *          switch's inhibit). LINE1 has nothing on it.
 *
 *          Not emulated: the comb filters, the gamma/RGB paths, clipping,
 *          the video port, TS capture, the NICAM decoder (a NICAM channel
 *          gets its FM mono sound), the audio PLL's frame lock, SECAM.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/dma.h>
#include <beige/i2c.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>
#include <beige/vid_capture.h>
#include <beige/vid_tv.h>
#include <beige/sound.h>

/* 32-bit registers (byte addresses) */
#define R_RS_BA1(n)     (0x200 + (n) * 16)
#define R_RS_BA2(n)     (0x204 + (n) * 16)
#define R_RS_PITCH(n)   (0x208 + (n) * 16)
#define R_RS_CONTROL(n) (0x20c + (n) * 16)
#define RS_WSWAP        (1u << 25)
#define RS_BSWAP        (1u << 24)
#define RS_ME           (1u << 20)
#define R_FIFO_SIZE     0x2a0
#define R_THRESHOLD     0x2a4
#define R_MAIN_CTRL     0x2a8
#define R_DMA_STATUS    0x2ac
#define R_AV_STATUS     0x2c0
#define R_IRQ1          0x2c4
#define R_IRQ2          0x2c8
#define R_IRQ_REPORT    0x2cc
#define R_IRQ_STATUS    0x2d0

/* IRQ_REPORT */
#define REP_DONE_RA0 (1u << 0)
#define REP_DONE_RA3 (1u << 3)
#define REP_RDCAP    (1u << 7)
#define REP_INTL     (1u << 8)
#define REP_FIDT     (1u << 9)

/* 8-bit registers */
#define R_REGION_ENABLE 0x004
#define TASK_A          0x040
#define TASK_B          0x080
#define R_ANALOG_IN1    0x102
#define R_DEC_BRIGHT    0x10a
#define R_DEC_CONTRAST  0x10b
#define R_DEC_SAT       0x10c
#define R_DEC_HUE       0x10d
#define R_STATUS_VIDEO1 0x11e
#define R_STATUS_VIDEO2 0x11f
#define R_NICAM_STATUS  0x142
#define R_AUDIO_STATUS  0x143
#define R_IDENT_SIF     0x145
#define R_LEVEL1        0x146
#define R_DEMODULATOR   0x14b
#define R_CARRIER1      0x150
#define R_CARRIER2      0x154
#define R_NUM_SAMPLES   0x158
#define R_AUDIO_FORMAT  0x15b
#define R_FM_DEMATRIX   0x162
#define R_CH1_LEVEL     0x163
#define R_CH2_LEVEL     0x164
#define R_MUTE_CTRL     0x16c
#define R_SIF_FREQ      0x16d
#define R_ANALOG_IO     0x16e
#define R_I2C_ATTR      0x180
#define R_I2C_DATA      0x181
#define R_GPMODE        0x1b0
#define R_GPSTATUS      0x1b4
#define R_OFMT_VIDEO_A  0x300
#define R_OFMT_VIDEO_B  0x302
#define R_ALPHA_NOCLIP  0x304

/* I2C attributes and status codes (saa7134-i2c.c) */
#define I2C_NOP      0
#define I2C_STOP     1
#define I2C_CONTINUE 2
#define I2C_START    3
#define I2C_IDLE      0
#define I2C_DONE_STOP 1
#define I2C_DONE_WR   5
#define I2C_DONE_RD   6
#define I2C_NO_DEVICE 9
#define I2C_NO_ACKN   10

#define SAA_AOUT_NONE 0 /* the audio-out jack has no cable */
#define SAA_AOUT_CD   1 /* cabled to the sound card's CD input */
#define SAA_AOUT_HOST 2 /* straight to the host's speakers */
#define SAA_AOUT_LINE 3 /* cabled to the sound card's line input */

#define SAA_TAP_LEN 32768 /* stereo frames of each audio path kept for the audio DMA: ~0.7 s */

#define SAA_BOARD_FLYVIDEO3000 1

/* One reader of a source's sound, resampled to the host's rate. */
typedef struct saa_areader_t {
    vinput_src_t *src;
    uint64_t      pos;  /* 48 kHz frames: the time asked of src */
    double        frac;
    int16_t       last[2];
    int16_t      *buf;
    int           buf_len;
} saa_areader_t;

/* What an audio path carried, stereo, at the host's sound rate. */
typedef struct saa_tap_t {
    int16_t  s[SAA_TAP_LEN][2];
    uint64_t w;
} saa_tap_t;

typedef struct saa7134_t {
    int     board;
    uint8_t pci_slot;
    uint8_t irq_state;
    uint8_t pci[256];

    mem_mapping_t mmio;
    uint8_t       regs[0x400];

    void   *i2c;
    void   *eeprom;
    uint8_t eeprom_data[256];
    uint8_t i2c_addr;
    int     i2c_rd;
    int     i2c_open;

    uint32_t gpio_in;

    uint32_t irq_report;
    uint32_t irq_status;
    uint8_t  ra_count[4];
    uint8_t  vbi_run[2]; /* a task's VBI region has reached a frame start */
    uint32_t av_status_last;

    /* video */
    vinput_t      *vin;
    vinput_src_t  *snow;
    tv_chanlist_t *chans;
    tv_chan_t     *tuned;
    tvtuner_t     *tuner;
    int            tuner_type;
    int            plan;
    int            pal;
    int            signal;
    int            field;
    int            blanking;
    pc_timer_t     field_timer;
    uint8_t       *line;  /* a converted line */
    uint8_t       *lu;    /* planar U */
    uint8_t       *lv;    /* planar V */

    /* audio */
    int           aout;
    void         *snd;
    void         *ain; /* Beige: the signal for the sound card's ADC */
    saa_areader_t r_sif;   /* the decoder's sound: the tuned channel */
    saa_areader_t r_line2; /* LINE2: the board's switch */
    saa_tap_t     t_sif;
    saa_tap_t     t_line2;
    int           tap_rate;
    pc_timer_t    audio_timer;
    double        adc_pos;    /* the audio DMA's read position, in tap frames */
    double        audio_bytes;
    uint32_t      audio_off;  /* bytes of the current block written */
    int           audio_buf;  /* 0: BA1, 1: BA2 */
    int           audio_on;
} saa7134_t;

static int
saa_log_on(void)
{
    static int on = -1;

    if (on < 0) {
        const char *e = getenv("BEIGE_SAA7134_LOG");

        on = e ? atoi(e) : 0;
        if (!on && getenv("BEIGE_TV_LOG"))
            on = 1;
    }
    return on;
}

static void
saa_log(int level, const char *fmt, ...)
{
    va_list ap;

    if (saa_log_on() >= level) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static inline uint32_t
RL(const saa7134_t *dev, int a)
{
    return dev->regs[a] | (dev->regs[a + 1] << 8) | (dev->regs[a + 2] << 16) | ((uint32_t) dev->regs[a + 3] << 24);
}

static inline uint16_t
RW(const saa7134_t *dev, int a)
{
    return dev->regs[a] | (dev->regs[a + 1] << 8);
}

static inline int
saa_clamp(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* --- Interrupts ----------------------------------------------------------- */

static void
saa_update_irq(saa7134_t *dev)
{
    if (dev->irq_report)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

/* A DMA report area's event: RA n, its status byte (VBI, task B, buffer)
   and in bits 3:0 the reports of that area lost since the driver last
   cleared it -- a new one while the last is still unacknowledged (inferred
   from LifeView's CAP7134.SYS, which walks its ring of expected events that
   many steps back and counts each event passed over as a dropped field or
   frame for its stream; a running count there dropped about six VBI
   samples for each one delivered). */
static void
saa_report_ra(saa7134_t *dev, int ra, int bits)
{
    if (dev->irq_report & (1u << ra))
        dev->ra_count[ra] = (dev->ra_count[ra] < 0x0f) ? (dev->ra_count[ra] + 1) : 0x0f;
    else
        dev->ra_count[ra] = 0;
    saa_log(1, "SAA7134: RA%i report %02X\n", ra, bits | dev->ra_count[ra]);
    dev->irq_status   = (dev->irq_status & ~(0xffu << (ra * 8))) | ((uint32_t) (bits | dev->ra_count[ra]) << (ra * 8));
    dev->irq_report |= 1u << ra;
    saa_update_irq(dev);
}

/* --- The decoder's state --------------------------------------------------- */

/* The standard the decoder sees: what the port carries. */
static int
saa_first_line(const saa7134_t *dev)
{
    return dev->pal ? 24 : 23; /* the first active line of a field */
}

static uint32_t
saa_av_status(saa7134_t *dev)
{
    uint32_t v = (1u << 3); /* PWR_ON */

    if (dev->signal) {
        v |= (1u << 4); /* RDCAP */
        v |= (1u << 5); /* INTL */
        if (!dev->pal)
            v |= (1u << 6); /* FIDT: 60 Hz */
    }
    return v;
}

/* The demodulated sound's state, from the tuner, the channel and CARRIER1/2.
   *main: the main carrier is on the plan's; *stereo / *dual: the A2 pilot. */
static tv_chan_t *saa_tuner_chan(saa7134_t *dev, int *off);

static int
saa_plan_carrier(const saa7134_t *dev, int *second)
{
    switch (dev->plan) {
        case TV_PLAN_PAL_I:
            *second = 6552;
            return 6000;
        case TV_PLAN_PAL_DK:
        case TV_PLAN_PAL_DK_CN:
            *second = 6258;
            return 6500;
        case TV_PLAN_NTSC_AIR:
        case TV_PLAN_NTSC_CABLE:
            *second = 4724;
            return 4500;
        default:
            *second = 5742;
            return 5500;
    }
}

static int
saa_carrier_khz(const saa7134_t *dev, int reg)
{
    const uint32_t v = dev->regs[reg] | (dev->regs[reg + 1] << 8) | (dev->regs[reg + 2] << 16);

    /* value = kHz * 2^24 / 12288 (saa7134-tvaudio.c) */
    return (int) (((uint64_t) v * 12288 + (1u << 23)) >> 24);
}

static void
saa_sif_state(saa7134_t *dev, int *carrier, int *stereo, int *dual, int *level)
{
    int        second;
    const int  main_c = saa_plan_carrier(dev, &second);
    const int  c1     = saa_carrier_khz(dev, R_CARRIER1);
    const int  c2     = saa_carrier_khz(dev, R_CARRIER2);
    int        off;
    tv_chan_t *ch = saa_tuner_chan(dev, &off);
    int        d  = abs(c1 - main_c);

    *carrier = 0;
    *stereo  = 0;
    *dual    = 0;
    *level   = 0;
    if (!ch || (tvtuner_band(dev->tuner) != TV_BAND_TV))
        return;
    /* the carrier's level as the measurement filter at CARRIER1 sees it:
       full on it, falling off over 250 kHz (inferred) */
    if (d < 250)
        *level = (250 - d) * 0x7fff / 250;
    if (d > 100)
        return;
    *carrier = 1;
    if (abs(c2 - second) <= 100) {
        int st = 0;
        int bi = 0;

        vinput_src_audio_info(tv_chan_source(dev->chans, ch), &st, &bi);
        *stereo = st && !bi;
        *dual   = bi;
    }
}

/* --- Register reads -------------------------------------------------------- */

static uint8_t
saa_readb_reg(saa7134_t *dev, uint32_t a)
{
    a &= 0x3ff;

    switch (a) {
        case R_STATUS_VIDEO1:
            /* bit 6 HLCK (1: no lock), 1:0 the colour standard */
            if (!dev->signal)
                return 0x40;
            return dev->pal ? 0x02 : 0x01;
        case R_STATUS_VIDEO2:
            /* SAA7114 1Fh: INTL, HLVLN (unlocked), FIDT (60 Hz), RDCAP */
            if (!dev->signal)
                return 0x40;
            return 0x81 | (dev->pal ? 0x00 : 0x20);

        case R_NICAM_STATUS:
            return 0x00;
        case R_AUDIO_STATUS:
            return 0x00; /* no NICAM */
        case R_IDENT_SIF: {
            int c, st, du, lv;

            saa_sif_state(dev, &c, &st, &du, &lv);
            /* bits 7:5: stereo, dual, the (second carrier's) mono
               identification (saa7134-tvaudio.c's getstereo) */
            return (c ? 0x20 : 0x00) | (st ? 0x80 : 0x00) | (du ? 0x40 : 0x00);
        }
        case 0x144:
        case 0x145 + 0x100: /* never */
            return 0x00;
        case R_LEVEL1:
        case R_LEVEL1 + 1: {
            int c, st, du, lv;

            saa_sif_state(dev, &c, &st, &du, &lv);
            return (a == R_LEVEL1) ? (lv & 0xff) : ((lv >> 8) & 0xff);
        }

        case R_I2C_ATTR:
        case R_I2C_DATA:
            return dev->regs[a];

        case R_GPSTATUS:
        case R_GPSTATUS + 1:
        case R_GPSTATUS + 2:
        case R_GPSTATUS + 3: {
            const uint32_t mode = RL(dev, R_GPMODE) & 0x0fffffff;
            const uint32_t out  = RL(dev, R_GPSTATUS) & 0x0fffffff;
            const uint32_t pins = (out & mode) | (dev->gpio_in & ~mode);

            return (pins >> ((a - R_GPSTATUS) * 8)) & 0xff;
        }

        case R_AV_STATUS:
        case R_AV_STATUS + 1:
        case R_AV_STATUS + 2:
        case R_AV_STATUS + 3: {
            uint32_t v = saa_av_status(dev);
            int      c, st, du, lv;

            saa_sif_state(dev, &c, &st, &du, &lv);
            if (st)
                v |= (1u << 17) | (1u << 15);
            if (du)
                v |= (1u << 16) | (1u << 15);
            return (v >> ((a - R_AV_STATUS) * 8)) & 0xff;
        }
        case R_IRQ_REPORT:
        case R_IRQ_REPORT + 1:
        case R_IRQ_REPORT + 2:
        case R_IRQ_REPORT + 3:
            return (dev->irq_report >> ((a - R_IRQ_REPORT) * 8)) & 0xff;
        case R_IRQ_STATUS:
        case R_IRQ_STATUS + 1:
        case R_IRQ_STATUS + 2:
        case R_IRQ_STATUS + 3:
            return (dev->irq_status >> ((a - R_IRQ_STATUS) * 8)) & 0xff;
        case R_DMA_STATUS:
        case R_DMA_STATUS + 1:
        case R_DMA_STATUS + 2:
        case R_DMA_STATUS + 3:
            return 0x00;

        default:
            return dev->regs[a];
    }
}

/* --- I2C ------------------------------------------------------------------ */

static void
saa_i2c_attr(saa7134_t *dev, uint8_t val, int rmw)
{
    const int attr = val >> 6;
    uint8_t   st   = dev->regs[R_I2C_ATTR] & 0x0f;
    uint8_t   d    = dev->regs[R_I2C_DATA];

    switch (attr) {
        case I2C_START:
            if (dev->i2c_open == 1)
                i2c_stop(dev->i2c, dev->i2c_addr); /* a repeated START */
            dev->i2c_addr = d >> 1;
            dev->i2c_rd   = d & 1;
            if (dev->tuner && (dev->i2c_addr == 0x61)) {
                /* The tuner's AFC follows its last programming at once (its
                   PLL locks in a few ms), not at the next field: LifeView's
                   scan reads the status straight after each retune. */
                int        off;
                tv_chan_t *tch = saa_tuner_chan(dev, &off);

                tvtuner_set_afc(dev->tuner, off, tch != NULL);
            }
            if (i2c_start(dev->i2c, dev->i2c_addr, dev->i2c_rd)) {
                dev->i2c_open = 1;
                st            = I2C_DONE_WR;
            } else if (rmw) {
                /* Inferred: LifeView's CVampI2c (34API.DLL) begins every
                   transfer by setting the attribute alone -- a dword read,
                   bits 7:6 set to START, written back with the data byte it
                   read (00h, FFh, the last byte read) -- and only then writes
                   the slave address with START. Given NO_DEVICE for the first
                   it polls the status for ever and never reaches the tuner,
                   so on the real chip that write cannot fail: it is taken as
                   done, addressing nobody. Linux writes the address with a
                   byte write first, so its probes still see NO_DEVICE. */
                dev->i2c_open = 2;
                st            = I2C_DONE_WR;
            } else {
                i2c_stop(dev->i2c, dev->i2c_addr);
                dev->i2c_open = 0;
                st            = I2C_NO_DEVICE;
            }
            saa_log(2, "SAA7134: I2C START %02X -> %i\n", d, st);
            break;
        case I2C_CONTINUE:
            if (!dev->i2c_open) {
                st = I2C_NO_DEVICE;
                break;
            }
            if (dev->i2c_open == 2) {
                st = I2C_DONE_WR;
                saa_log(2, "SAA7134: I2C general call byte %02X\n", d);
            } else if (dev->i2c_rd) {
                dev->regs[R_I2C_DATA] = i2c_read(dev->i2c, dev->i2c_addr);
                st                    = I2C_DONE_RD;
                saa_log(2, "SAA7134: I2C read %02X\n", dev->regs[R_I2C_DATA]);
            } else {
                st = i2c_write(dev->i2c, dev->i2c_addr, d) ? I2C_DONE_WR : I2C_NO_ACKN;
                saa_log(2, "SAA7134: I2C write %02X -> %i\n", d, st);
            }
            break;
        case I2C_STOP:
            if ((dev->i2c_open == 1) && dev->i2c_rd) {
                /* A read ends with the last byte clocked in under STOP:
                   LifeView's CVampI2c reads the tuner's status byte with
                   START C3h then STOP, and takes the data register. */
                dev->regs[R_I2C_DATA] = i2c_read(dev->i2c, dev->i2c_addr);
                saa_log(2, "SAA7134: I2C read %02X (STOP)\n", dev->regs[R_I2C_DATA]);
            }
            if (dev->i2c_open == 1)
                i2c_stop(dev->i2c, dev->i2c_addr);
            dev->i2c_open = 0;
            st            = I2C_DONE_STOP;
            break;
        default:
            /* NOP: writing an error status back clears it (i2c_reset) */
            if ((val & 0x0f) == st)
                st = (st >= 9) ? I2C_IDLE : st;
            break;
    }
    dev->regs[R_I2C_ATTR] = (val & 0xc0) | st;
}

/* --- The board ------------------------------------------------------------ */

static uint32_t
saa_gpio_pins(const saa7134_t *dev)
{
    const uint32_t mode = RL(dev, R_GPMODE) & 0x0fffffff;

    return (RL(dev, R_GPSTATUS) & mode) | (dev->gpio_in & ~mode);
}

static tv_chan_t *
saa_tuner_chan(saa7134_t *dev, int *off)
{
    *off = 0;
    if (!dev->tuner || !dev->chans)
        return NULL;
    return tv_chanlist_find(dev->chans, tvtuner_band(dev->tuner), tvtuner_freq(dev->tuner), off);
}

/* What the decoder's mode (ANALOG_IN_CTRL1 3:0) shows. */
static void
saa_tv_update(saa7134_t *dev)
{
    const int     mode = dev->regs[R_ANALOG_IN1] & 0x0f;
    tv_chan_t    *ch   = NULL;
    tv_chan_t    *tch;
    vinput_src_t *src;
    int           off;
    int           sig;
    int           tuner_in = 0;

    tch = saa_tuner_chan(dev, &off);
    if (dev->tuner)
        tvtuner_set_afc(dev->tuner, off, tch != NULL);

    if (mode == 1) {
        ch       = tch;
        tuner_in = 1;
    } else if (mode == 0)
        ch = tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);
    else if ((mode == 2) || (mode == 3) || (mode == 4) || (mode == 5)) {
        ch = tv_chanlist_input_nth(dev->chans, TV_INPUT_COMPOSITE, 1);
        if (!ch)
            ch = tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);
    } else
        ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);

    if (tuner_in && ch && dev->tuner && (tvtuner_band(dev->tuner) == TV_BAND_FM))
        src = dev->snow;
    else if (ch)
        src = tv_chan_source(dev->chans, ch);
    else
        src = tuner_in ? dev->snow : NULL;

    if (ch != dev->tuned) {
        if (ch)
            pclog("TV board: %s (%s)\n", ch->name, ch->url);
        dev->tuned = ch;
    }
    vinput_set_source(dev->vin, src);

    sig = vinput_has_signal(dev->vin);
    if (sig != dev->signal) {
        dev->signal = sig;
        /* RDCAP and INTL change (IRQ2 DEC1/DEC2 enable them; inferred) */
        if (dev->regs[R_IRQ2] & 0x08)
            dev->irq_report |= REP_RDCAP;
        if (dev->regs[R_IRQ2] & 0x10)
            dev->irq_report |= REP_INTL;
        saa_update_irq(dev);
    }
}

/* --- Video: conversion, scaling and DMA ------------------------------------ */

/* Writes len bytes at a channel's virtual address, through its page table
   when ME is set; BSWAP/WSWAP swap within dwords. */
static void
saa_dma_write(saa7134_t *dev, int ch, uint32_t va, uint8_t *buf, int len)
{
    const uint32_t ctl = RL(dev, R_RS_CONTROL(ch));

    if (ctl & (RS_BSWAP | RS_WSWAP)) {
        for (int i = 0; i + 3 < len; i += 4) {
            uint8_t b0 = buf[i], b1 = buf[i + 1], b2 = buf[i + 2], b3 = buf[i + 3];

            if (ctl & RS_BSWAP) {
                uint8_t t = b0;

                b0 = b1;
                b1 = t;
                t  = b2;
                b2 = b3;
                b3 = t;
            }
            if (ctl & RS_WSWAP) {
                uint8_t t0 = b0, t1 = b1;

                b0 = b2;
                b1 = b3;
                b2 = t0;
                b3 = t1;
            }
            buf[i]     = b0;
            buf[i + 1] = b1;
            buf[i + 2] = b2;
            buf[i + 3] = b3;
        }
    }
    while (len > 0) {
        int      n = 4096 - (va & 0xfff);
        uint32_t pa;

        if (n > len)
            n = len;
        if (ctl & RS_ME) {
            const uint32_t pt = (ctl & 0x000fffff) << 12;

            pa = (mem_readl_phys(pt + ((va >> 12) & 0x3ff) * 4) & 0xfffff000) | (va & 0xfff);
        } else
            pa = va;
        dma_bm_write(pa, buf, n, 4);
        buf += n;
        va += n;
        len -= n;
    }
}

typedef struct saa_pix_t {
    int bright;   /* offset on Y */
    int contrast; /* 64 = 1.0 */
    int sat;      /* 64 = 1.0 */
    int hcos;     /* 1.14 */
    int hsin;
} saa_pix_t;

static void
saa_pixel_setup(const saa7134_t *dev, int t, saa_pix_t *p)
{
    const int    dbright = dev->regs[R_DEC_BRIGHT];
    const int    dcon    = (int8_t) dev->regs[R_DEC_CONTRAST];
    const int    dsat    = (int8_t) dev->regs[R_DEC_SAT];
    const double hue     = (int8_t) dev->regs[R_DEC_HUE] * M_PI / 128.0;
    const int    sbright = dev->regs[t + 0x24];
    const int    scon    = dev->regs[t + 0x25];
    const int    ssat    = dev->regs[t + 0x26];

    /* decoder: brightness 80h, contrast 44h, saturation 40h nominal (the
       drivers' defaults); the scaler's 80h/40h/40h */
    p->bright   = (dbright - 0x80) + (sbright - 0x80);
    p->contrast = (dcon * 64 / 0x44) * scon / 0x40;
    p->sat      = dsat * ssat / 0x40;
    p->hcos     = (int) (cos(hue) * 16384.0);
    p->hsin     = (int) (sin(hue) * 16384.0);
}

static inline void
saa_adjust(const saa_pix_t *p, int y, int u, int v, int *yo, int *uo, int *vo)
{
    const int a = ((u - 128) * p->sat) / 64;
    const int b = ((v - 128) * p->sat) / 64;

    *yo = saa_clamp(((y - 16) * p->contrast) / 64 + 16 + p->bright, 0, 255);
    *uo = saa_clamp(((a * p->hcos - b * p->hsin) >> 14) + 128, 0, 255);
    *vo = saa_clamp(((a * p->hsin + b * p->hcos) >> 14) + 128, 0, 255);
}

static inline void
saa_rgb(int y, int u, int v, int *r, int *g, int *b)
{
    const int yy = (y - 16) * 1192;
    const int cb = u - 128;
    const int cr = v - 128;

    *r = saa_clamp((yy + cr * 1634 + 512) >> 10, 0, 255);
    *g = saa_clamp((yy - cb * 401 - cr * 833 + 512) >> 10, 0, 255);
    *b = saa_clamp((yy + cb * 2065 + 512) >> 10, 0, 255);
}

/* Bytes per output pixel of a format (planar: the Y plane's). */
static int
saa_fmt_bpp(int fmt)
{
    switch (fmt & 0x1f) {
        case 0x06:
        case 0x09:
        case 0x0a:
            return 1;
        case 0x11:
            return 3;
        case 0x12:
            return 4;
        default:
            return 2;
    }
}

/* One output line of a task: the source line (or NULL: black) through the
   horizontal window and scaling, into the format. */
static int
saa_make_line(saa7134_t *dev, int t, const saa_pix_t *p, const uint8_t *src, int fmt, int w, int mirror)
{
    const int xs    = RW(dev, t + 0x14) & 0xfff;
    const int xe    = RW(dev, t + 0x16) & 0xfff;
    int       xpsc  = dev->regs[t + 0x20] & 0x3f;
    int       xinc  = RW(dev, t + 0x2c);
    const int vw    = vinput_width(dev->vin);
    const int alpha = dev->regs[R_ALPHA_NOCLIP];
    uint8_t  *o     = dev->line;
    int       uvn   = 0;

    if (!xpsc)
        xpsc = 1;
    if (!xinc) {
        /* no increment: the window onto the output (inferred) */
        xinc = (w > 0) ? (int) (((int64_t) (xe - xs + 1) * 1024) / ((int64_t) w * xpsc)) : 1024;
        if (xinc <= 0)
            xinc = 1024;
    }
    for (int i = 0; i < w; i++) {
        const int k  = mirror ? (w - 1 - i) : i;
        const int x  = xs + (int) (((int64_t) k * xpsc * xinc) >> 10);
        int       y  = 16;
        int       u  = 128;
        int       v  = 128;
        int       r, g, b;

        if (src && (x <= xe) && (x < vw)) {
            const int px = x & ~1;

            saa_adjust(p, src[x * 2], src[px * 2 + 1], src[px * 2 + 3], &y, &u, &v);
        } else
            saa_adjust(p, 16, 128, 128, &y, &u, &v);

        switch (fmt & 0x1f) {
            case 0x06: /* Y8 */
                o[i] = y;
                break;
            case 0x09: /* planar 4:2:2 */
            case 0x0a: /* planar 4:2:0 */
                o[i] = y;
                if (!(i & 1)) {
                    dev->lu[uvn] = u;
                    dev->lv[uvn] = v;
                    uvn++;
                }
                break;
            case 0x10: /* RGB 565 */
                saa_rgb(y, u, v, &r, &g, &b);
                o[i * 2]     = ((g << 3) & 0xe0) | (b >> 3);
                o[i * 2 + 1] = (r & 0xf8) | (g >> 5);
                break;
            case 0x13: /* RGB 555 */
                saa_rgb(y, u, v, &r, &g, &b);
                o[i * 2]     = ((g << 2) & 0xe0) | (b >> 3);
                o[i * 2 + 1] = ((r >> 1) & 0x7c) | (g >> 6) | ((alpha & 1) << 7);
                break;
            case 0x11: /* RGB 24: B, G, R */
                saa_rgb(y, u, v, &r, &g, &b);
                o[i * 3]     = b;
                o[i * 3 + 1] = g;
                o[i * 3 + 2] = r;
                break;
            case 0x12: /* RGB 32: B, G, R, alpha */
                saa_rgb(y, u, v, &r, &g, &b);
                o[i * 4]     = b;
                o[i * 4 + 1] = g;
                o[i * 4 + 2] = r;
                o[i * 4 + 3] = alpha;
                break;
            default: /* packed YUV 4:2:2, U Y0 V Y1 */
                o[i * 2]     = (i & 1) ? v : u;
                o[i * 2 + 1] = y;
                break;
        }
    }
    return uvn;
}

/* A task's video region for this field into its DMA channel(s). */
static void
saa_task_video(saa7134_t *dev, int tb, int field)
{
    const int      t      = tb ? TASK_B : TASK_A;
    const int      ch     = tb ? 1 : 0;
    const int      fmt    = dev->regs[tb ? R_OFMT_VIDEO_B : R_OFMT_VIDEO_A];
    const int      w      = RW(dev, t + 0x1c) & 0xfff;
    const int      h      = RW(dev, t + 0x1e) & 0xfff;
    const int      ys     = RW(dev, t + 0x18) & 0xfff;
    const int      ye     = RW(dev, t + 0x1a) & 0xfff;
    int            yinc   = RW(dev, t + 0x30);
    const int      mirror = dev->regs[t + 0x32] & 0x02;
    const int      first  = saa_first_line(dev);
    const int      lines  = vinput_field_lines(dev->vin);
    const uint32_t main   = RL(dev, R_MAIN_CTRL);
    const int      planar = ((fmt & 0x1f) == 0x09) || ((fmt & 0x1f) == 0x0a);
    const uint32_t base   = RL(dev, field ? R_RS_BA2(ch) : R_RS_BA1(ch));
    const uint32_t pitch  = RL(dev, R_RS_PITCH(ch));
    const int      bpl    = w * saa_fmt_bpp(fmt);
    saa_pix_t      p;
    int            uvline = 0;

    if (!(main & (1u << ch)) || !w || !h || (w > 2048))
        return;
    if (!yinc)
        yinc = 1024;
    saa_pixel_setup(dev, t, &p);

    for (int j = 0; j < h; j++) {
        const int      fl  = ys + (int) (((int64_t) j * yinc) >> 10);
        const int      sl  = fl - first;
        const uint8_t *src = NULL;
        int            uvn;

        /* no signal: what the port renders (snow on an empty channel) */
        if ((fl <= ye) && (sl >= 0) && (sl < lines))
            src = vinput_line(dev->vin, sl);
        uvn = saa_make_line(dev, t, &p, src, fmt, w, mirror);
        saa_dma_write(dev, ch, base + j * pitch, dev->line, bpl);
        if (planar && !tb) {
            /* U and V on channels 4 and 5, every line (4:2:2) or every
               other (4:2:0) */
            if (((fmt & 0x1f) == 0x09) || !(j & 1)) {
                if (main & (1u << 4))
                    saa_dma_write(dev, 4, RL(dev, field ? R_RS_BA2(4) : R_RS_BA1(4)) + uvline * RL(dev, R_RS_PITCH(4)),
                                  dev->lu, uvn);
                if (main & (1u << 5))
                    saa_dma_write(dev, 5, RL(dev, field ? R_RS_BA2(5) : R_RS_BA1(5)) + uvline * RL(dev, R_RS_PITCH(5)),
                                  dev->lv, uvn);
                uvline++;
            }
        }
    }
    saa_log(3, "SAA7134: task %c field %i: %ix%i fmt %02X at %08X pitch %u\n", tb ? 'B' : 'A', field, w, h, fmt, base,
            pitch);
}

/* A task's raw VBI lines: the source's teletext or captions (vid_vbi.c)
   sampled at 27 MHz from 9.48 us after 0H (Linux's saa7134-vbi: 6.75 MHz x
   4, offset 256 samples), the first line VBI_V_START (task + 08h) of the
   field; blanking 10h. */
static void
saa_task_vbi(saa7134_t *dev, int tb, int field)
{
    const int      t     = tb ? TASK_B : TASK_A;
    const int      ch    = tb ? 3 : 2;
    const int      w     = RW(dev, t + 0x0c) & 0xfff;
    const int      vs    = RW(dev, t + 0x08) & 0x3ff;
    const int      ve    = RW(dev, t + 0x0a) & 0x3ff;
    const uint32_t base  = RL(dev, field ? R_RS_BA2(ch) : R_RS_BA1(ch));
    const uint32_t pitch = RL(dev, R_RS_PITCH(ch));
    int            h     = RW(dev, t + 0x0e) & 0xfff;

    /* only the lines of the window V_START..V_STOP, however many V_LEN asks
       for (inferred: LifeView's driver sizes its VBI buffers by the window,
       lines 10-21 for NTSC, and V_LEN can be left larger from its init) */
    if ((ve >= vs) && (h > ve - vs + 1))
        h = ve - vs + 1;
    if (!(RL(dev, R_MAIN_CTRL) & (1u << ch)) || !w || !h || (w > 2048) || (h > 64))
        return;
    for (int j = 0; j < h; j++) {
        /* 525 lines: the previous field's lines, so the first field's
           captions land in the buffer LifeView's driver hands the codecs as
           field 1 (inferred, as on the All-in-Wonder: with the current field
           the WDM CC Decoder found line 21 and CC1 but output no bytes; with
           the previous one it outputs CC1 at line confidence 99) */
        vinput_vbi_raw(dev->vin, !dev->pal, vs + j, dev->line, w, 27.0e6, 256.0 / 27.0, 0x10,
                       0xeb);
        saa_dma_write(dev, ch, base + j * pitch, dev->line, w);
    }
}

/* Which tasks take this field: TASK_CONDITIONS / FIELD_HANDLING (inferred
   from saa7134-core.c's set_dmabits: 0Dh with field handling 2 takes every
   field; field handling 1 splits them, 0Dh one field and 0Eh the other). */
static int
saa_task_takes(const saa7134_t *dev, int t, int field)
{
    const int fh = dev->regs[t + 0x01] & 0x03;

    if (fh != 1)
        return 1;
    /* 0Dh the second field, 0Eh the first: LifeView's driver records with
       task A on 0Dh and task B on 0Eh, both field handling 1, and enables
       RA0 bits 1 (task A, field 1) and 2 (task B, field 0) */
    return ((dev->regs[t + 0x00] & 0x03) == 0x01) ? (field == 1) : (field == 0);
}

static void
saa_field_end(saa7134_t *dev)
{
    const uint8_t  re   = dev->regs[R_REGION_ENABLE];
    const uint32_t irq1 = RL(dev, R_IRQ1);
    const int      f    = dev->field;

    if (!(dev->pci[0x04] & 0x04))
        return;
    for (int tb = 0; tb < 2; tb++) {
        const int t = tb ? TASK_B : TASK_A;

        if (!(re & (tb ? 0x10 : 0x01)) || !saa_task_takes(dev, t, f))
            continue;
        saa_task_video(dev, tb, f);
        if (irq1 & (1u << ((tb << 1) | f)))
            saa_report_ra(dev, 0, (f << 4) | (tb << 5));
    }
}

/* The VBI regions of the tasks that take this field (the task conditions,
   as for video) fill their buffers; the field raises one VBI report, the
   last such task's: see the file's top comment. A region enabled (with its
   DMA channel) mid-frame starts at the next frame, its first field 0
   (inferred: LifeView's CAP7134.SYS starts with BA1 and BA2 both 0 and every
   page-table entry on a scratch page, and programs a field's buffer -- BA2 8
   through entries 0-4, BA1 200008h through 200h-204h -- only after that
   field's first report; a field 0 after the first field-1 report went through
   entries 0-4 from offset 0, over the 8-byte heap header in front of the
   field-1 buffer, and Windows 98 hung in VMM when the graph was released). */
static void
saa_field_vbi(saa7134_t *dev)
{
    const uint8_t  re   = dev->regs[R_REGION_ENABLE];
    const uint32_t irq1 = RL(dev, R_IRQ1);
    const int      f    = dev->field;
    int            rep  = -1;

    if (!(dev->pci[0x04] & 0x04)) {
        dev->vbi_run[0] = dev->vbi_run[1] = 0;
        return;
    }
    for (int tb = 0; tb < 2; tb++) {
        if (!(re & (tb ? 0x20 : 0x02)) || !(RL(dev, R_MAIN_CTRL) & (1u << (tb ? 3 : 2)))) {
            dev->vbi_run[tb] = 0;
            continue;
        }
        if (!f)
            dev->vbi_run[tb] = 1;
        if (!dev->vbi_run[tb] || !saa_task_takes(dev, tb ? TASK_B : TASK_A, f))
            continue;
        saa_task_vbi(dev, tb, f);
        if (irq1 & (1u << (4 | (tb << 1) | f)))
            rep = tb;
    }
    if (rep >= 0)
        saa_report_ra(dev, 0, 0x40 | (f << 4) | (rep << 5));
}

static double
saa_vblank_period(const saa7134_t *dev)
{
    return dev->pal ? (25 * 64.0) : (21 * 63.556);
}

/* Two phases a field, as on the Bt848: at the end of its active video the
   field goes out; a blanking interval later the next begins (its VBI lines
   done then). */
static void
saa_field_timer(void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;

    if (!dev->blanking) {
        dev->blanking = 1;
        timer_on_auto(&dev->field_timer, saa_vblank_period(dev));
        saa_field_end(dev);
        return;
    }
    dev->blanking = 0;
    timer_on_auto(&dev->field_timer, vinput_field_period(dev->vin) - saa_vblank_period(dev));
    saa_tv_update(dev);
    vinput_next_field(dev->vin);
    dev->field = vinput_field(dev->vin);
    saa_field_vbi(dev);
}

/* --- Audio ---------------------------------------------------------------- */

/* Renders a source's sound into len stereo frames at the host rate. */
static void
saa_areader_render(saa7134_t *dev, saa_areader_t *r, vinput_src_t *src, double *out, int len, int rate)
{
    const double step = 48000.0 / (double) rate;
    int64_t      now;
    int          n;

    if (src != r->src) {
        vinput_src_activate(src, 1);
        vinput_src_activate(r->src, 0);
        r->src = src;
    }
    if (!src) {
        for (int i = 0; i < len * 2; i++)
            out[i] = 0.0;
        return;
    }
    now = (int64_t) (vinput_time_us(dev->vin) * 48 / 1000);
    if (((int64_t) r->pos < now - 9600) || ((int64_t) r->pos > now + 9600))
        r->pos = (uint64_t) now;
    n = (int) (r->frac + (double) len * step);
    if (n + 1 > r->buf_len) {
        r->buf_len = n + 64;
        r->buf     = realloc(r->buf, (size_t) r->buf_len * 4);
    }
    r->buf[0] = r->last[0];
    r->buf[1] = r->last[1];
    if (n > 0) {
        vinput_src_audio(src, r->buf + 2, n, r->pos * 1000 / 48);
        r->pos += n;
    }
    for (int i = 0; i < len; i++) {
        const double pos = r->frac + (double) i * step;
        int          k   = (int) pos;
        const double f   = pos - (double) k;
        int          k1  = k + 1;

        if (k > n)
            k = n;
        if (k1 > n)
            k1 = n;
        out[i * 2]     = r->buf[k * 2] * (1.0 - f) + r->buf[k1 * 2] * f;
        out[i * 2 + 1] = r->buf[k * 2 + 1] * (1.0 - f) + r->buf[k1 * 2 + 1] * f;
    }
    r->frac    = r->frac + (double) len * step - (double) n;
    r->last[0] = r->buf[n * 2];
    r->last[1] = r->buf[n * 2 + 1];
}

static void
saa_tap_put(saa_tap_t *t, double l, double r)
{
    l = (l > 32767.0) ? 32767.0 : ((l < -32768.0) ? -32768.0 : l);
    r = (r > 32767.0) ? 32767.0 : ((r < -32768.0) ? -32768.0 : r);
    t->s[t->w % SAA_TAP_LEN][0] = (int16_t) l;
    t->s[t->w % SAA_TAP_LEN][1] = (int16_t) r;
    t->w++;
}

/* LINE2 on the FlyVideo 3000: the board's switch on GPIO 15:13. */
static vinput_src_t *
saa_line2_source(saa7134_t *dev, int *mono)
{
    const uint32_t g = saa_gpio_pins(dev);
    tv_chan_t     *ch;
    int            off;

    *mono = 0;
    if (dev->board != SAA_BOARD_FLYVIDEO3000)
        return NULL;
    if (g & 0x8000)
        return NULL; /* the switch's inhibit (inferred) */
    if (g & 0x4000) {
        ch = tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);
        if (!ch)
            ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);
        return ch ? tv_chan_source(dev->chans, ch) : NULL;
    }
    ch = saa_tuner_chan(dev, &off);
    if (!ch)
        return NULL;
    if (g & 0x2000) {
        /* the tuner's FM output: a station */
        if (tvtuner_band(dev->tuner) != TV_BAND_FM)
            return NULL;
    } else {
        if (tvtuner_band(dev->tuner) != TV_BAND_TV)
            return NULL;
        *mono = 1; /* the tuner's own sound output is mono */
    }
    return tv_chan_source(dev->chans, ch);
}

/* The decoder's sound: the tuned TV channel, when the carrier is right. */
static vinput_src_t *
saa_sif_source(saa7134_t *dev, int *matrix)
{
    int        c, st, du, lv;
    int        off;
    tv_chan_t *ch;
    uint8_t    dm = dev->regs[R_FM_DEMATRIX];

    saa_sif_state(dev, &c, &st, &du, &lv);
    *matrix = MSP_MATRIX_MONO;
    if (!c)
        return NULL;
    ch = saa_tuner_chan(dev, &off);
    if (!ch)
        return NULL;
    /* FM_DEMATRIX: 80h automatic, 00h channel 1, 01h channel 2 (inferred
       from saa7134-tvaudio.c) */
    if (st)
        *matrix = ((dm & 0x0f) == 0x00) && !(dm & 0x80) ? MSP_MATRIX_MONO : MSP_MATRIX_STEREO;
    else if (du)
        *matrix = ((dm & 0x0f) == 0x01) ? MSP_MATRIX_B : MSP_MATRIX_A;
    return tv_chan_source(dev->chans, ch);
}

static void
saa_matrix(int matrix, int bilingual, double *l, double *r)
{
    switch (matrix) {
        case MSP_MATRIX_A:
            *l = *r = bilingual ? *l : (*l + *r) * 0.5;
            break;
        case MSP_MATRIX_B:
            *l = *r;
            break;
        case MSP_MATRIX_MONO:
            *l = *r = (*l + *r) * 0.5;
            break;
        default:
            break;
    }
}

static double
saa_level_gain(uint8_t v)
{
    /* CHANNEL1/2_LEVEL: 5 bits (saa7134-tvaudio.c's volume); taken as 0 dB
       at 0, 1 dB steps down to -15 dB, then up to +15 dB at 10h-1Fh being
       negative (two's complement; inferred) */
    int db = v & 0x1f;

    if (db & 0x10)
        db -= 0x20;
    return pow(10.0, db / 20.0);
}

static void
saa_aout_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    saa7134_t    *dev  = (saa7134_t *) priv;
    const int     rate = (sound_sample_rate > 0) ? sound_sample_rate : 48000;
    double       *sif  = malloc(sizeof(double) * len * 2);
    double       *ln2  = malloc(sizeof(double) * len * 2);
    int           matrix;
    int           mono2;
    int           st = 0, bi = 0;
    vinput_src_t *s_sif;
    vinput_src_t *s_ln2;
    const int     ocs  = dev->regs[R_ANALOG_IO] & 0x07;
    const int     mute = !!(dev->regs[R_MUTE_CTRL] & 0x40);
    const double  g1   = saa_level_gain(dev->regs[R_CH1_LEVEL]);
    const double  g2   = saa_level_gain(dev->regs[R_CH2_LEVEL]);

    dev->tap_rate = rate;
    s_sif         = saa_sif_source(dev, &matrix);
    s_ln2         = saa_line2_source(dev, &mono2);
    saa_areader_render(dev, &dev->r_sif, s_sif, sif, len, rate);
    if (s_sif)
        vinput_src_audio_info(s_sif, &st, &bi);
    if (s_ln2 && (s_ln2 == s_sif)) {
        /* The tuner's own mono output and the decoder hear one broadcast: one
           reader takes it (two would share the source's sound between them,
           and LINE2 got none). The mono carrier is language 1 of a dual one. */
        saa_areader_render(dev, &dev->r_line2, NULL, ln2, len, rate);
        for (int i = 0; i < len; i++) {
            ln2[i * 2]     = sif[i * 2];
            ln2[i * 2 + 1] = bi ? sif[i * 2] : sif[i * 2 + 1];
        }
    } else
        saa_areader_render(dev, &dev->r_line2, s_ln2, ln2, len, rate);

    if (saa_log_on()) {
        static int lo = -1, lm = -1, lmat = -1;
        static vinput_src_t *ls = NULL, *l2 = NULL;

        if ((ocs != lo) || (mute != lm) || (matrix != lmat) || (s_sif != ls) || (s_ln2 != l2))
            pclog("TV board: audio-out %s%s, decoder %s (matrix %i), LINE2 %s, GPIO %07X\n",
                  (ocs == 2) ? "decoder" : ((ocs == 1) ? "LINE2" : ((ocs == 0) ? "LINE1" : "?")), mute ? " (muted)" : "",
                  s_sif ? "sound" : "silent", matrix, s_ln2 ? "sound" : "silent", saa_gpio_pins(dev));
        lo   = ocs;
        lm   = mute;
        lmat = matrix;
        ls   = s_sif;
        l2   = s_ln2;
    }

    for (int i = 0; i < len; i++) {
        double l = sif[i * 2], r = sif[i * 2 + 1];
        double a = ln2[i * 2], b = ln2[i * 2 + 1];
        double out[2];

        saa_matrix(matrix, bi, &l, &r);
        l *= g1;
        r *= g2;
        if (mono2)
            a = b = (a + b) * 0.5;
        saa_tap_put(&dev->t_sif, l, r);
        saa_tap_put(&dev->t_line2, a, b);

        if (dev->aout == SAA_AOUT_NONE)
            continue;
        if (mute) {
            out[0] = out[1] = 0.0;
        } else if (ocs == 2) {
            out[0] = l;
            out[1] = r;
        } else if ((ocs & 3) == 1) {
            out[0] = a;
            out[1] = b;
            if (ocs & 4)
                out[1] = a; /* LINE2_LEFT */
        } else
            out[0] = out[1] = 0.0;
        /* Beige: the cable carries silence too, keeping the ADC's time */
        if ((dev->aout == SAA_AOUT_CD) || (dev->aout == SAA_AOUT_LINE))
            sound_ain_write(dev->ain, (dev->aout == SAA_AOUT_CD) ? SOUND_AIN_CD : SOUND_AIN_LINE, out[0], out[1]);
        if (mute || ((ocs != 2) && ((ocs & 3) != 1)))
            continue;
        for (int c = 0; c < 2; c++) {
            if (dev->aout == SAA_AOUT_CD)
                sound_cd_audio_filter_apply(c, &out[c]);
            else if (dev->aout == SAA_AOUT_LINE)
                sound_line_in_filter_apply(c, &out[c]);
            if (out[c] > 32767.0)
                out[c] = 32767.0;
            else if (out[c] < -32768.0)
                out[c] = -32768.0;
            buffer[i * 2 + c] += (int32_t) out[c];
        }
    }
    sound_ain_commit(dev->ain);
    free(sif);
    free(ln2);
}

/* The audio DMA's sample rate. */
static double
saa_audio_rate(const saa7134_t *dev)
{
    if ((dev->regs[R_AUDIO_FORMAT] & 0xc0) == 0xc0)
        return 32000.0;
    switch (dev->regs[R_SIF_FREQ] & 0x03) {
        case 2:
            return 44100.0;
        case 3:
            return 48000.0;
        default:
            return 32000.0;
    }
}

/* Fills len bytes of the audio DMA's stream from the chosen path's tap. */
static void
saa_adc_fill(saa7134_t *dev, uint8_t *buf, int len, double rate)
{
    const uint8_t    fmt    = dev->regs[R_AUDIO_FORMAT];
    const int        b16    = fmt & 0x01;
    const int        sgn    = !!(fmt & 0x04);
    const int        stereo = ((fmt >> 3) & 0x03) == 0x03;
    const saa_tap_t *t      = ((fmt & 0xc0) == 0xc0) ? &dev->t_sif
                                                     : ((dev->regs[R_ANALOG_IO] & 0x08) ? &dev->t_line2 : NULL);
    const int        bpf    = (b16 ? 2 : 1) * (stereo ? 2 : 1);
    const double     step   = (dev->tap_rate > 0) ? ((double) dev->tap_rate / rate) : 0.0;
    const double     w      = (double) (t ? t->w : 0);

    memset(buf, 0, len);
    if (!t || (step <= 0.0)) {
        if (!sgn && !b16)
            memset(buf, 0x80, len);
        return;
    }
    if ((dev->adc_pos > w) || (dev->adc_pos + (SAA_TAP_LEN / 2) < w)) {
        dev->adc_pos = w - dev->tap_rate * 0.05;
        if (dev->adc_pos < 0.0)
            dev->adc_pos = 0.0;
    }
    for (int i = 0; i + bpf <= len; i += bpf) {
        const uint64_t k = (uint64_t) dev->adc_pos;
        int            s[2] = { 0, 0 };

        if (k < t->w) {
            s[0] = t->s[k % SAA_TAP_LEN][0];
            s[1] = t->s[k % SAA_TAP_LEN][1];
            dev->adc_pos += step;
        }
        if (!stereo)
            s[0] = (s[0] + s[1]) / 2;
        for (int c = 0; c < (stereo ? 2 : 1); c++) {
            if (b16) {
                const int v = sgn ? s[c] : (s[c] + 32768);

                buf[i + c * 2]     = v & 0xff;
                buf[i + c * 2 + 1] = (v >> 8) & 0xff;
            } else
                buf[i + c] = (uint8_t) ((s[c] >> 8) + (sgn ? 0 : 128));
        }
    }
}

static void
saa_audio_timer(void *priv)
{
    saa7134_t     *dev = (saa7134_t *) priv;
    const uint32_t blk = (dev->regs[R_NUM_SAMPLES] | (dev->regs[R_NUM_SAMPLES + 1] << 8) |
                          (dev->regs[R_NUM_SAMPLES + 2] << 16)) + 1;
    const uint8_t  fmt = dev->regs[R_AUDIO_FORMAT];
    const int      bpf = ((fmt & 0x01) ? 2 : 1) * ((((fmt >> 3) & 0x03) == 0x03) ? 2 : 1);
    const double   rate = saa_audio_rate(dev);
    uint8_t        buf[4096];

    timer_on_auto(&dev->audio_timer, 1000.0);

    if (!(RL(dev, R_MAIN_CTRL) & (1u << 6)) || !(dev->pci[0x04] & 0x04) || (blk < 16)) {
        dev->audio_on = 0;
        return;
    }
    if (!dev->audio_on) {
        dev->audio_on    = 1;
        dev->audio_buf   = 0;
        dev->audio_off   = 0;
        dev->audio_bytes = 0.0;
        saa_log(1, "SAA7134: audio DMA on, blocks of %u bytes, format %02X, %.0f Hz, BA1 %08X BA2 %08X\n", blk, fmt,
                rate, RL(dev, R_RS_BA1(6)), RL(dev, R_RS_BA2(6)));
    }
    dev->audio_bytes += rate * bpf / 1000.0;
    while (dev->audio_bytes >= bpf) {
        int n = (int) dev->audio_bytes;

        n -= n % bpf;
        if (n > (int) sizeof(buf))
            n = sizeof(buf) - (sizeof(buf) % bpf);
        if ((uint32_t) n > blk - dev->audio_off)
            n = blk - dev->audio_off;
        if (n <= 0)
            break;
        saa_adc_fill(dev, buf, n, rate);
        saa_dma_write(dev, 6, RL(dev, dev->audio_buf ? R_RS_BA2(6) : R_RS_BA1(6)) + dev->audio_off, buf, n);
        dev->audio_off += n;
        dev->audio_bytes -= n;
        if (dev->audio_off >= blk) {
            const int b = dev->audio_buf;

            dev->audio_off = 0;
            dev->audio_buf ^= 1;
            if (RL(dev, R_IRQ1) & (1u << (24 + b)))
                saa_report_ra(dev, 3, b << 4);
        }
    }
}

/* --- Register writes ------------------------------------------------------- */

static void
saa_write(saa7134_t *dev, uint32_t a, uint32_t val, int len)
{
    a &= 0x3ff;

    if ((saa_log_on() >= 1) && !((a >= R_I2C_ATTR) && (a < R_I2C_ATTR + 4) && (saa_log_on() < 2)))
        pclog("SAA7134: write %03X = %0*X\n", a, len * 2, val);

    /* the interrupt report: write 1 to clear */
    if ((a >= R_IRQ_REPORT) && (a < R_IRQ_REPORT + 4)) {
        dev->irq_report &= ~(val << ((a - R_IRQ_REPORT) * 8));
        saa_update_irq(dev);
        return;
    }
    if (((a >= R_IRQ_STATUS) && (a < R_IRQ_STATUS + 4)) || ((a >= R_AV_STATUS) && (a < R_AV_STATUS + 4)) ||
        ((a >= R_DMA_STATUS) && (a < R_DMA_STATUS + 4)))
        return;

    if ((a <= R_I2C_ATTR) && (a + len > R_I2C_ATTR)) {
        /* the data, clock and timer bytes first, then the attribute acts */
        const int     sh    = (R_I2C_ATTR - a) * 8;
        const uint8_t old_d = dev->regs[R_I2C_DATA];

        for (int i = 1; i < 4; i++)
            if (R_I2C_ATTR - a + i < (uint32_t) len)
                dev->regs[R_I2C_ATTR + i] = (val >> (sh + i * 8)) & 0xff;
        for (int i = 0; i < len; i++)
            if ((a + i < R_I2C_ATTR) || (a + i > R_I2C_ATTR + 3))
                dev->regs[a + i] = (val >> (i * 8)) & 0xff;
        /* a write of the attribute that rewrites the data byte unchanged */
        const int rmw = (R_I2C_ATTR - a + 1 < (uint32_t) len) &&
                        (((val >> (sh + 8)) & 0xff) == old_d);

        saa_i2c_attr(dev, (val >> sh) & 0xff, rmw);
        return;
    }

    for (int i = 0; i < len; i++) {
        const uint32_t r = a + i;

        if ((r == R_STATUS_VIDEO1) || (r == R_STATUS_VIDEO2))
            continue;
        dev->regs[r] = (val >> (i * 8)) & 0xff;
    }

    if ((a >= R_IRQ1) && (a < R_IRQ2 + 4))
        saa_update_irq(dev);
    if ((a <= R_ANALOG_IN1) && (a + len > R_ANALOG_IN1))
        saa_tv_update(dev);
}

static uint8_t
saa_mmio_readb(uint32_t addr, void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;
    uint8_t    ret = saa_readb_reg(dev, addr);

    saa_log(3, "SAA7134: read %03X = %02X\n", addr & 0x3ff, ret);
    return ret;
}

static uint16_t
saa_mmio_readw(uint32_t addr, void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;

    return saa_readb_reg(dev, addr) | (saa_readb_reg(dev, addr + 1) << 8);
}

static uint32_t
saa_mmio_readl(uint32_t addr, void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;
    uint32_t   ret = saa_readb_reg(dev, addr) | (saa_readb_reg(dev, addr + 1) << 8) |
                   (saa_readb_reg(dev, addr + 2) << 16) | ((uint32_t) saa_readb_reg(dev, addr + 3) << 24);

    if ((saa_log_on() >= 2) && ((addr & 0x3ff) != R_IRQ_REPORT) && ((addr & 0x3ff) != R_IRQ_STATUS))
        pclog("SAA7134: readl %03X = %08X\n", addr & 0x3ff, ret);
    return ret;
}

static void
saa_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    saa_write((saa7134_t *) priv, addr, val, 1);
}

static void
saa_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    saa_write((saa7134_t *) priv, addr, val, 2);
}

static void
saa_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    saa_write((saa7134_t *) priv, addr, val, 4);
}

/* --- PCI configuration ------------------------------------------------------ */

static void
saa_remap(saa7134_t *dev)
{
    const uint32_t base = ((uint32_t) dev->pci[0x11] << 8) | ((uint32_t) dev->pci[0x12] << 16) |
                          ((uint32_t) dev->pci[0x13] << 24);

    mem_mapping_disable(&dev->mmio);
    if ((dev->pci[0x04] & 0x02) && (base & 0xfffffc00))
        mem_mapping_set_addr(&dev->mmio, base & 0xfffffc00, 0x400);
}

static uint8_t
saa_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;

    if (func)
        return 0xff;
    return dev->pci[addr & 0xff];
}

static void
saa_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;

    if (func)
        return;
    switch (addr) {
        case 0x04:
            dev->pci[0x04] = val & 0x46;
            saa_remap(dev);
            break;
        case 0x05:
            dev->pci[0x05] = val & 0x01;
            break;
        case 0x07:
            dev->pci[0x07] &= ~(val & 0xf9);
            break;
        case 0x0d:
            dev->pci[0x0d] = val;
            break;
        case 0x11:
            dev->pci[0x11] = val & 0xfc;
            saa_remap(dev);
            break;
        case 0x12:
        case 0x13:
            dev->pci[addr] = val;
            saa_remap(dev);
            break;
        case 0x3c:
            dev->pci[0x3c] = val;
            break;
        case 0x44:
            /* power management: the state (D3 hot back to D0 resets) */
            dev->pci[0x44] = val & 0x03;
            break;
        default:
            break;
    }
}

static void
saa_pci_init(saa7134_t *dev)
{
    uint8_t *p = dev->pci;

    memset(p, 0, 256);
    p[0x00] = 0x31;
    p[0x01] = 0x11;
    p[0x02] = 0x34;
    p[0x03] = 0x71;
    p[0x06] = 0x90; /* capabilities list, fast back-to-back */
    p[0x07] = 0x02; /* medium DEVSEL */
    p[0x08] = 0x01; /* revision */
    p[0x0a] = 0x80; /* multimedia, other */
    p[0x0b] = 0x04;
    p[0x10] = 0x00; /* 1 KB memory */
    /* the subsystem IDs the chip loads from the EEPROM at reset */
    p[0x2c] = dev->eeprom_data[0];
    p[0x2d] = dev->eeprom_data[1];
    p[0x2e] = dev->eeprom_data[2];
    p[0x2f] = dev->eeprom_data[3];
    p[0x34] = 0x40;
    p[0x3d] = 0x01; /* INTA */
    p[0x3e] = 0x02;
    p[0x3f] = 0x0a;
    p[0x40] = 0x01; /* power management 1.1, D1/D2 */
    p[0x42] = 0x02;
    p[0x43] = 0x06;
}

/* --- The device ------------------------------------------------------------- */

static void
saa_reset(void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;

    memset(dev->regs, 0, sizeof(dev->regs));
    dev->regs[R_DEC_BRIGHT]   = 0x80;
    dev->regs[R_DEC_CONTRAST] = 0x44;
    dev->regs[R_DEC_SAT]      = 0x40;
    for (int t = TASK_A; t <= TASK_B; t += 0x40) {
        dev->regs[t + 0x24] = 0x80;
        dev->regs[t + 0x25] = 0x40;
        dev->regs[t + 0x26] = 0x40;
    }
    dev->regs[R_ANALOG_IN1] = 0xc1;
    dev->regs[R_MUTE_CTRL]  = 0xff; /* everything muted (inferred) */
    dev->irq_report         = 0;
    dev->irq_status         = 0;
    memset(dev->ra_count, 0, sizeof(dev->ra_count));
    memset(dev->vbi_run, 0, sizeof(dev->vbi_run));
    if (dev->i2c_open == 1)
        i2c_stop(dev->i2c, dev->i2c_addr);
    dev->i2c_open = 0;
    dev->audio_on = 0;
    if (dev->tuner)
        tvtuner_reset(dev->tuner);
    dev->tuned  = NULL;
    dev->signal = 0;

    saa_pci_init(dev);
    mem_mapping_disable(&dev->mmio);
    saa_update_irq(dev);
}

static void *
saa_init(const device_t *info)
{
    saa7134_t *dev = calloc(1, sizeof(saa7134_t));
    int        plan;

    dev->board      = info->local;
    dev->tuner_type = device_get_config_int("tuner");
    plan            = device_get_config_int("tv_plan");
    if (plan > 0)
        dev->plan = plan - 1;
    else
        dev->plan = ((dev->tuner_type == TUNER_PHILIPS_FI1236) || (dev->tuner_type == TUNER_PHILIPS_FM1236))
                        ? TV_PLAN_NTSC_CABLE
                        : TV_PLAN_PAL_BG;
    dev->pal   = (dev->plan != TV_PLAN_NTSC_AIR) && (dev->plan != TV_PLAN_NTSC_CABLE);
    dev->vin   = vinput_init_port(dev->pal);
    dev->snow  = vinput_src_open("snow:", dev->pal);
    dev->chans = tv_chanlist_load(device_get_config_string("tv_channels"), dev->plan, dev->pal);
    dev->aout  = device_get_config_int("tv_audio_out");
    dev->line  = calloc(1, 2048 * 4 + 16);
    dev->lu    = calloc(1, 2048);
    dev->lv    = calloc(1, 2048);

    /* the boot EEPROM: subsystem vendor and ID first (a FlyVideo 3000's
       reads 68 51 38 01 10 28 ff...) */
    memset(dev->eeprom_data, 0xff, sizeof(dev->eeprom_data));
    dev->eeprom_data[0] = 0x68;
    dev->eeprom_data[1] = 0x51;
    dev->eeprom_data[2] = 0x38;
    dev->eeprom_data[3] = 0x01;
    dev->eeprom_data[4] = 0x10;
    dev->eeprom_data[5] = 0x28;
    dev->i2c    = i2c_addbus("saa7134_i2c");
    dev->eeprom = i2c_eeprom_init(dev->i2c, 0x50, dev->eeprom_data, sizeof(dev->eeprom_data), 0);
    dev->tuner  = tvtuner_init(dev->i2c, 0x61, dev->tuner_type);
    /* No station reads ADC 4 on the FlyVideo 3000: LifeView's TV scan tunes
       with VIDEOCONTROL mode 1200h, which leaves CAP7134.SYS's station test
       (mode 1000h:1100h) on 216A5h, and that takes every code but 4 for a
       station (inferred from the driver: with 0 every empty channel was
       added). Its radio test (217C6h, after mode 800h) wants the FM field
       strength's 3 or 4 instead. */
    tvtuner_set_afc_idle(dev->tuner, 4);

    dev->snd = sound_source_add_stream(I_NORMAL, saa_aout_get_buffer, dev);
    dev->ain = sound_ain_add(dev, sound_source_get_rate(dev->snd));

    mem_mapping_add(&dev->mmio, 0, 0, saa_mmio_readb, saa_mmio_readw, saa_mmio_readl, saa_mmio_writeb,
                    saa_mmio_writew, saa_mmio_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    pci_add_card(PCI_ADD_NORMAL, saa_pci_read, saa_pci_write, dev, &dev->pci_slot);

    timer_add(&dev->field_timer, saa_field_timer, dev, 0);
    timer_add(&dev->audio_timer, saa_audio_timer, dev, 0);

    saa_reset(dev);

    timer_on_auto(&dev->field_timer, vinput_field_period(dev->vin) - saa_vblank_period(dev));
    timer_on_auto(&dev->audio_timer, 1000.0);

    return dev;
}

static void
saa_close(void *priv)
{
    saa7134_t *dev = (saa7134_t *) priv;

    if (dev->snd)
        sound_source_remove(dev->snd);
    sound_ain_remove(dev->ain, dev);
    vinput_src_activate(dev->r_sif.src, 0);
    vinput_src_activate(dev->r_line2.src, 0);
    free(dev->r_sif.buf);
    free(dev->r_line2.buf);
    vinput_set_source(dev->vin, NULL);
    tvtuner_close(dev->tuner);
    tv_chanlist_close(dev->chans);
    vinput_src_close(dev->snow);
    i2c_eeprom_close(dev->eeprom);
    i2c_removebus(dev->i2c);
    vinput_close(dev->vin);
    free(dev->line);
    free(dev->lu);
    free(dev->lv);
    free(dev);
}

static const device_config_t saa_flyvideo_config[] = {
    // clang-format off
    {
        .name           = "tuner",
        .description    = "Tuner",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = TUNER_PHILIPS_FI1216MK2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Philips FI1216 MK2 (PAL B/G)",   .value = TUNER_PHILIPS_FI1216MK2 },
            { .description = "Philips FM1216 (PAL B/G, FM)",   .value = TUNER_PHILIPS_FM1216    },
            { .description = "Philips FI1236 (NTSC M)",        .value = TUNER_PHILIPS_FI1236    },
            { .description = ""                                                                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_channels",
        .description    = "Channel list (M3U)",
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
        .description    = "Channel plan",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The tuner's own",                         .value = 0 },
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
        .description    = "Audio out cable",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = SAA_AOUT_LINE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "To the sound card's line input", .value = SAA_AOUT_LINE },
            { .description = "To the sound card's CD input",   .value = SAA_AOUT_CD   },
            { .description = "Straight to the host",           .value = SAA_AOUT_HOST },
            { .description = "Not connected",                  .value = SAA_AOUT_NONE },
            { .description = ""                                                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t flyvideo3000_device = {
    .name          = "LifeView FlyVideo 3000 (SAA7134)",
    .internal_name = "flyvideo3000",
    .flags         = DEVICE_PCI,
    .local         = SAA_BOARD_FLYVIDEO3000,
    .init          = saa_init,
    .close         = saa_close,
    .reset         = saa_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = saa_flyvideo_config
};
