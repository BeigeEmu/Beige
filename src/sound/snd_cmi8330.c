/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          C-Media CMI8330/8330A ISA Plug and Play audio chip emulation.
 *
 *          One chip with four ISA PnP logical devices (card ID CMI0001):
 *            0 @@@0001  Windows Sound System codec (an AD1848 with C-Media's
 *                       enhanced mixer registers) and the OPL3
 *            1 @H@0001  MPU-401 UART
 *            2 @P@0001  game port
 *            3 @X@0001  Sound Blaster 16 (DSP, CT1745 mixer)
 *          The SB16 and WSS engines are independent and can run together
 *          (C-Media's and Linux's drivers play through one, record through
 *          the other). The enhanced registers (I16-I26, opened by I12 bit 6)
 *          follow the CMI8330A datasheet; the master volume (I19) and the
 *          WSS mute (I23 bit 2) are applied, the rest is stored. The codec's
 *          I6/I7 mute bit is not a mute here: C-Media's Windows driver writes
 *          80h there and plays. Not emulated: 3D surround, S/PDIF, the external
 *          wavetable input.
 *
 * Authors: Beige contributors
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
#include <beige/io.h>
#include <beige/midi.h>
#include <beige/timer.h>
#include <beige/pic.h>
#include <beige/sound.h>
#include <beige/gameport.h>
#include <beige/snd_ad1848.h>
#include <beige/snd_mpu401.h>
#include <beige/snd_opl.h>
#include <beige/snd_sb.h>
#include <beige/plat_unused.h>
#include <beige/log.h>
#include <beige/isapnp.h>

#ifdef ENABLE_CMI8330_LOG
int cmi8330_do_log = ENABLE_CMI8330_LOG;

static void
cmi8330_log(void *priv, const char *fmt, ...)
{
    if (cmi8330_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define cmi8330_log(priv, fmt, ...)
#endif

/* Enhanced registers (WSS I16-I26 with MODE2 set) */
#define CMI_REG_RECMUX  0x10 /* Spiren Ensbmix 3dsen Rcdlen Rcdren Rlnlen Rlnren Rmicen */
#define CMI_REG_MUTE    0x11 /* Spiplay Mgctl - Vlnlm Vlnrm Vcdlm Vcdrm Vmicm */
#define CMI_REG_MICSPK  0x12
#define CMI_REG_MASTER  0x13 /* left 7:4, right 3:0 */
#define CMI_REG_MUTE2   0x17 /* - - Rsynren Rsynlen Fmute Wssm Vsynlm Vsynrm */

typedef struct cmi8330_t {
    ad1848_t ad1848;
    sb_t    *sb;
    mpu_t   *mpu;
    void    *gameport;
    void    *pnp_card;

    uint16_t wss_addr;
    uint16_t opl_addr;
    uint16_t sb_addr;

    int32_t buffer[SOUNDBUFLEN * 2];
    int32_t sb_buffer[SOUNDBUFLEN * 2];

    void *src_snd; /* the WSS codec's sound source (the SB16's is sb->src_snd) */
    int32_t music_buffer[MUSICBUFLEN * 2];

    void *log;
} cmi8330_t;

static double cmi8330_master_vols[16];
static double cmi8330_input_gain_vols_4bits[16];

static uint8_t cmi8330_pnp_rom[] = {
    /* CMI0001, serial 0, dummy checksum (filled in by isapnp_add_card) */
    0x0d, 0xa9, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
    /* PnP version 1.0, vendor version 1.0 */
    0x0a, 0x10, 0x10,
    /* ANSI identifier */
    0x82, 0x11, 0x00, 'C', 'M', 'I', '8', '3', '3', '0', ' ', 'P', 'n', 'P', ' ', 'A', 'u', 'd', 'i', 'o',

    /* Logical device 0: @@@0001, WSS codec + OPL3 */
    0x15, 0x00, 0x00, 0x00, 0x01, 0x00,
    /* IRQ 5, 7, 9, 10, 11, 12 */
    0x22, 0xa0, 0x1e,
    /* DMA 0, 1, 3, 8-bit */
    0x2a, 0x0b, 0x08,
    /* Start dependent functions, preferred: WSS 530h, OPL 388h */
    0x31, 0x00,
    0x47, 0x01, 0x30, 0x05, 0x30, 0x05, 0x08, 0x08,
    0x47, 0x01, 0x88, 0x03, 0x88, 0x03, 0x08, 0x08,
    /* acceptable: WSS E80h or F40h, OPL 388h-3F8h */
    0x30,
    0x47, 0x01, 0x80, 0x0e, 0x80, 0x0e, 0x08, 0x08,
    0x47, 0x01, 0x88, 0x03, 0xf8, 0x03, 0x08, 0x08,
    0x30,
    0x47, 0x01, 0x40, 0x0f, 0x40, 0x0f, 0x08, 0x08,
    0x47, 0x01, 0x88, 0x03, 0xf8, 0x03, 0x08, 0x08,
    /* End dependent functions */
    0x38,

    /* Logical device 1: @H@0001, MPU-401 */
    0x15, 0x01, 0x00, 0x00, 0x01, 0x00,
    /* I/O 300h-330h, 16-byte alignment, 2 addresses; no IRQ (C-Media's INF
       gives it none: an interrupt-driven MPU would cost the SB16 or WSS theirs) */
    0x47, 0x01, 0x00, 0x03, 0x30, 0x03, 0x10, 0x02,

    /* Logical device 2: @P@0001, game port */
    0x15, 0x02, 0x00, 0x00, 0x01, 0x00,
    /* I/O 200h-208h, 8-byte alignment, 8 addresses */
    0x47, 0x01, 0x00, 0x02, 0x08, 0x02, 0x08, 0x08,

    /* Logical device 3: @X@0001, Sound Blaster 16 */
    0x15, 0x03, 0x00, 0x00, 0x01, 0x00,
    /* I/O 220h or 240h, 16 addresses */
    0x47, 0x01, 0x20, 0x02, 0x40, 0x02, 0x20, 0x10,
    /* IRQ 5, 7, 9, 10, 11, 12 */
    0x22, 0xa0, 0x1e,
    /* DMA 0, 1, 3, 8-bit */
    0x2a, 0x0b, 0x08,
    /* DMA 5, 7, 16-bit */
    0x2a, 0xa0, 0x12,

    /* End tag, dummy checksum (filled in by isapnp_add_card) */
    0x79, 0x00
};

/* WSS base + 0-3: the configuration/ID ports of a Windows Sound System card.
   PnP sets the IRQ and DMA, so only the ID (04h) is answered. */
static uint8_t
cmi8330_wss_read(UNUSED(uint16_t addr), UNUSED(void *priv))
{
    return 0x04;
}

static void
cmi8330_wss_write(UNUSED(uint16_t addr), UNUSED(uint8_t val), UNUSED(void *priv))
{
    /* Ignored: the IRQ and DMA come from Plug and Play. */
}

static void
cmi8330_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    cmi8330_t    *dev    = (cmi8330_t *) priv;
    const uint8_t master = dev->ad1848.xregs[CMI_REG_MASTER];
    const double  vol_l  = cmi8330_master_vols[master >> 4];
    const double  vol_r  = cmi8330_master_vols[master & 0x0f];
    const int     wss_on = !(dev->ad1848.xregs[CMI_REG_MUTE2] & 0x04);

    memset(dev->buffer, 0, len * 2 * sizeof(int32_t));

    /* WSS DAC (its I6/I7 attenuation applied by the codec) */
    ad1848_update(&dev->ad1848);
    if (wss_on) {
        for (uint16_t c = 0; c < len * 2; c++)
            dev->buffer[c] += dev->ad1848.buffer[c] / 2;
    }
    dev->ad1848.pos = 0;

    for (uint16_t c = 0; c < len * 2; c += 2) {
        buffer[c] += (int32_t) (dev->buffer[c] * vol_l);
        buffer[c + 1] += (int32_t) (dev->buffer[c + 1] * vol_r);
    }
}

/* The SB16 DSP through the SB16 mixer, on a source of its own: the DSP runs it
   at the rate the guest programs (snd_sb_dsp.c), the WSS codec's at the host's. */
static void
cmi8330_get_sb_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    cmi8330_t    *dev    = (cmi8330_t *) priv;
    const uint8_t master = dev->ad1848.xregs[CMI_REG_MASTER];
    const double  vol_l  = cmi8330_master_vols[master >> 4];
    const double  vol_r  = cmi8330_master_vols[master & 0x0f];

    memset(dev->sb_buffer, 0, len * 2 * sizeof(int32_t));
    sb_get_buffer_sb16_awe32(dev->sb_buffer, len, dev->sb);

    for (uint16_t c = 0; c < len * 2; c += 2) {
        buffer[c] += (int32_t) (dev->sb_buffer[c] * vol_l);
        buffer[c + 1] += (int32_t) (dev->sb_buffer[c + 1] * vol_r);
    }
}

static void
cmi8330_get_music_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    cmi8330_t    *dev    = (cmi8330_t *) priv;
    const uint8_t master = dev->ad1848.xregs[CMI_REG_MASTER];
    const double  vol_l  = cmi8330_master_vols[master >> 4];
    const double  vol_r  = cmi8330_master_vols[master & 0x0f];

    memset(dev->music_buffer, 0, len * 2 * sizeof(int32_t));

    /* OPL3 through the SB16 mixer's FM volume (always run: the OPL buffer
       must be drained) */
    sb_get_music_buffer_sb16_awe32(dev->music_buffer, len, dev->sb);

    /* Not Fmute (I23 bit 3): C-Media's own Windows driver sets it (I23 = 38h)
       and still plays FM through CMOPL.DRV, so it can't silence the OPL3 */

    for (uint16_t c = 0; c < len * 2; c += 2) {
        buffer[c] += (int32_t) (dev->music_buffer[c] * vol_l);
        buffer[c + 1] += (int32_t) (dev->music_buffer[c + 1] * vol_r);
    }
}

#define CMI8330_RECORD_CLAMP(x) (((x) < -32768) ? -32768 : (((x) > 32767) ? 32767 : (x)))

/* Beige: the chip's record mux, which feeds its one ADC whichever engine
   records (C-Media's Win9x driver selects the sources here, records through
   the SB16 DSP and leaves 3Dh/3Eh at their reset value). With any of the
   enhanced record switches on (I16 bits 4-0: CD left/right, line
   left/right, mic), the ADC hears what they select, line and CD at their
   record gains (I19h, I1Ah: taken as 2 dB steps, 15 = 0 dB, as the master
   volume; the datasheet gives no scale); otherwise the engine's own
   selector stands (returns 0). The host's input is the microphone, and the
   line input while nothing emulated drives it; what is cabled to the line
   and CD inputs (a TV card, the CD-ROM drives) is recorded from there. The
   mic gain (Vadmic) is stored only; the external wavetable and S/PDIF-in
   routes have nothing behind them. */
static int
cmi8330_record_mux(void *priv, const int16_t *host, int c, int32_t *l, int32_t *r)
{
    const cmi8330_t *dev    = (const cmi8330_t *) priv;
    const uint8_t   *x      = dev->ad1848.xregs;
    const uint8_t    recmux = x[CMI_REG_RECMUX] & 0x1f;

    if (!recmux)
        return 0;

    const int16_t *eline = sound_in_get_ain(SOUND_AIN_LINE);
    const int16_t *ecd   = sound_in_get_ain(SOUND_AIN_CD);
    const double   mic   = (host[c] + host[c + 1]) / 2;
    const double   ln_l  = (eline ? eline[c] : host[c]) * cmi8330_master_vols[x[0x19] >> 4];
    const double   ln_r  = (eline ? eline[c + 1] : host[c + 1]) * cmi8330_master_vols[x[0x19] & 0x0f];
    const double   cd_l  = (ecd ? ecd[c] : 0) * cmi8330_master_vols[x[0x1a] >> 4];
    const double   cd_r  = (ecd ? ecd[c + 1] : 0) * cmi8330_master_vols[x[0x1a] & 0x0f];
    const double   m     = (recmux & 0x01) ? mic : 0.0;

    *l = (int32_t) lrint(m + ((recmux & 0x04) ? ln_l : 0.0) + ((recmux & 0x10) ? cd_l : 0.0));
    *r = (int32_t) lrint(m + ((recmux & 0x02) ? ln_r : 0.0) + ((recmux & 0x08) ? cd_r : 0.0));
    return 1;
}

/* The WSS codec's record path, as snd_wss.c's: the host input resampled to the
   codec's rate, with a low-pass filter when decimating. */
static void
cmi8330_record_aa_design(ad1848_t *ad1848, int out_rate, int in_rate)
{
    const double fc    = (0.9 * 0.5) * ((double) out_rate);
    const double w0    = (2.0 * M_PI * fc) / ((double) in_rate);
    const double cw    = cos(w0);
    const double sw    = sin(w0);
    const double alpha = sw / (2.0 * 0.70710678118654752);
    const double a0    = 1.0 + alpha;

    ad1848->record_aa_b0_mic = ((1.0 - cw) / 2.0) / a0;
    ad1848->record_aa_b1_mic = (1.0 - cw) / a0;
    ad1848->record_aa_b2_mic = ad1848->record_aa_b0_mic;
    ad1848->record_aa_a1_mic = (-2.0 * cw) / a0;
    ad1848->record_aa_a2_mic = (1.0 - alpha) / a0;
}

static double
cmi8330_record_aa_step(ad1848_t *ad1848, int ch, double x)
{
    const double y = (ad1848->record_aa_b0_mic * x) + ad1848->record_aa_z1_mic[ch];

    ad1848->record_aa_z1_mic[ch] = (ad1848->record_aa_b1_mic * x) - (ad1848->record_aa_a1_mic * y)
                                   + ad1848->record_aa_z2_mic[ch];
    ad1848->record_aa_z2_mic[ch] = (ad1848->record_aa_b2_mic * x) - (ad1848->record_aa_a2_mic * y);

    return y;
}

static void
cmi8330_put_buffer(int16_t *buffer, int len, void *priv)
{
    cmi8330_t *dev    = (cmi8330_t *) priv;
    ad1848_t  *ad1848 = &dev->ad1848;
    const int  cap_rate = sound_backend_input_get_rate();
    const int  denom    = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    const int  rate     = ad1848->freq;

    if (rate <= 0)
        return;

    if ((denom != ad1848->record_denom_mic) || (rate != ad1848->record_rate_mic)) {
        ad1848->record_denom_mic      = denom;
        ad1848->record_rate_mic       = rate;
        ad1848->record_phase_mic      = 0;
        ad1848->record_prev_l_mic     = 0;
        ad1848->record_prev_r_mic     = 0;
        ad1848->record_prev_valid_mic = 0;
        ad1848->record_aa_z1_mic[0] = ad1848->record_aa_z1_mic[1] = 0.0;
        ad1848->record_aa_z2_mic[0] = ad1848->record_aa_z2_mic[1] = 0.0;
        ad1848->record_aa_active_mic = 0;
        if (rate < denom) {
            cmi8330_record_aa_design(ad1848, rate, denom);
            ad1848->record_aa_active_mic = 1;
        }
    }

    const int interp = (rate != denom);
    const int filt   = ad1848->record_aa_active_mic;
    const int gain_l = ad1848->regs[0] & 0x0f;
    const int gain_r = ad1848->regs[1] & 0x0f;
    /* Beige: the codec's own input select (I0/I1 bits 7:6: 00 line, 10
       mic), unless the record mux (cmi8330_record_mux()) is in use. */
    const int16_t *eline = sound_in_get_ain(SOUND_AIN_LINE);
    const int      sel_l_mic  = ((ad1848->regs[0] & 0xc0) == 0x80);
    const int      sel_l_line = ((ad1848->regs[0] & 0xc0) == 0x40);
    const int      sel_r_mic  = ((ad1848->regs[1] & 0xc0) == 0x80);
    const int      sel_r_line = ((ad1848->regs[1] & 0xc0) == 0x40);

    for (int c = 0; c < len * 2; c += 2) {
        const int32_t cap_l = (int32_t) buffer[c];
        const int32_t cap_r = (int32_t) buffer[c + 1];
        const int32_t mic   = (cap_l + cap_r) / 2;
        int32_t       mix_l = (mic * sel_l_mic) + ((eline ? eline[c] : cap_l) * sel_l_line);
        int32_t       mix_r = (mic * sel_r_mic) + ((eline ? eline[c + 1] : cap_r) * sel_r_line);

        (void) cmi8330_record_mux(dev, buffer, c, &mix_l, &mix_r);

        if (filt) {
            mix_l = (int32_t) lrint(cmi8330_record_aa_step(ad1848, 0, (double) mix_l));
            mix_r = (int32_t) lrint(cmi8330_record_aa_step(ad1848, 1, (double) mix_r));
        }

        const int32_t in_l = CMI8330_RECORD_CLAMP(mix_l * cmi8330_input_gain_vols_4bits[gain_l]);
        const int32_t in_r = CMI8330_RECORD_CLAMP(mix_r * cmi8330_input_gain_vols_4bits[gain_r]);

        if (!ad1848->record_prev_valid_mic) {
            ad1848->record_prev_l_mic     = in_l;
            ad1848->record_prev_r_mic     = in_r;
            ad1848->record_prev_valid_mic = 1;
        }

        ad1848->record_phase_mic += rate;
        while (ad1848->record_phase_mic >= denom) {
            int32_t out_l = in_l;
            int32_t out_r = in_r;

            ad1848->record_phase_mic -= denom;
            if (interp) {
                const int32_t num = rate - ad1848->record_phase_mic;

                out_l = ad1848->record_prev_l_mic + (int32_t) ((((int64_t) (in_l - ad1848->record_prev_l_mic)) * num) / rate);
                out_r = ad1848->record_prev_r_mic + (int32_t) ((((int64_t) (in_r - ad1848->record_prev_r_mic)) * num) / rate);
            }

            ad1848->record_buffer[ad1848->record_pos_write_mic]                = (int16_t) out_l;
            ad1848->record_buffer[(ad1848->record_pos_write_mic + 1) & 0xffff] = (int16_t) out_r;
            ad1848->record_pos_write_mic = (ad1848->record_pos_write_mic + 2) & 0xffff;
        }

        ad1848->record_prev_l_mic = in_l;
        ad1848->record_prev_r_mic = in_r;
    }
}

static void
cmi8330_put_buffer_sb(int16_t *buffer, int len, void *priv)
{
    const cmi8330_t *dev = (cmi8330_t *) priv;

    sb_put_buffer_sb16_awe32(buffer, len, dev->sb);
}

static void
cmi8330_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    cmi8330_t *dev = (cmi8330_t *) priv;
    sb_t      *sb  = dev->sb;

    switch (ld) {
        case 0: /* WSS + OPL3 */
            if (dev->wss_addr) {
                io_removehandler(dev->wss_addr, 4, cmi8330_wss_read, NULL, NULL, cmi8330_wss_write, NULL, NULL, dev);
                io_removehandler(dev->wss_addr + 4, 4, ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &dev->ad1848);
                dev->wss_addr = 0;
            }
            if (dev->opl_addr) {
                io_removehandler(dev->opl_addr, 4, sb->opl.read, NULL, NULL, sb->opl.write, NULL, NULL, sb->opl.priv);
                dev->opl_addr = 0;
            }
            ad1848_setirq(&dev->ad1848, 0);
            ad1848_setdma(&dev->ad1848, 4);

            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED) {
                    dev->wss_addr = config->io[0].base;
                    io_sethandler(dev->wss_addr, 4, cmi8330_wss_read, NULL, NULL, cmi8330_wss_write, NULL, NULL, dev);
                    io_sethandler(dev->wss_addr + 4, 4, ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &dev->ad1848);
                }
                if (config->io[1].base != ISAPNP_IO_DISABLED) {
                    dev->opl_addr = config->io[1].base;
                    io_sethandler(dev->opl_addr, 4, sb->opl.read, NULL, NULL, sb->opl.write, NULL, NULL, sb->opl.priv);
                }
                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED)
                    ad1848_setirq(&dev->ad1848, config->irq[0].irq);
                if (config->dma[0].dma != ISAPNP_DMA_DISABLED)
                    ad1848_setdma(&dev->ad1848, config->dma[0].dma);
            }
            cmi8330_log(dev->log, "WSS %04X, OPL %04X, IRQ %d, DMA %d\n", dev->wss_addr, dev->opl_addr,
                        dev->ad1848.irq, dev->ad1848.dma);
            break;

        case 1: /* MPU-401 */
            mpu401_change_addr(dev->mpu, 0);
            mpu401_setirq(dev->mpu, -1);
            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED)
                    mpu401_change_addr(dev->mpu, config->io[0].base);
                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED)
                    mpu401_setirq(dev->mpu, config->irq[0].irq);
            }
            break;

        case 2: /* Game port */
            gameport_remap(dev->gameport, (config->activate && (config->io[0].base != ISAPNP_IO_DISABLED)) ? config->io[0].base : 0);
            break;

        case 3: /* Sound Blaster 16 */
            if (dev->sb_addr) {
                io_removehandler(dev->sb_addr, 4, sb->opl.read, NULL, NULL, sb->opl.write, NULL, NULL, sb->opl.priv);
                io_removehandler(dev->sb_addr + 8, 2, sb->opl.read, NULL, NULL, sb->opl.write, NULL, NULL, sb->opl.priv);
                io_removehandler(dev->sb_addr + 4, 2, sb_ct1745_mixer_read, NULL, NULL, sb_ct1745_mixer_write, NULL, NULL, sb);
                dev->sb_addr = 0;
            }
            sb_dsp_setaddr(&sb->dsp, 0);
            sb_dsp_setirq(&sb->dsp, 0);
            sb_dsp_setdma8(&sb->dsp, ISAPNP_DMA_DISABLED);
            sb_dsp_setdma16(&sb->dsp, ISAPNP_DMA_DISABLED);

            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED) {
                    dev->sb_addr = config->io[0].base;
                    io_sethandler(dev->sb_addr, 4, sb->opl.read, NULL, NULL, sb->opl.write, NULL, NULL, sb->opl.priv);
                    io_sethandler(dev->sb_addr + 8, 2, sb->opl.read, NULL, NULL, sb->opl.write, NULL, NULL, sb->opl.priv);
                    io_sethandler(dev->sb_addr + 4, 2, sb_ct1745_mixer_read, NULL, NULL, sb_ct1745_mixer_write, NULL, NULL, sb);
                    sb_dsp_setaddr(&sb->dsp, dev->sb_addr);
                }
                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED)
                    sb_dsp_setirq(&sb->dsp, config->irq[0].irq);
                if (config->dma[0].dma != ISAPNP_DMA_DISABLED)
                    sb_dsp_setdma8(&sb->dsp, config->dma[0].dma);

                const uint8_t dma16 = config->dma[1].dma;
                sb_dsp_setdma16_enabled(&sb->dsp, dma16 != ISAPNP_DMA_DISABLED);
                sb_dsp_setdma16_translate(&sb->dsp, dma16 < ISAPNP_DMA_DISABLED);
                if (dma16 != ISAPNP_DMA_DISABLED)
                    sb_dsp_setdma16(&sb->dsp, dma16);
            }
            cmi8330_log(dev->log, "SB16 %04X\n", dev->sb_addr);
            break;

        default:
            break;
    }
}

static void *
cmi8330_init(UNUSED(const device_t *info))
{
    cmi8330_t *dev = calloc(1, sizeof(cmi8330_t));

    dev->log = log_open("CMI8330");

    /* WSS codec: an AD1848 with the enhanced registers */
    ad1848_init(&dev->ad1848, AD1848_TYPE_DEFAULT);
    dev->ad1848.cmi8330 = 1;
    dev->ad1848.xregs[CMI_REG_RECMUX] = 0x40; /* SB16 mixer enabled */
    dev->ad1848.xregs[CMI_REG_MUTE]   = 0x40; /* Mgctl */
    dev->ad1848.xregs[CMI_REG_MICSPK] = 0x10; /* PC speaker volume 10b */
    dev->ad1848.xregs[CMI_REG_MASTER] = 0xcc;
    ad1848_setirq(&dev->ad1848, 0);
    ad1848_setdma(&dev->ad1848, 4);

    /* SB16 with the chip's OPL3 */
    dev->sb      = calloc(1, sizeof(sb_t));
    dev->sb->pnp = 1;
    dev->sb->opl_enabled = 1;
    fm_driver_get_cs(FM_YMF262, &dev->sb->opl);
    sb_dsp_set_real_opl(&dev->sb->dsp, 1);
    sb_dsp_init(&dev->sb->dsp, SB16_DSP_405, SB_SUBTYPE_DEFAULT, dev->sb);
    sb_dsp_setdma16_supported(&dev->sb->dsp, 1);
    sb_ct1745_mixer_reset(dev->sb);
    dev->sb->mixer_enabled            = 1;
    dev->sb->mixer_sb16.output_filter = 1;
    sb_dsp_setaddr(&dev->sb->dsp, 0);
    sb_dsp_setirq(&dev->sb->dsp, 0);
    sb_dsp_setdma8(&dev->sb->dsp, ISAPNP_DMA_DISABLED);
    sb_dsp_setdma16(&dev->sb->dsp, ISAPNP_DMA_DISABLED);

    dev->src_snd = sound_source_add_stream(I_NORMAL, cmi8330_get_buffer, dev);
    sound_source_set_label(dev->src_snd, "WSS");
    dev->ad1848.clock = sound_source_get_pos_ptr(dev->src_snd);
    dev->sb->src_snd = sound_source_add_stream(I_NORMAL, cmi8330_get_sb_buffer, dev);
    sound_source_set_label(dev->sb->src_snd, "Sound Blaster");
    dev->sb->dsp.clock = sound_source_get_pos_ptr(dev->sb->src_snd);
    dev->sb->src_music = sound_source_add_stream(I_MUSIC, cmi8330_get_music_buffer, dev);
    if (dev->sb->opl.set_clock != NULL)
        dev->sb->opl.set_clock(dev->sb->opl.priv, sound_source_get_pos_ptr(dev->sb->src_music));
    sound_in_add_handler_ex(cmi8330_put_buffer, dev, SOUND_IN_OWN_INPUTS);
    sound_in_add_handler_ex(cmi8330_put_buffer_sb, dev, SOUND_IN_OWN_INPUTS); /* Beige: 3Dh/3Eh, as the SB16's */
    dev->sb->record_mux      = cmi8330_record_mux; /* Beige: or the chip's record mux */
    dev->sb->record_mux_priv = dev;
    sound_in_start_input();
    sound_set_cd_audio_filter(sb16_awe32_filter_cd_audio, dev->sb);
    sound_set_line_in_filter(sb16_awe32_filter_line_in, dev->sb); /* Beige: Line 38h/39h */

    dev->mpu = (mpu_t *) calloc(1, sizeof(mpu_t));
    mpu401_init(dev->mpu, 0, -1, M_UART, device_get_config_int("receive_input401"));
    sb_dsp_set_mpu(&dev->sb->dsp, dev->mpu);

    if (device_get_config_int("receive_input"))
        midi_in_handler(1, sb_dsp_input_msg, sb_dsp_input_sysex, sb_dsp_input_remain, &dev->sb->dsp);

    dev->gameport = gameport_add(&gameport_pnp_device);
    gameport_remap(dev->gameport, 0);

    dev->pnp_card = isapnp_add_card(cmi8330_pnp_rom, sizeof(cmi8330_pnp_rom), cmi8330_pnp_config_changed,
                                    NULL, NULL, NULL, dev);

    for (uint8_t c = 0; c < 16; c++) {
        /* Master: 2 dB steps, 15 = 0 dB (the datasheet gives no scale) */
        cmi8330_master_vols[c] = pow(10.0, -((15 - c) * 2.0) / 20.0);

        double gain = 0.0;
        if (c & 0x01)
            gain += 1.5;
        if (c & 0x02)
            gain += 3.0;
        if (c & 0x04)
            gain += 6.0;
        if (c & 0x08)
            gain += 12.0;
        cmi8330_input_gain_vols_4bits[c] = pow(10.0, gain / 20.0); /* Beige: amplitude, not truncated to an int */
    }

    return dev;
}

static void
cmi8330_close(void *priv)
{
    cmi8330_t *dev = (cmi8330_t *) priv;

    sound_source_remove(dev->src_snd);
    sb_close(dev->sb); /* and the SB16's sources */
    free(dev->mpu);

    if (dev->log != NULL) {
        log_close(dev->log);
        dev->log = NULL;
    }

    free(dev);
}

static void
cmi8330_speed_changed(void *priv)
{
    cmi8330_t *dev = (cmi8330_t *) priv;

    ad1848_speed_changed(&dev->ad1848);
    sb_speed_changed(dev->sb);
}

static const device_config_t cmi8330_config[] = {
  // clang-format off
    {
        .name           = "receive_input",
        .description    = "Receive MIDI input",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "receive_input401",
        .description    = "Receive MIDI input (MPU-401)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t cmi8330_device = {
    .name          = "C-Media CMI8330",
    .internal_name = "cmi8330",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = cmi8330_init,
    .close         = cmi8330_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = cmi8330_speed_changed,
    .force_redraw  = NULL,
    .config        = cmi8330_config
};

const device_t cmi8330_onboard_device = {
    .name          = "C-Media CMI8330 (On-Board)",
    .internal_name = "cmi8330_onboard",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = 1,
    .init          = cmi8330_init,
    .close         = cmi8330_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = cmi8330_speed_changed,
    .force_redraw  = NULL,
    .config        = cmi8330_config
};
