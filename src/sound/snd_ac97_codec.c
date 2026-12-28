/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          AC'97 audio codec emulation.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2021-2025 RichardG.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H

#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/snd_ac97.h>
#include <beige/sound.h>
#include <beige/plat_fallthrough.h>
#include <beige/plat_unused.h>

static int ac97_stac9708_slot_pair(const ac97_codec_t *dev, uint8_t reg);
static int ac97_stac9721_slot_pair(const ac97_codec_t *dev, uint8_t reg);
static int ac97_stac9758_slot_pair(const ac97_codec_t *dev, uint8_t reg);

static const struct {
    const device_t *device;

    /* Definitions for *_flags and vendor_regs in snd_ac97.h */
    uint32_t min_rate;
    uint32_t max_rate;
    uint32_t misc_flags;
    uint16_t reset_flags;
    uint16_t extid_flags;
    uint8_t  pcsr_mask;  /* register 26 bits [15:8] */
    uint8_t  eascr_mask; /* register 2A bits [14:11] */
    uint8_t  modem_flags;
    uint16_t gpi_mask; /* modem GPIO input-capable bits */
    uint16_t gpo_mask; /* modem GPIO output-capable bits */

    const ac97_vendor_reg_t *vendor_regs;

    int (*slot_pair)(const ac97_codec_t *dev, uint8_t reg); /* DAC slot pair by volume register, see ac97_codec_getslots */
} ac97_codecs[] = {
  // clang-format off
    {
        /* AC'97 1.03 predecessor of the AD1881: no extended audio ID; the
           sample rates come from the generators at 78h/7Ah, selected by 76h. */
        .device      = &ad1819_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = (1 << AC97_3D_SHIFT),
        .pcsr_mask   = 0xbf,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x74, 0x0000, 0xff07}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    {
        .device      = &ad1881_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = AC97_HPOUT | (1 << AC97_3D_SHIFT), /* Beige: 0410h with no register 04h: the SoundMAX driver's check of an AD1881(A) */
        .extid_flags = AC97_VRA,
        .pcsr_mask   = 0xbf,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x74, 0x0000, 0xff07}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    /* Beige: the later SoundMAX codecs, from Analog Devices' data sheets (AD1881A 2000, AD1885 2000,
       AD1886A 2001, AD1980 2002, AD1981A 2002, AD1981B 2003). Where a sheet's register map and its
       register description disagree, the description wins. The AD198x's jack sense pins are the
       codec's "jacks" option, and 72h's JSMT mutes outputs by its data sheet's table; their EQ
       keeps its coefficients (60h/62h), but the filter is not applied (the sheets give neither
       the biquad's form nor its fixed-point scale); MSPLT (76h bit 13) splits the mutes. The
       pins change at run time (ac97_codec_set_jacks(), the "ac97" command), with the JS timers
       and interrupt status (ac97_codec_jack_eval()); the AD1980's down-mix and spread follow
       76h and the pins (ac97_codec_ad_downmix(), ac97_codec_ad_spread()). */
    {
        .device      = &ad1881a_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = AC97_HPOUT | (1 << AC97_3D_SHIFT), /* 0410h, though 04h is reserved (reads 0000h) */
        .extid_flags = AC97_VRA,
        .pcsr_mask   = 0xbf,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x74, 0x0000, 0xff07}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    {
        .device      = &ad1885_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_AUXOUT | AC97_AUXOUT_6B | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = AC97_HPOUT | (1 << AC97_3D_SHIFT),
        .extid_flags = AC97_VRA,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x72, 0x0000, 0xfff0}, {0, 0x74, 0x7000, 0xf200}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    /* Beige: AD1887 (data sheet rev. 0, 2001): a headphone-only codec. It has no Master Volume
       (02h reads 0000h, writes do nothing): its one output is the headphone amplifier at 04h, 6-bit,
       +6 dB to -88.5 dB. No mono out, PC beep, phone, video or aux in; 26h has PR6 (headphone).
       28h reads 0001h (the register map's 0005h would claim S/PDIF, which it has not). */
    {
        .device      = &ad1887_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_NO_MASTER | AC97_AUXOUT | AC97_AUXOUT_6B | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = AC97_HPOUT,
        .extid_flags = AC97_VRA,
        .pcsr_mask   = 0x7f,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x74, 0x7000, 0xf000}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    {
        .device      = &ad1886a_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_AUXOUT | AC97_AUXOUT_6B | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = AC97_HPOUT | (1 << AC97_3D_SHIFT),
        .extid_flags = AC97_VRA | AC97_SPDIF,
        .pcsr_mask   = 0x7f,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x72, 0x0000, 0xf770}, {0, 0x74, 0x7000, 0xf200}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    {
        .device      = &ad1980_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        /* 02h/04h/06h/36h/38h: 5 bits, D5/D13 saturating (what the 5-bit clamp does) */
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PHONE | AC97_AUXIN | AC97_MS | AC97_LPBK | AC97_DSA | AC97_AD_JACK | AC97_AD_6CH | AC97_AD_LODIS,
        .reset_flags = AC97_HPOUT | AC97_DAC_20B,
        .extid_flags = AC97_VRA | AC97_DRA | AC97_SPDIF | AC97_CDAC | AC97_SDAC | AC97_LDAC | AC97_AMAP | AC97_REV_2_2,
        .pcsr_mask   = 0xff,
        .eascr_mask  = 0x07,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x60, 0x8080, 0x80ff}, {0, 0x62, 0x0000, 0xffff}, {0, 0x72, 0x0000, 0xfff3}, {0, 0x74, 0x1001, 0xfd77}, {0, 0x76, 0x0000, 0xffff}, {0}}
    },
    {
        .device      = &ad1981a_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PHONE | AC97_AUXIN | AC97_LPBK | AC97_DSA | AC97_AD_JACK,
        .reset_flags = AC97_HPOUT | AC97_DAC_20B,
        .extid_flags = AC97_VRA | AC97_SPDIF | AC97_AMAP | AC97_REV_2_2,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x60, 0x8080, 0xc0ff}, {0, 0x62, 0x0000, 0xffff}, {0, 0x64, 0x8000, 0x8f8f}, {0, 0x72, 0x0000, 0x1ff3}, {0, 0x74, 0x7001, 0xf117}, {0, 0x76, 0x0000, 0xaa4f}, {0}}
    },
    {
        .device      = &ad1981b_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PHONE | AC97_AUXIN | AC97_MS | AC97_LPBK | AC97_DSA | AC97_AD_JACK | AC97_AD_LODIS,
        .reset_flags = AC97_HPOUT | AC97_DAC_20B,
        .extid_flags = AC97_VRA | AC97_SPDIF | AC97_AMAP | AC97_REV_2_2,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x60, 0x8080, 0xc0ff}, {0, 0x62, 0x0000, 0xffff}, {0, 0x64, 0x8000, 0x8f8f}, {0, 0x72, 0x0000, 0x1ff3}, {0, 0x74, 0x7001, 0xf117}, {0, 0x76, 0x0000, 0xbacf}, {0}}
    },
    {
        .device      = &ak4540_device,
        .misc_flags  = AC97_AUDIO | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK | AC97_AKM_RESET,
        .pcsr_mask   = 0x1f
    },
    {
        .device      = &alc100_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK,
        .reset_flags = (22 << AC97_3D_SHIFT),
        .extid_flags = AC97_AMAP,
        .pcsr_mask   = 0xbf,
        /* Beige: MX72, extension control 2: bias currents and references, 1199h (ALC100 data sheet 1.1) */
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x72, 0x1199, 0x3cff}, {0}}
    },
    {
        .device      = &cs4297_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_AUXOUT | AC97_AUXOUT_6B | AC97_MONOOUT | AC97_MONOOUT_6B | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_HPOUT | AC97_DAC_18B | AC97_ADC_18B,
        .pcsr_mask   = 0x7f,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5a, 0x0301, 0x0000}, {0}}
    },
    {
        .device      = &cs4297a_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_HPOUT | AC97_DAC_20B | AC97_ADC_18B | (6 << AC97_3D_SHIFT),
        .extid_flags = AC97_AMAP,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5e, 0x0000, 0x01b0}, {0, 0x60, 0x0023, 0x0001}, {0, 0x68, 0x0000, 0xdfff}, {0}}
    },
    {
        .device      = &ice1232_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_HPOUT | AC97_DAC_18B | AC97_ADC_18B | (27 << AC97_3D_SHIFT),
        .extid_flags = AC97_VRA | AC97_AMAP,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5a, 0x0021, 0x00fd}, {0}}
    },
    {
        .device      = &stac9708_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = (26 << AC97_3D_SHIFT) | AC97_DAC_18B | AC97_ADC_18B,
        .extid_flags = AC97_SDAC,
        .pcsr_mask   = 0xff,
        .eascr_mask  = 0x02,
        /* 0x72 reads 0x8000 on a real SQ2500's STAC9708. The Aureal driver checks it: with
           bit 15 clear it applies its "LA4 rear inversion" workaround (writes 0x0007 here and
           negates the Vortex EQ, so front and rear leave the chip in opposite polarity). */
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x6c, 0x0000, 0x0003}, {0, 0x6e, 0x0000, 0x000f}, {0, 0x72, 0x8000, 0x0007}, {0, 0x74, 0x0000, 0x0003}, {0}},
        .slot_pair   = ac97_stac9708_slot_pair
    },
    {
        .device      = &stac9721_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = (26 << AC97_3D_SHIFT) | AC97_DAC_18B | AC97_ADC_18B,
        .extid_flags = AC97_AMAP,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x6c, 0x0000, 0x0000}, {0, 0x6e, 0x0000, 0x0003}, {0, 0x70, 0x0000, 0xffff}, {0, 0x72, 0x0000, 0x0006}, {0, 0x74, 0x0000, 0x0003}, {0, 0x76, 0x0000, 0xffff}, {0, 0x78, 0x0000, 0x3802}, {0}},
        .slot_pair   = ac97_stac9721_slot_pair
    },
    {
        .device      = &stac9758_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_AUXOUT | AC97_AUXOUT_6B | AC97_MONOOUT | AC97_MONOOUT_6B | AC97_PCBEEP | AC97_PCBEEP_GEN | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_DSA | AC97_LFE_6B | AC97_CENTER_6B | AC97_SURR_6B,
        .reset_flags = (26 << AC97_3D_SHIFT) | AC97_HPOUT | AC97_DAC_20B | AC97_ADC_20B,
        .extid_flags = AC97_VRA | AC97_DRA | AC97_SPDIF | AC97_CDAC | AC97_SDAC | AC97_LDAC | AC97_AMAP | AC97_REV_2_3,
        .pcsr_mask   = 0xff,
        .eascr_mask  = 0x07,
        /* Defaults from the datasheet. 0x04 is the DAC-A (front) volume and 0x14 the DAC-B
           (surround) to mixer volume; despite a passing mention in the datasheet, 0x74 is
           the EAPD access register, not the STAC9708/9721 multi-channel slot mapping. */
        .vendor_regs = (const ac97_vendor_reg_t[]) {
            {0, 0x64, 0xd794, 0xfffe}, /* Universal Jacks output select */
            {0, 0x66, 0x0201, 0x0707}, /* Universal Jacks input select */
            {0, 0x68, 0x2001, 0xffff}, /* I/O misc */
            {0, 0x6a, 0x0000, 0x000e}, /* digital audio control */
            {0, 0x6c, 0x0000, 0x0000}, /* revision code */
            {0, 0x6e, 0x1000, 0xffff}, /* analog special */
            {0, 0x72, 0x0000, 0xf7ff}, /* various functions */
            {0, 0x74, 0x0800, 0x8803}, /* EAPD access */
            {0, 0x76, 0x0000, 0x0003}, /* analog misc */
            {0, 0x78, 0x0000, 0xf003}, /* ADAT and HPF bypass */
            {1, 0x60, 0x1800, 0x0000}, /* codec class/revision */
            {1, 0x62, 0xffff, 0xffff}, /* PCI subsystem vendor ID */
            {1, 0x64, 0xffff, 0xffff}, /* PCI subsystem ID */
            {1, 0x66, 0x0000, 0x001f}, /* function select */
            {1, 0x68, 0x0010, 0xfff1}, /* function information */
            {1, 0x6a, 0x0000, 0x0000}, /* sense details */
            {1, 0x6c, 0x3760, 0xfff0}, /* DAC slot mapping */
            {1, 0x6e, 0x3000, 0xf001}, /* ADC slot mapping */
            {0}
        },
        .slot_pair   = ac97_stac9758_slot_pair
    },
    {
        .device      = &tr28023_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_MONOOUT | AC97_MONOOUT_6B | AC97_PCBEEP | AC97_PHONE | AC97_POP | AC97_MS | AC97_LPBK,
        .pcsr_mask   = 0x3f
    },
    {
        .device      = &w83971d_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_MONOOUT | AC97_MONOOUT_6B | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = (27 << AC97_3D_SHIFT),
        .pcsr_mask   = 0x3f
    },
    {
        .device      = &wm9701a_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_DAC_18B | AC97_ADC_18B,
        .pcsr_mask   = 0x3f
    },
    /* Beige: Yamaha YMF743 and YMF753 (data sheets 2000-12-18 and 2001-03-06; the latter is filed as
       "YMF743 v2.2" in Specs). Both run at 48 kHz only (no VRA). 00h reads 0040h: no tone or 3D bits,
       so 08h and 22h (which they have) stay unwritable here. 02h/06h saturate D5 as a 5-bit clamp. */
    {
        .device      = &ymf743_device,
        .misc_flags  = AC97_AUDIO | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_DAC_18B,
        .extid_flags = AC97_AMAP,
        .pcsr_mask   = 0xbf,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x62, 0x0224, 0x000c}, {0, 0x64, 0x8848, 0x9f9f}, {0, 0x66, 0x0000, 0xffff}, {0, 0x68, 0x0c00, 0x0c00}, {0}}
    },
    {
        .device      = &ymf753_device,
        .misc_flags  = AC97_AUDIO | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_DAC_18B,
        .extid_flags = AC97_SPDIF | AC97_AMAP | AC97_REV_2_2,
        .pcsr_mask   = 0xbf,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x62, 0x0224, 0x000c}, {0, 0x64, 0x8808, 0x9f9f}, {0, 0x66, 0x0040, 0x002f}, {0, 0x68, 0x0c00, 0x0c00}, {0}}
    },
#ifdef USE_SOFTMODEM
    {
        .device      = &si3036_device,
        .misc_flags  = AC97_MODEM | AC97_GAIN_3B,
        .min_rate    = 7200,
        .max_rate    = 13714,
        .modem_flags = AC97_LIN1 | AC97_LIN2,
        .gpi_mask    = 0xe83a,
        .gpo_mask    = 0xfc3f,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5a, 0x0142, 0x0000}, {0, 0x5c, 0xf010, 0xfefd}, {0, 0x5e, 0x004c, 0x0000}, {0, 0x62, 0x0000, 0x01f8}, {0, 0x64, 0x0080, 0x0000}, {0}}
    }
#endif
  // clang-format on
};

#ifdef ENABLE_AC97_CODEC_LOG
int ac97_codec_do_log = ENABLE_AC97_CODEC_LOG;

static void
ac97_codec_log(const char *fmt, ...)
{
    va_list ap;

    if (ac97_codec_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ac97_codec_log(fmt, ...)
#endif

/* Beige: AC'97 volume and gain controls step 1.5 dB (master 0 to
   -94.5 dB, the 5-bit gains +12 to -34.5 dB with 08h at 0 dB), not 2 dB as
   the AK4531 of the ES1370 does: 32767 * 10^((n - 63) * 1.5 / 20), index 63
   being 0 dB. With 2 dB steps a master at 14h came out -40 dB, not -30. */
static const int32_t codec_attn[] = {
    // clang-format off
        1,     1,     1,     1,     1,     1,     2,     2,     2,     3,     3,     4,     5,     6,     7,     8,
       10,    12,    14,    16,    20,    23,    28,    33,    39,    46,    55,    65,    78,    92,   110,   130,
      155,   184,   219,   260,   309,   368,   437,   519,   617,   734,   872,  1036,  1232,  1464,  1740,  2067,
     2457,  2920,  3471,  4125,  4903,  5827,  6925,  8231,  9782, 11626, 13818, 16422, 19518, 23197, 27570, 32767,
    38944, 46285, 55009, 65379, 77703, 92350, 109758, 130448
    // clang-format on
};

/* Beige: AD198x jack sense mute tables, indexed by JSMT[2:0] (72h bits 12:10),
   JS1 and JS0: the outputs forced to mute (FMUTE). Reserved rows mute nothing.
   AD1981A Table I and AD1981B Table VIII are the same; AD1980 Table IX. */
#define AD_FM_HP   0x01
#define AD_FM_LINE 0x02
#define AD_FM_MONO 0x04
#define AD_FM_CLFE 0x08
static const uint8_t ad1981_jack_fmute[32] = {
    // clang-format off
    0, 0, 0, 0,
    AD_FM_HP | AD_FM_LINE, AD_FM_HP,              AD_FM_LINE,              AD_FM_LINE,
    AD_FM_HP | AD_FM_LINE, AD_FM_HP,              AD_FM_LINE | AD_FM_MONO, AD_FM_LINE | AD_FM_MONO,
    0, 0, 0, 0,
    AD_FM_HP | AD_FM_LINE, AD_FM_HP | AD_FM_MONO, AD_FM_LINE,              AD_FM_MONO,
    AD_FM_HP | AD_FM_LINE, AD_FM_HP | AD_FM_MONO, AD_FM_LINE,              AD_FM_LINE | AD_FM_MONO,
    AD_FM_HP | AD_FM_LINE, AD_FM_HP | AD_FM_MONO, AD_FM_LINE | AD_FM_MONO, AD_FM_LINE | AD_FM_MONO,
    0, 0, 0, 0
    // clang-format on
};
static const uint8_t ad1980_jack_fmute[32] = {
    // clang-format off
    0, 0, 0, 0,
    AD_FM_LINE | AD_FM_CLFE,            AD_FM_LINE | AD_FM_CLFE,                         0,                                    0,
    AD_FM_HP | AD_FM_CLFE,              AD_FM_HP | AD_FM_CLFE,                           AD_FM_MONO,                           AD_FM_MONO,
    0, 0, 0, 0,
    AD_FM_LINE | AD_FM_CLFE,            AD_FM_MONO,                                      AD_FM_LINE | AD_FM_CLFE | AD_FM_MONO, AD_FM_LINE | AD_FM_CLFE | AD_FM_MONO,
    AD_FM_HP | AD_FM_LINE | AD_FM_CLFE, AD_FM_HP | AD_FM_LINE | AD_FM_CLFE | AD_FM_MONO, AD_FM_MONO,                           AD_FM_MONO,
    0, 0, 0, 0,
    0, 0, 0, 0
    // clang-format on
};

ac97_codec_t **ac97_codec             = NULL;
int            ac97_codec_count       = 0;
int            ac97_codec_id          = 0;

void (*ac97_codec_update)(void *priv) = NULL;
void  *ac97_codec_update_priv         = NULL;

/* Beige: a codec and the AD198x's JS0/JS1 timers. */
typedef struct ac97_codec_priv_t {
    ac97_codec_t codec; /* first: the controllers hold an ac97_codec_t * */
    pc_timer_t   js_timer[2];
} ac97_codec_priv_t;

/* Beige: the AD198x codecs, for the "ac97" command. */
#define AD_JACK_CODECS 4
static ac97_codec_t *ad_jack_codecs[AD_JACK_CODECS];

static void ac97_codec_reset_ex(ac97_codec_t *dev, uint8_t flags);

/* Beige: AD198x jack sense (72h; AD1980 p. 24, AD1981A p. 18, AD1981B p. 23). A
   pin is recognized at once or, with its JSxTMR, once it has been high for 278 ms
   (250 ms on the AD1981A); a pin going low is taken at once (the sheets time only
   the high level). In interrupt mode (JSxMD) a recognized change, either way, sets
   JSxINT (inferred: the sheets say only that the pin "has generated an
   interrupt"). The interrupt, JS0INT | JS1INT, goes out in slot 12 bit 0 or as
   slot 6's valid bit (INTS, 74h bit 4); no AC'97 controller here reads either, so
   software sees it by reading 72h. The recognized state drives the mutes, down-mix
   and spread in either mode (the sheets give no other use of the mode). */
static void
ac97_codec_jack_recognize(ac97_codec_t *dev, int pin, int state)
{
    const uint8_t bit = 1 << pin;
    const int     irq = !!(dev->regs[0x72 >> 1] & 0x0003);

    if (!!(dev->jacks & bit) == !!state)
        return;

    dev->jacks = (dev->jacks & ~bit) | (state ? bit : 0);
    ac97_codec_log("AC97 Codec %d: JS%d %s\n", dev->codec_id, pin, state ? "high" : "low");

    if (dev->regs[0x72 >> 1] & (0x0010 << pin)) /* JSxMD */
        dev->regs[0x72 >> 1] |= bit;            /* JSxINT */
    if (!irq && (dev->regs[0x72 >> 1] & 0x0003))
        ac97_codec_log("AC97 Codec %d: JS interrupt (%s)\n", dev->codec_id,
                       (dev->regs[0x74 >> 1] & 0x0010) ? "slot 6 valid" : "slot 12 bit 0");

    if (dev->update)
        dev->update(dev->update_priv);
}

static void
ac97_codec_jack_eval(ac97_codec_t *dev, int pin)
{
    ac97_codec_priv_t *priv = (ac97_codec_priv_t *) dev;
    const uint8_t      bit  = 1 << pin;

    if (!(dev->jack_pins & bit) || (dev->jacks & bit) || !(dev->regs[0x72 >> 1] & (0x0040 << pin))) {
        timer_disable(&priv->js_timer[pin]);
        ac97_codec_jack_recognize(dev, pin, dev->jack_pins & bit);
    } else if (!timer_is_enabled(&priv->js_timer[pin]))
        timer_set_delay_u64(&priv->js_timer[pin],
                            ((ac97_codecs[dev->model].device == &ad1981a_device) ? 250000ULL : 278000ULL) * TIMER_USEC);
}

static void
ac97_codec_js0_timer(void *priv)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;

    ac97_codec_jack_recognize(dev, 0, dev->jack_pins & 0x01);
}

static void
ac97_codec_js1_timer(void *priv)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;

    ac97_codec_jack_recognize(dev, 1, dev->jack_pins & 0x02);
}

void
ac97_codec_set_jacks(ac97_codec_t *dev, uint8_t pins)
{
    if (!(ac97_codecs[dev->model].misc_flags & AC97_AD_JACK))
        return;

    dev->jack_pins = pins & 0x03;
    ac97_codec_jack_eval(dev, 0);
    ac97_codec_jack_eval(dev, 1);
}

/* Beige: AD1980 down-mix (76h DMIX[1:0], p. 28; 72h JS0DMX/JS1DMX): 0 off, 1
   6-to-4 (centre and LFE summed into the mixer's left and right), 2 6-to-2 (the
   surround channels too). DMIX1 forces it; else JS0DMX with JS0 high or JS1DMX
   with JS1 high starts it (JS1DMX's text in the sheet repeats JSSPRD's: taken as
   JS0DMX's for JS1). No AC'97 controller here sends centre, LFE or surround
   samples, so there is nothing to mix into the front: it is state only. */
static int
ac97_codec_ad_downmix(const ac97_codec_t *dev)
{
    if (!(ac97_codecs[dev->model].misc_flags & AC97_AD_6CH))
        return 0;

    const uint16_t js   = dev->regs[0x72 >> 1];
    const uint16_t misc = dev->regs[0x76 >> 1];

    if (!(misc & 0x0200) && !((js & 0x2000) && (dev->jacks & 0x01)) && !((js & 0x4000) && (dev->jacks & 0x02)))
        return 0;

    return (misc & 0x0100) ? 2 : 1;
}

/* Beige: AD1980 spread (76h SPRD, p. 27; 72h JSSPRD with both jacks in): the
   centre/LFE outputs play MONO_OUT, and the selectors are forced to LOSEL = 0 and
   HPSEL = 1, so Line_out and SURR/HP_OUT both play the mixer. */
static int
ac97_codec_ad_spread(const ac97_codec_t *dev)
{
    if (!(ac97_codecs[dev->model].misc_flags & AC97_AD_6CH))
        return 0;

    return (dev->regs[0x76 >> 1] & 0x0080) || ((dev->regs[0x72 >> 1] & 0x8000) && ((dev->jacks & 0x03) == 0x03));
}

/* Beige: AD198x MSPLT (76h bit 13): bit 7 of these registers becomes a right
   channel mute of its own and bit 15 mutes the left only; without it bit 7
   reads 0 and does nothing. */
static int
ac97_codec_split_reg(const ac97_codec_t *dev, uint8_t reg)
{
    if (!(ac97_codecs[dev->model].misc_flags & AC97_AD_JACK))
        return 0;
    switch (reg) {
        case 0x02:
        case 0x04:
        case 0x10:
        case 0x12:
        case 0x16:
        case 0x18:
        case 0x1c:
        case 0x64: /* AD1981A/B Mixer ADC Volume */
            return 1;
        default:
            return 0;
    }
}

static int
ac97_codec_msplt(const ac97_codec_t *dev, uint8_t reg)
{
    return ac97_codec_split_reg(dev, reg) && (dev->regs[0x76 >> 1] & 0x2000);
}

/* Beige: the outputs the AD198x's jack sense forces to mute (AD_FM_*). */
static uint8_t
ac97_codec_jack_fmute(const ac97_codec_t *dev)
{
    if (!(ac97_codecs[dev->model].misc_flags & AC97_AD_JACK))
        return 0;
    const uint8_t idx = ((dev->regs[0x72 >> 1] >> 8) & 0x1c) | (dev->jacks & 0x03);
    return (ac97_codecs[dev->model].misc_flags & AC97_AD_6CH) ? ad1980_jack_fmute[idx] : ad1981_jack_fmute[idx];
}

/* Beige: frame f of a poll's block as the ADC inputs (see AC97_IN_*), from
   the host's input handed to put_buffer and the emulated line/CD. */
void
ac97_codec_record_input(int16_t *dst, const int16_t *host, int f)
{
    const int16_t *eline = sound_in_get_ain(SOUND_AIN_LINE);
    const int16_t *ecd   = sound_in_get_ain(SOUND_AIN_CD);

    for (int ch = 0; ch < 2; ch++) {
        const int c = f * 2 + ch;

        dst[AC97_IN_HOST + ch] = host[c];
        dst[AC97_IN_LINE + ch] = eline ? eline[c] : host[c];
        dst[AC97_IN_CD + ch]   = ecd ? ecd[c] : 0;
    }
}

static double
ac97_codec_record_vol(ac97_codec_t *dev, uint8_t reg, int right)
{
    int l;
    int r;

    ac97_codec_getattn(dev, reg, &l, &r);
    return (double) (right ? r : l) / 32767.0;
}

/* Beige: the microphone: the host's input mixed to mono, with the 20 dB
   boost of 0Eh bit 6. */
static double
ac97_codec_record_micval(ac97_codec_t *dev, const int *in)
{
    const double mic = (double) ((in[AC97_IN_HOST] + in[AC97_IN_HOST + 1]) / 2);

    return (dev->regs[0x0e >> 1] & 0x0040) ? (mic * 10.0) : mic;
}

/* Beige: the codec's stereo mix on one side: Line In, CD and Mic at their
   volumes, and the PCM out the controller passes (already at the PCM volume). */
static double
ac97_codec_record_mix(ac97_codec_t *dev, int right, const int *in, const int *pcm)
{
    double v = in[AC97_IN_LINE + right] * ac97_codec_record_vol(dev, 0x10, right);

    v += in[AC97_IN_CD + right] * ac97_codec_record_vol(dev, 0x12, right);
    v += ac97_codec_record_micval(dev, in) * ac97_codec_record_vol(dev, 0x0e, 1);
    if (pcm)
        v += pcm[right];
    return v;
}

/* Beige: what the record select (1Ah) puts on one ADC side. Video, aux and
   phone have nothing cabled to them. */
static double
ac97_codec_record_source(ac97_codec_t *dev, int sel, int right, const int *in, const int *pcm)
{
    switch (sel & 7) {
        case 0: /* Mic */
            return ac97_codec_record_micval(dev, in);
        case 1: /* CD */
            return in[AC97_IN_CD + right];
        case 4: /* Line In */
            return in[AC97_IN_LINE + right];
        case 5: /* Stereo Mix */
            return ac97_codec_record_mix(dev, right, in, pcm);
        case 6: /* Mono Mix */
            return (ac97_codec_record_mix(dev, 0, in, pcm) + ac97_codec_record_mix(dev, 1, in, pcm)) / 2.0;
        default:
            return 0.0;
    }
}

static int
ac97_codec_record_clamp(double v)
{
    return (v > 32767.0) ? 32767 : ((v < -32768.0) ? -32768 : (int) v);
}

/* Beige: one ADC frame as the codec makes it (86Box PR 9386's model): record
   select 1Ah, record gain 1Ch (mute, 0 to +22.5 dB in 1.5 dB steps), ADC
   powerdown (26h PR0) silent. pcm: the PCM out at its volume, or NULL. */
void
ac97_codec_record_frame(ac97_codec_t *dev, const int *in, const int *pcm, int *l, int *r)
{
    uint16_t sel;
    uint16_t gain;

    if ((dev == NULL) || (dev->regs[0x26 >> 1] & 0x0100) || (dev->regs[0x1c >> 1] & 0x8000)) {
        *l = *r = 0;
        return;
    }
    sel  = dev->regs[0x1a >> 1];
    gain = dev->regs[0x1c >> 1];
    *l   = ac97_codec_record_clamp(ac97_codec_record_source(dev, sel >> 8, 0, in, pcm) * pow(10.0, (((gain >> 8) & 0x0f) * 1.5) / 20.0));
    *r   = ac97_codec_record_clamp(ac97_codec_record_source(dev, sel, 1, in, pcm) * pow(10.0, ((gain & 0x0f) * 1.5) / 20.0));
}

/* Beige: the mic ADC (slot 6), whatever the record select says. */
int
ac97_codec_record_mic(ac97_codec_t *dev, const int *in)
{
    if ((dev == NULL) || (dev->regs[0x26 >> 1] & 0x0100))
        return 0;
    return ac97_codec_record_clamp(ac97_codec_record_micval(dev, in));
}

/* Beige: BEIGE_AC97_LOG=1 in the environment logs the guest's codec register
   reads and writes (to beige.log), for drivers' mixer problems. */
static int
ac97_codec_trace(void)
{
    static int trace = -1;

    if (trace < 0)
        trace = (getenv("BEIGE_AC97_LOG") != NULL) && (atoi(getenv("BEIGE_AC97_LOG")) > 0);
    return trace;
}

uint16_t
ac97_codec_readw(ac97_codec_t *dev, uint8_t reg)
{
    /* Redirect a read from extended pages 1+ to the right array. */
    reg &= 0x7e;
    uint16_t ret = dev->regs[0x24 >> 1] & 0x000f;
    if ((ret > 0) && (reg >= 0x60) && (reg < 0x6f)) { /* Extended */
        ret = (ret <= dev->vendor_reg_page_max) ? dev->vendor_reg_pages[(ret << 3) | ((reg & 0x0e) >> 1)] : 0;
    } else if (reg == 0x54) { /* GPIO Status */
        ret  = dev->gpo & ~dev->regs[0x4c >> 1]; /* outputs */
        ret |= dev->gpi & dev->regs[0x4c >> 1] & ~dev->regs[0x50 >> 1]; /* non-sticky inputs */
        ret |= dev->regs[reg >> 1] & dev->regs[0x4c >> 1] & dev->regs[0x50 >> 1]; /* sticky inputs */
    } else {
        ret = dev->regs[reg >> 1];

        if (ac97_codecs[dev->model].misc_flags & AC97_AD_JACK) {
            if (reg == 0x72) /* JS1ST/JS0ST: the pins */
                ret = (ret & ~0x000c) | ((dev->jacks & 0x03) << 2);
            else if (reg == 0x62) /* EQ data: the coefficient BCA and CHS point at */
                ret = dev->eq[(dev->regs[0x60 >> 1] >> 6) & 1][dev->regs[0x60 >> 1] & 0x3f];
            else if (ac97_codec_split_reg(dev, reg) && !ac97_codec_msplt(dev, reg))
                ret &= ~0x0080;
        }
    }

    ac97_codec_log("AC97 Codec %d: readw(%02X) = %04X\n", dev->codec_id, reg, ret);
    if (ac97_codec_trace())
        pclog("AC97 Codec %d: readw(%02X) = %04X\n", dev->codec_id, reg, ret);

    return ret;
}

void
ac97_codec_writew(ac97_codec_t *dev, uint8_t reg, uint16_t val)
{
    ac97_codec_log("AC97 Codec %d: writew(%02X, %04X)\n", dev->codec_id, reg, val);
    if (ac97_codec_trace())
        pclog("AC97 Codec %d: writew(%02X, %04X)\n", dev->codec_id, reg, val);

    reg &= 0x7e;
    uint16_t       i    = 0;
    uint16_t       prev = dev->regs[reg >> 1];
    const uint16_t wval = val;
    int            j;

    /* Initial filtering by codec type. */
    if (!(ac97_codecs[dev->model].misc_flags & AC97_AUDIO) && (reg <= 0x3a))
        return;
    if (!(ac97_codecs[dev->model].misc_flags & AC97_MODEM) && (reg >= 0x3c) && (reg <= 0x58))
        return;

    switch (reg) {
        case 0x00: /* Reset / ID code */
            /* Beige: the AK4540 ignores a write of 0000h, and its register reset keeps the
               powerdown register (26h) as it was (AK4540 data sheet, "Reset Register"). */
            if (ac97_codecs[dev->model].misc_flags & AC97_AKM_RESET) {
                if (val == 0x0000)
                    return;
                const uint16_t pcsr = dev->regs[0x26 >> 1];
                ac97_codec_reset_ex(dev, AC97_AUDIO);
                dev->regs[0x26 >> 1] = pcsr;
                return;
            }
            ac97_codec_reset_ex(dev, AC97_AUDIO);
            return;

        case 0x02: /* Master Volume */
            if (ac97_codecs[dev->model].misc_flags & AC97_NO_MASTER)
                return;
            val &= 0xbf3f;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_MASTER_6B)) {
clamp_5b:
                if (val & 0x2000)
                    val = (val & ~0x2000) | 0x1f00;
clamp_5b_r:
                if (val & 0x0020)
                    val = (val & ~0x0020) | 0x001f;
            }
            break;

        case 0x04: /* Aux Out Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_AUXOUT))
                return;
            val &= 0xbf3f;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_AUXOUT_6B))
                goto clamp_5b;
            break;

        case 0x06: /* Mono Out Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_MONOOUT))
                return;
            val &= 0x803f;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_MONOOUT_6B))
                goto clamp_5b_r;
            break;

        case 0x08: /* Master Tone Control */
            if (!(ac97_codecs[dev->model].reset_flags & AC97_TONECTL))
                return;
            val &= 0x0f0f;
            break;

        case 0x0a: /* PC Beep Volume */
            if (ac97_codecs[dev->model].misc_flags & AC97_PCBEEP)
                i |= 0x801e;
            if (ac97_codecs[dev->model].misc_flags & AC97_PCBEEP_GEN)
                i |= 0x1fe0;
            val &= i;
            break;

        case 0x0c: /* Phone Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_PHONE))
                return;
            val &= 0x801f;
            break;

        case 0x0e: /* Mic Volume */
            val &= 0x805f;
            break;

        case 0x10: /* Line In Volume */
        case 0x12: /* CD Volume */
        case 0x18: /* PCM Out Volume */
line_gain:
            val &= 0x9f1f;
            break;

        case 0x14: /* Video Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_VIDEO))
                return;
            goto line_gain;

        case 0x16: /* Aux In Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_AUXIN))
                return;
            goto line_gain;

        case 0x1a: /* Record Select Control */
            val &= 0x0707;
            break;

        case 0x1c: /* Record Gain */
            val &= (ac97_codecs[dev->model].misc_flags & AC97_GAIN_3B) ? 0x8e0e : 0x8f0f;
            break;

        case 0x1e: /* Record Gain Mic */
            if (!(ac97_codecs[dev->model].reset_flags & AC97_MICPCM))
                return;
            val &= (ac97_codecs[dev->model].misc_flags & AC97_GAIN_3B) ? 0x800e : 0x800f;
            break;

        case 0x20: /* General Purpose */
            i = AC97_MIX | (ac97_codecs[dev->model].misc_flags & (AC97_POP | AC97_MS | AC97_LPBK));
            if (ac97_codecs[dev->model].reset_flags >> AC97_3D_SHIFT)
                i |= AC97_3D;
            if (ac97_codecs[dev->model].reset_flags & AC97_SIMSTEREO)
                i |= AC97_ST;
            if (ac97_codecs[dev->model].reset_flags & AC97_LOUDNESS)
                i |= AC97_LD;
            if (ac97_codecs[dev->model].extid_flags & AC97_DRA)
                i |= AC97_DRSS_MASK;
            val &= i;
            break;

        case 0x22:      /* 3D Control */
            switch (ac97_codecs[dev->model].reset_flags >> AC97_3D_SHIFT) {
                case 1:  /* Analog Devices */
                case 6:  /* Crystal */
                case 27: /* Winbond */
                    val &= 0x000f;
                    break;

                case 22: /* Avance Logic / Realtek */
                    val &= 0x0003;
                    break;

                case 26: /* SigmaTel */
                    i = 0x0003;
                    if (ac97_codecs[dev->model].extid_flags & AC97_SDAC)
                        i |= 0x000c;
                    val &= i;
                    break;

                default:
                    return;
            }
            break;

        case 0x24: /* Audio Interrupt and Paging Mechanism */
            if ((ac97_codecs[dev->model].extid_flags & AC97_REV_MASK) < AC97_REV_2_3)
                return;
            val &= 0x000f;
            break;

        case 0x26: /* Powerdown Control/Status */
            i   = ac97_codecs[dev->model].pcsr_mask << 8;
            val = (val & i) | (prev & ~i);

            /* Update status bits to reflect powerdowns. */
            val = (val & ~0x300f) | (~(val >> 8) & 0x000f); /* also clear write-only PR4 and PR5 */
            if (val & 0x0800) /* PR3 clears both ANL and REF */
                val &= ~0x0004;
            break;

        case 0x28: /* Extended Audio ID */
            if (ac97_codecs[dev->model].misc_flags & AC97_DSA)
                i |= 0x0030;
            val = (val & i) | (prev & ~i);
            break;

        case 0x2a: /* Extended Audio Status/Control */
            i = ac97_codecs[dev->model].extid_flags & (AC97_VRA | AC97_DRA | AC97_SPDIF | AC97_VRM);
            if (ac97_codecs[dev->model].extid_flags & AC97_SPDIF)
                i |= AC97_SPSA_MASK << AC97_SPSA_SHIFT;
            i |= (ac97_codecs[dev->model].eascr_mask << 11) & 0x7800;
            val = (val & i) | (prev & ~i);

            /* Reset DAC and PCM ADC sample rates to 48 KHz (96 KHz with DRA) if VRA is being cleared.
               Beige: VRA covers the PCM L/R ADC (32h) too, per AC'97 2.x; VRM only the Mic ADC (34h). */
            if (!(val & AC97_VRA)) {
                for (i = 0x2c; i <= 0x32; i += 2)
                    dev->regs[i >> 1] = 48000;
            }

            /* Reset the Mic ADC sample rate to 48 KHz if VRM is being cleared. */
            if (!(val & AC97_VRM))
                dev->regs[0x34 >> 1] = 48000;
            break;

        case 0x2c: /* PCM Front DAC Rate */
        case 0x32: /* PCM L/R ADC Rate */
rate_vrx:          /* Writable only if VRA/VRM is set. */
            i = (reg >= 0x34) ? AC97_VRM : AC97_VRA; /* Beige: 32h is VRA's (was VRM's) */
            if (!(ac97_codecs[dev->model].extid_flags & i))
                return;
rate:
            /* Limit to supported sample rate range.
               Beige: a codec without a range of its own (the ICE1232 /
               VT1611A) takes AC'97's 8 to 48 kHz: with none, every rate
               written became 0. */
            {
                const uint32_t min_rate = ac97_codecs[dev->model].min_rate ? ac97_codecs[dev->model].min_rate : 8000;
                const uint32_t max_rate = ac97_codecs[dev->model].max_rate ? ac97_codecs[dev->model].max_rate : 48000;

                if (val < min_rate)
                    val = min_rate;
                else if (val > max_rate)
                    val = max_rate;
            }
            break;

        case 0x2e: /* PCM Surround DAC Rate */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_SDAC))
                return;
            goto rate_vrx;

        case 0x30: /* PCM LFE DAC Rate */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_LDAC))
                return;
            goto rate_vrx;

        case 0x34: /* Mic ADC Rate */
            if (!(ac97_codecs[dev->model].reset_flags & AC97_MICPCM))
                return;
            goto rate_vrx;

        case 0x36: /* Center/LFE Volume */
            if (ac97_codecs[dev->model].extid_flags & AC97_LDAC)
                i |= 0xbf00;
            if (ac97_codecs[dev->model].extid_flags & AC97_CDAC)
                i |= 0x00bf;
            val &= i;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_LFE_6B) && (val & 0x2000))
                val = (val & ~0x2000) | 0x1f00;
            if (!(ac97_codecs[dev->model].misc_flags & AC97_CENTER_6B))
                goto clamp_5b_r;
            break;

        case 0x38: /* Surround Volume */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_SDAC))
                return;
            val &= 0xbfbf;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_SURR_6B))
                goto clamp_5b;
            break;

        case 0x3a: /* S/PDIF Control */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_SPDIF))
                return;
            break;

        case 0x3c: /* Reset / Extended Modem ID */
            ac97_codec_reset_ex(dev, AC97_MODEM);
            return;

        case 0x3e: /* Extended Modem Control/Status */
            i = 0x0300;
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN1)
                i |= 0x0c00;
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN2)
                i |= 0x3000;
            if (ac97_codecs[dev->model].modem_flags & AC97_HSET)
                i |= 0xc000;
            val &= i;

            /* Update status bits to reflect powerdowns. */
            val |= (~val & i) >> 8;
            break;

        case 0x40: /* Line1 DAC/ADC Rate */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN1))
                return;
            goto rate;

        case 0x42: /* Line2 DAC/ADC Rate */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN2))
                return;
            goto rate;

        case 0x44: /* Handset DAC/ADC Rate */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_HSET))
                return;
            goto rate;

        case 0x46: /* Line 1 DAC/ADC Level */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN1))
                return;
modem_gain:
            val &= (ac97_codecs[dev->model].misc_flags & AC97_GAIN_3B) ? 0x8e8e : 0x8f8f;
            break;

        case 0x48: /* Line 2 DAC/ADC Level */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN2))
                return;
            goto modem_gain;

        case 0x4a: /* Handset DAC/ADC Level */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_HSET))
                return;
            goto modem_gain;

        case 0x56: /* Miscellaneous Modem AFE Status/Control */
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN1)
                i |= 0x0007;
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN2)
                i |= 0x0070;
            if (ac97_codecs[dev->model].modem_flags & AC97_HSET)
                i |= 0x0700;
            val &= i;
            break;

        case 0x4c: /* GPIO Pin Configuration */
            val &= ac97_codecs[dev->model].gpi_mask | ac97_codecs[dev->model].gpo_mask;
            break;

        case 0x4e: /* GPIO Pin Polarity/Type */
            val |= ~(ac97_codecs[dev->model].gpi_mask | ac97_codecs[dev->model].gpo_mask);
            break;

        case 0x50: /* GPIO Pin Sticky */
            dev->regs[0x54 >> 1] &= val; /* clear sticky inputs that are no longer sticky (assumed undefined behavior) */
            fallthrough;

        case 0x52: /* GPIO Pin Wake-up Mask */
            val &= ac97_codecs[dev->model].gpi_mask;
            break;

        case 0x54: /* GPIO Pin Status */
            val = dev->regs[reg >> 1] & ~val; /* clear sticky inputs */
            break;

        case 0x60 ... 0x6e: /* Extended */
            /* Get extended register page. */
            i = dev->regs[0x24 >> 1] & 0x000f;

            /* Redirect a write to page 1+ to the right array, part 1. */
            if (i > 0) {
                /* Don't overflow the pages. */
                if (i > dev->vendor_reg_page_max)
                    return;

                /* Get actual previous value. */
                prev = dev->vendor_reg_pages[(i << 3) | ((reg & 0x0e) >> 1)];
            }
            fallthrough;

        case 0x5a ... 0x5e: /* Vendor Reserved */
        case 0x70 ... 0x7a:
            /* Stop if no vendor-specific registers are defined. */
            if (!ac97_codecs[dev->model].vendor_regs)
                return;

            /* Look for a matching vendor-specific register. */
            for (j = 0; ac97_codecs[dev->model].vendor_regs[j].index; j++) {
                /* If a match was found, inject written bits. */
                if ((ac97_codecs[dev->model].vendor_regs[j].page == i) && (ac97_codecs[dev->model].vendor_regs[j].index == reg)) {
                    val = (val & ac97_codecs[dev->model].vendor_regs[j].write_mask) | (prev & ~ac97_codecs[dev->model].vendor_regs[j].write_mask);
                    break;
                }
            }

            /* No match found. */
            if (!ac97_codecs[dev->model].vendor_regs[j].index)
                return;

            /* Redirect a write to page 1+ to the right array, part 2. */
            if (i > 0) {
                dev->vendor_reg_pages[(i << 3) | ((reg & 0x0e) >> 1)] = val;
                return;
            }

            /* Beige: AD198x EQ data goes to the coefficient BCA and CHS point
               at, only while EQM (60h bit 15) holds the equalizer off. */
            if ((reg == 0x62) && (ac97_codecs[dev->model].misc_flags & AC97_AD_JACK) && (dev->regs[0x60 >> 1] & 0x8000))
                dev->eq[(dev->regs[0x60 >> 1] >> 6) & 1][dev->regs[0x60 >> 1] & 0x3f] = val;

            /* Analog Devices sample rate generators, written with or without VRA
               (the AD1819 has none, and its drivers use these). */
            if ((ac97_codecs[dev->model].misc_flags & AC97_AD_SRG) && ((reg == 0x78) || (reg == 0x7a)))
                goto rate;
            break;

        case 0x7c: /* Vendor ID1 */
        case 0x7e: /* Vendor ID2 */
            return;

        default:
            break;
    }

    /* Beige: AD198x MSPLT keeps bit 7 as the right channel's own mute. */
    if (ac97_codec_msplt(dev, reg))
        val |= wval & 0x0080;

    dev->regs[reg >> 1] = val;

    /* Beige: the AD198x's JS timers may have been turned on or off. */
    if ((reg == 0x72) && (ac97_codecs[dev->model].misc_flags & AC97_AD_JACK)) {
        ac97_codec_jack_eval(dev, 0);
        ac97_codec_jack_eval(dev, 1);
    }

    /* Analog Devices: generator 1 (7A) is the DAC rate at 2C, generator 0 (78)
       the ADC rate at 32; 76 says which one each converter runs from. */
    if (ac97_codecs[dev->model].misc_flags & AC97_AD_SRG) {
        if ((reg == 0x2a) || (reg == 0x2c) || (reg == 0x32)) {
            dev->regs[0x7a >> 1] = dev->regs[0x2c >> 1];
            dev->regs[0x78 >> 1] = dev->regs[0x32 >> 1];
        } else if ((reg == 0x78) || (reg == 0x7a)) {
            dev->regs[0x2c >> 1] = dev->regs[0x7a >> 1];
            dev->regs[0x32 >> 1] = dev->regs[0x78 >> 1];
        }
    }
}

void
ac97_codec_reset(void *priv)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;
    ac97_codec_reset_ex(dev, AC97_AUDIO | AC97_MODEM);
}

static void
ac97_codec_reset_ex(ac97_codec_t *dev, uint8_t flags)
{
    ac97_codec_log("AC97 Codec %d: reset(%02X)\n", dev->codec_id, flags);

    memset(dev->regs, 0, sizeof(dev->regs));

    if ((flags & AC97_AUDIO) && (ac97_codecs[dev->model].misc_flags & AC97_AUDIO)) {
        /* Set default level and gain values. */
        if (!(ac97_codecs[dev->model].misc_flags & AC97_NO_MASTER))
            dev->regs[0x02 >> 1] = AC97_MUTE;
        if (ac97_codecs[dev->model].misc_flags & AC97_AUXOUT)
            dev->regs[0x04 >> 1] = AC97_MUTE;
        if (ac97_codecs[dev->model].misc_flags & AC97_MONOOUT)
            dev->regs[0x06 >> 1] = AC97_MUTE;
        if (ac97_codecs[dev->model].misc_flags & AC97_PHONE)
            dev->regs[0x0c >> 1] = AC97_MUTE | 0x0008;
        dev->regs[0x0e >> 1] = AC97_MUTE | 0x0008;                                               /* mic */
        dev->regs[0x10 >> 1] = dev->regs[0x12 >> 1] = dev->regs[0x18 >> 1] = AC97_MUTE | 0x0808; /* line in, CD, PCM out */
        if (ac97_codecs[dev->model].misc_flags & AC97_VIDEO)
            dev->regs[0x14 >> 1] = AC97_MUTE | 0x0808;
        if (ac97_codecs[dev->model].misc_flags & AC97_AUXIN)
            dev->regs[0x16 >> 1] = AC97_MUTE | 0x0808;
        dev->regs[0x18 >> 1] = AC97_MUTE | 0x0808; /* PCM */
        dev->regs[0x1c >> 1] = AC97_MUTE;     /* record gain */
        if (ac97_codecs[dev->model].reset_flags & AC97_MICPCM)
            dev->regs[0x1e >> 1] = AC97_MUTE; /* mic record gain */
        /* The center/LFE and surround volumes reset to 8080h, mute on at
           0 dB (AC '97 Component Specification 2.2, section 5.8.4, p. 61),
           but only for the DACs the codec has: LDAC, CDAC and SDAC in the
           Extended Audio ID register 28h (p. 59). A field with no DAC behind
           it reads 0 (section 4.5.2, p. 39), and a driver detects a 4-channel
           codec from SDAC plus a surround volume that resets to 8080h
           (p. 41). */
        if (ac97_codecs[dev->model].extid_flags & AC97_LDAC)
            dev->regs[0x36 >> 1] = AC97_MUTE_L;
        if (ac97_codecs[dev->model].extid_flags & AC97_CDAC)
            dev->regs[0x36 >> 1] |= AC97_MUTE_R;
        if (ac97_codecs[dev->model].extid_flags & AC97_SDAC)
            dev->regs[0x38 >> 1] = AC97_MUTE_L | AC97_MUTE_R;

        /* Set flags. */
        dev->regs[0x00 >> 1] = ac97_codecs[dev->model].reset_flags;
        dev->regs[0x26 >> 1] = 0x000f;        /* codec ready */
        dev->regs[0x28 >> 1] = (dev->codec_id << 14) | ac97_codecs[dev->model].extid_flags;
        ac97_codec_writew(dev, 0x2a, 0x0000); /* reset variable DAC/ADC sample rates */
        uint16_t i = ac97_codecs[dev->model].extid_flags & (AC97_CDAC | AC97_SDAC | AC97_LDAC);
        dev->regs[0x2a >> 1] |= i | (i << 5); /* any additional DACs are ready but powered down */
        if (ac97_codecs[dev->model].extid_flags & AC97_SPDIF)
            dev->regs[0x2a >> 1] |= AC97_SPCV;
        if (ac97_codecs[dev->model].reset_flags & AC97_MICPCM)
            dev->regs[0x2a >> 1] |= AC97_MADC | AC97_PRL;
    }

    if ((flags & AC97_MODEM) && (ac97_codecs[dev->model].misc_flags & AC97_MODEM)) {
        if (ac97_codecs[dev->model].modem_flags & AC97_LIN1) {
            dev->regs[0x3e >> 1] |= 0x0c00;
            dev->regs[0x40 >> 1] = /*4*/8000;
            dev->regs[0x46 >> 1] = 0x8080;
        }
        if (ac97_codecs[dev->model].modem_flags & AC97_LIN2) {
            dev->regs[0x3e >> 1] |= 0x3000;
            dev->regs[0x42 >> 1] = /*4*/8000;
            dev->regs[0x48 >> 1] = 0x8080;
        }
        if (ac97_codecs[dev->model].modem_flags & AC97_HSET) {
            dev->regs[0x3e >> 1] |= 0xc000;
            dev->regs[0x44 >> 1] = /*4*/8000;
            dev->regs[0x4a >> 1] = 0x8080;
        }
        dev->regs[0x4c >> 1] = ac97_codecs[dev->model].gpi_mask | ac97_codecs[dev->model].gpo_mask;
        dev->regs[0x4e >> 1] = 0xffff;

        /* Set flags. */
        dev->regs[0x3c >> 1] = (dev->codec_id << 14) | (ac97_codecs[dev->model].modem_flags & ~AC97_CIDR);
        if (ac97_codecs[dev->model].modem_flags & AC97_CIDR)
            dev->regs[0x56 >> 1] |= 0x2000;
        if (ac97_codecs[dev->model].modem_flags & AC97_CID1)
            dev->regs[0x56 >> 1] |= 0x4000;
        if (ac97_codecs[dev->model].modem_flags & AC97_CID2)
            dev->regs[0x56 >> 1] |= 0x8000;
    }

    /* Set vendor ID. */
    dev->regs[0x7c >> 1] = ac97_codecs[dev->model].device->local >> 16;
    dev->regs[0x7e >> 1] = ac97_codecs[dev->model].device->local;

    /* Set vendor-specific registers. */
    if (ac97_codecs[dev->model].vendor_regs) {
        for (int i = 0; ac97_codecs[dev->model].vendor_regs[i].index; i++) {
            if (ac97_codecs[dev->model].vendor_regs[i].page > 0)
                dev->vendor_reg_pages[(ac97_codecs[dev->model].vendor_regs[i].page << 3) | ((ac97_codecs[dev->model].vendor_regs[i].index & 0x0e) >> 1)] = ac97_codecs[dev->model].vendor_regs[i].value;
            else
                dev->regs[ac97_codecs[dev->model].vendor_regs[i].index >> 1] = ac97_codecs[dev->model].vendor_regs[i].value;
        }
    }

    if (flags & AC97_MODEM)
        dev->gpi = dev->gpo = 0;

    /* Beige: 72h is clear, so the AD198x's JS timers are off. */
    if (ac97_codecs[dev->model].misc_flags & AC97_AD_JACK) {
        ac97_codec_jack_eval(dev, 0);
        ac97_codec_jack_eval(dev, 1);
    }
}

void
ac97_codec_getattn(void *priv, uint8_t reg, int *l, int *r)
{
    const ac97_codec_t *dev = (ac97_codec_t *) priv;
    int                 hp_6db = 0;

    /* Beige: a codec without a register has nothing there: silence, not the
       0000h it reads (which would be an unmuted +12 dB gain). */
    if (((reg == 0x04) && !(ac97_codecs[dev->model].misc_flags & AC97_AUXOUT)) ||
        ((reg == 0x06) && !(ac97_codecs[dev->model].misc_flags & AC97_MONOOUT)) ||
        ((reg == 0x0c) && !(ac97_codecs[dev->model].misc_flags & AC97_PHONE)) ||
        ((reg == 0x14) && !(ac97_codecs[dev->model].misc_flags & AC97_VIDEO)) ||
        ((reg == 0x16) && !(ac97_codecs[dev->model].misc_flags & AC97_AUXIN))) {
        *l = *r = 0;
        return;
    }

    /* Beige: without a master volume (AD1887) the controllers' "master" is the
       headphone output, whose 6-bit scale starts at +6 dB. */
    if ((reg == 0x02) && (ac97_codecs[dev->model].misc_flags & AC97_NO_MASTER)) {
        reg    = 0x04;
        hp_6db = 4;
    }

    /* Beige: AD198x jack sense. The controllers' "master" is what the host
       hears: Line_out while it plays the mixer and is not forced to mute
       (nor turned off by LODIS); failing that the headphone output, if it
       carries the mixer (the AD1981's always does, the AD1980's with HPSEL)
       and is not forced to mute; else nothing. The AD1980's spread forces
       LOSEL = 0 and HPSEL = 1 (ac97_codec_ad_spread()). */
    if (ac97_codecs[dev->model].misc_flags & AC97_AD_JACK) {
        const uint8_t fm   = ac97_codec_jack_fmute(dev);
        uint16_t      misc = dev->regs[0x76 >> 1];
        const int     six  = !!(ac97_codecs[dev->model].misc_flags & AC97_AD_6CH);
        int           off  = 0;

        if (ac97_codec_ad_spread(dev))
            misc = (misc & ~0x0020) | 0x0400;

        switch (reg) {
            case 0x02:
                if ((fm & AD_FM_LINE) || (six && (misc & 0x0020)) ||
                    ((ac97_codecs[dev->model].misc_flags & AC97_AD_LODIS) && (misc & 0x1000))) {
                    if (!(fm & AD_FM_HP) && (!six || (misc & 0x0400)))
                        reg = 0x04;
                    else
                        off = 1;
                }
                break;
            case 0x04:
                off = !!(fm & AD_FM_HP);
                break;
            case 0x06:
                off = !!(fm & AD_FM_MONO);
                break;
            case 0x36:
                off = !!(fm & AD_FM_CLFE);
                break;
            case 0x38: /* AD1980 surround: on the headphone pins unless HPSEL, on Line_out with LOSEL */
                if (six)
                    off = !((!(misc & 0x0400) && !(fm & AD_FM_HP)) || ((misc & 0x0020) && !(fm & AD_FM_LINE)));
                break;
            default:
                break;
        }
        if (off) {
            *l = *r = 0;
            ac97_codec_log("AC97 Codec %d: getattn(%02X) = jack mute\n", dev->codec_id, reg);
            return;
        }
    }

    uint16_t val = dev->regs[reg >> 1];

    /* Apply full mute and powerdowns. Each powerdown bit silences only the
       block it names (AC '97 Component Specification 2.2, Table 27, p. 57,
       and section 8, p. 84): PR2 and PR3 (26h bits 10 and 11) power down the
       analog mixer, which every output path crosses, while PR1 (26h bit 9)
       powers down only the front PCM out DACs, behind PCM Out Volume 18h.
       Line In, CD and the other analog inputs keep playing through the mixer
       with PR1 set. The surround, center and LFE DACs have their own
       powerdowns, PRJ, PRI and PRK in 2Ah (p. 60).
       Beige: with MSPLT, bit 15 mutes the left channel only and bit 7 the right. */
    const int split     = ac97_codec_msplt(dev, reg);
    int       full_mute = (reg < 0x36) && !split;
    uint16_t  pwrdn     = dev->regs[0x26 >> 1];
    if ((full_mute && (val & AC97_MUTE)) ||                     /* full mute */
        (pwrdn & 0x0c00) ||                                     /* analog mixer powerdown */
        ((reg == 0x18) && (pwrdn & 0x0200)) ||                  /* front PCM DAC powerdown */
        ((reg == 0x38) && (dev->regs[0x2a >> 1] & AC97_PRJ))) { /* surround DAC powerdown */
        *l = 0;
        *r = 0;
    } else { /* per-channel mute */
        /* Determine attenuation value. */
        uint8_t l_val = ((reg == 0x06) || (reg == 0x0c) || (reg == 0x0e)) ? val : (val >> 8); /* mono controls only have the right bits */
        uint8_t r_val = val;
        /* Master, Aux Out and Mono Out (02h to 06h) and the surround,
           center and LFE volumes (36h and 38h) are attenuation-only levels
           where 0 is 0 dB (AC '97 Component Specification 2.2, sections
           5.7.2 and 5.8.4, pp. 51 and 61). The mixer gains between them
           (0Ch to 18h) are 5-bit gains where 08h is 0 dB. A codec without
           the sixth level bit stores 1xxxxx as 011111 on write, so the same
           6-bit lookup serves both widths. */
        if ((reg <= 0x06) || (reg >= 0x36)) { /* 6-bit level; Beige: hp_6db only on 02h-06h */
            const int hp = (reg <= 0x06) ? hp_6db : 0;
            *l = codec_attn[0x3f + hp - (l_val & 0x3f)];
            *r = codec_attn[0x3f + hp - (r_val & 0x3f)];
        } else { /* 5-bit gain */
            *l = codec_attn[0x47 - (l_val & 0x1f)];
            *r = codec_attn[0x47 - (r_val & 0x1f)];
        }

        /* Apply per-channel mute and center/LFE powerdowns where applicable. */
        if ((reg >= 0x36) || split) {
            if ((val & AC97_MUTE_L) ||                                /* left mute */
                ((reg == 0x36) && (dev->regs[0x2a >> 1] & AC97_PRK))) /* LFE DAC powerdown */
                *l = 0;
            if ((val & AC97_MUTE_R) ||                                /* right mute */
                ((reg == 0x36) && (dev->regs[0x2a >> 1] & AC97_PRI))) /* center DAC powerdown */
                *r = 0;
        }
    }

    ac97_codec_log("AC97 Codec %d: getattn(%02X) = %d %d\n", dev->codec_id, reg, *l, *r);
}

/* AC-Link output slot pairs, as returned by the slot_pair callbacks. */
static const uint8_t ac97_slot_pairs[4][2] = { { 3, 4 }, { 7, 8 }, { 6, 9 }, { 10, 11 } };

/* Index of a DAC pair by its volume register: front (PCM Out), surround, center/LFE. */
static int
ac97_dac_index(uint8_t reg)
{
    return (reg == 0x38) ? 1 : ((reg == 0x36) ? 2 : 0);
}

/* AC'97 2.3 DAC slot assignment by DSA[1:0]. */
static int
ac97_dsa_slot_pair(const ac97_codec_t *dev, uint8_t reg)
{
    static const uint8_t pairs[4][3] = { { 0, 1, 2 }, { 1, 2, 3 }, { 2, 3, 0 }, { 3, 0, 1 } };

    return pairs[(dev->regs[0x28 >> 1] >> 4) & 0x0003][ac97_dac_index(reg)];
}

/* STAC9708 multi-channel programming register (0x74), MC[1:0]. */
static int
ac97_stac9708_slot_pair(const ac97_codec_t *dev, uint8_t reg)
{
    static const uint8_t pairs[4][2] = { { 0, 1 }, { 1, 2 }, { 2, 1 }, { 2, 3 } }; /* front, surround */

    return pairs[dev->regs[0x74 >> 1] & 0x0003][ac97_dac_index(reg)];
}

/* STAC9721: the same register, with one DAC pair; as the primary codec. */
static int
ac97_stac9721_slot_pair(const ac97_codec_t *dev, UNUSED(uint8_t reg))
{
    return dev->regs[0x74 >> 1] & 0x0003;
}

/* STAC9758 DAC slot mapping (page 01h 0x6C), once marked valid (MV) in page 01h 0x6E:
   the first slot of each pair, front in bits 15:12 down to center/LFE in 7:4. */
static int
ac97_stac9758_slot_pair(const ac97_codec_t *dev, uint8_t reg)
{
    if (!(dev->vendor_reg_pages[(1 << 3) | ((0x6e & 0x0e) >> 1)] & 0x0001))
        return ac97_dsa_slot_pair(dev, reg);

    switch ((dev->vendor_reg_pages[(1 << 3) | ((0x6c & 0x0e) >> 1)] >> (12 - (4 * ac97_dac_index(reg)))) & 0x000f) {
        case 3:
            return 0;
        case 7:
            return 1;
        case 6:
            return 2;
        case 10:
            return 3;
        default:
            return -1;
    }
}

/* Get the AC-Link output slots feeding the DAC pair with the given volume register:
   0x18 (PCM Out) for front, 0x38 for surround, or 0x36 for center/LFE, with left as
   LFE and right as center there, as getattn has them. Both are 0 for a DAC pair the
   codec doesn't have. */
void
ac97_codec_getslots(void *priv, uint8_t reg, int *l, int *r)
{
    const ac97_codec_t *dev = (ac97_codec_t *) priv;
    int                 pair;

    *l = *r = 0;
    if (((reg == 0x38) && !(ac97_codecs[dev->model].extid_flags & AC97_SDAC)) ||
        ((reg == 0x36) && !(ac97_codecs[dev->model].extid_flags & (AC97_CDAC | AC97_LDAC))))
        return;

    pair = ac97_codecs[dev->model].slot_pair ? ac97_codecs[dev->model].slot_pair(dev, reg) : ac97_dsa_slot_pair(dev, reg);
    if (pair < 0)
        return;

    if (reg == 0x36) {
        *l = ac97_slot_pairs[pair][1];
        *r = ac97_slot_pairs[pair][0];
    } else {
        *l = ac97_slot_pairs[pair][0];
        *r = ac97_slot_pairs[pair][1];
    }
}

uint32_t
ac97_codec_getrate(void *priv, uint8_t reg)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;

    /* Get configured sample rate, which is always 48000 if VRA/VRM is not set. */
    uint32_t ret = dev->regs[reg >> 1];

    /* Analog Devices: the DAC runs from generator 1 with DLSR (76 bit 10) set,
       the ADC with ALSR (76 bit 8), else from generator 0. */
    if ((reg == 0x2c) && (ac97_codecs[dev->model].misc_flags & AC97_AD_SRG))
        ret = dev->regs[((dev->regs[0x76 >> 1] & 0x0400) ? 0x7a : 0x78) >> 1];
    else if ((reg == 0x32) && (ac97_codecs[dev->model].misc_flags & AC97_AD_SRG))
        ret = dev->regs[((dev->regs[0x76 >> 1] & 0x0100) ? 0x7a : 0x78) >> 1];

    /* If this is the PCM DAC, double sample rate if DRA is set. */
    if ((reg == 0x2c) && (dev->regs[0x2a >> 1] & AC97_DRA))
        ret <<= 1;

    ac97_codec_log("AC97 Codec %d: getrate(%02X) = %d\n", dev->codec_id, reg, ret);

    return ret;
}

void
ac97_codec_setgpi(void *priv, uint16_t gpi)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;

    ac97_codec_log("AC97 Codec %d: setgpi(%04X)\n", dev->codec_id, gpi);

    /* Set status bits for sticky inputs. */
    gpi &= ac97_codecs[dev->model].gpi_mask;
    dev->regs[0x54 >> 1] |= (dev->gpi ^ gpi) & dev->regs[0x4c >> 1] & dev->regs[0x50 >> 1]; /* set on (transition & input & sticky) */
    dev->gpi = gpi;
}

void
ac97_codec_setgpo(void *priv, uint16_t gpo)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;

    ac97_codec_log("AC97 Codec %d: setgpo(%04X)\n", dev->codec_id, gpo);

    dev->gpo = gpo & ac97_codecs[dev->model].gpo_mask;
}

static void *
ac97_codec_init(const device_t *info)
{
    ac97_codec_t *dev = calloc(1, sizeof(ac97_codec_priv_t));

    for (; dev->model < (sizeof(ac97_codecs) / sizeof(ac97_codecs[0])); dev->model++) {
        if (ac97_codecs[dev->model].device->local == info->local)
            break;
    }
    if (dev->model >= (sizeof(ac97_codecs) / sizeof(ac97_codecs[0]))) {
        fatal("AC97 Codec %d: Unknown ID %c%c%c%02X\n", ac97_codec_id, (uint32_t) ((info->local >> 24) & 0xff), (uint32_t) ((info->local >> 16) & 0xff), (uint32_t) ((info->local >> 8) & 0xff), (uint32_t) (info->local & 0xff));
        free(dev);
        return NULL;
    }
    ac97_codec_log("AC97 Codec %d: init(%c%c%c%02X)\n", ac97_codec_id,
                   (ac97_codecs[dev->model].device->local >> 24) & 0xff, (ac97_codecs[dev->model].device->local >> 16) & 0xff,
                   (ac97_codecs[dev->model].device->local >> 8) & 0xff, ac97_codecs[dev->model].device->local & 0xff);

    /* Associate this codec to the current controller. */
    if (!ac97_codec || (ac97_codec_count <= 0)) {
        pclog("AC97 Codec %d: No controller to associate codec\n", ac97_codec_id);
        free(dev);
        return NULL;
    }
    *ac97_codec = dev;
    if (--ac97_codec_count == 0)
        ac97_codec = NULL;
    else
        ac97_codec++;
    dev->codec_id    = ac97_codec_id++;
    dev->update      = ac97_codec_update;
    dev->update_priv = ac97_codec_update_priv;

    /* Allocate vendor-specific register pages if required. */
    if (ac97_codecs[dev->model].vendor_regs) {
        /* Get the highest vendor-specific register page number. */
        for (uint16_t i = 0; ac97_codecs[dev->model].vendor_regs[i].index; i++) {
            if (ac97_codecs[dev->model].vendor_regs[i].page > dev->vendor_reg_page_max)
                dev->vendor_reg_page_max = ac97_codecs[dev->model].vendor_regs[i].page;
        }

        /* Allocate pages 1+. */
        if (dev->vendor_reg_page_max > 0) {
            ac97_codec_log("AC97 Codec %d: Allocating %d vendor-specific register pages\n", dev->codec_id, dev->vendor_reg_page_max);
            int i                 = 16 * (dev->vendor_reg_page_max + 1); /* indexed from page 0 */

            dev->vendor_reg_pages = (uint16_t *) calloc(1, i);
        }
    }

    /* Beige: what is plugged into the AD198x's jacks (JS0 line out, JS1 headphones). */
    if (ac97_codecs[dev->model].misc_flags & AC97_AD_JACK) {
        dev->jacks = dev->jack_pins = device_get_config_int("jacks") & 0x03;
        timer_add(&((ac97_codec_priv_t *) dev)->js_timer[0], ac97_codec_js0_timer, dev, 0);
        timer_add(&((ac97_codec_priv_t *) dev)->js_timer[1], ac97_codec_js1_timer, dev, 0);
        for (int i = 0; i < AD_JACK_CODECS; i++) {
            if (ad_jack_codecs[i] == NULL) {
                ad_jack_codecs[i] = dev;
                break;
            }
        }
    }

    /* Initialize codec registers. */
    ac97_codec_reset(dev);

    return dev;
}

static void
ac97_codec_close(void *priv)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;
    if (!dev)
        return;

    ac97_codec_log("AC97 Codec %d: close()\n", dev->codec_id);

    if (ac97_codecs[dev->model].misc_flags & AC97_AD_JACK) {
        timer_disable(&((ac97_codec_priv_t *) dev)->js_timer[0]);
        timer_disable(&((ac97_codec_priv_t *) dev)->js_timer[1]);
        for (int i = 0; i < AD_JACK_CODECS; i++) {
            if (ad_jack_codecs[i] == dev)
                ad_jack_codecs[i] = NULL;
        }
    }

    if (dev->vendor_reg_pages)
        free(dev->vendor_reg_pages);
    free(dev);
}

/* Beige: debug_cmd / automation "ac97": "jacks <0-3> [n]" sets the JS pins of
   the n-th AD198x codec (bit 0 JS0, line out; bit 1 JS1, headphones), "state
   [n]" says what it has. Returns 0 with the reason in out on an error. */
int
ac97_codec_command(const char *args, char *out, int out_len)
{
    char          verb[16] = "";
    unsigned int  a        = 0;
    unsigned int  b        = 0;
    int           n        = sscanf(args, "%15s %u %u", verb, &a, &b);
    unsigned int  idx      = 0;
    ac97_codec_t *dev;

    if (!strcmp(verb, "jacks") && (n >= 2)) {
        if (a > 3) {
            snprintf(out, out_len, "jacks takes 0-3 (bit 0 JS0, bit 1 JS1)");
            return 0;
        }
        idx = (n >= 3) ? b : 0;
    } else if (!strcmp(verb, "state"))
        idx = (n >= 2) ? a : 0;
    else {
        snprintf(out, out_len, "ac97 jacks <0-3> [codec] | state [codec]");
        return 0;
    }

    if ((idx >= AD_JACK_CODECS) || ((dev = ad_jack_codecs[idx]) == NULL)) {
        snprintf(out, out_len, "no AD198x codec %u", idx);
        return 0;
    }

    if (!strcmp(verb, "jacks"))
        ac97_codec_set_jacks(dev, a);

    const uint8_t fm = ac97_codec_jack_fmute(dev);
    const int     dm = ac97_codec_ad_downmix(dev);

    snprintf(out, out_len,
             "%s: pins %u, recognized %u, 72h %04X, 74h %04X, 76h %04X, interrupt %s, forced mute%s%s%s%s%s, "
             "down-mix %s, spread %s",
             ac97_codecs[dev->model].device->name, dev->jack_pins, dev->jacks, ac97_codec_readw(dev, 0x72),
             dev->regs[0x74 >> 1], dev->regs[0x76 >> 1],
             (dev->regs[0x72 >> 1] & 0x0003) ? ((dev->regs[0x74 >> 1] & 0x0010) ? "on (slot 6 valid)" : "on (slot 12 bit 0)") : "off",
             fm ? "" : " none", (fm & AD_FM_HP) ? " hp" : "", (fm & AD_FM_LINE) ? " line" : "",
             (fm & AD_FM_MONO) ? " mono" : "", (fm & AD_FM_CLFE) ? " c/lfe" : "",
             (dm == 2) ? "6-to-2" : ((dm == 1) ? "6-to-4" : "off"), ac97_codec_ad_spread(dev) ? "on" : "off");

    return 1;
}

const device_t *
ac97_codec_get(uint32_t id)
{
    for (int i = 0; i < (sizeof(ac97_codecs) / sizeof(ac97_codecs[0])); i++) {
        if (ac97_codecs[i].device->local == id)
            return ac97_codecs[i].device;
    }
    return &tr28023_device; /* fallback */
}

const device_t ad1819_device = {
    .name          = "Analog Devices AD1819",
    .internal_name = "ad1819",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_AD1819,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ad1881_device = {
    .name          = "Analog Devices AD1881",
    .internal_name = "ad1881",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_AD1881,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

#define AC97_CODEC_DEVICE(dev, dev_name, dev_internal, id) \
    const device_t dev = {                                  \
        .name          = dev_name,                          \
        .internal_name = dev_internal,                      \
        .flags         = DEVICE_AC97,                       \
        .local         = id,                                \
        .init          = ac97_codec_init,                   \
        .close         = ac97_codec_close,                  \
        .reset         = ac97_codec_reset,                  \
        .available     = NULL,                              \
        .speed_changed = NULL,                              \
        .force_redraw  = NULL,                              \
        .config        = NULL                               \
    }

/* Beige: the AD198x's jack sense pins. The host's speakers are taken as
   plugged into the line out unless the user says otherwise. */
static const device_config_t ad198x_config[] = {
    // clang-format off
    {
        .name           = "jacks",
        .description    = "Jacks plugged in",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",                    .value = 0 },
            { .description = "Line out",                .value = 1 },
            { .description = "Headphones",              .value = 2 },
            { .description = "Line out and headphones", .value = 3 },
            { .description = ""                                    }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

#define AC97_CODEC_DEVICE_JACKS(dev, dev_name, dev_internal, id) \
    const device_t dev = {                                        \
        .name          = dev_name,                                \
        .internal_name = dev_internal,                            \
        .flags         = DEVICE_AC97,                             \
        .local         = id,                                      \
        .init          = ac97_codec_init,                         \
        .close         = ac97_codec_close,                        \
        .reset         = ac97_codec_reset,                        \
        .available     = NULL,                                    \
        .speed_changed = NULL,                                    \
        .force_redraw  = NULL,                                    \
        .config        = ad198x_config                            \
    }

/* Beige */
AC97_CODEC_DEVICE(ad1881a_device, "Analog Devices AD1881A", "ad1881a", AC97_CODEC_AD1881A);
AC97_CODEC_DEVICE(ad1885_device, "Analog Devices AD1885", "ad1885", AC97_CODEC_AD1885);
AC97_CODEC_DEVICE(ad1887_device, "Analog Devices AD1887", "ad1887", AC97_CODEC_AD1887);
AC97_CODEC_DEVICE(ad1886a_device, "Analog Devices AD1886A", "ad1886a", AC97_CODEC_AD1886A);
AC97_CODEC_DEVICE_JACKS(ad1980_device, "Analog Devices AD1980", "ad1980", AC97_CODEC_AD1980);
AC97_CODEC_DEVICE_JACKS(ad1981a_device, "Analog Devices AD1981A", "ad1981a", AC97_CODEC_AD1981A);
AC97_CODEC_DEVICE_JACKS(ad1981b_device, "Analog Devices AD1981B", "ad1981b", AC97_CODEC_AD1981B);
AC97_CODEC_DEVICE(ymf743_device, "Yamaha YMF743", "ymf743", AC97_CODEC_YMF743);
AC97_CODEC_DEVICE(ymf753_device, "Yamaha YMF753", "ymf753", AC97_CODEC_YMF753);

const device_t ak4540_device = {
    .name          = "Asahi Kasei AK4540",
    .internal_name = "ak4540",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_AK4540,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t alc100_device = {
    .name          = "Avance Logic ALC100",
    .internal_name = "alc100",
    .flags         = DEVICE_AC97 | DEVICE_AUDIO_IN, /* Beige: see ice1232_device */
    .local         = AC97_CODEC_ALC100,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4297_device = {
    .name          = "Crystal CS4297",
    .internal_name = "cs4297",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_CS4297,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4297a_device = {
    .name          = "Crystal CS4297A",
    .internal_name = "cs4297a",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_CS4297A,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ice1232_device = {
    .name          = "ICEnsemble ICE1232 / VIA VT1611A",
    .internal_name = "ice1232",
    /* Beige: audio input -- this, the ALC100 and the WM9701A are the
       on-board sound (snd_device) of the VIA 686 boards, whose AC'97
       controller records through them; Settings enables audio input for
       the machine's internal sound by this flag. */
    .flags         = DEVICE_AC97 | DEVICE_AUDIO_IN,
    .local         = AC97_CODEC_ICE1232,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t stac9708_device = {
    .name          = "SigmaTel STAC9708",
    .internal_name = "stac9708",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_STAC9708,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t stac9721_device = {
    .name          = "SigmaTel STAC9721",
    .internal_name = "stac9721",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_STAC9721,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t stac9758_device = {
    .name          = "SigmaTel STAC9758",
    .internal_name = "stac9758",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_STAC9758,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t tr28023_device = {
    .name          = "TriTech TR28023 / Creative CT1297",
    .internal_name = "tr28023",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_TR28023,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t w83971d_device = {
    .name          = "Winbond W83971D",
    .internal_name = "w83971d",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_W83971D,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t wm9701a_device = {
    .name          = "Wolfson WM9701A",
    .internal_name = "wm9701a",
    .flags         = DEVICE_AC97 | DEVICE_AUDIO_IN, /* Beige: see ice1232_device */
    .local         = AC97_CODEC_WM9701A,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

#ifdef USE_SOFTMODEM
const device_t si3036_device = {
    .name          = "Silicon Laboratories Si3036 Modem",
    .internal_name = "si3036",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_SI3036,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
#endif
