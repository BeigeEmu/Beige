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
 *          mixer volumes, the 96 kHz timer and the bank-switched playback
 *          and capture engine. Playback voices play 8/16-bit mono/stereo
 *          PCM at any rate with their gains; the low-pass filter and the
 *          effect sends (and the effect banks) are not emulated. The REC
 *          capture slot records the native mix, the ADC slot silence.
 *
 * Authors: Beige contributors.
 *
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
#define REG_AC97CMDDATA    0x0060
#define REG_AC97CMDADR     0x0062
#define REG_PRISTATUSDATA  0x0064
#define REG_PRISTATUSADR   0x0066
#define REG_SECSTATUSDATA  0x0068
#define REG_SECSTATUSADR   0x006a
#define REG_LEGACYOUTVOL   0x0080
#define REG_NATIVEDACOUTVOL 0x0084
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
#define REG_PLAYCTRLBASE   0x0158
#define REG_RECCTRLBASE    0x015c

#define DS1_MMIO_SIZE      0x8000
#define DS1_PLAY_VOICES    64
#define DS1_PLAY_BANK_SIZE 30 /* dwords */
#define DS1_REC_BANK_SIZE  4
#define DS1_EFF_BANK_SIZE  4
#define DS1_FRAME_MAX      1024
#define DS1_RING           8192 /* stereo frames */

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

    /* PCI Audio engine. */
    pc_timer_t frame_timer;
    pc_timer_t hw_timer;
    int        engine_on;
    uint32_t   status;
    uint32_t   bank;
    uint32_t   next_bank; /* where this frame's state goes */
    uint32_t   sample_count;
    int        frame_len;
    double     rec_pos[2];
    int32_t    ring[DS1_RING * 2];
    int        ring_rp;
    int        ring_level;
    int32_t    mix[DS1_FRAME_MAX * 2];
    int32_t    legacy_buf[SOUNDBUFLEN * 2];

    void *src_snd; /* the native DAC's sound source, at the host rate */
} ds1_t;

static const uint8_t ds1_legacy_irqs[8] = { 5, 7, 9, 10, 11, 0, 0, 0 };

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
        dev->line_l = dev->line_r = 0;
        return;
    }

    ac97_codec_getattn(dev->codec, 0x02, &dev->master_l, &dev->master_r);
    ac97_codec_getattn(dev->codec, 0x18, &dev->pcm_l, &dev->pcm_r);
    ac97_codec_getattn(dev->codec, 0x12, &dev->cd_l, &dev->cd_r);
    ac97_codec_getattn(dev->codec, 0x10, &dev->line_l, &dev->line_r);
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

static int16_t
ds1_fetch(uint32_t base, uint32_t fmt, uint32_t idx)
{
    uint32_t n = idx;

    if (fmt & 0x00010000) /* stereo: bit 0 picks the right channel */
        n = (idx << 1) | (fmt & 1);

    if (fmt & 0x80000000) /* 8-bit unsigned */
        return (int16_t) ((mem_readb_phys(base + n) ^ 0x80) << 8);

    return (int16_t) mem_readw_phys(base + (n << 1));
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
    uint64_t       pos;
    int64_t        delta = b[PB_DELTA];
    int64_t        eg    = (int32_t) b[PB_EG_GAIN];
    int64_t        gl    = (int32_t) b[PB_LEFT_GAIN];
    int64_t        gr    = (int32_t) b[PB_RIGHT_GAIN];
    const int64_t  d_delta = ((int64_t) b[PB_DELTA_END] - delta) / len;
    const int64_t  d_eg    = ((int64_t) (int32_t) b[PB_EG_GAIN_END] - eg) / len;
    const int64_t  d_gl    = ((int64_t) (int32_t) b[PB_LEFT_GAIN_END] - gl) / len;
    const int64_t  d_gr    = ((int64_t) (int32_t) b[PB_RIGHT_GAIN_END] - gr) / len;

    if (loop_end > loop_start) {
        /* Position: sample index in the high bits, a 28-bit fraction (the
           pitch delta is 4.28: 10000000h plays at 48 kHz). */
        pos = ((uint64_t) b[PB_START] << 28) | (b[PB_START_FRAC] >> 4);
        if ((pos >> 28) >= loop_end)
            pos = (uint64_t) loop_start << 28;

        for (int i = 0; i < len; i++) {
            uint32_t idx  = (uint32_t) (pos >> 28);
            uint32_t idx2 = (idx + 1 >= loop_end) ? loop_start : idx + 1;
            int32_t  s0   = ds1_fetch(base, fmt, idx);
            int32_t  s1   = ds1_fetch(base, fmt, idx2);
            int32_t  frac = (int32_t) ((pos >> 12) & 0xffff);
            int64_t  s    = s0 + (((s1 - s0) * frac) >> 16);

            s = (s * (eg >> 15)) >> 15; /* gains: 40000000h is unity */
            dev->mix[i * 2] += (int32_t) ((s * (gl >> 15)) >> 15);
            dev->mix[i * 2 + 1] += (int32_t) ((s * (gr >> 15)) >> 15);

            pos += (uint64_t) delta;
            while ((pos >> 28) >= loop_end) {
                pos -= (uint64_t) (loop_end - loop_start) << 28;
                b[PB_LOOP_COUNT]++;
            }

            delta += d_delta;
            eg += d_eg;
            gl += d_gl;
            gr += d_gr;
        }
        b[PB_START]      = (uint32_t) (pos >> 28);
        b[PB_START_FRAC] = (uint32_t) ((pos & 0x0fffffff) << 4);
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

/* Capture slot 0 (REC) records the native mix, slot 1 (ADC) the AC'97 ADC,
   silence here. Rate: 48000 * 4096 / (SLOTSR + 1); format bit 0 is 8-bit,
   bit 1 stereo. The bank's start and loop_end are byte offsets. */
static void
ds1_capture(ds1_t *dev, int slot, int len)
{
    uint32_t       c[DS1_REC_BANK_SIZE];
    const uint32_t table = ds1_reg32(dev, REG_RECCTRLBASE);
    const uint32_t cur   = table + ((slot * 2 + dev->bank) * DS1_REC_BANK_SIZE * 4);
    const uint32_t next  = table + ((slot * 2 + dev->next_bank) * DS1_REC_BANK_SIZE * 4);
    const uint32_t sr    = ds1_reg32(dev, slot ? REG_ADCSLOTSR : REG_RECSLOTSR) & 0xffff;
    const uint32_t fmt   = ds1_reg32(dev, slot ? REG_ADCFORMAT : REG_RECFORMAT);
    const double   step  = 4096.0 / (double) (sr + 1); /* captured frames per 48 kHz sample */
    const int      size  = ((fmt & 1) ? 1 : 2) * ((fmt & 2) ? 2 : 1);

    if (table == 0)
        return;

    dma_bm_read(cur, (uint8_t *) c, sizeof(c), 4);

    for (int i = 0; i < len; i++) {
        dev->rec_pos[slot] += step;
        while (dev->rec_pos[slot] >= 1.0) {
            int32_t l = 0;
            int32_t r = 0;
            uint8_t buf[4];

            dev->rec_pos[slot] -= 1.0;
            if (slot == 0) {
                l = dev->mix[i * 2];
                r = dev->mix[i * 2 + 1];
                l = (l > 32767) ? 32767 : ((l < -32768) ? -32768 : l);
                r = (r > 32767) ? 32767 : ((r < -32768) ? -32768 : r);
            }
            if (fmt & 1) {
                buf[0] = ((uint16_t) (fmt & 2 ? l : (l + r) / 2) >> 8) ^ 0x80;
                buf[1] = ((uint16_t) r >> 8) ^ 0x80;
            } else if (fmt & 2) {
                buf[0] = l & 0xff;
                buf[1] = (l >> 8) & 0xff;
                buf[2] = r & 0xff;
                buf[3] = (r >> 8) & 0xff;
            } else {
                int32_t m = (l + r) / 2;
                buf[0] = m & 0xff;
                buf[1] = (m >> 8) & 0xff;
            }
            if (c[1] >= (uint32_t) size) {
                if (c[2] + size > c[1])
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

    dma_bm_write(next, (uint8_t *) c, sizeof(c), 4);
}

static void
ds1_frame(void *priv)
{
    ds1_t   *dev = (ds1_t *) priv;
    int      len = dev->frame_len;
    uint32_t table;
    uint32_t voices;

    if (!dev->engine_on)
        return;

    timer_advance_u64(&dev->frame_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / 48000.0) * len));

    memset(dev->mix, 0, len * 2 * sizeof(int32_t));

    /* MODE bit 1 asks for the end of this frame: the banks switch, the bit
       clears itself and the frame interrupt (STATUS bit 31) is raised. The
       frame plays the current bank and leaves its state in the other one,
       which the next frame plays; unasked, the state goes back in the current
       bank and nothing is raised. Every driver asks again in its interrupt
       handler (Linux ORs bit 1 in, Yamaha's Windows driver and SETUPDS write
       MODE whole), and the Windows driver waits for the bit to clear before
       it changes MAPOFEFFECT. */
    dev->next_bank = (dev->mmio[REG_MODE] & 0x02) ? (dev->bank ^ 1) : dev->bank;

    table = ds1_reg32(dev, REG_PLAYCTRLBASE);
    if (table != 0) {
        voices = mem_readl_phys(table);
        if (voices > DS1_PLAY_VOICES)
            voices = DS1_PLAY_VOICES;
        for (uint32_t v = 0; v < voices; v++) {
            uint32_t bank_addr = mem_readl_phys(table + 4 + (v << 2));
            if (bank_addr)
                ds1_play_voice(dev, bank_addr, len);
        }
    }

    for (int slot = 0; slot < 2; slot++) {
        if (ds1_reg32(dev, REG_MAPOFREC) & (1 << slot))
            ds1_capture(dev, slot, len);
    }

    /* Into the ring the sound handler takes from. */
    for (int i = 0; i < len; i++) {
        int wp = (dev->ring_rp + dev->ring_level) % DS1_RING;
        if (dev->ring_level >= DS1_RING) {
            dev->ring_rp = (dev->ring_rp + 1) % DS1_RING;
            dev->ring_level--;
            wp = (dev->ring_rp + dev->ring_level) % DS1_RING;
        }
        dev->ring[wp * 2]     = dev->mix[i * 2];
        dev->ring[wp * 2 + 1] = dev->mix[i * 2 + 1];
        dev->ring_level++;
    }

    dev->sample_count += len;
    if (dev->next_bank != dev->bank) {
        dev->bank = dev->next_bank;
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
        dev->frame_len = ds1_frame_len(dev);
        /* One frame of latency ahead of the sound handler. */
        dev->ring_rp    = 0;
        dev->ring_level = dev->frame_len;
        memset(dev->ring, 0, dev->frame_len * 2 * sizeof(int32_t));
        timer_set_delay_u64(&dev->frame_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / 48000.0) * dev->frame_len));
    } else
        timer_disable(&dev->frame_timer);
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
    dev->sample_count = 0;
    dev->ring_rp = dev->ring_level = 0;
    dev->rec_pos[0] = dev->rec_pos[1] = 0.0;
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
                break; /* read only */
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

static void
ds1_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    ds1_t  *dev     = (ds1_t *) priv;
    int32_t nat_l   = ds1_vol14(dev, REG_NATIVEDACOUTVOL, 0);
    int32_t nat_r   = ds1_vol14(dev, REG_NATIVEDACOUTVOL, 1);

    for (int c = 0; c < len; c++) {
        int64_t l = 0;
        int64_t r = 0;

        if (dev->ring_level > 0) {
            l += ((int64_t) dev->ring[dev->ring_rp * 2] * nat_l) >> 14;
            r += ((int64_t) dev->ring[dev->ring_rp * 2 + 1] * nat_r) >> 14;
            dev->ring_rp = (dev->ring_rp + 1) % DS1_RING;
            dev->ring_level--;
        }

        /* Then the AC'97: PCM out, master. */
        l = (((l * dev->pcm_l) >> 15) * dev->master_l) >> 15;
        r = (((r * dev->pcm_r) >> 15) * dev->master_r) >> 15;

        buffer[c * 2] += (int32_t) l;
        buffer[c * 2 + 1] += (int32_t) r;
    }
}

/* The SB Pro voice, through the SB Pro mixer, into the digital mixer, on a
   source of its own: the DSP runs it at the rate the guest programs
   (snd_sb_dsp.c), while the native DAC's ring is read at the host's rate. */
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
    sb_ct1345_mixer_reset(dev->sb);
    sb_dsp_irq_attach(&dev->sb->dsp, ds1_sb_irq_update, dev);
    fm_driver_get_cs(FM_YMF289B, &dev->sb->opl);
    dev->sb->opl_mixer = dev;
    dev->sb->opl_mix   = ds1_filter_opl;

    dev->mpu = calloc(1, sizeof(mpu_t));
    mpu401_init(dev->mpu, 0, -1, M_UART, device_get_config_int("receive_input"));
    mpu401_irq_attach(dev->mpu, ds1_mpu_irq_update, ds1_mpu_irq_pending, dev);

    dev->gameport = gameport_add(&gameport_pnp_1io_device);

    dev->src_snd = sound_source_add_stream(I_NORMAL, ds1_get_buffer, dev);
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
        .flags         = DEVICE_PCI,                         \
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
