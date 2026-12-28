/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Yamaha DS-1 family PCI audio controllers: YMF724F (DS-1),
 *          YMF740C (DS-1L), YMF744B (DS-1S) and YMF754 (DS-1E).
 *
 *          The PCI configuration space and the Legacy Audio block (Sound
 *          Blaster Pro, OPL3 FM, MPU-401 UART, joystick, the D-DMA slave)
 *          follow Yamaha's data sheets (YMF724F 1999-01-14, YMF740C
 *          1999-01-14, YMF744B 1999-02-03, YMF754 1999-06-28).
 *
 *          The data sheets do not document the PCI Audio registers in the
 *          32 KB memory space. What is emulated of them follows the
 *          register use of the Linux ymfpci driver, whose DSP and
 *          controller microcode is the one Yamaha's own Windows 9x driver
 *          (YDSXG.VXD) uploads too: the AC'97 command port, the digital
 *          mixer volumes, the 96 kHz timer and the bank-switched playback,
 *          capture and effect engine. Playback voices play 8/16-bit
 *          mono/stereo PCM at any rate, looped or once, with their gains,
 *          low-pass filter and effect sends; the effect slots write the
 *          sends to host memory, where the driver makes its reverb and
 *          chorus. The REC capture slot records the digital loop mix, the
 *          ADC slot the AC'97's ADC (the host's audio input).
 *
 *          The one-shot voices, the filter, the effect slots, recording,
 *          the rear pair, the S/PDIF paths, the SB Pro mixer's levels and
 *          the SB DMA paths come from 86Box's YMF7xx emulation
 *          (snd_ymf7xx.c) by dob205.
 *
 *          Not emulated: the ZV port, GPIO, and the SB Pro and FM in the
 *          digital loop mix (they play on sources of their own).
 *
 * Authors: dob205 (86Box's snd_ymf7xx.c),
 *          Beige contributors.
 *
 *          Copyright 2026 dob205.
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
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
#include <beige/ddma.h>
#include <beige/gameport.h>
#include <beige/io.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/pic.h>
#include <beige/sound.h>
#include <beige/snd_ac97.h>
#include <beige/snd_mpu401.h>
#include <beige/snd_opl.h>
#include <beige/snd_sb.h>
#include <beige/plat_unused.h>

#ifdef ENABLE_DS1_LOG
int ds1_do_log = ENABLE_DS1_LOG;

static void
ds1_log(const char *fmt, ...)
{
    va_list ap;

    if (ds1_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ds1_log(fmt, ...)
#endif

enum {
    DS1_YMF724 = 0, /* DS-1 */
    DS1_YMF740,     /* DS-1L: no D-DMA, PC/PCI only */
    DS1_YMF744,     /* DS-1S: legacy bases in 60-67h, dummy I/O BARs */
    DS1_YMF754      /* DS-1E: as the DS-1S */
};

#define DS1_ONBOARD 0x100

#define DS1_IS_1S(dev) ((dev)->type >= DS1_YMF744)

/* PCI Audio registers (memory space), named as in Linux's ymfpci.h. */
#define REG_INTFLAG        0x0004
#define REG_GLOBALCTRL     0x0008
#define REG_TIMERCTRL      0x0010
#define REG_TIMERCOUNT     0x0012
#define REG_SPDIFOUTCTRL   0x0018
#define REG_SPDIFOUTSTATUS 0x001c
#define REG_SPDIFINCTRL    0x0034
#define REG_SPDIFINSTATUS  0x0038
#define REG_AC97CMDDATA    0x0060
#define REG_AC97CMDADR     0x0062
#define REG_PRISTATUSDATA  0x0064
#define REG_PRISTATUSADR   0x0066
#define REG_SECSTATUSDATA  0x0068
#define REG_SECSTATUSADR   0x006a
#define REG_SECCONFIG      0x0070
#define REG_LEGACYOUTVOL   0x0080
#define REG_NATIVEDACOUTVOL 0x0084
#define REG_NATIVEDACLOOPVOL 0x0098
#define REG_PRIADCLOOPVOL  0x00a4
#define REG_SPDIFOUTVOL    0x00b8
#define REG_SPDIFLOOPVOL   0x00bc
#define REG_ADCSLOTSR      0x00c0
#define REG_RECSLOTSR      0x00c4
#define REG_ADCFORMAT      0x00c8
#define REG_RECFORMAT      0x00cc
#define REG_STATUS         0x0100
#define REG_CTRLSELECT     0x0104
#define REG_MODE           0x0108
#define REG_SAMPLECOUNT    0x010c
#define REG_NUMOFSAMPLES   0x0110
#define REG_CONFIG         0x0114
#define REG_PLAYCTRLSIZE   0x0140
#define REG_RECCTRLSIZE    0x0144
#define REG_EFFCTRLSIZE    0x0148
#define REG_MAPOFREC       0x0150
#define REG_MAPOFEFFECT    0x0154
#define REG_PLAYCTRLBASE   0x0158
#define REG_RECCTRLBASE    0x015c
#define REG_EFFCTRLBASE    0x0160

#define GLOBALCTRL_DRECSRC 0x0100 /* DS-1E: the ADC slot records the S/PDIF input or the ZV port */
#define GLOBALCTRL_DRECZV  0x0200 /* ... the ZV port */
#define SECCONFIG_4CHEN    0x0010 /* effect sends 2 and 3 are the rear pair */
#define SPDIFOUT_ENABLE    0x0001 /* the digital mix */
#define SPDIFOUT_EFFECT    0x0002 /* effect sends 2 and 3 instead */
#define SPDIFOUT_NONAUDIO  0x0002 /* channel status: AC-3 data */
#define SPDIFIN_ENABLE     0x0001
#define SPDIFIN_RATE_MASK  0x0006
#define SPDIFIN_RATE_48K   0x0002
#define SPDIFIN_NO_LOCK    0x0004
#define SPDIFIN_LOOP       0x0010 /* the input goes out as it came */
#define SPDIFIN_GENERAL    0x0004 /* channel status of a consumer source, copying allowed */

#define DS1_MMIO_SIZE      0x8000
#define DS1_PLAY_VOICES    64
#define DS1_PLAY_BANK_SIZE 30 /* dwords */
#define DS1_REC_BANK_SIZE  4
#define DS1_EFF_BANK_SIZE  4
#define DS1_EFF_SLOTS      5
#define DS1_EFF_BUSES      3
#define DS1_RATE           48000
#define DS1_FRAME_MAX      1024
#define DS1_RING           8192 /* stereo frames */
#define DS1_IN_RING        16384 /* input frames, a power of two */
#define DS1_LPF_ONE        16384.0 /* the filter state in the bank: 18.14 */

/* Playback bank dwords. */
enum {
    PB_FORMAT = 0,
    PB_LOOP_DEFAULT,
    PB_BASE,
    PB_LOOP_START,
    PB_LOOP_END,
    PB_LOOP_FRAC,
    PB_DELTA_END,
    PB_LPFK_END,
    PB_EG_GAIN_END,
    PB_LEFT_GAIN_END,
    PB_RIGHT_GAIN_END,
    PB_EFF1_GAIN_END,
    PB_EFF2_GAIN_END,
    PB_EFF3_GAIN_END,
    PB_LPFQ,
    PB_STATUS, /* 15: the first of the state the engine carries on */
    PB_NUM_OF_FRAMES,
    PB_LOOP_COUNT,
    PB_START,
    PB_START_FRAC,
    PB_DELTA,
    PB_LPFK,
    PB_EG_GAIN,
    PB_LEFT_GAIN,
    PB_RIGHT_GAIN,
    PB_EFF1_GAIN,
    PB_EFF2_GAIN,
    PB_EFF3_GAIN,
    PB_LPFD1,
    PB_LPFD2
};

typedef struct ds1_t {
    int      type;
    int      onboard;
    uint16_t device_id;
    uint8_t  revision;

    uint8_t pci_slot;
    uint8_t irq_state;
    uint8_t pci_regs[256];

    mem_mapping_t mmio_mapping;
    uint8_t       mmio[DS1_MMIO_SIZE];

    /* Legacy Audio. */
    sb_t    *sb;
    mpu_t   *mpu;
    void    *gameport;
    uint16_t sb_base;
    uint16_t fm_base;
    uint16_t mpu_base;
    uint16_t joy_base;
    uint16_t ddma_base;
    int      sb_dma_path;  /* DS1_SB_DMA_* */
    int      sb_dma_state; /* the last answer logged, -1 none */
    int (*sb_dma_readb)(void *priv);
    int (*sb_dma_readw)(void *priv);
    int (*sb_dma_writeb)(void *priv, uint8_t val);
    int (*sb_dma_writew)(void *priv, uint16_t val);
    void    *sb_dma_priv;
    int      sb_pending;
    int      mpu_pending;
    uint16_t isa_irqs; /* legacy IRQ lines driven */
    uint8_t  scan_ctrl;
    uint8_t  fm_index;      /* current FM index and array (F2h, F3h) */
    uint8_t  fm_array;
    uint8_t  fm_regs[2][256]; /* the FM registers read back */

    /* AC'97. */
    ac97_codec_t *codec;
    int           master_l, master_r;
    int           pcm_l, pcm_r;
    int           cd_l, cd_r;
    int           line_l, line_r; /* Beige: the codec's Line In (10h) */
    int           rear_l, rear_r; /* the surround DAC (38h) */

    /* PCI Audio engine. */
    pc_timer_t frame_timer;
    pc_timer_t hw_timer;
    int        engine_on;
    uint32_t   status;
    uint32_t   bank;
    uint32_t   next_bank; /* where this frame's state goes */
    uint32_t   play_table; /* the play control table in use */
    uint32_t   sample_count;
    int        frame_len;
    double     rec_pos[2];
    int32_t    ring[DS1_RING * 2]; /* the output, after its volumes */
    int        ring_rp;
    int        ring_level;
    int        ring_primed;
    double     mix[DS1_FRAME_MAX * 2];
    double     eff[DS1_EFF_BUSES][DS1_FRAME_MAX]; /* the effect sends */
    double     adc[DS1_FRAME_MAX * 2];
    double     spdif[DS1_FRAME_MAX * 2];

    /* The host's input, as the codec's ADC inputs (AC97_IN_*). */
    int16_t    in_ring[DS1_IN_RING * AC97_IN_CH];
    uint32_t   in_wr;
    uint32_t   in_rd;
    double     in_frac;
    int        in_rate;
    int        in_started;
    int        in_primed;

    /* What is cabled to the S/PDIF jacks. No setting yet: 0. */
    int        spdif_listen;  /* the output is heard in place of the codec's */
    int        spdif_in_host; /* the input gets the host's audio input */
    int32_t    legacy_buf[SOUNDBUFLEN * 2];

    void *src_snd; /* the native DAC's sound source, at 48 kHz */
} ds1_t;

static const uint8_t ds1_legacy_irqs[8] = { 5, 7, 9, 10, 11, 0, 0, 0 };

/* How the SB Pro's DMA requests reach the 8237 (the "sb_dma" option). */
enum {
    DS1_SB_DMA_ALWAYS = 0,
    DS1_SB_DMA_WIRED,
    DS1_SB_DMA_NO_CABLE
};

static void ds1_engine_update(ds1_t *dev);

/* --- Interrupts ---------------------------------------------------------- */

static int
ds1_native_irq(const ds1_t *dev)
{
    if (dev->status & 0x80000000) /* frame */
        return 1;
    if (dev->mmio[REG_INTFLAG] & 0x01) /* timer */
        return 1;
    return 0;
}

/* SIEN/IMOD (40h bit 14, 42h bit 15): the legacy blocks interrupt on their
   ISA IRQ lines (also when serialized, which here is the same), or on INTA#
   with the PCI Audio. */
static void
ds1_update_irqs(ds1_t *dev)
{
    uint16_t legacy = dev->pci_regs[0x40] | (dev->pci_regs[0x41] << 8);
    int      sien   = !!(legacy & 0x4000);
    int      imod   = !!(dev->pci_regs[0x43] & 0x80);
    int      lad    = !!(legacy & 0x8000);
    int      inta   = ds1_native_irq(dev);
    uint16_t isa    = 0x0000;
    int      sb     = !lad && dev->sb_pending;
    int      mpu    = !lad && dev->mpu_pending && (legacy & 0x0018) == 0x0018;

    if (!sien && imod)
        inta |= sb | mpu;
    else {
        if (sb && ds1_legacy_irqs[(legacy >> 8) & 7])
            isa |= 1 << ds1_legacy_irqs[(legacy >> 8) & 7];
        if (mpu && ds1_legacy_irqs[(legacy >> 11) & 7])
            isa |= 1 << ds1_legacy_irqs[(legacy >> 11) & 7];
    }

    for (int i = 0; i < 16; i++) {
        uint16_t bit = 1 << i;
        if ((isa & bit) && !(dev->isa_irqs & bit))
            picint(bit);
        else if (!(isa & bit) && (dev->isa_irqs & bit))
            picintc(bit);
    }
    dev->isa_irqs = isa;

    if (inta)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static void
ds1_sb_irq_update(void *priv, int set)
{
    ds1_t *dev = (ds1_t *) priv;

    dev->sb_pending = set;
    ds1_update_irqs(dev);
}

static void
ds1_mpu_irq_update(void *priv, int set)
{
    ds1_t *dev = (ds1_t *) priv;

    dev->mpu_pending = set;
    ds1_update_irqs(dev);
}

static int
ds1_mpu_irq_pending(void *priv)
{
    const ds1_t *dev = (ds1_t *) priv;

    return dev->mpu_pending;
}

/* --- Legacy Audio -------------------------------------------------------- */

/* The chip has no SB mixer circuit: the SB Pro mixer's master, MIDI and voice
   volumes make DSP coefficients. The data sheets' tables (2-2-2) are these
   attenuations of the master's and the source's setting added up, 4 dB more
   for the voice, as a 14-bit coefficient; setting 0 mutes. */
static double
ds1_sb_coef(uint8_t master, uint8_t source, double offset)
{
    static const double level_db[8] = { 0.0, -26.0, -16.0, -10.0, -6.0, -4.0, -2.0, 0.0 };

    if (!master || !source)
        return 0.0;

    return (double) lrint(16383.0 * pow(10.0, (level_db[master] + level_db[source] + offset) / 20.0)) / 16383.0;
}

static void
ds1_sb_mixer_apply(ds1_t *dev)
{
    sb_ct1345_mixer_t *mixer = &dev->sb->mixer_sbpro;
    const uint8_t      ml    = (mixer->regs[0x22] >> 5) & 7;
    const uint8_t      mr    = (mixer->regs[0x22] >> 1) & 7;

    mixer->voice_l = ds1_sb_coef(ml, (mixer->regs[0x04] >> 5) & 7, -4.0);
    mixer->voice_r = ds1_sb_coef(mr, (mixer->regs[0x04] >> 1) & 7, -4.0);
    mixer->fm_l    = ds1_sb_coef(ml, (mixer->regs[0x26] >> 5) & 7, 0.0);
    mixer->fm_r    = ds1_sb_coef(mr, (mixer->regs[0x26] >> 1) & 7, 0.0);

    /* The master volume is in the levels above. */
    mixer->master_l = mixer->master_r = 1.0;
}

/* The defaults: master, MIDI and voice at 4 (MIDI -12 dB, voice -16 dB). */
static void
ds1_sb_mixer_reset(ds1_t *dev)
{
    static const uint8_t regs[3] = { 0x04, 0x22, 0x26 };
    const uint8_t        index   = dev->sb->mixer_sbpro.index;

    sb_ct1345_mixer_reset(dev->sb);
    for (int i = 0; i < 3; i++) {
        sb_ct1345_mixer_write(4, regs[i], dev->sb);
        sb_ct1345_mixer_write(5, 0x99, dev->sb);
    }
    sb_ct1345_mixer_write(4, index, dev->sb);
    ds1_sb_mixer_apply(dev);
}

/* The SB Pro mixer, with the DS-1's suspend/resume (F0h, F1h) and interrupt
   flag (F8h) registers. The CD, line and mic controls exist but do nothing:
   those inputs are mixed in the AC'97. */
static uint8_t
ds1_sb_mixer_read(uint16_t addr, void *priv)
{
    ds1_t                   *dev   = (ds1_t *) priv;
    const sb_ct1345_mixer_t *mixer = &dev->sb->mixer_sbpro;

    if (addr & 1) {
        switch (mixer->index) {
            case 0xf0:
                /* SBPDA follows SBPDR at once: the state is always ready. */
                return (dev->scan_ctrl & 0x0f) | ((dev->scan_ctrl & 0x01) << 7);
            case 0xf1:
                return 0x00;
            case 0xf2: /* DS-1S/1E */
                if (DS1_IS_1S(dev))
                    return dev->fm_index;
                break;
            case 0xf3:
                if (DS1_IS_1S(dev))
                    return dev->fm_array;
                break;
            case 0xf4: /* FIFO empty; MPU-401 in UART mode */
                if (DS1_IS_1S(dev))
                    return 0x80 | ((dev->mpu->mode == M_UART) ? 0x01 : 0x00);
                break;
            case 0xf8:
                return dev->sb->dsp.sb_irq8 ? 0x01 : 0x00;
            case 0x04:
            case 0x0a:
            case 0x0c:
            case 0x0e:
            case 0x22:
            case 0x26:
            case 0x28:
            case 0x2e: /* the bits that do not exist read 1 */
                return sb_ct1345_mixer_read(addr, dev->sb) | 0x11;
            default:
                break;
        }
    }

    return sb_ct1345_mixer_read(addr, dev->sb);
}

static void
ds1_sb_mixer_write(uint16_t addr, uint8_t val, void *priv)
{
    ds1_t             *dev   = (ds1_t *) priv;
    sb_ct1345_mixer_t *mixer = &dev->sb->mixer_sbpro;

    if (addr & 1) {
        switch (mixer->index) {
            case 0xf0:
                dev->scan_ctrl = val & 0x0f;
                return;
            case 0xf1:
            case 0xf8:
                return;
            case 0xf2:
            case 0xf3:
            case 0xf4:
                if (DS1_IS_1S(dev))
                    return;
                break;
            default:
                break;
        }
    }

    sb_ct1345_mixer_write(addr, val, dev->sb);

    if (addr & 1) {
        if (mixer->index == 0x00)
            ds1_sb_mixer_reset(dev);
        else
            ds1_sb_mixer_apply(dev);
    }
}

/* The bits that exist in each FM register (data sheet 2-1-2; the rest read
   0, as do the registers that do not exist). */
static uint8_t
ds1_fm_mask(int array, uint8_t reg)
{
    const uint8_t slot = reg & 0x1f;

    if ((reg >= 0x20) && (reg < 0xa0)) /* operators: 6, 7, Eh, Fh and 16h- do not exist */
        return ((slot & 7) >= 6 || slot >= 0x16) ? 0x00 : 0xff;
    if ((reg >= 0xe0) && (reg < 0xf6))
        return ((slot & 7) >= 6 || slot >= 0x16) ? 0x00 : 0x07;
    if ((reg >= 0xa0) && (reg <= 0xa8))
        return 0xff;
    if ((reg >= 0xb0) && (reg <= 0xb8))
        return 0x3f;
    if ((reg >= 0xc0) && (reg <= 0xc8))
        return 0xff;

    switch (reg) {
        case 0x00:
        case 0x01:
            return 0xff; /* LSI test */
        case 0x02:
        case 0x03:
            return array ? 0x00 : 0xff;
        case 0x04:
            return array ? 0x3f : 0xe3;
        case 0x05:
            return array ? 0x07 : 0x00;
        case 0x08:
            return array ? 0x00 : 0x40;
        case 0xbd:
            return array ? 0x00 : 0xff;
        default:
            return 0x00;
    }
}

/* The FM: the data ports read back the registers written (the data sheets'
   "R/W" data ports; Yamaha's SETUPDS finds the FM that way), the address
   ports read the status. */
static uint8_t
ds1_opl_read(uint16_t addr, void *priv)
{
    ds1_t *dev = (ds1_t *) priv;

    if (addr & 1)
        return dev->fm_regs[dev->fm_array][dev->fm_index];

    return dev->sb->opl.read(addr, dev->sb->opl.priv);
}

static void
ds1_opl_write(uint16_t addr, uint8_t val, void *priv)
{
    ds1_t *dev = (ds1_t *) priv;

    if (addr & 1)
        dev->fm_regs[dev->fm_array][dev->fm_index] = val & ds1_fm_mask(dev->fm_array, dev->fm_index);
    else {
        dev->fm_index = val;
        dev->fm_array = (addr >> 1) & 1;
    }

    dev->sb->opl.write(addr, val, dev->sb->opl.priv);
}

/* The D-DMA slave (4C-4Dh): its registers are those of the 8237 channel the
   SB Pro uses, which is where the transfers are made here. */
static uint8_t
ds1_ddma_read(uint16_t addr, void *priv)
{
    const ds1_t *dev = (ds1_t *) priv;

    return ddma_slave_read(dev->sb->dsp.sb_8_dmanum, addr);
}

static void
ds1_ddma_write(uint16_t addr, uint8_t val, void *priv)
{
    const ds1_t *dev = (ds1_t *) priv;

    ddma_slave_write(dev->sb->dsp.sb_8_dmanum, addr, val);
}

/* Whether the SB Pro's DMA requests reach the 8237. The chip has neither a
   DMA controller nor DRQ lines; SMOD (42h bits 12:11) picks how they cross
   the PCI bus:
   - 0, PC/PCI: over PCREQ# and PCGNT#, which the card gets from the board's
     SB-Link header by a cable, for a channel the chipset takes from there.
   - 2, Distributed DMA: the chipset sends the channel to the slave at 4Ch.
   Without a path the DSP waits for ever, as on the real card. The option's
   default lets the requests through whatever the board has: most boards have
   no header, and DOS programs would be left with FM alone. An on-board chip
   is wired to its chipset. */
static int
ds1_sb_dma_connected(const ds1_t *dev)
{
    const int      smod = (dev->pci_regs[0x43] >> 3) & 3;
    const uint16_t ddma = dev->pci_regs[0x4c] | (dev->pci_regs[0x4d] << 8);

    if (dev->onboard || (dev->sb_dma_path == DS1_SB_DMA_ALWAYS))
        return 1;

    switch (smod) {
        case 0:
            return (dev->sb_dma_path == DS1_SB_DMA_WIRED) && machine_has_flags_64(machine, MACHINE_SBLINK) &&
                   pcpci_channel_is_routed(dev->sb->dsp.sb_8_dmanum);
        case 2:
            return (dev->type != DS1_YMF740) && (ddma & 0x0001) &&
                   ddma_channel_is_mapped(dev->sb->dsp.sb_8_dmanum, ddma & 0xfff0);
        default:
            return 0;
    }
}

static int
ds1_sb_dma_gate(ds1_t *dev)
{
    const int connected = ds1_sb_dma_connected(dev);

    if (connected != dev->sb_dma_state) {
        dev->sb_dma_state = connected;
        ds1_log("DS-1: SB DMA %s: channel %i, SMOD %i, 4Ch %02X%02X\n", connected ? "connected" : "NOT connected",
                dev->sb->dsp.sb_8_dmanum, (dev->pci_regs[0x43] >> 3) & 3, dev->pci_regs[0x4d], dev->pci_regs[0x4c]);
    }

    return connected;
}

static int
ds1_sb_dma_readb(void *priv)
{
    ds1_t *dev = (ds1_t *) priv;

    return ds1_sb_dma_gate(dev) ? dev->sb_dma_readb(dev->sb_dma_priv) : DMA_NODATA;
}

static int
ds1_sb_dma_readw(void *priv)
{
    ds1_t *dev = (ds1_t *) priv;

    return ds1_sb_dma_gate(dev) ? dev->sb_dma_readw(dev->sb_dma_priv) : DMA_NODATA;
}

static int
ds1_sb_dma_writeb(void *priv, uint8_t val)
{
    ds1_t *dev = (ds1_t *) priv;

    return ds1_sb_dma_gate(dev) ? dev->sb_dma_writeb(dev->sb_dma_priv, val) : 1;
}

static int
ds1_sb_dma_writew(void *priv, uint16_t val)
{
    ds1_t *dev = (ds1_t *) priv;

    return ds1_sb_dma_gate(dev) ? dev->sb_dma_writew(dev->sb_dma_priv, val) : 1;
}

static void
ds1_unmap_legacy(ds1_t *dev)
{
    if (dev->sb_base) {
        sb_dsp_setaddr(&dev->sb->dsp, 0);
        io_removehandler(dev->sb_base, 4, ds1_opl_read, NULL, NULL, ds1_opl_write, NULL, NULL, dev);
        io_removehandler(dev->sb_base + 8, 2, ds1_opl_read, NULL, NULL, ds1_opl_write, NULL, NULL, dev);
        io_removehandler(dev->sb_base + 4, 2, ds1_sb_mixer_read, NULL, NULL, ds1_sb_mixer_write, NULL, NULL, dev);
        dev->sb_base = 0;
    }
    if (dev->fm_base) {
        io_removehandler(dev->fm_base, 4, ds1_opl_read, NULL, NULL, ds1_opl_write, NULL, NULL, dev);
        dev->fm_base = 0;
    }
    if (dev->mpu_base) {
        mpu401_change_addr(dev->mpu, 0);
        dev->mpu_base = 0;
    }
    if (dev->joy_base) {
        gameport_remap(dev->gameport, 0);
        dev->joy_base = 0;
    }
    if (dev->ddma_base) {
        io_removehandler(dev->ddma_base, 16, ds1_ddma_read, NULL, NULL, ds1_ddma_write, NULL, NULL, dev);
        ddma_claim_slave(dev->ddma_base, 0);
        dev->ddma_base = 0;
    }
}

static void
ds1_remap_legacy(ds1_t *dev)
{
    static const uint16_t fm_io[4]  = { 0x388, 0x398, 0x3a0, 0x3a8 };
    static const uint16_t sb_io[4]  = { 0x220, 0x240, 0x260, 0x280 };
    static const uint16_t mpu_io[4] = { 0x330, 0x300, 0x332, 0x334 };
    static const uint16_t joy_io[4] = { 0x201, 0x202, 0x204, 0x205 };
    static const int      sb_dma[4] = { 0, 1, -1, 3 };
    const uint16_t        legacy    = dev->pci_regs[0x40] | (dev->pci_regs[0x41] << 8);
    const uint16_t        ext       = dev->pci_regs[0x42] | (dev->pci_regs[0x43] << 8);
    uint16_t              fm;
    uint16_t              sbb;
    uint16_t              mpu;
    uint16_t              joy;

    ds1_unmap_legacy(dev);

    sb_dsp_setirq(&dev->sb->dsp, ds1_legacy_irqs[(legacy >> 8) & 7]);
    sb_dsp_setdma8(&dev->sb->dsp, sb_dma[(legacy >> 6) & 3]);

    /* SBVER (42h bits 14:13) changes what E1h answers, nothing else. */
    switch ((ext >> 13) & 3) {
        case 1:
            dev->sb->dsp.version_override = 0x0201;
            break;
        case 2:
            dev->sb->dsp.version_override = 0x0105;
            break;
        default:
            dev->sb->dsp.version_override = 0x0000; /* 3.01, the DSP's own */
            break;
    }

    if (legacy & 0x8000) /* LAD */
        goto done;

    if (DS1_IS_1S(dev)) {
        fm  = (dev->pci_regs[0x60] | (dev->pci_regs[0x61] << 8)) & 0xfffc;
        sbb = (dev->pci_regs[0x62] | (dev->pci_regs[0x63] << 8)) & 0xfff0;
        mpu = (dev->pci_regs[0x64] | (dev->pci_regs[0x65] << 8)) & 0xfffe;
        joy = dev->pci_regs[0x66] | (dev->pci_regs[0x67] << 8);
    } else {
        fm  = fm_io[ext & 3];
        sbb = sb_io[(ext >> 2) & 3];
        mpu = mpu_io[(ext >> 4) & 3];
        joy = joy_io[(ext >> 6) & 3];
    }

    /* Beige: the 10-bit decode (40h bit 5) is not emulated; the blocks answer
       at their bases only. */
    if ((legacy & 0x0001) && sbb) {
        dev->sb_base = sbb;
        sb_dsp_setaddr(&dev->sb->dsp, sbb);
        io_sethandler(sbb, 4, ds1_opl_read, NULL, NULL, ds1_opl_write, NULL, NULL, dev);
        io_sethandler(sbb + 8, 2, ds1_opl_read, NULL, NULL, ds1_opl_write, NULL, NULL, dev);
        io_sethandler(sbb + 4, 2, ds1_sb_mixer_read, NULL, NULL, ds1_sb_mixer_write, NULL, NULL, dev);
    }
    if ((legacy & 0x0002) && fm) {
        dev->fm_base = fm;
        io_sethandler(fm, 4, ds1_opl_read, NULL, NULL, ds1_opl_write, NULL, NULL, dev);
    }
    if ((legacy & 0x0008) && mpu) {
        dev->mpu_base = mpu;
        mpu401_change_addr(dev->mpu, mpu);
    }
    if ((legacy & 0x0004) && joy) {
        dev->joy_base = joy;
        gameport_remap(dev->gameport, joy);
    }

    /* The D-DMA slave, while SMOD (42h bits 12:11) selects Distributed DMA
       and CE (4Ch bit 0) enables it. The DS-1L has neither. */
    if ((dev->type != DS1_YMF740) && (((ext >> 11) & 3) == 2) && (dev->pci_regs[0x4c] & 0x01)) {
        uint16_t base = (dev->pci_regs[0x4c] | (dev->pci_regs[0x4d] << 8)) & 0xfff0;
        if (base) {
            dev->ddma_base = base;
            ddma_claim_slave(base, 1);
            io_sethandler(base, 16, ds1_ddma_read, NULL, NULL, ds1_ddma_write, NULL, NULL, dev);
        }
    }

done:
    ds1_log("DS-1: legacy %04X ext %04X: SB %04X FM %04X MPU %04X joy %04X DDMA %04X\n",
            legacy, ext, dev->sb_base, dev->fm_base, dev->mpu_base, dev->joy_base, dev->ddma_base);
    ds1_update_irqs(dev);
}

/* --- AC'97 ---------------------------------------------------------------- */

static int
ds1_codec_in_reset(const ds1_t *dev)
{
    return !!(dev->pci_regs[0x48] & 0x01); /* CRST */
}

static void
ds1_update_volumes(ds1_t *dev)
{
    if (dev->codec == NULL) {
        dev->master_l = dev->master_r = dev->pcm_l = dev->pcm_r = dev->cd_l = dev->cd_r = 0;
        dev->line_l = dev->line_r = dev->rear_l = dev->rear_r = 0;
        return;
    }

    ac97_codec_getattn(dev->codec, 0x02, &dev->master_l, &dev->master_r);
    ac97_codec_getattn(dev->codec, 0x18, &dev->pcm_l, &dev->pcm_r);
    ac97_codec_getattn(dev->codec, 0x12, &dev->cd_l, &dev->cd_r);
    ac97_codec_getattn(dev->codec, 0x10, &dev->line_l, &dev->line_r);
    ac97_codec_getattn(dev->codec, 0x38, &dev->rear_l, &dev->rear_r);
}

/* Beige: the codec's volumes changed by themselves (AD198x jacks). */
static void
ds1_codec_changed(void *priv)
{
    ds1_update_volumes((ds1_t *) priv);
}

/* An AC'97 command: AC97CMDADR (62h) bit 15 set reads the register in bits
   6:0 into PRISTATUSDATA (64h), clear writes AC97CMDDATA (60h) to it.
   Commands complete at once (PRISTATUSADR bit 15, busy, never reads set).
   There is no secondary codec. */
static void
ds1_ac97_command(ds1_t *dev)
{
    uint16_t adr  = dev->mmio[REG_AC97CMDADR] | (dev->mmio[REG_AC97CMDADR + 1] << 8);
    uint16_t data = dev->mmio[REG_AC97CMDDATA] | (dev->mmio[REG_AC97CMDDATA + 1] << 8);
    uint8_t  reg  = adr & 0x7f;
    uint16_t ret  = 0xffff;

    if (adr & 0x0300) { /* secondary codec: none */
        if (adr & 0x8000) {
            dev->mmio[REG_SECSTATUSDATA]     = 0xff;
            dev->mmio[REG_SECSTATUSDATA + 1] = 0xff;
            dev->mmio[REG_SECSTATUSADR]      = reg;
            dev->mmio[REG_SECSTATUSADR + 1]  = 0x00;
        }
        return;
    }

    if (adr & 0x8000) {
        if ((dev->codec != NULL) && !ds1_codec_in_reset(dev))
            ret = ac97_codec_readw(dev->codec, reg);
        dev->mmio[REG_PRISTATUSDATA]     = ret & 0xff;
        dev->mmio[REG_PRISTATUSDATA + 1] = ret >> 8;
        ds1_log("DS-1: AC'97 read %02X = %04X\n", reg, ret);
    } else if ((dev->codec != NULL) && !ds1_codec_in_reset(dev)) {
        ds1_log("DS-1: AC'97 write %02X = %04X\n", reg, data);
        ac97_codec_writew(dev->codec, reg, data);
        ds1_update_volumes(dev);
    }
    dev->mmio[REG_PRISTATUSADR]     = reg;
    dev->mmio[REG_PRISTATUSADR + 1] = 0x00;
}

/* --- PCI Audio engine --------------------------------------------------- */

static inline uint32_t
ds1_reg32(const ds1_t *dev, uint32_t addr)
{
    return dev->mmio[addr] | (dev->mmio[addr + 1] << 8) | (dev->mmio[addr + 2] << 16) | ((uint32_t) dev->mmio[addr + 3] << 24);
}

static inline void
ds1_set_reg32(ds1_t *dev, uint32_t addr, uint32_t val)
{
    dev->mmio[addr]     = val & 0xff;
    dev->mmio[addr + 1] = (val >> 8) & 0xff;
    dev->mmio[addr + 2] = (val >> 16) & 0xff;
    dev->mmio[addr + 3] = val >> 24;
}

static int
ds1_engine_running(const ds1_t *dev)
{
    return (dev->mmio[REG_CONFIG] & 0x01) && (dev->mmio[REG_MODE] & 0x01) &&
           !(dev->pci_regs[0x48] & 0x01) && (dev->pci_regs[0x04] & 0x04);
}

static int
ds1_frame_len(const ds1_t *dev)
{
    uint32_t n = ds1_reg32(dev, REG_NUMOFSAMPLES) & 0x3ff;

    /* Beige: NUMOFSAMPLES is taken as the frame length less one; nothing
       documents its reset value, so 0 means 256 samples. */
    if (n == 0)
        return 256;
    return (int) n + 1;
}

/* A voice's samples come over the bus a line at a time. */
typedef struct ds1_line_t {
    uint32_t addr;
    int      valid;
    uint8_t  data[64];
} ds1_line_t;

static uint8_t
ds1_fetch_byte(ds1_line_t *line, uint32_t addr)
{
    if (!line->valid || (line->addr != (addr & ~0x3f))) {
        line->addr  = addr & ~0x3f;
        line->valid = 1;
        dma_bm_read(line->addr, line->data, sizeof(line->data), 4);
    }

    return line->data[addr & 0x3f];
}

static int16_t
ds1_fetch(ds1_line_t *line, uint32_t base, uint32_t fmt, uint32_t idx)
{
    uint32_t n = idx;

    if (fmt & 0x00010000) /* stereo: bit 0 picks the right channel */
        n = (idx << 1) | (fmt & 1);

    if (fmt & 0x80000000) /* 8-bit unsigned */
        return (int16_t) ((ds1_fetch_byte(line, base + n) ^ 0x80) << 8);

    n = base + (n << 1);

    const uint8_t lo = ds1_fetch_byte(line, n);
    return (int16_t) (lo | (ds1_fetch_byte(line, n + 1) << 8));
}

/* The bank's gains and filter coefficients: 40000000h is 1. */
static inline double
ds1_gain(uint32_t val)
{
    return (double) (int32_t) val / 1073741824.0;
}

static inline uint32_t
ds1_lpf_store(double d)
{
    d *= DS1_LPF_ONE;
    return (uint32_t) (int32_t) ((d > 2147483647.0) ? 2147483647.0 : ((d < -2147483648.0) ? -2147483648.0 : d));
}

static void
ds1_play_voice(ds1_t *dev, uint32_t bank_addr, int len)
{
    uint32_t b[DS1_PLAY_BANK_SIZE];
    uint32_t cur  = bank_addr + (dev->bank * DS1_PLAY_BANK_SIZE * 4);
    uint32_t next = bank_addr + (dev->next_bank * DS1_PLAY_BANK_SIZE * 4);

    dma_bm_read(cur, (uint8_t *) b, sizeof(b), 4);

    const uint32_t fmt        = b[PB_FORMAT];
    const uint32_t base       = b[PB_BASE];
    const uint32_t loop_start = b[PB_LOOP_START];
    const uint32_t loop_end   = b[PB_LOOP_END];
    /* No loop at all marks a sample played once (Yamaha's XG synthesizer:
       pianos, drums): it plays to loop_end and stays there, silent. */
    const int      oneshot    = (loop_end == loop_start);

    if ((loop_end >= loop_start) && (loop_end != 0) && (base != 0)) {
        ds1_line_t    line    = { 0 };
        uint64_t      pos;
        int64_t       delta   = b[PB_DELTA];
        const int64_t d_delta = ((int64_t) b[PB_DELTA_END] - delta) / len;
        double        eg      = ds1_gain(b[PB_EG_GAIN]);
        double        gl      = ds1_gain(b[PB_LEFT_GAIN]);
        double        gr      = ds1_gain(b[PB_RIGHT_GAIN]);
        double        k       = ds1_gain(b[PB_LPFK]);
        double        d1      = (int32_t) b[PB_LPFD1] / DS1_LPF_ONE;
        double        d2      = (int32_t) b[PB_LPFD2] / DS1_LPF_ONE;
        double        ge[DS1_EFF_BUSES];
        double        d_ge[DS1_EFF_BUSES];
        const double  d_eg    = (ds1_gain(b[PB_EG_GAIN_END]) - eg) / len;
        const double  d_gl    = (ds1_gain(b[PB_LEFT_GAIN_END]) - gl) / len;
        const double  d_gr    = (ds1_gain(b[PB_RIGHT_GAIN_END]) - gr) / len;
        const double  d_k     = (ds1_gain(b[PB_LPFK_END]) - k) / len;
        const double  q       = ds1_gain(b[PB_LPFQ]);
        /* Resonance: none at lpfQ 1.0, kept small enough to stay stable. */
        double        res     = (q > 0.0) ? ((1.0 / q) - 1.0) : 0.0;
        int           sends   = 0;

        res = (res < 0.0) ? 0.0 : ((res > 0.5) ? 0.5 : res);

        for (int e = 0; e < DS1_EFF_BUSES; e++) {
            ge[e]   = ds1_gain(b[PB_EFF1_GAIN + e]);
            d_ge[e] = (ds1_gain(b[PB_EFF1_GAIN_END + e]) - ge[e]) / len;
            if (b[PB_EFF1_GAIN + e] || b[PB_EFF1_GAIN_END + e])
                sends = 1;
        }

        /* Position: sample index in the high bits, a 28-bit fraction (the
           pitch delta is 4.28: 10000000h plays at 48 kHz). Nothing tells how
           START_FRAC is aligned: the drivers only ever write 0 there. */
        pos = ((uint64_t) b[PB_START] << 28) | (b[PB_START_FRAC] >> 4);
        if (!oneshot && ((pos >> 28) >= loop_end))
            pos = (uint64_t) loop_start << 28;

        for (int i = 0; i < len; i++) {
            const uint32_t idx  = (uint32_t) (pos >> 28);
            const double   frac = (double) (pos & 0x0fffffff) / 268435456.0;
            double         s0   = 0.0;
            double         s1   = 0.0;
            double         s;

            if (idx < loop_end) {
                s0 = ds1_fetch(&line, base, fmt, idx);
                if (idx + 1 < loop_end)
                    s1 = ds1_fetch(&line, base, fmt, idx + 1);
                else if (!oneshot)
                    s1 = ds1_fetch(&line, base, fmt, loop_start);
            }
            s = s0 + ((s1 - s0) * frac);

            /* The low-pass filter: lpfK is a one-pole coefficient (Linux's
               table has 1 - exp(-2 pi fc / 48000) for half the voice's rate),
               1.0 fully open. The filter's structure is not documented: two
               such stages, lpfQ below 1.0 feeding some resonance back, are
               an approximation. */
            if ((k < 1.0) || (res > 0.0)) {
                const double kc = (k > 1.0) ? 1.0 : ((k < 0.0) ? 0.0 : k);

                d1 += kc * (s - d1 + (res * (d1 - d2)));
                d2 += kc * (d1 - d2);
                s = d2;
            } else
                d1 = d2 = s;

            s *= eg;
            dev->mix[i * 2] += s * gl;
            dev->mix[i * 2 + 1] += s * gr;
            if (sends) {
                for (int e = 0; e < DS1_EFF_BUSES; e++) {
                    dev->eff[e][i] += s * ge[e];
                    ge[e] += d_ge[e];
                }
            }

            if (!oneshot) {
                pos += (uint64_t) delta;
                while ((pos >> 28) >= loop_end) {
                    pos -= (uint64_t) (loop_end - loop_start) << 28;
                    b[PB_LOOP_COUNT]++;
                }
            } else if (idx < loop_end) {
                pos += (uint64_t) delta;
                if ((pos >> 28) >= loop_end) {
                    pos = (uint64_t) loop_end << 28;
                    b[PB_LOOP_COUNT]++;
                }
            }

            delta += d_delta;
            eg += d_eg;
            gl += d_gl;
            gr += d_gr;
            k += d_k;
        }
        b[PB_START]      = (uint32_t) (pos >> 28);
        b[PB_START_FRAC] = (uint32_t) ((pos & 0x0fffffff) << 4);
        b[PB_LPFD1]      = ds1_lpf_store(d1);
        b[PB_LPFD2]      = ds1_lpf_store(d2);
    }

    b[PB_NUM_OF_FRAMES]++;
    b[PB_DELTA]     = b[PB_DELTA_END];
    b[PB_LPFK]      = b[PB_LPFK_END];
    b[PB_EG_GAIN]   = b[PB_EG_GAIN_END];
    b[PB_LEFT_GAIN] = b[PB_LEFT_GAIN_END];
    b[PB_RIGHT_GAIN] = b[PB_RIGHT_GAIN_END];
    b[PB_EFF1_GAIN] = b[PB_EFF1_GAIN_END];
    b[PB_EFF2_GAIN] = b[PB_EFF2_GAIN_END];
    b[PB_EFF3_GAIN] = b[PB_EFF3_GAIN_END];

    /* The state goes on in the bank the next frame plays. */
    dma_bm_write(next + (PB_STATUS * 4), (uint8_t *) &b[PB_STATUS],
                 (DS1_PLAY_BANK_SIZE - PB_STATUS) * 4, 4);
}

/* A digital mixer volume, 14 bits a side, left in the low word. */
static inline double
ds1_mixvol(const ds1_t *dev, uint32_t reg, int right)
{
    return (double) ((ds1_reg32(dev, reg) >> (right ? 16 : 0)) & 0x3fff) / 16383.0;
}

static inline int16_t
ds1_clip16(double v)
{
    return (int16_t) lrint((v > 32767.0) ? 32767.0 : ((v < -32768.0) ? -32768.0 : v));
}

/* --- Input --------------------------------------------------------------- */

/* The receiver's lock and rate bits (34h bits 2:1). */
static uint32_t
ds1_spdif_in_rate(const ds1_t *dev)
{
    if (!dev->spdif_in_host)
        return SPDIFIN_NO_LOCK;

    return (dev->in_rate == DS1_RATE) ? SPDIFIN_RATE_48K : 0;
}

/* The host's input is open only while something takes it: a capture slot, or
   the enabled S/PDIF input it is cabled to. */
static void
ds1_update_input(ds1_t *dev)
{
    const int on = dev->engine_on &&
                   ((dev->mmio[REG_MAPOFREC] & 0x03) ||
                    (dev->spdif_in_host && (dev->mmio[REG_SPDIFINCTRL] & SPDIFIN_ENABLE)));

    if (on && !dev->in_started) {
        dev->in_wr = dev->in_rd = 0;
        dev->in_frac            = 0.0;
        dev->in_primed          = 0;
        sound_in_start_input();
        dev->in_started = 1;
    } else if (!on && dev->in_started) {
        sound_in_stop_input();
        dev->in_started = 0;
    }
}

/* The host's input, as sound.c hands it over (interleaved stereo at the
   capture rate). Kept within a quarter second of the ADC. */
static void
ds1_put_buffer(int16_t *buffer, int len, void *priv)
{
    ds1_t    *dev      = (ds1_t *) priv;
    const int cap_rate = sound_backend_input_get_rate();
    uint32_t  keep;

    if (!dev->in_started)
        return;

    dev->in_rate = (cap_rate > 0) ? cap_rate : SOUND_FREQ;

    for (int c = 0; c < len; c++) {
        ac97_codec_record_input(&dev->in_ring[(dev->in_wr % DS1_IN_RING) * AC97_IN_CH], buffer, c);
        dev->in_wr++;
    }

    keep = (uint32_t) (dev->in_rate / 4);
    if (keep > (DS1_IN_RING / 2))
        keep = DS1_IN_RING / 2;
    if ((dev->in_wr - dev->in_rd) > keep) {
        dev->in_rd   = dev->in_wr - (keep / 2);
        dev->in_frac = 0.0;
    }
}

/* One 48 kHz frame of the input, 0 while there is none. The host's blocks are
   20 ms long: 40 ms in hand keep it from running dry between them. */
static int
ds1_input_frame(ds1_t *dev, int *in)
{
    const int16_t *p0    = &dev->in_ring[(dev->in_rd % DS1_IN_RING) * AC97_IN_CH];
    const int16_t *p1    = &dev->in_ring[((dev->in_rd + 1) % DS1_IN_RING) * AC97_IN_CH];
    const uint32_t avail = dev->in_wr - dev->in_rd;

    if (!dev->in_primed && (avail >= (uint32_t) (dev->in_rate / 25)))
        dev->in_primed = 1;
    if (!dev->in_primed || (avail < 2)) {
        dev->in_primed = 0;
        memset(in, 0, AC97_IN_CH * sizeof(int));
        return 0;
    }

    for (int ch = 0; ch < AC97_IN_CH; ch++)
        in[ch] = (int) lrint(p0[ch] + ((p1[ch] - p0[ch]) * dev->in_frac));

    dev->in_frac += (double) dev->in_rate / DS1_RATE;
    while ((dev->in_frac >= 1.0) && ((dev->in_wr - dev->in_rd) > 1)) {
        dev->in_frac -= 1.0;
        dev->in_rd++;
    }
    if (dev->in_frac >= 1.0)
        dev->in_frac = 0.0;

    return 1;
}

/* This frame's inputs: the codec's ADC, which runs even with nothing coming
   in from the host (its record select also has the codec's own mix), and the
   S/PDIF receiver, whose rate converter makes 48 kHz of its input. */
static void
ds1_input(ds1_t *dev, int len)
{
    const int to_spdif = DS1_IS_1S(dev) && dev->spdif_in_host;
    double    pcm_gl;
    double    pcm_gr;

    memset(dev->adc, 0, len * 2 * sizeof(double));
    memset(dev->spdif, 0, len * 2 * sizeof(double));
    if (!dev->in_started)
        return;

    pcm_gl = ds1_mixvol(dev, REG_NATIVEDACOUTVOL, 0) * dev->pcm_l / 32768.0;
    pcm_gr = ds1_mixvol(dev, REG_NATIVEDACOUTVOL, 1) * dev->pcm_r / 32768.0;

    for (int i = 0; i < len; i++) {
        int in[AC97_IN_CH];
        int pcm[2];
        int l;
        int r;

        ds1_input_frame(dev, in);
        if (to_spdif) {
            if (dev->mmio[REG_SPDIFINCTRL] & SPDIFIN_ENABLE) {
                dev->spdif[i * 2]     = in[AC97_IN_HOST];
                dev->spdif[i * 2 + 1] = in[AC97_IN_HOST + 1];
            }
            in[AC97_IN_HOST] = in[AC97_IN_HOST + 1] = 0;
        }

        pcm[0] = ds1_clip16(dev->mix[i * 2] * pcm_gl);
        pcm[1] = ds1_clip16(dev->mix[i * 2 + 1] * pcm_gr);
        ac97_codec_record_frame(dev->codec, in, pcm, &l, &r);
        dev->adc[i * 2]     = l;
        dev->adc[i * 2 + 1] = r;
    }
}

/* Capture slot 0 (REC) records the digital loop mix: the voices, the ADC and
   the S/PDIF input, each at its loop volume. Slot 1 (ADC) records the AC'97's
   ADC, or on the DS-1E, as GLOBALCTRL says, the S/PDIF input or the ZV port
   (nothing there) directly. Rate: 48000 * 4096 / (SLOTSR + 1); format bit 0
   is 8-bit, bit 1 stereo. The bank's start and loop_end are byte offsets. */
static void
ds1_capture(ds1_t *dev, int slot, int len)
{
    uint32_t       c[DS1_REC_BANK_SIZE];
    const uint32_t table = ds1_reg32(dev, REG_RECCTRLBASE);
    const uint32_t cur   = table + ((slot * 2 + dev->bank) * DS1_REC_BANK_SIZE * 4);
    const uint32_t next  = table + ((slot * 2 + dev->next_bank) * DS1_REC_BANK_SIZE * 4);
    const uint32_t sr    = ds1_reg32(dev, slot ? REG_ADCSLOTSR : REG_RECSLOTSR) & 0xffff;
    const uint32_t fmt   = ds1_reg32(dev, slot ? REG_ADCFORMAT : REG_RECFORMAT);
    const uint32_t gctrl = ds1_reg32(dev, REG_GLOBALCTRL);
    const double   step  = 4096.0 / (double) (sr + 1); /* captured frames per 48 kHz sample */
    const int      size  = ((fmt & 1) ? 1 : 2) * ((fmt & 2) ? 2 : 1);
    double         vol[3][2];

    if (table == 0)
        return;

    for (int ch = 0; ch < 2; ch++) {
        if (slot == 0) {
            vol[0][ch] = ds1_mixvol(dev, REG_NATIVEDACLOOPVOL, ch);
            vol[1][ch] = ds1_mixvol(dev, REG_PRIADCLOOPVOL, ch);
            vol[2][ch] = ds1_mixvol(dev, REG_SPDIFLOOPVOL, ch);
        } else {
            const int direct = (dev->type == DS1_YMF754) && (gctrl & GLOBALCTRL_DRECSRC);

            vol[0][ch] = 0.0;
            vol[1][ch] = direct ? 0.0 : 1.0;
            vol[2][ch] = (direct && !(gctrl & GLOBALCTRL_DRECZV)) ? 1.0 : 0.0;
        }
    }

    dma_bm_read(cur, (uint8_t *) c, sizeof(c), 4);

    for (int i = 0; i < len; i++) {
        dev->rec_pos[slot] += step;
        while (dev->rec_pos[slot] >= 1.0) {
            int32_t v[2];
            uint8_t buf[4];

            dev->rec_pos[slot] -= 1.0;
            for (int ch = 0; ch < 2; ch++)
                v[ch] = ds1_clip16((dev->mix[i * 2 + ch] * vol[0][ch]) + (dev->adc[i * 2 + ch] * vol[1][ch]) +
                                   (dev->spdif[i * 2 + ch] * vol[2][ch]));
            if (!(fmt & 2))
                v[0] = (v[0] + v[1]) / 2;
            if (fmt & 1) {
                buf[0] = ((uint16_t) v[0] >> 8) ^ 0x80;
                buf[1] = ((uint16_t) v[1] >> 8) ^ 0x80;
            } else {
                buf[0] = v[0] & 0xff;
                buf[1] = (v[0] >> 8) & 0xff;
                buf[2] = v[1] & 0xff;
                buf[3] = (v[1] >> 8) & 0xff;
            }
            if ((c[0] != 0) && (c[1] >= (uint32_t) size)) {
                if ((c[2] > c[1]) || (size > (int64_t) c[1] - c[2]))
                    c[2] = 0;
                dma_bm_write(c[0] + c[2], buf, size, size);
                c[2] += size;
                if (c[2] >= c[1]) {
                    c[2] = 0;
                    c[3]++;
                }
            }
        }
    }

    /* The state (start, number of loops) goes on in the next frame's bank;
       the buffer there is the driver's. */
    dma_bm_write(next + 8, (uint8_t *) &c[2], 8, 4);
}

/* The effect slots enabled in MAPOFEFFECT each write one of the voices' effect
   sends to a ring in host memory, as 16-bit mono; the driver makes the effect
   of it and plays the result on a voice. The banks are laid out as the capture
   banks but count in samples (Linux's AC-3 set-up). Which slot takes which
   send is assumed: 0-2 take sends 1-3, and 3-4, Linux's AC-3 slots, the pair
   it sends there, 2 and 3. */
static void
ds1_effects(ds1_t *dev, int len)
{
    static const uint8_t slot_bus[DS1_EFF_SLOTS] = { 0, 1, 2, 1, 2 };
    const uint32_t       map                     = ds1_reg32(dev, REG_MAPOFEFFECT);
    const uint32_t       table                   = ds1_reg32(dev, REG_EFFCTRLBASE);

    if (table == 0)
        return;

    for (int slot = 0; slot < DS1_EFF_SLOTS; slot++) {
        uint32_t      c[DS1_EFF_BANK_SIZE];
        uint8_t       buf[DS1_FRAME_MAX * 2];
        const double *bus = dev->eff[slot_bus[slot]];

        if (!(map & (1 << slot)))
            continue;

        dma_bm_read(table + ((slot * 2 + dev->bank) * DS1_EFF_BANK_SIZE * 4), (uint8_t *) c, sizeof(c), 4);
        if ((c[0] == 0) || (c[1] == 0))
            continue;
        if (c[2] >= c[1])
            c[2] = 0;

        for (int done = 0; done < len;) {
            int run = len - done;

            if ((uint32_t) run > (c[1] - c[2]))
                run = (int) (c[1] - c[2]);
            for (int i = 0; i < run; i++) {
                const int16_t v = ds1_clip16(bus[done + i]);

                buf[i * 2]     = v & 0xff;
                buf[i * 2 + 1] = (v >> 8) & 0xff;
            }
            dma_bm_write(c[0] + (c[2] * 2), buf, run * 2, 2);
            done += run;
            c[2] += run;
            if (c[2] >= c[1])
                c[2] = 0;
        }

        dma_bm_write(table + ((slot * 2 + dev->next_bank) * DS1_EFF_BANK_SIZE * 4) + 8, (uint8_t *) &c[2], 4, 4);
    }
}

/* This frame into the ring the sound handler takes from: the digital mixer's
   volumes, then the AC'97's. */
static void
ds1_output(ds1_t *dev, int len)
{
    const uint32_t spdif_out  = ds1_reg32(dev, REG_SPDIFOUTCTRL);
    const int      spdif_loop = DS1_IS_1S(dev) && (dev->mmio[REG_SPDIFINCTRL] & SPDIFIN_LOOP);
    /* The S/PDIF output: none on the DS-1L; a receiver without a decoder
       plays nothing of an AC-3 stream. */
    const int      spdif_on   = (dev->type != DS1_YMF740) && (spdif_out & (SPDIFOUT_ENABLE | SPDIFOUT_EFFECT)) &&
                                !(dev->mmio[REG_SPDIFOUTSTATUS] & SPDIFOUT_NONAUDIO);
    /* Four channels: effect sends 2 and 3 are the rear left and right, on the
       codec's surround DAC. With no rear speakers they are folded into the
       front, at half each so that the same sound on both does not clip. */
    const int      rear       = !!(dev->mmio[REG_SECCONFIG] & SECCONFIG_4CHEN);
    const int      master[2]  = { dev->master_l, dev->master_r };
    const int      pcm[2]     = { dev->pcm_l, dev->pcm_r };
    const int      surr[2]    = { dev->rear_l, dev->rear_r };
    double         dac[2];
    double         in[2];
    double         codec[2];
    double         back[2];

    for (int ch = 0; ch < 2; ch++) {
        dac[ch]   = ds1_mixvol(dev, REG_NATIVEDACOUTVOL, ch);
        in[ch]    = ds1_mixvol(dev, REG_SPDIFOUTVOL, ch);
        codec[ch] = ((double) pcm[ch] * master[ch]) / (32768.0 * 32768.0);
        back[ch]  = rear ? ((dac[ch] * surr[ch] * master[ch]) / (32768.0 * 32768.0)) : 0.0;
        if (back[ch] > 0.0) {
            codec[ch] /= 2.0;
            back[ch] /= 2.0;
        }
    }

    for (int i = 0; i < len; i++) {
        int wp;

        if (dev->ring_level >= DS1_RING) { /* nobody takes it: drop the oldest */
            dev->ring_rp = (dev->ring_rp + 1) % DS1_RING;
            dev->ring_level--;
        }
        wp = (dev->ring_rp + dev->ring_level) % DS1_RING;

        for (int ch = 0; ch < 2; ch++) {
            const double digital = (dev->mix[i * 2 + ch] * dac[ch]) + (dev->spdif[i * 2 + ch] * in[ch]);
            double       v;

            if (!dev->spdif_listen)
                v = (digital * codec[ch]) + (dev->eff[1 + ch][i] * back[ch]);
            else if (spdif_loop)
                v = dev->spdif[i * 2 + ch];
            else if (!spdif_on)
                v = 0.0;
            else if (spdif_out & SPDIFOUT_EFFECT) /* left on send 3, right on 2 */
                v = dev->eff[2 - ch][i];
            else
                v = digital;
            dev->ring[wp * 2 + ch] = ds1_clip16(v);
        }
        dev->ring_level++;
    }
}

static void
ds1_frame(void *priv)
{
    ds1_t   *dev = (ds1_t *) priv;
    int      len = dev->frame_len;
    uint32_t voices;

    if (!dev->engine_on)
        return;

    timer_advance_u64(&dev->frame_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / 48000.0) * len));

    memset(dev->mix, 0, len * 2 * sizeof(double));
    memset(dev->eff, 0, sizeof(dev->eff));

    /* MODE bit 1 asks for the end of this frame: the banks switch, the bit
       clears itself and the frame interrupt (STATUS bit 31) is raised. The
       frame plays the current bank and leaves its state in the other one,
       which the next frame plays; unasked, the state goes back in the current
       bank and nothing is raised. Every driver asks again in its interrupt
       handler (Linux ORs bit 1 in, Yamaha's Windows drivers and SETUPDS write
       MODE whole), and the Windows driver waits for the bit to clear before
       it changes MAPOFEFFECT. */
    dev->next_bank = (dev->mmio[REG_MODE] & 0x02) ? (dev->bank ^ 1) : dev->bank;

    /* The play control table changes with the banks: a driver that builds the
       next table while this one plays has filled only the bank that will play
       then. */
    if (dev->play_table == 0)
        dev->play_table = ds1_reg32(dev, REG_PLAYCTRLBASE);
    if (dev->play_table != 0) {
        voices = mem_readl_phys(dev->play_table);
        if (voices > DS1_PLAY_VOICES)
            voices = DS1_PLAY_VOICES;
        for (uint32_t v = 0; v < voices; v++) {
            uint32_t bank_addr = mem_readl_phys(dev->play_table + 4 + (v << 2));
            if (bank_addr)
                ds1_play_voice(dev, bank_addr, len);
        }
    }

    ds1_effects(dev, len);
    ds1_input(dev, len);
    for (int slot = 0; slot < 2; slot++) {
        if (ds1_reg32(dev, REG_MAPOFREC) & (1 << slot))
            ds1_capture(dev, slot, len);
    }
    ds1_output(dev, len);

    dev->sample_count += len;
    if (dev->next_bank != dev->bank) {
        dev->bank       = dev->next_bank;
        dev->play_table = ds1_reg32(dev, REG_PLAYCTRLBASE);
        dev->mmio[REG_MODE] &= ~0x02;
        dev->status |= 0x80000000;
        ds1_update_irqs(dev);
    }
}

/* Starts or stops the engine as CONFIG, MODE, CRST and bus mastering say. */
static void
ds1_engine_update(ds1_t *dev)
{
    int on = ds1_engine_running(dev);

    if (on == dev->engine_on)
        return;

    dev->engine_on = on;
    if (on) {
        dev->frame_len  = ds1_frame_len(dev);
        dev->play_table = ds1_reg32(dev, REG_PLAYCTRLBASE);
        timer_set_delay_u64(&dev->frame_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / 48000.0) * dev->frame_len));
    } else
        timer_disable(&dev->frame_timer);
    ds1_update_input(dev);
    ds1_log("DS-1: engine %s\n", on ? "on" : "off");
}

/* The timer (10h, 12h): with TIMERCTRL bits 1:0 set it counts TIMERCOUNT + 1
   ticks of 96 kHz, then sets INTFLAG bit 0. */
static void
ds1_hw_timer(void *priv)
{
    ds1_t   *dev   = (ds1_t *) priv;
    uint16_t count = dev->mmio[REG_TIMERCOUNT] | (dev->mmio[REG_TIMERCOUNT + 1] << 8);

    if ((dev->mmio[REG_TIMERCTRL] & 0x03) != 0x03)
        return;

    timer_advance_u64(&dev->hw_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / 96000.0) * (count + 1)));
    dev->mmio[REG_INTFLAG] |= 0x01;
    ds1_update_irqs(dev);
}

static void
ds1_hw_timer_update(ds1_t *dev)
{
    uint16_t count = dev->mmio[REG_TIMERCOUNT] | (dev->mmio[REG_TIMERCOUNT + 1] << 8);

    if ((dev->mmio[REG_TIMERCTRL] & 0x03) == 0x03) {
        if (!timer_is_enabled(&dev->hw_timer))
            timer_set_delay_u64(&dev->hw_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / 96000.0) * (count + 1)));
    } else
        timer_disable(&dev->hw_timer);
}

static void
ds1_engine_reset(ds1_t *dev)
{
    timer_disable(&dev->frame_timer);
    timer_disable(&dev->hw_timer);
    dev->engine_on    = 0;
    dev->status       = 0;
    dev->bank         = 0;
    dev->play_table   = 0;
    dev->sample_count = 0;
    dev->ring_rp = dev->ring_level = dev->ring_primed = 0;
    dev->rec_pos[0] = dev->rec_pos[1] = 0.0;
    ds1_update_input(dev);
}

/* --- Memory space -------------------------------------------------------- */

static uint8_t
ds1_mmio_readb(uint32_t addr, void *priv)
{
    ds1_t   *dev = (ds1_t *) priv;
    uint32_t val;

    addr &= DS1_MMIO_SIZE - 1;

    switch (addr & ~3) {
        case REG_STATUS:
            val = dev->status | (dev->engine_on ? 0x00000002 : 0);
            break;
        case REG_CTRLSELECT:
            val = dev->bank;
            break;
        case REG_SAMPLECOUNT:
            val = dev->sample_count;
            break;
        case REG_SPDIFINCTRL:
            val = ds1_reg32(dev, REG_SPDIFINCTRL);
            if (DS1_IS_1S(dev))
                val = (val & ~SPDIFIN_RATE_MASK) | ds1_spdif_in_rate(dev);
            break;
        case REG_SPDIFINSTATUS:
            val = (DS1_IS_1S(dev) && (ds1_spdif_in_rate(dev) != SPDIFIN_NO_LOCK)) ? SPDIFIN_GENERAL : 0;
            break;
        case REG_PLAYCTRLSIZE:
            val = DS1_PLAY_BANK_SIZE;
            break;
        case REG_RECCTRLSIZE:
            val = DS1_REC_BANK_SIZE;
            break;
        case REG_EFFCTRLSIZE:
            val = DS1_EFF_BANK_SIZE;
            break;
        default:
            return dev->mmio[addr];
    }

    return (val >> ((addr & 3) << 3)) & 0xff;
}

static uint16_t
ds1_mmio_readw(uint32_t addr, void *priv)
{
    return ds1_mmio_readb(addr, priv) | (ds1_mmio_readb(addr + 1, priv) << 8);
}

static uint32_t
ds1_mmio_readl(uint32_t addr, void *priv)
{
    return ds1_mmio_readw(addr, priv) | (ds1_mmio_readw(addr + 2, priv) << 16);
}

/* Writes the bytes [addr, addr + n) and then acts on them. */
static void
ds1_mmio_write(ds1_t *dev, uint32_t addr, uint32_t val, int n)
{
    int ac97    = 0;
    int engine  = 0;
    int timer   = 0;
    int irq     = 0;
    int input   = 0;

    addr &= DS1_MMIO_SIZE - 1;

    if (addr < 0x1000)
        ds1_log("DS-1: MMIO %04X <- %0*X\n", addr, n * 2, val);

    for (int i = 0; i < n; i++, val >>= 8) {
        uint32_t a = (addr + i) & (DS1_MMIO_SIZE - 1);
        uint8_t  v = val & 0xff;

        switch (a) {
            case REG_INTFLAG: /* write 1 to clear */
                dev->mmio[a] &= ~v;
                irq = 1;
                break;
            case REG_INTFLAG + 1:
                dev->mmio[a] &= ~v;
                break;
            case REG_STATUS + 3: /* bit 31 (frame), write 1 to clear */
                if (v & 0x80)
                    dev->status &= ~0x80000000;
                irq = 1;
                break;
            case REG_SAMPLECOUNT: /* the drivers zero it at each frame */
            case REG_SAMPLECOUNT + 1:
            case REG_SAMPLECOUNT + 2:
            case REG_SAMPLECOUNT + 3:
                dev->sample_count = (dev->sample_count & ~(0xffu << ((a & 3) << 3))) | ((uint32_t) v << ((a & 3) << 3));
                break;
            case REG_STATUS:
            case REG_STATUS + 1:
            case REG_STATUS + 2:
            case REG_CTRLSELECT:
            case REG_CTRLSELECT + 1:
            case REG_CTRLSELECT + 2:
            case REG_CTRLSELECT + 3:
            case REG_PRISTATUSDATA:
            case REG_PRISTATUSDATA + 1:
            case REG_PRISTATUSADR:
            case REG_PRISTATUSADR + 1:
            case REG_SECSTATUSDATA:
            case REG_SECSTATUSDATA + 1:
            case REG_SECSTATUSADR:
            case REG_SECSTATUSADR + 1:
            case REG_SPDIFINSTATUS:
            case REG_SPDIFINSTATUS + 1:
            case REG_SPDIFINSTATUS + 2:
            case REG_SPDIFINSTATUS + 3:
                break; /* read only */
            case REG_MAPOFREC:
            case REG_SPDIFINCTRL:
                dev->mmio[a] = v;
                input        = 1;
                break;
            case REG_AC97CMDADR + 1:
                dev->mmio[a] = v;
                ac97 |= 1;
                break;
            case REG_AC97CMDDATA:
            case REG_AC97CMDDATA + 1:
                dev->mmio[a] = v;
                ac97 |= 2;
                break;
            case REG_TIMERCTRL:
            case REG_TIMERCOUNT:
            case REG_TIMERCOUNT + 1:
                dev->mmio[a] = v;
                timer = 1;
                break;
            case REG_MODE:
            case REG_CONFIG:
                dev->mmio[a] = v;
                engine = 1;
                irq    = 1;
                break;
            case REG_MODE + 2:
                dev->mmio[a] = v & ~0x01;
                if (v & 0x01) { /* bit 16: reset */
                    ds1_engine_reset(dev);
                    irq = 1;
                }
                break;
            default:
                if ((a >= REG_PLAYCTRLSIZE) && (a < REG_PLAYCTRLSIZE + 12))
                    break; /* read only */
                dev->mmio[a] = v;
                break;
        }
    }

    /* A read goes with the address (62h, its high byte, bit 15 set), a write
       with the data (60h): Linux writes both in one dword, Yamaha's SETUPDS
       the address first. */
    if (ac97) {
        const int rd = !!(dev->mmio[REG_AC97CMDADR + 1] & 0x80);
        if ((rd && (ac97 & 1)) || (!rd && (ac97 & 2)))
            ds1_ac97_command(dev);
    }
    if (timer)
        ds1_hw_timer_update(dev);
    if (engine)
        ds1_engine_update(dev);
    if (input)
        ds1_update_input(dev);
    if (irq)
        ds1_update_irqs(dev);
}

static void
ds1_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ds1_mmio_write((ds1_t *) priv, addr, val, 1);
}

static void
ds1_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    ds1_mmio_write((ds1_t *) priv, addr, val, 2);
}

static void
ds1_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    ds1_mmio_write((ds1_t *) priv, addr, val, 4);
}

static void
ds1_mmio_remap(ds1_t *dev)
{
    uint32_t base = (dev->pci_regs[0x11] << 8) | (dev->pci_regs[0x12] << 16) | ((uint32_t) dev->pci_regs[0x13] << 24);

    base &= 0xffff8000;
    mem_mapping_disable(&dev->mmio_mapping);
    if ((dev->pci_regs[0x04] & 0x02) && base)
        mem_mapping_set_addr(&dev->mmio_mapping, base, DS1_MMIO_SIZE);
}

/* --- Sound output -------------------------------------------------------- */

static inline int32_t
ds1_vol14(const ds1_t *dev, uint32_t reg, int right)
{
    return (dev->mmio[reg + (right ? 2 : 0)] | (dev->mmio[reg + (right ? 3 : 1)] << 8)) & 0x3fff;
}

/* The native DAC's frames are made at 48 kHz and taken at 48 kHz, but in
   blocks of another length: one frame stays in hand. The first block of a
   stream (and the first after a gap) starts late instead of breaking off. */
static void
ds1_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    ds1_t *dev = (ds1_t *) priv;
    int    c   = 0;

    if (!dev->ring_primed) {
        const int avail = dev->ring_level - (dev->engine_on ? dev->frame_len : 0);

        if (avail <= 0)
            return;
        dev->ring_primed = 1;
        if (avail < len)
            c = len - avail;
    }

    for (; c < len; c++) {
        if (dev->ring_level <= 0) {
            dev->ring_primed = 0;
            break;
        }
        buffer[c * 2] += dev->ring[dev->ring_rp * 2];
        buffer[c * 2 + 1] += dev->ring[dev->ring_rp * 2 + 1];
        dev->ring_rp = (dev->ring_rp + 1) % DS1_RING;
        dev->ring_level--;
    }
}

/* The SB Pro voice, through the SB Pro mixer, into the digital mixer, on a
   source of its own: the DSP runs it at the rate the guest programs
   (snd_sb_dsp.c), while the native DAC runs at 48 kHz. */
static void
ds1_get_legacy_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    ds1_t  *dev   = (ds1_t *) priv;
    int32_t leg_l = ds1_vol14(dev, REG_LEGACYOUTVOL, 0);
    int32_t leg_r = ds1_vol14(dev, REG_LEGACYOUTVOL, 1);
    int     lpd   = (dev->pci_regs[0x41] & 0x80) != 0;

    memset(dev->legacy_buf, 0, len * 2 * sizeof(int32_t));
    sb_get_buffer_sbpro(dev->legacy_buf, len, dev->sb);

    if (lpd)
        return;

    for (int c = 0; c < len; c++) {
        int64_t l = ((int64_t) dev->legacy_buf[c * 2] * leg_l) >> 14;
        int64_t r = ((int64_t) dev->legacy_buf[c * 2 + 1] * leg_r) >> 14;

        /* Then the AC'97: PCM out, master. */
        l = (((l * dev->pcm_l) >> 15) * dev->master_l) >> 15;
        r = (((r * dev->pcm_r) >> 15) * dev->master_r) >> 15;

        buffer[c * 2] += (int32_t) l;
        buffer[c * 2 + 1] += (int32_t) r;
    }
}

/* The FM, after the SB Pro mixer's FM and master controls. */
static void
ds1_filter_opl(void *priv, double *out_l, double *out_r)
{
    const ds1_t *dev = (ds1_t *) priv;

    if (dev->pci_regs[0x41] & 0x80) {
        *out_l = *out_r = 0.0;
        return;
    }

    *out_l = (((*out_l * ds1_vol14(dev, REG_LEGACYOUTVOL, 0)) / 16384.0) * dev->pcm_l / 32768.0) * dev->master_l / 32768.0;
    *out_r = (((*out_r * ds1_vol14(dev, REG_LEGACYOUTVOL, 1)) / 16384.0) * dev->pcm_r / 32768.0) * dev->master_r / 32768.0;
}

static void
ds1_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const ds1_t *dev    = (ds1_t *) priv;
    const int    cd     = channel ? dev->cd_r : dev->cd_l;
    const int    master = channel ? dev->master_r : dev->master_l;

    *buffer = ((*buffer * cd) / 32768.0) * master / 32768.0;
}

/* Beige: the line input: the codec's Line In (10h) and master, as the CD input. */
static void
ds1_filter_line_in(int channel, double *buffer, void *priv)
{
    const ds1_t *dev    = (ds1_t *) priv;
    const int    line   = channel ? dev->line_r : dev->line_l;
    const int    master = channel ? dev->master_r : dev->master_l;

    *buffer = ((*buffer * line) / 32768.0) * master / 32768.0;
}

/* --- PCI configuration --------------------------------------------------- */

static void
ds1_pci_reset_header(ds1_t *dev)
{
    dev->pci_regs[0x04] = dev->pci_regs[0x05] = 0x00;
    dev->pci_regs[0x06] = 0x10;
    dev->pci_regs[0x07] = 0x02;
    dev->pci_regs[0x0d] = 0x00;
    memset(&dev->pci_regs[0x10], 0, 0x0c);
    if (DS1_IS_1S(dev)) {
        dev->pci_regs[0x14] = 0x01;
        dev->pci_regs[0x18] = 0x01;
    }
    dev->pci_regs[0x3c] = 0x00;
}

static uint8_t
ds1_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const ds1_t *dev = (ds1_t *) priv;
    const int    acpi = dev->pci_regs[0x58] & 0x01;

    if (func > 0)
        return 0xff;

    switch (addr) {
        case 0x00:
            return 0x73;
        case 0x01:
            return 0x10;
        case 0x02:
            return dev->device_id & 0xff;
        case 0x03:
            return dev->device_id >> 8;
        case 0x06:
            return (dev->pci_regs[0x06] & ~0x10) | (acpi ? 0x00 : 0x10);
        case 0x08:
            return dev->revision;
        case 0x09:
            return 0x00;
        case 0x0a:
            return 0x01;
        case 0x0b:
            return 0x04;
        case 0x0e:
            return 0x00;
        case 0x2c ... 0x2f: /* from the write registers 44-47h */
            return dev->pci_regs[addr + 0x18];
        case 0x34:
            return acpi ? 0x00 : 0x50;
        case 0x3d:
            return 0x01;
        case 0x3e:
            return 0x05;
        case 0x3f:
            return 0x19;
        case 0x48:
            if (DS1_IS_1S(dev)) /* ACLS: the AC-link runs */
                return (dev->pci_regs[0x48] & 0x05) |
                       ((!(dev->pci_regs[0x48] & 0x01) && !(dev->pci_regs[0x4b] & 0x30)) ? 0x08 : 0x00);
            return dev->pci_regs[0x48];
        case 0x50:
            return 0x01;
        case 0x51:
            return 0x00;
        case 0x52:
            return 0x01;
        case 0x53:
            return 0x04;
        default:
            return dev->pci_regs[addr];
    }
}

static void
ds1_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    ds1_t  *dev    = (ds1_t *) priv;
    uint8_t old;
    int     legacy = 0;

    if (func > 0)
        return;

    ds1_log("DS-1: PCI write %02X = %02X\n", addr, val);

    switch (addr) {
        case 0x04:
            dev->pci_regs[addr] = val & 0x46;
            ds1_mmio_remap(dev);
            ds1_engine_update(dev);
            break;
        case 0x05:
            dev->pci_regs[addr] = val & 0x01;
            break;
        case 0x07: /* write 1 to clear */
            dev->pci_regs[addr] &= ~(val & 0xf9);
            break;
        case 0x0d:
            dev->pci_regs[addr] = val;
            break;
        case 0x11:
            dev->pci_regs[addr] = val & 0x80;
            ds1_mmio_remap(dev);
            break;
        case 0x12:
        case 0x13:
            dev->pci_regs[addr] = val;
            ds1_mmio_remap(dev);
            break;
        case 0x14 ... 0x1b: /* DS-1S/1E: dummy I/O ranges (64 and 4 bytes) */
            if (DS1_IS_1S(dev)) {
                if (addr == 0x14)
                    dev->pci_regs[addr] = (val & 0xc0) | 0x01;
                else if (addr == 0x18)
                    dev->pci_regs[addr] = (val & 0xfc) | 0x01;
                else if ((addr == 0x15) || (addr == 0x19))
                    dev->pci_regs[addr] = val;
            }
            break;
        case 0x3c:
            dev->pci_regs[addr] = val;
            break;
        case 0x40:
        case 0x41:
            dev->pci_regs[addr] = val;
            legacy              = 1;
            break;
        case 0x42:
            if (!DS1_IS_1S(dev))
                dev->pci_regs[addr] = val;
            legacy = 1;
            break;
        case 0x43:
            dev->pci_regs[addr] = val & 0xf9;
            legacy              = 1;
            break;
        case 0x44 ... 0x47:
            dev->pci_regs[addr] = val;
            break;
        case 0x48:
            old = dev->pci_regs[addr];
            if (DS1_IS_1S(dev))
                dev->pci_regs[addr] = val & 0x01; /* WRST clears itself at once */
            else
                dev->pci_regs[addr] = val & 0x03;
            if ((val & 0x01) && !(old & 0x01) && (dev->codec != NULL)) {
                ac97_codec_reset(dev->codec); /* CRST# asserted */
                ds1_update_volumes(dev);
            }
            ds1_engine_update(dev);
            break;
        case 0x4a:
            dev->pci_regs[addr] = val & (DS1_IS_1S(dev) ? 0x45 : 0x3f);
            break;
        case 0x4b:
            dev->pci_regs[addr] = val;
            /* PR7-PR0 go to the AC'97's power-down register (26h) over the link. */
            if ((dev->codec != NULL) && !ds1_codec_in_reset(dev)) {
                uint16_t pr = ac97_codec_readw(dev->codec, 0x26);
                ac97_codec_writew(dev->codec, 0x26, (pr & 0x00ff) | (val << 8));
                ds1_update_volumes(dev);
            }
            break;
        case 0x4c:
            if (dev->type != DS1_YMF740) {
                dev->pci_regs[addr] = val & 0xf1;
                legacy              = 1;
            }
            break;
        case 0x4d:
            if (dev->type != DS1_YMF740) {
                dev->pci_regs[addr] = val;
                legacy              = 1;
            }
            break;
        case 0x4e:
            if (DS1_IS_1S(dev))
                dev->pci_regs[addr] = val;
            break;
        case 0x4f:
            if (DS1_IS_1S(dev))
                dev->pci_regs[addr] = val & 0x1f;
            break;
        case 0x54:
            old                 = dev->pci_regs[addr];
            dev->pci_regs[addr] = val & 0x03;
            if (((old & 0x03) == 0x03) && !(val & 0x03)) {
                /* D3hot to D0: configuration 00-3Fh back to its defaults. */
                ds1_pci_reset_header(dev);
                ds1_mmio_remap(dev);
                ds1_engine_update(dev);
            }
            break;
        case 0x58:
            dev->pci_regs[addr] = val & 0x01;
            break;
        case 0x5a:
            if (DS1_IS_1S(dev))
                dev->pci_regs[addr] = val;
            break;
        case 0x60 ... 0x67:
            if (DS1_IS_1S(dev)) {
                dev->pci_regs[addr] = val;
                legacy              = 1;
            }
            break;
        default:
            break;
    }

    if (legacy)
        ds1_remap_legacy(dev);
}

/* --- Device -------------------------------------------------------------- */

static void
ds1_reset(void *priv)
{
    ds1_t *dev = (ds1_t *) priv;

    ds1_engine_reset(dev);
    ds1_unmap_legacy(dev);

    memset(dev->pci_regs, 0, sizeof(dev->pci_regs));
    ds1_pci_reset_header(dev);
    dev->pci_regs[0x40] = 0x7f; /* Legacy Audio Control: 907Fh */
    dev->pci_regs[0x41] = 0x90;
    dev->pci_regs[0x44] = 0x73; /* Subsystem IDs: Yamaha's */
    dev->pci_regs[0x45] = 0x10;
    dev->pci_regs[0x46] = dev->device_id & 0xff;
    dev->pci_regs[0x47] = dev->device_id >> 8;
    dev->pci_regs[0x48] = 0x01; /* CRST active */
    mem_mapping_disable(&dev->mmio_mapping);

    memset(dev->mmio, 0, sizeof(dev->mmio));
    /* Beige: no reset values are documented; the legacy output starts at
       0 dB, the rest at 0 (off) until a driver sets them. */
    ds1_set_reg32(dev, REG_LEGACYOUTVOL, 0x3fff3fff);

    dev->sb_pending = dev->mpu_pending = 0;
    dev->scan_ctrl  = 0;
    dev->fm_index = dev->fm_array = 0;
    memset(dev->fm_regs, 0, sizeof(dev->fm_regs));
    ds1_sb_mixer_reset(dev);

    if (dev->codec != NULL)
        ac97_codec_reset(dev->codec);
    ds1_update_volumes(dev);

    ds1_remap_legacy(dev);
}

static void *
ds1_init(const device_t *info)
{
    ds1_t *dev = calloc(1, sizeof(ds1_t));

    dev->type    = info->local & 0xff;
    dev->onboard = !!(info->local & DS1_ONBOARD);
    switch (dev->type) {
        case DS1_YMF724:
            dev->device_id = 0x000d;
            dev->revision  = 0x03;
            break;
        case DS1_YMF740:
            dev->device_id = 0x000c;
            dev->revision  = 0x03;
            break;
        case DS1_YMF744:
            dev->device_id = 0x0010;
            dev->revision  = 0x02;
            break;
        default:
            dev->device_id = 0x0012;
            dev->revision  = 0x00;
            break;
    }

    /* Legacy Audio: SB Pro DSP 3.01 and mixer, the YMF289B-compatible FM. */
    dev->sb              = calloc(1, sizeof(sb_t));
    dev->sb->opl_enabled = 1;
    sb_dsp_set_real_opl(&dev->sb->dsp, 1);
    sb_dsp_init(&dev->sb->dsp, SBPRO_DSP_301, SB_SUBTYPE_DEFAULT, dev);
    sb_dsp_irq_attach(&dev->sb->dsp, ds1_sb_irq_update, dev);
    if (!dev->onboard)
        dev->sb_dma_path = device_get_config_int("sb_dma");
    dev->sb_dma_state  = -1;
    dev->sb_dma_readb  = dev->sb->dsp.dma_readb;
    dev->sb_dma_readw  = dev->sb->dsp.dma_readw;
    dev->sb_dma_writeb = dev->sb->dsp.dma_writeb;
    dev->sb_dma_writew = dev->sb->dsp.dma_writew;
    dev->sb_dma_priv   = dev->sb->dsp.dma_priv;
    sb_dsp_dma_attach(&dev->sb->dsp, ds1_sb_dma_readb, ds1_sb_dma_readw,
                      ds1_sb_dma_writeb, ds1_sb_dma_writew, dev);
    fm_driver_get_cs(FM_YMF289B, &dev->sb->opl);
    dev->sb->opl_mixer = dev;
    dev->sb->opl_mix   = ds1_filter_opl;

    dev->mpu = calloc(1, sizeof(mpu_t));
    mpu401_init(dev->mpu, 0, -1, M_UART, device_get_config_int("receive_input"));
    mpu401_irq_attach(dev->mpu, ds1_mpu_irq_update, ds1_mpu_irq_pending, dev);

    dev->gameport = gameport_add(&gameport_pnp_1io_device);

    dev->src_snd = sound_source_add(DS1_RATE, DS1_RATE / 50, ds1_get_buffer, dev);
    sound_source_set_label(dev->src_snd, "PCM");
    dev->sb->src_snd = sound_source_add_stream(I_NORMAL, ds1_get_legacy_buffer, dev);
    sound_source_set_label(dev->sb->src_snd, "Sound Blaster");
    dev->sb->dsp.clock = sound_source_get_pos_ptr(dev->sb->src_snd);
    dev->sb->src_music = sound_source_add_stream(I_MUSIC, sb_get_music_buffer_sbpro, dev->sb);
    if (dev->sb->opl.set_clock != NULL)
        dev->sb->opl.set_clock(dev->sb->opl.priv, sound_source_get_pos_ptr(dev->sb->src_music));
    sound_set_cd_audio_filter(NULL, NULL);
    sound_set_cd_audio_filter(ds1_filter_cd_audio, dev);
    sound_set_line_in_filter(NULL, NULL);
    sound_set_line_in_filter(ds1_filter_line_in, dev);
    dev->in_rate = SOUND_FREQ;
    sound_in_add_handler_ex(ds1_put_buffer, dev, SOUND_IN_OWN_INPUTS);

    timer_add(&dev->frame_timer, ds1_frame, dev, 0);
    timer_add(&dev->hw_timer, ds1_hw_timer, dev, 0);

    mem_mapping_add(&dev->mmio_mapping, 0, 0,
                    ds1_mmio_readb, ds1_mmio_readw, ds1_mmio_readl,
                    ds1_mmio_writeb, ds1_mmio_writew, ds1_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    pci_add_card(dev->onboard ? PCI_ADD_SOUND : PCI_ADD_NORMAL, ds1_pci_read, ds1_pci_write, dev, &dev->pci_slot);

    /* The AC'97 codec: the card's own; an on-board one is the machine's. */
    ac97_codec             = &dev->codec;
    ac97_codec_count       = 1;
    ac97_codec_id          = 0;
    ac97_codec_update      = ds1_codec_changed;
    ac97_codec_update_priv = dev;
    if (!dev->onboard)
        device_add(ac97_codec_get(device_get_config_int("codec")));

    ds1_reset(dev);

    return dev;
}

static void
ds1_close(void *priv)
{
    ds1_t *dev = (ds1_t *) priv;

    if (dev->in_started)
        sound_in_stop_input();
    sound_in_remove_handler(ds1_put_buffer, dev);
    sound_source_remove(dev->src_snd);
    sound_source_remove(dev->sb->src_snd);
    sound_source_remove(dev->sb->src_music);
    sb_dsp_close(&dev->sb->dsp);
    free(dev->mpu);
    free(dev->sb);
    free(dev);
}

static void
ds1_speed_changed(void *priv)
{
    ds1_t *dev = (ds1_t *) priv;

    sb_dsp_speed_changed(&dev->sb->dsp);
}

static const device_config_t ds1_config[] = {
    // clang-format off
    {
        .name           = "codec",
        .description    = "Codec",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = AC97_CODEC_YMF743,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Yamaha YMF743",          .value = AC97_CODEC_YMF743 },
            { .description = "Yamaha YMF753",          .value = AC97_CODEC_YMF753 },
            { .description = "Analog Devices AD1881",  .value = AC97_CODEC_AD1881 },
            { .description = "Asahi Kasei AK4540",     .value = AC97_CODEC_AK4540 },
            { .description = ""                                                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "receive_input",
        .description    = "Receive MIDI input (MPU-401)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "sb_dma",
        .description    = "Sound Blaster DMA",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = DS1_SB_DMA_ALWAYS,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Works on every board",                 .value = DS1_SB_DMA_ALWAYS   },
            { .description = "As wired, with the SB-Link cable",     .value = DS1_SB_DMA_WIRED    },
            { .description = "As wired, without the SB-Link cable",  .value = DS1_SB_DMA_NO_CABLE },
            { .description = ""                                                                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t ds1_onboard_config[] = {
    // clang-format off
    {
        .name           = "receive_input",
        .description    = "Receive MIDI input (MPU-401)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

#define DS1_DEVICE(dev_name, full_name, int_name, loc, cfg)   \
    const device_t dev_name = {                              \
        .name          = full_name,                          \
        .internal_name = int_name,                           \
        .flags         = DEVICE_PCI | DEVICE_AUDIO_IN,       \
        .local         = (loc),                              \
        .init          = ds1_init,                           \
        .close         = ds1_close,                          \
        .reset         = ds1_reset,                          \
        .available     = NULL,                               \
        .speed_changed = ds1_speed_changed,                  \
        .force_redraw  = NULL,                               \
        .config        = cfg                                 \
    }

DS1_DEVICE(ymf724f_device, "Yamaha YMF724F (DS-1)", "ymf724f", DS1_YMF724, ds1_config);
DS1_DEVICE(ymf740c_device, "Yamaha YMF740C (DS-1L)", "ymf740c", DS1_YMF740, ds1_config);
DS1_DEVICE(ymf744b_device, "Yamaha YMF744B (DS-1S)", "ymf744b", DS1_YMF744, ds1_config);
DS1_DEVICE(ymf754_device, "Yamaha YMF754 (DS-1E)", "ymf754", DS1_YMF754, ds1_config);
DS1_DEVICE(ymf740c_onboard_device, "Yamaha YMF740C (DS-1L) (On-Board)", "ymf740c_onboard", DS1_YMF740 | DS1_ONBOARD, ds1_onboard_config);
