/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          C/MS emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2024-2026 Jasmine Iwanek.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/sound.h>
#include <beige/snd_cms.h>
#include <beige/sound.h>
#include <beige/plat_unused.h>
#include "saasound/SAASound.h"

#ifdef ENABLE_CMS_LOG
uint8_t cms_do_log = ENABLE_CMS_LOG;

static void
cms_log(const char *fmt, ...)
{
    va_list ap;

    if (cms_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cms_log(fmt, ...)
#endif

/* Envelope generators (Philips SAA1099 datasheet, 1986-11: Table 3 and Fig. 5).
   Register 18h/19h: bit 0 inverts the right side, bits 3-1 the waveform, bit 4 3-bit resolution
   (the envelope runs twice as fast, in steps of two), bit 5 the clock (0: each half period of
   frequency generator 1/4, 1: each write to the address register), bit 7 enable. Enable and
   resolution act at once; the other (buffered) bits wait for the end of the running period,
   or act at once when the envelope is off or a single one has ended. Generator 0 shapes
   channel 2 and generator 1 channel 5 (Fig. 1), whose amplitude then loses its LSB. */
static int
cms_env_period(const uint8_t ctrl)
{
    const uint8_t mode = (ctrl >> 1) & 7;

    return ((mode == 4) || (mode == 5)) ? 32 : 16;
}

static void
cms_env_start(cms_t *cms, const int chip, const int gen, const uint8_t val)
{
    cms->env_ctrl[chip][gen]   = val;
    cms->env_loaded[chip][gen] = 0;
    cms->env_step[chip][gen]   = 0;
    cms->env_done[chip][gen]   = 0;
}

static void
cms_env_clock(cms_t *cms, const int chip, const int gen)
{
    const uint8_t reg = cms->regs[chip][0x18 + gen];

    if (!(reg & 0x80) || cms->env_done[chip][gen])
        return;

    cms->env_step[chip][gen] += (reg & 0x10) ? 2 : 1;
    if (cms->env_step[chip][gen] >= cms_env_period(cms->env_ctrl[chip][gen])) {
        /* End of the period: positions (3)/(4) in Fig. 5. */
        if (cms->env_loaded[chip][gen])
            cms_env_start(cms, chip, gen, cms->env_pending[chip][gen]);
        else {
            cms->env_step[chip][gen] = 0;
            /* Zero amplitude and the single envelopes stop here (the odd modes repeat). */
            if (!(cms->env_ctrl[chip][gen] & 0x02))
                cms->env_done[chip][gen] = 1;
        }
    }
}

static void
cms_env_write(cms_t *cms, const int chip, const int gen, const uint8_t val)
{
    const uint8_t old = cms->regs[chip][0x18 + gen];

    cms->regs[chip][0x18 + gen] = val;

    if (!(val & 0x80) || !(old & 0x80) || cms->env_done[chip][gen])
        cms_env_start(cms, chip, gen, val);
    else {
        cms->env_pending[chip][gen] = val;
        cms->env_loaded[chip][gen]  = 1;
    }
}

/* Envelope level 0-15 for the left (right = 0) or right side. */
static int
cms_env_level(const cms_t *cms, const int chip, const int gen, const int right)
{
    const uint8_t ctrl = cms->env_ctrl[chip][gen];
    const int     step = cms->env_step[chip][gen];
    int           level;

    if (cms->env_done[chip][gen])
        level = 0;
    else switch ((ctrl >> 1) & 7) {
        default:
        case 0: /* Zero amplitude */
            level = 0;
            break;
        case 1: /* Maximum amplitude */
            level = 15;
            break;
        case 2: /* Single decay */
        case 3: /* Repetitive decay */
            level = 15 - step;
            break;
        case 4: /* Single triangular */
        case 5: /* Repetitive triangular */
            level = (step < 16) ? step : (31 - step);
            break;
        case 6: /* Single attack */
        case 7: /* Repetitive attack */
            level = step;
            break;
    }

    if (right && (ctrl & 0x01))
        level = 15 - level;
    if (cms->regs[chip][0x18 + gen] & 0x10)
        level &= 0x0e;

    return level;
}

static void
cms_update_legacy(cms_t *cms)
{
    const int clk = (cms->clock != NULL) ? sound_clock_pos(cms->clock) : sound_pos_global;

    for (; cms->pos < clk; cms->pos++) {
        int16_t out_l = 0;
        int16_t out_r = 0;

        for (uint8_t c = 0; c < 4; c++) {
            switch (cms->noisetype[c >> 1][c & 1]) {
                case 0:
                    cms->noisefreq[c >> 1][c & 1] = CMS_MASTER_CLOCK / 256;
                    break;
                case 1:
                    cms->noisefreq[c >> 1][c & 1] = CMS_MASTER_CLOCK / 512;
                    break;
                case 2:
                    cms->noisefreq[c >> 1][c & 1] = CMS_MASTER_CLOCK / 1024;
                    break;
                case 3:
                    cms->noisefreq[c >> 1][c & 1] = cms->freq[c >> 1][(c & 1) * 3];
                    break;

                default:
                    break;
            }
        }
        for (uint8_t c = 0; c < 2; c++) {
            if (cms->regs[c][0x1C] & 1) {
                for (uint8_t d = 0; d < 6; d++) {
                    /* Beige: channels 2 and 5 under envelope control (SAA1099 datasheet). */
                    const int env = ((d == 2) || (d == 5)) && (cms->regs[c][0x18 + (d / 3)] & 0x80);
                    int       vol_l = cms->vol[c][d][0] * 90;
                    int       vol_r = cms->vol[c][d][1] * 90;
                    int       on;

                    if (env) {
                        vol_l = ((cms->vol[c][d][0] & 0x0e) * 90 * cms_env_level(cms, c, d / 3, 0)) / 16;
                        vol_r = ((cms->vol[c][d][1] & 0x0e) * 90 * cms_env_level(cms, c, d / 3, 1)) / 16;
                    }

                    if (cms->regs[c][0x14] & (1 << d))
                        on = cms->stat[c][d];
                    else if (cms->regs[c][0x15] & (1 << d))
                        on = cms->noise[c][d / 3] & 1;
                    else
                        on = env; /* With tone and noise off, the envelope itself is heard. */

                    if (on) {
                        out_l += vol_l;
                        out_r += vol_r;
                    }

                    /* The generators run whether enabled or not: 1 and 4 may clock an envelope. */
                    cms->count[c][d] += cms->freq[c][d];
                    if (cms->count[c][d] >= 24000) {
                        cms->count[c][d] -= 24000;
                        cms->stat[c][d] ^= 1;
                        if (((d == 1) || (d == 4)) && !(cms->env_ctrl[c][d / 3] & 0x20))
                            cms_env_clock(cms, c, d / 3);
                    }
                }
                for (uint8_t d = 0; d < 2; d++) {
                    cms->noisecount[c][d] += cms->noisefreq[c][d];
                    while (cms->noisecount[c][d] >= 24000) {
                        cms->noisecount[c][d] -= 24000;
                        const uint32_t noise    = cms->noise[c][d];
                        const uint32_t feedback = !(((noise >> 17) ^ (noise >> 10)) & 1);
                        cms->noise[c][d]        = (noise << 1) | feedback;
                    }
                }
            }
        }
        cms->buffer[cms->pos << 1]       = out_l;
        cms->buffer[(cms->pos << 1) + 1] = out_r;
    }
}

void
cms_chips_init(cms_t *cms)
{
    if (cms_legacy)
        return;

    for (uint8_t c = 0; c < 2; c++) {
        cms->saa[c] = newSAASND();
        SAASNDSetClockRate(cms->saa[c], CMS_MASTER_CLOCK);
        SAASNDSetSampleRate(cms->saa[c], SOUND_FREQ);
        SAASNDSetHighpass(cms->saa[c], false);
    }
}

void
cms_chips_close(cms_t *cms)
{
    for (uint8_t c = 0; c < 2; c++) {
        if (cms->saa[c] != NULL) {
            deleteSAASND(cms->saa[c]);
            cms->saa[c] = NULL;
        }
    }
}

void
cms_update(cms_t *cms)
{
    const int clk = (cms->clock != NULL) ? sound_clock_pos(cms->clock) : sound_pos_global;
    int       len = clk - cms->pos;

    if (cms->saa[0] == NULL) {
        cms_update_legacy(cms);
        return;
    }

    if (len <= 0)
        return;

    if ((cms->pos + len) > SOUNDBUFLEN)
        len = SOUNDBUFLEN - cms->pos;

    int16_t chip_buf[2][SOUNDBUFLEN * 2];

    for (uint8_t c = 0; c < 2; c++)
        SAASNDGenerateMany(cms->saa[c], (unsigned char *) chip_buf[c], len);

    /* SAASound's output is about twice as loud as the level the old emulation used. */
    for (int c = 0; c < (len << 1); c++)
        cms->buffer[(cms->pos << 1) + c] = (chip_buf[0][c] + chip_buf[1][c]) >> 1;

    cms->pos += len;
}

void
cms_get_buffer(int32_t *buffer, const uint16_t len, void *priv)
{
    cms_t *const cms = (cms_t *) priv;

    cms_update(cms);

    for (uint16_t c = 0; c < len * 2; c++)
        buffer[c] += cms->buffer[c] * 2.0;

    cms->pos = 0;
}

static void
cms_write_legacy(cms_t *cms, const uint8_t chip, const uint8_t val)
{
    uint8_t       voice;
    const uint8_t reg     = cms->ports[chip] & 31;
    const uint8_t old_val = cms->regs[chip][reg];

    cms->regs[chip][reg] = val;
    switch (reg) {
        case 0x00 ... 0x05: /*Volume*/
            voice                    = reg & 7;
            cms->vol[chip][voice][0] = val & 0x0f;
            cms->vol[chip][voice][1] = val >> 4;
            break;
        case 0x08 ... 0x0D: /*Frequency*/
            voice                   = reg & 7;
            cms->latch[chip][voice] = (cms->latch[chip][voice] & 0x700) | val;
            cms->freq[chip][voice]  = (CMS_MASTER_CLOCK / 512 << (cms->latch[chip][voice] >> 8)) / (511 - (cms->latch[chip][voice] & 255));
            break;
        case 0x10 ... 0x12: /*Octave*/
            voice                       = (reg & 3) << 1;
            cms->latch[chip][voice]     = (cms->latch[chip][voice] & 0xFF) | ((val & 7) << 8);
            cms->latch[chip][voice + 1] = (cms->latch[chip][voice + 1] & 0xFF) | ((val & 0x70) << 4);
            cms->freq[chip][voice]      = (CMS_MASTER_CLOCK / 512 << (cms->latch[chip][voice] >> 8)) / (511 - (cms->latch[chip][voice] & 255));
            cms->freq[chip][voice + 1]  = (CMS_MASTER_CLOCK / 512 << (cms->latch[chip][voice + 1] >> 8)) / (511 - (cms->latch[chip][voice + 1] & 255));
            break;
        case 0x16: /*Noise*/
            cms->noisetype[chip][0] = val & 3;
            cms->noisetype[chip][1] = (val >> 4) & 3;
            break;
        case 0x18 ... 0x19: /*Envelope*/
            cms->regs[chip][reg] = old_val;
            cms_env_write(cms, chip, reg & 1, val);
            break;

        default:
            break;
    }
}

void
cms_write(uint16_t port, uint8_t val, void *priv)
{
    cms_t        *const cms = (cms_t *) priv;
    const uint8_t chip = (port & 2) >> 1;

    cms_log("cms_write: port=%04x val=%02x\n", port, val);

    switch (port & 0x0f) {
        case 0x01: /* SAA #1 Register Select Port */
        case 0x03: /* SAA #2 Register Select Port */
            cms->ports[chip] = val & 31;
            /* Beige: with the legacy core an address write clocks the envelopes set to
               the external clock (SAA1099 datasheet). */
            if (cms->saa[chip] == NULL) {
                cms_update(cms);
                for (uint8_t gen = 0; gen < 2; gen++) {
                    if (cms->env_ctrl[chip][gen] & 0x20)
                        cms_env_clock(cms, chip, gen);
                }
            }
            break;

        case 0x00: /* SAA #1 Data Port */
        case 0x02: /* SAA #2 Data Port */
            cms_update(cms);
            if (cms->saa[chip] != NULL)
                SAASNDWriteAddressData(cms->saa[chip], cms->ports[chip], val);
            else
                cms_write_legacy(cms, chip, val);
            break;

        case 0x06: /* GameBlaster Write Port */
        case 0x07: /* GameBlaster Write Port */
            cms->latched_data = val;
            break;

        default:
            break;
    }
}

uint8_t
cms_read(const uint16_t port, void *priv)
{
    const cms_t *cms = (cms_t *) priv;
    uint8_t      ret = 0xff;

    switch (port & 0x0f) {
        case 0x01: /* SAA #1 Register Select Port */
            ret = cms->ports[0];
            break;
        case 0x03: /* SAA #2 Register Select Port */
            ret = cms->ports[1];
            break;
        case 0x04: /* GameBlaster Read port (Always returns 0x7F) */
            ret = 0x7f;
            break;
        case 0x0a: /* GameBlaster Read Port */
        case 0x0b: /* GameBlaster Read Port */
            ret = cms->latched_data;
            break;

        default:
            break;
    }

    cms_log("cms_read: port=%04x ret=%02x\n", port, ret);

    return ret;
}

void *
cms_init(UNUSED(const device_t *info))
{
    cms_t *const cms = calloc(1, sizeof(cms_t));

    cms_log("cms_init\n");

    uint16_t port = device_get_config_hex16("base");

    io_sethandler(port, 0x0010,
                  cms_read, NULL, NULL,
                  cms_write, NULL, NULL,
                  cms);

    cms_chips_init(cms);

    cms->source = sound_source_add_stream(I_NORMAL, cms_get_buffer, cms);
    cms->clock  = sound_source_get_pos_ptr(cms->source);

    return cms;
}

void
cms_close(void *priv)
{
    cms_t *const cms = (cms_t *) priv;

    cms_log("cms_close\n");

    sound_source_remove(cms->source);

    cms_chips_close(cms);

    free(cms);
}

static const device_config_t cms_config[] = {
  // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x220,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x210", .value = 0x210 },
            { .description = "0x220", .value = 0x220 },
            { .description = "0x230", .value = 0x230 },
            { .description = "0x240", .value = 0x240 },
            { .description = "0x250", .value = 0x250 },
            { .description = "0x260", .value = 0x260 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t cms_device = {
    .name          = "Creative Music System / Game Blaster",
    .internal_name = "cms",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = cms_init,
    .close         = cms_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = cms_config
};
