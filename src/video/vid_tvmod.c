/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The TV part of a video card with a decoder on its I2C bus: the
 *          tuner, the MSP sound decoder, the channel list and the board's
 *          audio-out cable. Used by the miroMEDIA TV (S3 Trio64V+ with
 *          miro's TIMO module) and the Voodoo3 3500 TV; the card owns its
 *          video port (vinput_init_port()) and its decoder, and says once a
 *          field which input the decoder selects.
 *
 *          What reaches the port: the tuned channel (snow off any station,
 *          and for a few fields after the tuner is retuned, while the
 *          decoder would find the new signal), or what a socket carries.
 *          The tuner's AFC and field strength and what the MSP detects
 *          follow what the tuner receives, whatever input the decoder
 *          shows. The audio-out carries the MSP's output (the tuner's sound
 *          or the audio-in socket's) by its volume, source and matrix, to
 *          the sound card's line or CD input, the host, or nothing.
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
#include <beige/sound.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>

/* Fields of snow after the tuner moves: the decoder loses its lock and the
   picture rolls in (86Box PR 9457 shows the same while retuning). */
#define TV_RETUNE_FIELDS 3

struct tv_module_t {
    const char    *name;
    vinput_t      *vin;
    tvtuner_t     *tuner;
    msp34xx_t     *msp;
    int            msp_type;
    /* a card's own audio processor instead of an MSP (the RV111's TEA6320) */
    tv_audio_proc_t aproc;
    void           *aproc_priv;
    tv_chanlist_t *chans;
    vinput_src_t  *snow;
    vinput_src_t  *socket[3]; /* TV_INPUT_COMPOSITE/SVIDEO overrides */
    tv_chan_t     *tuned;
    int            plan;
    int            input;

    /* retuning */
    int last_freq;
    int last_band;
    int settle;

    /* the audio-out */
    int           aout; /* TV_AOUT_* */
    void         *snd;
    void         *ain; /* Beige: the signal for the sound card's ADC */
    vinput_src_t *asrc; /* what it plays, activated */
    uint64_t      a_pos; /* 48 kHz frames: the time asked of asrc */
    double        a_frac;
    int16_t      *a_buf;
    int           a_buf_len;
    int16_t       a_last[2];
    double        lg;
    double        lgr;
    int           lm;
    vinput_src_t *ls;
    /* Beige: BEIGE_TV_LOG=2, the audio-out's level and which source channel it
       follows (to tell the languages of a bilingual source apart) */
    double lv_out[2], lv_src[2], lv_dot[2];
    int    lv_n;
};

static int
tv_module_level_log(void)
{
    static int lvl = -1;

    if (lvl < 0) {
        const char *e = getenv("BEIGE_TV_LOG");

        lvl = e ? atoi(e) : 0;
    }
    return lvl >= 2;
}

static int
tv_module_std(const tv_module_t *m, int fm)
{
    if (fm)
        return 0x0040;
    switch (m->plan) {
        case TV_PLAN_PAL_I:
            return 0x000a;
        case TV_PLAN_PAL_DK:
        case TV_PLAN_PAL_DK_CN:
            return 0x0004;
        case TV_PLAN_NTSC_AIR:
        case TV_PLAN_NTSC_CABLE:
            /* BTSC on the 3400C/3451G; the 34x5D has no BTSC decoder and
               finds M Dual-FM (its table 6-13), mono here */
            return ((m->msp_type == MSP_3405D) || (m->msp_type == MSP_3415D)) ? 0x0002 : 0x0020; /* BTSC on the 3440G too */
        default:
            return 0x0003;
    }
}

static vinput_src_t *
tv_module_socket(tv_module_t *m, int input)
{
    tv_chan_t *ch;

    if (m->socket[input])
        return m->socket[input];
    ch = tv_chanlist_input(m->chans, input);
    return ch ? tv_chan_source(m->chans, ch) : NULL;
}

void
tv_module_update(tv_module_t *m, int input)
{
    tv_chan_t    *ch  = NULL;
    tv_chan_t    *tch = NULL; /* what the tuner receives */
    vinput_src_t *src = NULL;
    int           off = 0;
    int           fm  = 0;

    if (!m || !m->chans)
        return;
    m->input = input;

    if (m->tuner) {
        const int band = tvtuner_band(m->tuner);
        const int freq = tvtuner_freq(m->tuner);

        fm  = (band == TV_BAND_FM);
        tch = tv_chanlist_find(m->chans, band, freq, &off);
        tvtuner_set_afc(m->tuner, off, tch != NULL);
        if ((freq != m->last_freq) || (band != m->last_band)) {
            m->last_freq = freq;
            m->last_band = band;
            m->settle    = TV_RETUNE_FIELDS;
        } else if (m->settle > 0)
            m->settle--;
    }

    if (input == TV_INPUT_TUNER) {
        if (m->tuner) {
            ch  = tch;
            src = (ch && !fm && !m->settle) ? tv_chan_source(m->chans, ch) : m->snow;
        }
    } else if ((input == TV_INPUT_COMPOSITE) || (input == TV_INPUT_SVIDEO)) {
        src = tv_module_socket(m, input);
        ch  = m->socket[input] ? NULL : tv_chanlist_input(m->chans, input);
    }

    if (ch != m->tuned) {
        if (ch)
            pclog("%s: %s (%s)\n", m->name, ch->name, ch->url);
        m->tuned = ch;
    }
    vinput_set_source(m->vin, src);

    /* what the MSP detects: the tuned channel's sound carrier */
    if (m->msp) {
        int stereo    = 0;
        int bilingual = 0;

        if (tch && tch->src)
            vinput_src_audio_info(tch->src, &stereo, &bilingual);
        msp34xx_set_signal(m->msp, tch != NULL, stereo, bilingual, tv_module_std(m, fm));
    }
}

/* The audio-out: the MSP's output -- the tuned channel's sound or the
   audio-in socket's (the composite or S-Video entry's), by the MSP's
   source, matrix and volume; or the card's audio processor's source and
   volume. With neither, the tuner's sound. */
static vinput_src_t *
tv_module_aout_route(tv_module_t *m, double *gain, double *gain_r, int *matrix)
{
    tv_chan_t *ch  = NULL;
    int        sel = MSP_SRC_TUNER;
    int        off;

    *matrix = MSP_MATRIX_STEREO;
    if (m->msp)
        *gain = *gain_r = msp34xx_output(m->msp, &sel, matrix);
    else if (m->aproc) {
        *gain = m->aproc(m->aproc_priv, &sel, matrix, gain_r);
        if (sel < 0)
            *gain = *gain_r = 0.0;
    } else
        *gain = *gain_r = 1.0;
    if (((*gain <= 0.0) && (*gain_r <= 0.0)) || !m->chans)
        return NULL;
    if (sel == MSP_SRC_SCART) {
        if (m->socket[TV_INPUT_COMPOSITE])
            return m->socket[TV_INPUT_COMPOSITE];
        ch = tv_chanlist_input(m->chans, TV_INPUT_COMPOSITE);
        if (!ch)
            ch = tv_chanlist_input(m->chans, TV_INPUT_SVIDEO);
    } else if (m->tuner)
        ch = tv_chanlist_find(m->chans, tvtuner_band(m->tuner), tvtuner_freq(m->tuner), &off);
    return ch ? tv_chan_source(m->chans, ch) : NULL;
}

static void
tv_module_aout_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    tv_module_t  *m    = (tv_module_t *) priv;
    const int     rate = (sound_sample_rate > 0) ? sound_sample_rate : 48000;
    const double  step = 48000.0 / (double) rate;
    double        gain;
    double        gain_r;
    int           matrix;
    int           n;
    int           stereo;
    int           bilingual;
    int64_t       now;
    vinput_src_t *src = tv_module_aout_route(m, &gain, &gain_r, &matrix);

    if ((gain != m->lg) || (gain_r != m->lgr) || (matrix != m->lm) || (src != m->ls))
        pclog("%s: audio-out %s, gain %.3f/%.3f, matrix %i\n", m->name, src ? "a source" : "nothing", gain, gain_r,
              matrix);
    m->lg  = gain;
    m->lgr = gain_r;
    m->lm = matrix;
    m->ls = src;

    if (src != m->asrc) {
        vinput_src_activate(src, 1);
        vinput_src_activate(m->asrc, 0);
        m->asrc = src;
    }
    if (!src)
        return;

    /* the sound follows the picture's clock; resynchronised when they part */
    now = (int64_t) (vinput_time_us(m->vin) * 48 / 1000);
    if (((int64_t) m->a_pos < now - 9600) || ((int64_t) m->a_pos > now + 9600))
        m->a_pos = (uint64_t) now;

    n = (int) (m->a_frac + (double) len * step);
    if (n + 1 > m->a_buf_len) {
        m->a_buf_len = n + 64;
        m->a_buf     = realloc(m->a_buf, (size_t) m->a_buf_len * 4);
    }
    m->a_buf[0] = m->a_last[0];
    m->a_buf[1] = m->a_last[1];
    if (n > 0) {
        vinput_src_audio(src, m->a_buf + 2, n, m->a_pos * 1000 / 48);
        m->a_pos += n;
    }

    vinput_src_audio_info(src, &stereo, &bilingual);
    for (int i = 0; i < len; i++) {
        const double pos = m->a_frac + (double) i * step;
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
        l = m->a_buf[k * 2] * (1.0 - f) + m->a_buf[k1 * 2] * f;
        r = m->a_buf[k * 2 + 1] * (1.0 - f) + m->a_buf[k1 * 2 + 1] * f;
        /* a bilingual source has language 1 on L and 2 on R: sound A and B;
           a stereo one's sound A is the mono mix, B its right channel */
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
        out[1] *= gain_r;
        if (tv_module_level_log()) {
            m->lv_out[0] += out[0] * out[0];
            m->lv_out[1] += out[1] * out[1];
            m->lv_src[0] += l * l;
            m->lv_src[1] += r * r;
            m->lv_dot[0] += out[0] * l;
            m->lv_dot[1] += out[0] * r;
            if (++m->lv_n >= 2 * rate) {
                /* correlation of the left output with the source's L and R:
                   1.0 means it carries that channel (language 1 / 2) */
                const double eo = m->lv_out[0] > 0.0 ? m->lv_out[0] : 1.0;
                const double cl = m->lv_src[0] > 0.0 ? m->lv_dot[0] / sqrt(eo * m->lv_src[0]) : 0.0;
                const double cr = m->lv_src[1] > 0.0 ? m->lv_dot[1] / sqrt(eo * m->lv_src[1]) : 0.0;

                pclog("%s: audio-out level L %.1f R %.1f dBFS (source L %.1f R %.1f), out L ~ source L %.2f, ~ source R %.2f\n",
                      m->name, 10.0 * log10(m->lv_out[0] / m->lv_n / 1073741824.0 + 1e-12),
                      10.0 * log10(m->lv_out[1] / m->lv_n / 1073741824.0 + 1e-12),
                      10.0 * log10(m->lv_src[0] / m->lv_n / 1073741824.0 + 1e-12),
                      10.0 * log10(m->lv_src[1] / m->lv_n / 1073741824.0 + 1e-12), cl, cr);
                memset(m->lv_out, 0, sizeof(m->lv_out));
                memset(m->lv_src, 0, sizeof(m->lv_src));
                memset(m->lv_dot, 0, sizeof(m->lv_dot));
                m->lv_n = 0;
            }
        }
        if ((m->aout == TV_AOUT_CD) || (m->aout == TV_AOUT_LINE))
            sound_ain_write(m->ain, (m->aout == TV_AOUT_CD) ? SOUND_AIN_CD : SOUND_AIN_LINE, out[0], out[1]);
        for (int c = 0; c < 2; c++) {
            if (m->aout == TV_AOUT_CD)
                sound_cd_audio_filter_apply(c, &out[c]);
            else if (m->aout == TV_AOUT_LINE)
                sound_line_in_filter_apply(c, &out[c]);
            if (out[c] > 32767.0)
                out[c] = 32767.0;
            else if (out[c] < -32768.0)
                out[c] = -32768.0;
            buffer[i * 2 + c] += (int32_t) out[c];
        }
    }
    sound_ain_commit(m->ain);
    m->a_frac    = m->a_frac + (double) len * step - (double) n;
    m->a_last[0] = m->a_buf[n * 2];
    m->a_last[1] = m->a_buf[n * 2 + 1];
}

tv_module_t *
tv_module_init(const char *name, vinput_t *vin, int plan, const char *chan_file, int aout)
{
    tv_module_t *m   = calloc(1, sizeof(tv_module_t));
    const int    pal = (plan != TV_PLAN_NTSC_AIR) && (plan != TV_PLAN_NTSC_CABLE);

    m->name      = name;
    m->vin       = vin;
    m->plan      = plan;
    m->input     = -1;
    m->last_freq = -1;
    m->msp_type  = -1;
    m->snow      = vinput_src_open("snow:", pal);
    m->chans     = tv_chanlist_load(chan_file, plan, pal);
    m->aout      = aout;
    m->lg        = -1.0;
    m->lm        = -1;
    if (aout != TV_AOUT_NONE) {
        m->snd = sound_source_add_stream(I_NORMAL, tv_module_aout_get_buffer, m);
        m->ain = sound_ain_add(m, sound_source_get_rate(m->snd));
    }
    return m;
}

/* Beige: the tuner's AFC and lock for its new frequency, as soon as the guest
   retunes. tv_module_update() does it once a field, and a driver that reads
   the status right after a retune (3dfx's WDM scan) saw the previous
   frequency's lock and took an empty channel next to a station for one. */
static void
tv_module_retuned(void *priv)
{
    tv_module_t *m   = (tv_module_t *) priv;
    int          off = 0;
    tv_chan_t   *tch;

    if (!m->chans)
        return;
    tch = tv_chanlist_find(m->chans, tvtuner_band(m->tuner), tvtuner_freq(m->tuner), &off);
    tvtuner_set_afc(m->tuner, off, tch != NULL);
}

void
tv_module_add_tuner(tv_module_t *m, void *i2c, uint8_t addr, int type)
{
    m->tuner = tvtuner_init(i2c, addr, type);
    tvtuner_set_retune_hook(m->tuner, tv_module_retuned, m);
    pclog("%s: %s at I2C %02Xh\n", m->name, tvtuner_name(type), addr << 1);
}

void
tv_module_add_msp(tv_module_t *m, void *i2c, uint8_t addr, int type)
{
    m->msp      = msp34xx_init(i2c, addr, type);
    m->msp_type = type;
}

void
tv_module_set_audio_proc(tv_module_t *m, tv_audio_proc_t fn, void *priv)
{
    if (!m)
        return;
    m->aproc      = fn;
    m->aproc_priv = priv;
}

void
tv_module_set_socket(tv_module_t *m, int input, vinput_src_t *src)
{
    if (m && (input >= TV_INPUT_COMPOSITE) && (input <= TV_INPUT_SVIDEO))
        m->socket[input] = src;
}

tvtuner_t *
tv_module_tuner(const tv_module_t *m)
{
    return m ? m->tuner : NULL;
}

int
tv_module_plan(const tv_module_t *m)
{
    return m ? m->plan : TV_PLAN_PAL_BG;
}

void
tv_module_reset(tv_module_t *m)
{
    if (!m)
        return;
    if (m->tuner)
        tvtuner_reset(m->tuner);
    if (m->msp)
        msp34xx_reset(m->msp);
    m->last_freq = -1;
    m->settle    = 0;
}

void
tv_module_close(tv_module_t *m)
{
    if (!m)
        return;
    if (m->snd)
        sound_source_remove(m->snd);
    sound_ain_remove(m->ain, m);
    vinput_src_activate(m->asrc, 0);
    if (m->vin)
        vinput_set_source(m->vin, NULL);
    free(m->a_buf);
    tvtuner_close(m->tuner);
    msp34xx_close(m->msp);
    tv_chanlist_close(m->chans);
    vinput_src_close(m->snow); /* the sockets' sources stay the caller's */
    free(m);
}
