/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Definitions for AC'97 audio emulation.
 *
 *
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2021-2025 RichardG.
 */
#ifndef SOUND_AC97_H
#define SOUND_AC97_H

#define AC97_VENDOR_ID(a, b, c, i) ((((a) &0xff) << 24) | (((b) &0xff) << 16) | (((c) &0xff) << 8) | ((i) &0xff))

/* Misc support bits (misc_flags). Most of these are not part of any
   registers, but control enabling/disabling of registers and bits. */
#define AC97_AUDIO      (1 << 0)  /* audio codec */
#define AC97_MODEM      (1 << 1)  /* modem codec */
#define AC97_MASTER_6B  (1 << 2)  /* register 02 bits [13,5] (ML5/MR5) */
#define AC97_AUXOUT     (1 << 3)  /* register 04 */
#define AC97_AUXOUT_6B  (1 << 4)  /* register 04 bits [13,5] (ML5/MR5) */
#define AC97_MONOOUT    (1 << 5)  /* register 06 */
#define AC97_MONOOUT_6B (1 << 6)  /* register 06 bit 5 (MM5) */
#define AC97_PCBEEP     (1 << 9)  /* register 0A */
#define AC97_PCBEEP_GEN (1 << 10) /* register 0A bits [12:5] (F[7:0]) */
#define AC97_PHONE      (1 << 11) /* register 0C */
#define AC97_VIDEO      (1 << 12) /* register 14 */
#define AC97_AUXIN      (1 << 13) /* register 16 */
#define AC97_POP        (1 << 15) /* register 20 bit 15 (POP) - definition shared with General Purpose bits */
#define AC97_MS         (1 << 8)  /* register 20 bit 8 (MS) - definition shared with General Purpose bits */
#define AC97_LPBK       (1 << 7)  /* register 20 bit 7 (LPBK) - definition shared with General Purpose bits */
#define AC97_DSA        (1 << 14) /* register 28 bits [5:4] (DSA[1:0]) */
#define AC97_LFE_6B     (1 << 16) /* register 36 bit 13 (LFE5) */
#define AC97_CENTER_6B  (1 << 17) /* register 36 bit 5 (CNT5) */
#define AC97_SURR_6B    (1 << 18) /* register 38 bits [13,5] (LSR5/RSR5) */
#define AC97_GAIN_3B    (1 << 19) /* registers [1C:1E] (audio) or [46:4A] (modem) bits [8,0] are always 0 (spec violation?) if this is set */
#define AC97_AD_SRG     (1 << 20) /* Analog Devices sample rate generators: registers 78/7A, selected by 76 */
#define AC97_AKM_RESET  (1 << 21) /* Beige: AK4540: writing 0000h to 00h does nothing, and its reset leaves 26h alone */
#define AC97_NO_MASTER  (1 << 22) /* Beige: no register 02: the headphone output (04, +6 to -88.5 dB) is the only output (AD1887) */
#define AC97_AD_JACK    (1 << 23) /* Beige: AD198x: jack sense 72, EQ coefficient memory 60/62, MSPLT (76 bit 13); AD1981 mute table */
#define AC97_AD_6CH     (1 << 24) /* Beige: AD1980: its 6-channel jack sense mute table, HPSEL/LOSEL (76 bits 10/5) */
#define AC97_AD_LODIS   (1 << 25) /* Beige: AD1980/AD1981B: LODIS (76 bit 12) */
/* Reset bits (reset_flags), register 00. */
#define AC97_MICPCM    (1 << 0)
#define AC97_MODEMLINE (1 << 1)
#define AC97_TONECTL   (1 << 2)
#define AC97_SIMSTEREO (1 << 3)
#define AC97_HPOUT     (1 << 4)
#define AC97_LOUDNESS  (1 << 5)
#define AC97_DAC_18B   (1 << 6)
#define AC97_DAC_20B   (1 << 7)
#define AC97_ADC_18B   (1 << 8)
#define AC97_ADC_20B   (1 << 9)
#define AC97_3D_SHIFT  10

/* Extended Audio ID bits (extid_flags), register 28. */
#define AC97_VRA      (1 << 0)
#define AC97_DRA      (1 << 1)
#define AC97_SPDIF    (1 << 2)
#define AC97_VRM      (1 << 3)
#define AC97_CDAC     (1 << 6)
#define AC97_SDAC     (1 << 7)
#define AC97_LDAC     (1 << 8)
#define AC97_AMAP     (1 << 9)
#define AC97_REV_2_1  (0 << 10)
#define AC97_REV_2_2  (1 << 10)
#define AC97_REV_2_3  (2 << 10)
#define AC97_REV_MASK (3 << 10)

/* Volume bits. */
#define AC97_MUTE   (1 << 15)
#define AC97_MUTE_L (1 << 15)
#define AC97_MUTE_R (1 << 7)

/* General Purpose bits, register 20. */
/* POP already defined */
#define AC97_ST        (1 << 14)
#define AC97_3D        (1 << 13)
#define AC97_LD        (1 << 12)
#define AC97_DRSS_MASK (3 << 10)
#define AC97_MIX       (1 << 9)
/* MS already defined */
/* LPBK already defined */

/* Extended Audio Status/Control bits, register 2A. */
#define AC97_SPSA_SHIFT 4
#define AC97_SPSA_MASK  3
#define AC97_MADC       (1 << 9)
#define AC97_SPCV       (1 << 10)
#define AC97_PRI        (1 << 11)
#define AC97_PRJ        (1 << 12)
#define AC97_PRK        (1 << 13)
#define AC97_PRL        (1 << 14)

/* Extended Modem ID bits, register 3C. */
#define AC97_LIN1 (1 << 0)
#define AC97_LIN2 (1 << 1)
#define AC97_HSET (1 << 2)
#define AC97_CID1 (1 << 3)
#define AC97_CID2 (1 << 4)
#define AC97_CIDR (1 << 7) /* special case: not part of register 3C, but rather 56 bit 13 */

/* Codec IDs. */
#define AC97_CODEC_AD1819   AC97_VENDOR_ID('A', 'D', 'S', 0x03)
#define AC97_CODEC_AD1881   AC97_VENDOR_ID('A', 'D', 'S', 0x40)
#define AC97_CODEC_AD1881A  AC97_VENDOR_ID('A', 'D', 'S', 0x48) /* Beige: AD188x/AD198x from their data sheets */
#define AC97_CODEC_AD1885   AC97_VENDOR_ID('A', 'D', 'S', 0x60)
#define AC97_CODEC_AD1887   AC97_VENDOR_ID('A', 'D', 'S', 0x62)
#define AC97_CODEC_AD1886A  AC97_VENDOR_ID('A', 'D', 'S', 0x63)
#define AC97_CODEC_AD1980   AC97_VENDOR_ID('A', 'D', 'S', 0x70)
#define AC97_CODEC_AD1981A  AC97_VENDOR_ID('A', 'D', 'S', 0x72)
#define AC97_CODEC_AD1981B  AC97_VENDOR_ID('A', 'D', 'S', 0x74)
#define AC97_CODEC_YMF743   AC97_VENDOR_ID('Y', 'M', 'H', 0x00) /* Beige: Yamaha */
#define AC97_CODEC_YMF753   AC97_VENDOR_ID('Y', 'M', 'H', 0x03)
#define AC97_CODEC_AK4540   AC97_VENDOR_ID('A', 'K', 'M', 0x00) /* Beige: was the AD1881's ADS40h */
#define AC97_CODEC_ALC100   AC97_VENDOR_ID('A', 'L', 'C', 0x20)
#define AC97_CODEC_CS4297   AC97_VENDOR_ID('C', 'R', 'Y', 0x03)
#define AC97_CODEC_CS4297A  AC97_VENDOR_ID('C', 'R', 'Y', 0x11)
#define AC97_CODEC_ICE1232  AC97_VENDOR_ID('I', 'C', 'E', 0x11)
#define AC97_CODEC_STAC9708 AC97_VENDOR_ID(0x83, 0x84, 0x76, 0x08)
#define AC97_CODEC_STAC9721 AC97_VENDOR_ID(0x83, 0x84, 0x76, 0x09)
#define AC97_CODEC_STAC9758 AC97_VENDOR_ID(0x83, 0x84, 0x76, 0x58)
#define AC97_CODEC_TR28023  AC97_VENDOR_ID('T', 'R', 'A', 0x03)
#define AC97_CODEC_W83971D  AC97_VENDOR_ID('W', 'E', 'C', 0x01)
#define AC97_CODEC_WM9701A  AC97_VENDOR_ID('W', 'M', 'L', 0x00)
#define AC97_CODEC_SI3036   AC97_VENDOR_ID('S', 'I', 'L', 0x22)

typedef struct ac97_vendor_reg_t {
    uint8_t  page; /* for paged registers [60:6F], 0 otherwise */
    uint8_t  index;
    uint16_t value;
    uint16_t write_mask;
} ac97_vendor_reg_t;

typedef struct ac97_codec_t {
    int                      model;
    uint16_t                 regs[64];
    uint8_t                  codec_id;
    uint8_t                  vendor_reg_page_max;
    const ac97_vendor_reg_t *vendor_regs;
    uint16_t                *vendor_reg_pages;
    uint16_t                 gpi;
    uint16_t                 gpo;
    uint8_t                  jacks;     /* Beige: AD198x jack sense as recognized: bit 0 JS0 (line out), bit 1 JS1 (headphones) */
    uint16_t                 eq[2][64]; /* Beige: AD198x EQ coefficient memory, left/right, by BCA */
    uint8_t                  jack_pins; /* Beige: AD198x JS0/JS1 pins (ac97_codec_set_jacks()) */
    void                   (*update)(void *priv); /* Beige: the controller re-reads its volumes */
    void                    *update_priv;
} ac97_codec_t;

extern uint16_t        ac97_codec_readw(ac97_codec_t *dev, uint8_t reg);
extern void            ac97_codec_writew(ac97_codec_t *dev, uint8_t reg, uint16_t val);
extern void            ac97_codec_reset(void *priv);
extern void            ac97_codec_getattn(void *priv, uint8_t reg, int *l, int *r);
extern uint32_t        ac97_codec_getrate(void *priv, uint8_t reg);
extern void            ac97_codec_getslots(void *priv, uint8_t reg, int *l, int *r);
extern void            ac97_codec_setgpi(void *priv, uint16_t gpi);
extern void            ac97_codec_setgpo(void *priv, uint16_t gpo);
/* Beige: what an AC'97 ADC can record, AC97_IN_CH values a frame: the host's
   input (the microphone; Line In too while nothing emulated drives it), and
   the emulated Line In and CD. */
#define AC97_IN_HOST 0
#define AC97_IN_LINE 2
#define AC97_IN_CD   4
#define AC97_IN_CH   6
extern void ac97_codec_record_input(int16_t *dst, const int16_t *host, int f);
extern void ac97_codec_record_frame(ac97_codec_t *dev, const int *in, const int *pcm, int *l, int *r);
extern int  ac97_codec_record_mic(ac97_codec_t *dev, const int *in);
extern const device_t *ac97_codec_get(uint32_t id);

extern void    ac97_via_set_slot(void *priv, int slot, int irq_pin);
extern void    ac97_via_set_irq_hook(void *priv, void (*hook)(void *priv, int modem, int set), void *hook_priv);
extern uint8_t ac97_via_read_status(void *priv);
extern void    ac97_via_write_control(void *priv, uint8_t val);
extern void    ac97_via_remap_audio_sgd(void *priv, uint16_t new_io_base, uint8_t enable);
extern void    ac97_via_remap_modem_sgd(void *priv, uint16_t new_io_base, uint8_t enable);
extern void    ac97_via_remap_audio_codec(void *priv, uint16_t new_io_base, uint8_t enable);
extern void    ac97_via_remap_modem_codec(void *priv, uint16_t new_io_base, uint8_t enable);

extern ac97_codec_t **ac97_codec;
extern int            ac97_codec_count;
extern int            ac97_codec_id;

/* Beige: set beside ac97_codec by a controller: called when a codec's
   volumes change without a register write (AD198x jacks), else NULL. */
extern void (*ac97_codec_update)(void *priv);
extern void  *ac97_codec_update_priv;

/* Beige: the AD198x's jack pins at run time, and the debug_cmd / automation
   "ac97" command ("jacks <0-3> [codec]", "state"). */
extern void ac97_codec_set_jacks(ac97_codec_t *dev, uint8_t pins);
extern int  ac97_codec_command(const char *args, char *out, int out_len);

#ifdef EMU_DEVICE_H
extern const device_t ad1819_device;
extern const device_t ad1881_device;
extern const device_t ad1881a_device;
extern const device_t ad1885_device;
extern const device_t ad1887_device;
extern const device_t ad1886a_device;
extern const device_t ad1980_device;
extern const device_t ad1981a_device;
extern const device_t ad1981b_device;
extern const device_t ymf743_device;
extern const device_t ymf753_device;
extern const device_t ak4540_device;
extern const device_t alc100_device;
extern const device_t cs4297_device;
extern const device_t cs4297a_device;
#    define ct1297_device tr28023_device
extern const device_t ice1232_device;
extern const device_t stac9708_device;
extern const device_t stac9721_device;
extern const device_t stac9758_device;
extern const device_t tr28023_device;
#    define vt1611a_device ice1232_device
extern const device_t w83971d_device;
extern const device_t wm9701a_device;
#ifdef USE_SOFTMODEM
extern const device_t si3036_device;
#endif

extern const device_t ac97_via_device;

/* Beige: the ICH2's AC'97 audio (func 0) and modem (func 1) controllers,
   its device 31 functions 5 and 6 (intel_ich2.c hands their configuration
   space over). */
extern uint8_t ac97_ich_pci_read(void *priv, int func, int addr);
extern void    ac97_ich_pci_write(void *priv, int func, int addr, uint8_t val);
extern void    ac97_ich_set_slot(void *priv, uint8_t *slotp, int pin);
extern void    ac97_ich_set_disabled(void *priv, int audio, int modem);
extern void    ac97_ich_set_variant(void *priv, uint16_t audio_id, uint16_t modem_id, uint8_t rev, int six_ch);
extern const device_t ac97_ich_device;
#endif

#endif /*SOUND_AC97_H*/
