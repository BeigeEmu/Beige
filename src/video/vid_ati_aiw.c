/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          ATI All-in-Wonder boards: the multimedia parts around the Mach64
 *          (vid_ati_mach64.c) -- the Brooktree Bt829 decoder and the tuner on
 *          the card's I2C bus, the TV sound, the video input the decoder
 *          sees (vid_tvchan.c's channel list), and the GT-B's capture unit,
 *          which takes the decoder's fields into video memory for the
 *          overlay or the program.
 *
 *          The ATI All-in-Wonder (3D Rage II+ DVD, 109-38600-00): Philips
 *          FI1236 NTSC tuner, Bt829(A), Philips TEA5582 BTSC stereo decoder,
 *          ImpacTV TV-out; BIOS 113-38603-101, whose multimedia table
 *          ("MMEDIA") names the tuner (1), the decoder (BT829) and the audio
 *          (TEA5582). The All-in-Wonder Pro (Rage Pro, 109-52300-02): Temic
 *          4006 FN5 tuner, Bt829B, HC4052 audio switch, ImpacTV2.
 *
 *          The names and bit fields of the capture unit's registers (block 1
 *          40h-8Fh) come from X.Org's atiregs.h. How the unit follows them
 *          here is worked out from what ATI's drivers program (BEIGE_TV_LOG=1
 *          logs it).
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
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/i2c.h>
#include <beige/sound.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>
#include <beige/vid_bt829.h>
#include <beige/plat_unused.h>
#include "vid_ati_mach64.h"

/* Block 1 offsets of the capture unit. */
#define CAP_START_END   0x40
#define CAP_X_WIDTH     0x44
#define CAP_VIDEO_FORMAT 0x48
#define CAP_VBI_START_END 0x4c
#define CAP_CONFIG      0x50
#define CAP_TRIG_CNTL   0x54
#define CAP_BUF0_OFFSET 0x80
#define CAP_BUF1_OFFSET 0x84
#define CAP_ONESHOT_OFFSET 0x88
#define CAP_BUF_PITCH   0x8c

#define CAPREG(a, r)    ((a)->mach64->gtb_capture[((r) - 0x40) >> 2])

/* CAPTURE_CONFIG */
#define CFG_INPUT_MODE   (1u << 0)  /* one-shot (else continuous) */
#define CFG_START_FIELD  (1u << 1)
#define CFG_BUF_MODE     (1u << 2)  /* double buffered */
#define CFG_START_BUF    (1u << 3)
#define CFG_BUF_TYPE(c)  (((c) >> 4) & 3) /* 0 field, 1 alternating, 2 frame */
#define CFG_FIELD_FLIP   (1u << 6)
#define CFG_MIRROR       (1u << 12)
#define CFG_ONESHOT_MODE (1u << 14) /* ONESHOT_MODE_FRAME: a frame, else a field */
#define CFG_HORZ_DOWN(c) (((c) >> 16) & 3)
#define CFG_VERT_DOWN(c) (((c) >> 18) & 3)
#define CFG_OVL_BUF_MODE (1u << 28)
#define CFG_OVL_BUF_NEXT (1u << 29)

/* TRIG_CNTL */
#define TRIG_CAPTURE_EN  (1u << 31)
#define TRIG_OVL_CUR_BUF (1u << 5)
#define TRIG_OVL_BUF_ST  (1u << 6)
#define TRIG_CAP_BUF_ST  (1u << 7)
#define TRIG_TRIGGER     3u /* write 1: capture the next field/frame; reads 1 pending, 2 in progress, 0 done */

/* CRTC_INT_CNTL status bits */
#define INT_CAPBUF0      (1u << 17)
#define INT_CAPBUF1      (1u << 19)
#define INT_ONESHOT      (1u << 23)

#define AIW_LATCH_ADDR    0x3e /* 7Ch */
#define AIW_LATCH_MUTE    0x10 /* the board's audio off */
#define AIW_LATCH_TVAUDIO 0x40 /* the tuner's audio, else the video input's */

/* The decoder's inputs on the board, as ATI's Video Player 5.2 selects them
   on the Rage II card: MUXSEL 10 (MUX0) the tuner, 01 (MUX2) composite, 11
   (MUX1) S-video (with the chroma ADC on). The sockets are wired to those
   pins, so MUXSEL alone tells which one is seen: ATI's Video for Windows
   driver leaves CONTROL's COMP bit clear for S-video, its WDM driver sets
   it. */
#define AIW_MUX_TUNER     0
#define AIW_MUX_SVIDEO    1

#define AIW_AOUT_LINE 0
#define AIW_AOUT_CD   1
#define AIW_AOUT_HOST 2
#define AIW_AOUT_NONE 3

#define FIELD_W 1024
#define FIELD_H 320

typedef struct ati_aiw_t {
    mach64_t *mach64;
    int       pro;

    vinput_t      *vin;
    vinput_src_t  *snow;
    tv_chanlist_t *chans;
    tv_chan_t     *tuned;
    int            plan;
    int            pal;
    tvtuner_t     *tuner;
    bt829_t       *dec;

    pc_timer_t timer;
    int        odd;
    int        frame_buf;  /* the buffer this frame goes to */
    int        last_buf;   /* the buffer filled last */
    int        cap_count;

    uint8_t *field;

    /* the TV sound out of the card's audio cable */
    int           aout;
    void         *snd;
    void         *ain; /* Beige: the signal for the sound card's ADC */
    vinput_src_t *asrc;
    uint64_t      a_pos;
    double        a_frac;
    int16_t      *a_buf;
    int           a_buf_len;
    int16_t       a_last[2];

    /* the Rage II card's board latch (a PCF8574A at 70h) */
    uint8_t latch;
    uint8_t latch_in;

    int trigger;   /* CAP_TRIGGER's state: 0 done, 1 pending, 2 in progress */
    int os_req;   /* one-shot host capture: 0 none, 1 asked, 2 a frame's second field next */
    int os_count;
    uint32_t int_en; /* CRTC_INT_CNTL's enables, for the log */

    uint32_t logged[0x14];
} ati_aiw_t;

static void
aiw_log(const char *fmt, ...)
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

static const char *
aiw_name(const ati_aiw_t *aiw)
{
    return aiw->pro ? "AIW Pro" : "AIW";
}

/* What reaches the decoder: the tuner's channel (snow off any station), or
   a socket of the channel list, as MUXSEL picks. */
static void
aiw_tv_update(ati_aiw_t *aiw)
{
    const int     mux = bt829_mux(aiw->dec);
    tv_chan_t    *ch  = NULL;
    vinput_src_t *src = NULL;
    int           off = 0;

    if (!aiw->chans)
        return;

    if (mux == AIW_MUX_TUNER) {
        if (aiw->tuner) {
            ch = tv_chanlist_find(aiw->chans, TV_BAND_TV, tvtuner_freq(aiw->tuner), &off);
            tvtuner_set_afc(aiw->tuner, off, ch != NULL);
            src = ch ? tv_chan_source(aiw->chans, ch) : aiw->snow;
        }
    } else {
        ch  = tv_chanlist_input(aiw->chans, (mux == AIW_MUX_SVIDEO) ? TV_INPUT_SVIDEO : TV_INPUT_COMPOSITE);
        src = ch ? tv_chan_source(aiw->chans, ch) : NULL;
    }

    if (ch != aiw->tuned) {
        if (ch)
            pclog("%s: %s (%s)\n", aiw_name(aiw), ch->name, ch->url);
        aiw->tuned = ch;
    }
    vinput_set_source(aiw->vin, src);
}

/* --- Sound -------------------------------------------------------------- */

static vinput_src_t *
aiw_aout_source(ati_aiw_t *aiw)
{
    int off;

    if (!aiw->chans)
        return NULL;
    if (!aiw->pro) {
        /* the Rage II card switches and mutes its audio by the board latch */
        if (aiw->latch & AIW_LATCH_MUTE)
            return NULL;
        if (aiw->latch & AIW_LATCH_TVAUDIO) {
            tv_chan_t *ch = aiw->tuner ? tv_chanlist_find(aiw->chans, TV_BAND_TV, tvtuner_freq(aiw->tuner), &off) : NULL;

            return ch ? tv_chan_source(aiw->chans, ch) : NULL;
        }
        if (bt829_mux(aiw->dec) == AIW_MUX_TUNER)
            return NULL;
        return aiw->tuned ? aiw->tuned->src : NULL;
    }
    if (bt829_mux(aiw->dec) == AIW_MUX_TUNER) {
        tv_chan_t *ch = aiw->tuner ? tv_chanlist_find(aiw->chans, TV_BAND_TV, tvtuner_freq(aiw->tuner), &off) : NULL;

        return ch ? tv_chan_source(aiw->chans, ch) : NULL;
    }
    return aiw->tuned ? aiw->tuned->src : NULL;
}

static void
aiw_aout_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    ati_aiw_t    *aiw  = (ati_aiw_t *) priv;
    const int     rate = (sound_sample_rate > 0) ? sound_sample_rate : 48000;
    const double  step = 48000.0 / (double) rate;
    vinput_src_t *src  = aiw_aout_source(aiw);
    int64_t       now;
    int           n;

    if (src != aiw->asrc) {
        vinput_src_activate(src, 1);
        vinput_src_activate(aiw->asrc, 0);
        aiw->asrc = src;
    }
    if (!src)
        return;

    now = (int64_t) (vinput_time_us(aiw->vin) * 48 / 1000);
    if (((int64_t) aiw->a_pos < now - 9600) || ((int64_t) aiw->a_pos > now + 9600))
        aiw->a_pos = (uint64_t) now;

    n = (int) (aiw->a_frac + (double) len * step);
    if (n + 1 > aiw->a_buf_len) {
        aiw->a_buf_len = n + 64;
        aiw->a_buf     = realloc(aiw->a_buf, (size_t) aiw->a_buf_len * 4);
    }
    aiw->a_buf[0] = aiw->a_last[0];
    aiw->a_buf[1] = aiw->a_last[1];
    if (n > 0) {
        vinput_src_audio(src, aiw->a_buf + 2, n, aiw->a_pos * 1000 / 48);
        aiw->a_pos += n;
    }

    for (int i = 0; i < len; i++) {
        const double pos = aiw->a_frac + (double) i * step;
        int          k   = (int) pos;
        const double f   = pos - (double) k;
        int          k1  = k + 1;
        double       out[2];

        if (k > n)
            k = n;
        if (k1 > n)
            k1 = n;
        out[0] = aiw->a_buf[k * 2] * (1.0 - f) + aiw->a_buf[k1 * 2] * f;
        out[1] = aiw->a_buf[k * 2 + 1] * (1.0 - f) + aiw->a_buf[k1 * 2 + 1] * f;
        if ((aiw->aout == AIW_AOUT_CD) || (aiw->aout == AIW_AOUT_LINE))
            sound_ain_write(aiw->ain, (aiw->aout == AIW_AOUT_CD) ? SOUND_AIN_CD : SOUND_AIN_LINE, out[0], out[1]);
        for (int c = 0; c < 2; c++) {
            if (aiw->aout == AIW_AOUT_CD)
                sound_cd_audio_filter_apply(c, &out[c]);
            else if (aiw->aout == AIW_AOUT_LINE)
                sound_line_in_filter_apply(c, &out[c]);
            if (out[c] > 32767.0)
                out[c] = 32767.0;
            else if (out[c] < -32768.0)
                out[c] = -32768.0;
            buffer[i * 2 + c] += (int32_t) out[c];
        }
    }
    sound_ain_commit(aiw->ain);
    aiw->a_frac    = aiw->a_frac + (double) len * step - (double) n;
    aiw->a_last[0] = aiw->a_buf[n * 2];
    aiw->a_last[1] = aiw->a_buf[n * 2 + 1];
}

/* --- The capture unit ---------------------------------------------------- */

static void
aiw_store_field(ati_aiw_t *aiw, uint32_t base, int frame_line, int interleave)
{
    mach64_t      *mach64 = aiw->mach64;
    svga_t        *svga   = &mach64->svga;
    const uint32_t cfg    = CAPREG(aiw, CAP_CONFIG);
    const uint32_t se     = CAPREG(aiw, CAP_START_END);
    const uint32_t xw     = CAPREG(aiw, CAP_X_WIDTH);
    const int      uyvy   = (CAPREG(aiw, CAP_VIDEO_FORMAT) & 0x0f) == 0x0c;
    const int      hdown  = CFG_HORZ_DOWN(cfg);
    const int      vdown  = CFG_VERT_DOWN(cfg);
    uint32_t       pitch  = (CAPREG(aiw, CAP_BUF_PITCH) & 0xfff) * 2;
    int            w;
    int            h;
    int            y0     = se & 0xfff;
    int            y1     = (se >> 16) & 0xfff;
    int            x0     = xw & 0xfff;
    int            xn     = (xw >> 16) & 0xfff;

    /* No CAPTURE_BUF_PITCH: the GT-B's player shows the capture with the
       scaler's pitch; the Rage Pro's ATIVBTXX.SYS leaves both 0 and the
       scaler shows one field of the frame buffer (twice the line pitch):
       its lines are CAPTURE_X_WIDTH apart. */
    if (!pitch && !aiw->pro)
        pitch = (mach64->scaler_buf_pitch & 0xfff) * 2;

    if (!bt829_field(aiw->dec, aiw->vin, aiw->odd, uyvy, aiw->field, FIELD_W * 2, FIELD_W, FIELD_H, &w, &h))
        return;

    /* The lines and the bytes of each the unit takes.  The unit counts lines
       from vertical sync; ATI's drivers put the window's first line on the
       decoder's first active one (19..258 for 240 NTSC lines), so the window
       is taken from the decoder's first line on. */
    if (y1 < y0)
        y1 = y0;
    y1 -= y0;
    y0 = 0;
    if (y1 >= h)
        y1 = h - 1;
    if (!xn)
        xn = w * 2;
    x0 &= ~1;

    if (!pitch)
        pitch = xn;

    for (int y = y0, oy = 0; y <= y1; y += (1 << vdown), oy++) {
        const uint8_t *src = aiw->field + (size_t) y * FIELD_W * 2;
        const uint32_t row = (uint32_t) ((interleave ? (oy * 2 + frame_line) : oy)) * pitch;

        /* 4:2:2 pairs: four bytes from every (1 << HORZ_DOWN)th pair */
        for (int i = 0; (i * 4 + 4) <= xn; i++) {
            int            px = (x0 / 2) + i * (2 << hdown);
            const uint8_t *s;
            uint32_t       a;

            if (cfg & CFG_MIRROR)
                px = w - 2 - px;
            if ((px < 0) || (px + 2 > w))
                break;
            s = src + (px & ~1) * 2;
            a = (base + row + i * 4) & mach64->vram_mask;
            for (int k = 0; k < 4; k++)
                svga->vram[(a + k) & mach64->vram_mask] = s[k];
            svga->changedvram[a >> 12] = svga->monitor->mon_changeframecount;
            if (mach64->core)
                mach64_core_mark(mach64, a, 4);
        }
    }
}

static void
aiw_capture(ati_aiw_t *aiw)
{
    mach64_t      *mach64 = aiw->mach64;
    const uint32_t trig   = CAPREG(aiw, CAP_TRIG_CNTL);
    const uint32_t cfg    = CAPREG(aiw, CAP_CONFIG);
    const int      type   = CFG_BUF_TYPE(cfg);
    const int      first  = aiw->odd != !!(cfg & CFG_START_FIELD); /* the frame's first field */
    /* CAPTURE_CONFIG bit 0: one-shot input mode on the GT-B (ATICAP.DRV runs
       continuously with 40h), but the continuous mode on the Rage Pro, as on
       its successor the Rage 128 (CAP0_CONFIG_CONTINUOS): the All-in-Wonder
       Pro's ATIVBTXX.SYS sets 65h (+ OVL_BUF_MODE), enables only the
       CAPBUF0/1 interrupts and never triggers. */
    const int      oneshot = aiw->pro ? !(cfg & CFG_INPUT_MODE) : !!(cfg & CFG_INPUT_MODE);
    int            buf;
    uint32_t       base;

    if (!(trig & TRIG_CAPTURE_EN))
        return;

    /* One-shot input mode: CAP_TRIGGER asks for a field or frame. It goes
       to ONESHOT_BUF_OFFSET when the driver set one; the All-in-Wonder
       Pro's WDM capture driver (ATIVBTXX.SYS) sets none, only
       CAPTURE_BUF0/1, and its triggered frames go there (with 0 they
       landed on the visible screen). */
    if (oneshot && (aiw->trigger == 1) && (!aiw->pro || (CAPREG(aiw, CAP_ONESHOT_OFFSET) & 0x7fffff)))
        aiw->os_req = 1;

    if (aiw->os_req) {
        /* the one-shot host capture: the next field (or, with
           ONESHOT_MODE_FRAME, the next frame from START_FIELD's field on)
           to ONESHOT_BUF_OFFSET, then ONESHOT_CAP_INT. ATI's capture driver
           asks for one by writing ONESHOT_BUF_OFFSET while the continuous
           capture runs (CAPTURE_CONFIG 40h), with only that interrupt on. */
        const uint32_t ob    = CAPREG(aiw, CAP_ONESHOT_OFFSET) & 0x7fffff;
        const int      frame = !!(cfg & CFG_ONESHOT_MODE);
        int            done  = 1;

        if ((aiw->os_req == 1) && frame && !first)
            done = 0;
        else if (frame) {
            aiw_store_field(aiw, ob, aiw->os_req - 1, 1);
            done = (aiw->os_req++ == 2);
        } else
            aiw_store_field(aiw, ob, 0, 0);
        if (done) {
            aiw->os_req = 0;
            if (oneshot) {
                aiw->trigger = 0;
                CAPREG(aiw, CAP_TRIG_CNTL) &= ~TRIG_TRIGGER;
            }
            mach64_aiw_irq(mach64, INT_ONESHOT);
            mach64_ragepro_capture_event(mach64, 4);
            if (aiw->os_count++ < 4)
                aiw_log("%s: one-shot %s into %06X\n", aiw_name(aiw), frame ? "frame" : "field", ob);
        }
    }
    if (oneshot && (!aiw->pro || !aiw->trigger || (CAPREG(aiw, CAP_ONESHOT_OFFSET) & 0x7fffff)))
        return; /* no continuous capture */
    if (oneshot && (aiw->trigger == 1) && (type == 2) && !first)
        return; /* a triggered frame starts with its first field */

    if (aiw->trigger == 1) {
        aiw->trigger = 2;
        CAPREG(aiw, CAP_TRIG_CNTL) = (trig & ~TRIG_TRIGGER) | 2;
    }

    switch (type) {
        case 1: /* alternating: each field its own buffer by its parity */
            buf = (cfg & CFG_BUF_MODE) ? (aiw->odd ? 0 : 1) : 0;
            break;
        case 2: /* frame: both fields interleaved in one buffer */
            if (first && (cfg & CFG_BUF_MODE))
                aiw->frame_buf ^= 1;
            buf = (cfg & CFG_BUF_MODE) ? aiw->frame_buf : 0;
            break;
        default: /* field: every field a buffer, alternating when double buffered */
            if (cfg & CFG_BUF_MODE)
                aiw->frame_buf ^= 1;
            buf = (cfg & CFG_BUF_MODE) ? aiw->frame_buf : 0;
            break;
    }

    base = CAPREG(aiw, buf ? CAP_BUF1_OFFSET : CAP_BUF0_OFFSET) & 0x7fffff;
    if (type == 2)
        aiw_store_field(aiw, base, (aiw->odd ^ !!(cfg & CFG_FIELD_FLIP)) ? 0 : 1, 1);
    else
        aiw_store_field(aiw, base, 0, 0);

    if ((type != 2) || !first) {
        /* the buffer is complete */
        aiw->last_buf = buf;
        CAPREG(aiw, CAP_TRIG_CNTL) &= ~TRIG_TRIGGER; /* a triggered capture is complete */
        aiw->trigger = 0;
        if (buf)
            CAPREG(aiw, CAP_TRIG_CNTL) |= TRIG_CAP_BUF_ST;
        else
            CAPREG(aiw, CAP_TRIG_CNTL) &= ~TRIG_CAP_BUF_ST;
        if (cfg & CFG_OVL_BUF_MODE) {
            if (buf)
                CAPREG(aiw, CAP_TRIG_CNTL) |= TRIG_OVL_CUR_BUF | TRIG_OVL_BUF_ST;
            else
                CAPREG(aiw, CAP_TRIG_CNTL) &= ~(TRIG_OVL_CUR_BUF | TRIG_OVL_BUF_ST);
        }
        mach64_aiw_irq(mach64, buf ? INT_CAPBUF1 : INT_CAPBUF0);
        mach64_ragepro_capture_event(mach64, buf ? 3 : 2);
        if (aiw->cap_count++ < 8)
            aiw_log("%s: captured %s field into buffer %d at %06X\n", aiw_name(aiw), aiw->odd ? "odd" : "even", buf, base);
    }
}

static void
aiw_timer(void *priv)
{
    ati_aiw_t *aiw = (ati_aiw_t *) priv;

    timer_on_auto(&aiw->timer, vinput_field_period(aiw->vin));
    aiw_tv_update(aiw);
    vinput_next_field(aiw->vin);
    aiw->odd = !vinput_field(aiw->vin);
    bt829_set_signal(aiw->dec, vinput_has_signal(aiw->vin), vinput_is_pal(aiw->vin), aiw->odd);
    aiw_capture(aiw);
}

/* A capture register was written: log the new values. */
void
ati_aiw_cap_written(void *priv, uint32_t off)
{
    ati_aiw_t *aiw = (ati_aiw_t *) priv;
    const int  i   = ((off & 0x3fc) - 0x40) >> 2;

    if ((i < 0) || (i >= 0x14))
        return;
    if (((i << 2) + 0x40) == CAP_TRIG_CNTL) {
        /* CAP_TRIGGER: 1 starts a capture, else no action; it reads its
           state (Rage 128 CAP0_TRIGGER_R/_W: the GT-B's player waits on it) */
        uint32_t *t = &aiw->mach64->gtb_capture[i];

        if (!(off & 3) && ((*t & TRIG_TRIGGER) == 1))
            aiw->trigger = 1;
        *t = (*t & ~TRIG_TRIGGER) | aiw->trigger;
    }
    if (((i << 2) + 0x40) == CAP_ONESHOT_OFFSET && ((off & 3) == 3) && (!aiw->pro || (aiw->mach64->gtb_capture[i] & 0x7fffff)))
        aiw->os_req = 1; /* a one-shot host capture asked for (ATIVBTXX.SYS clears the offset to 0: not a request) */
    if (aiw->mach64->gtb_capture[i] != aiw->logged[i]) {
        aiw->logged[i] = aiw->mach64->gtb_capture[i];
        aiw_log("%s: capture [%02X] = %08X\n", aiw_name(aiw), (i << 2) + 0x40, aiw->logged[i]);
    }
}

/* CRTC_INT_CNTL was written: log its enables when they change. */
void
ati_aiw_int_written(void *priv, uint32_t enables)
{
    ati_aiw_t *aiw = (ati_aiw_t *) priv;

    if (enables != aiw->int_en) {
        aiw->int_en = enables;
        aiw_log("%s: CRTC_INT_CNTL enables %08X\n", aiw_name(aiw), enables);
    }
}

uint8_t
ati_aiw_cap_readb(void *priv, uint32_t off, uint8_t val)
{
    (void) priv;
    (void) off;
    return val;
}

/* Which scaler buffer the overlay shows: with OVL_BUF_MODE, the one the
   capture filled last; else OVL_BUF_NEXT's choice. */
int
ati_aiw_overlay_buf(void *priv)
{
    ati_aiw_t     *aiw = (ati_aiw_t *) priv;
    const uint32_t cfg = CAPREG(aiw, CAP_CONFIG);

    if (cfg & CFG_OVL_BUF_MODE)
        return aiw->last_buf;
    return !!(cfg & CFG_OVL_BUF_NEXT);
}

/* --- The multimedia peripheral port (the ImpacTV) ------------------------ */

uint8_t
ati_aiw_mpp_read(mach64_t *mach64)
{
    ati_aiw_t     *aiw  = (ati_aiw_t *) mach64->aiw;
    const uint32_t addr = mach64->mpp[2];

    aiw_log("%s: MPP read [%04X] (config %08X)\n", aiw_name(aiw), addr, mach64->mpp[0]);
    if (mach64->mpp[0] & 0x00300000)
        mach64->mpp[2] = (addr + 1) & 0xffff;
    return 0xff;
}

void
ati_aiw_mpp_write(mach64_t *mach64, uint8_t val)
{
    ati_aiw_t     *aiw  = (ati_aiw_t *) mach64->aiw;
    const uint32_t addr = mach64->mpp[2];

    aiw_log("%s: MPP write [%04X] = %02X (config %08X)\n", aiw_name(aiw), addr, val, mach64->mpp[0]);
    if (mach64->mpp[0] & 0x00300000)
        mach64->mpp[2] = (addr + 1) & 0xffff;
}

/* --- Set-up --------------------------------------------------------------- */

void
ati_aiw_reset(void *priv)
{
    ati_aiw_t *aiw = (ati_aiw_t *) priv;

    if (!aiw)
        return;
    bt829_reset(aiw->dec);
    if (aiw->tuner)
        tvtuner_reset(aiw->tuner);
    aiw->frame_buf = 0;
    aiw->last_buf  = 0;
    aiw->trigger   = 0;
    aiw->os_req    = 0;
    aiw->latch     = 0xff; /* a PCF8574 comes up with every pin high */
    memset(aiw->logged, 0, sizeof(aiw->logged));
}

/* --- The board latch ----------------------------------------------------- *
 *
 * ATI's modular capture drivers (TUNER.DLL, SWITCHER.DLL, TRIGGER.DLL,
 * DECBT819.DLL and PH8524.DLL of the Video Player 5.2) tell their boards
 * apart by an 8-bit I2C port (PCF8574/8574A) at 70h, 40h, 78h, 76h, 72h, 42h
 * or 7Ch: they read it, write it back with the low bits set (a PCF8574's
 * inputs) and read it again. The address is the board: 70h/40h/78h have the
 * Bt819 at 88h and the tuner at C0h (the ATI-TV add-ons on the AMC
 * connector), 72h/42h/7Ch/76h the decoder at 8Ah and the tuner at C6h; with
 * 70h/72h PH8524.DLL looks for a TDA8425 (bit 4), with 76h (and no port at
 * all) the tuner type comes from the BIOS's multimedia table through the
 * display driver's escape 7306h, accepted only for product types 2-4 (the
 * All-in-Wonder Pro and Plus). The low nibble is the tuner type. 7Ch is the
 * one left for the All-in-Wonder: decoder at 8Ah, tuner at C6h, no TDA8425,
 * the audio switched by SWITCHER.DLL through the port, and DECBT819.DLL
 * swapping its inputs 1 and 2. The player writes bit 6 set for the tuner's
 * audio, clear for the video input's, and bit 4 set to mute (E1h TV, B1h
 * muted, A1h video in). All of this is read from those
 * modules: the part and its address on the real card are not known. */
static uint8_t
aiw_latch_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), UNUSED(void *priv))
{
    return 1;
}

static uint8_t
aiw_latch_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    const ati_aiw_t *aiw = (const ati_aiw_t *) priv;

    /* quasi-bidirectional: a pin written 1 reads its input */
    return aiw->latch & aiw->latch_in;
}

static uint8_t
aiw_latch_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    ati_aiw_t *aiw = (ati_aiw_t *) priv;

    if (data != aiw->latch)
        aiw_log("%s: board latch = %02X\n", aiw_name(aiw), data);
    aiw->latch = data;
    return 1;
}

void *
ati_aiw_init(mach64_t *mach64, int pro)
{
    ati_aiw_t *aiw  = calloc(1, sizeof(ati_aiw_t));
    void      *bus  = i2c_gpio_get_bus(mach64->i2c);
    const int  plan = device_get_config_int("tv_plan");
    int        p;

    aiw->mach64 = mach64;
    aiw->pro    = pro;
    p           = (plan > 0) ? (plan - 1) : (pro ? TV_PLAN_PAL_BG : TV_PLAN_NTSC_CABLE);
    aiw->plan   = p;
    aiw->pal    = (p != TV_PLAN_NTSC_AIR) && (p != TV_PLAN_NTSC_CABLE);
    aiw->field  = calloc(FIELD_W * 2, FIELD_H);

    aiw->vin   = vinput_init_port(aiw->pal);
    aiw->snow  = vinput_src_open("snow:", aiw->pal);
    aiw->chans = tv_chanlist_load(device_get_config_string("tv_channels"), p, aiw->pal);

    /* The Rage II card: the FI1236 (NTSC M) and a Bt829 at 8Ah; the Pro: the
       Temic 4006 FN5 (a PAL B/G-D/K-I module, the 4002 FH5's IF) and a
       Bt829B. The addresses are what ATI's drivers look for: the decoder at
       8Ah, the tuner at C6h (TUNER.DLL's for the 7Ch board and for a board
       known from its BIOS table). */
    aiw->dec   = bt829_init(bus, 0x45, pro ? BT829_BT829B : BT829_BT829);
    aiw->tuner = tvtuner_init(bus, 0x63, pro ? TUNER_TEMIC_4002FH5 : TUNER_PHILIPS_FI1236);
    if (!pro) {
        aiw->latch    = 0xff;
        aiw->latch_in = 0xe0 | 0x01; /* bits 7:5 pulled up, bit 4 low, the FI1236 (type 1) */
        i2c_sethandler(bus, AIW_LATCH_ADDR, 1, aiw_latch_start, aiw_latch_read, aiw_latch_write, NULL, aiw);
    }

    aiw->aout = device_get_config_int("tv_audio_out");
    if (aiw->aout != AIW_AOUT_NONE) {
        aiw->snd = sound_source_add_stream(I_NORMAL, aiw_aout_get_buffer, aiw);
        aiw->ain = sound_ain_add(aiw, sound_source_get_rate(aiw->snd));
    }

    timer_add(&aiw->timer, aiw_timer, aiw, 0);
    timer_on_auto(&aiw->timer, vinput_field_period(aiw->vin));
    return aiw;
}

void
ati_aiw_close(void *priv)
{
    ati_aiw_t *aiw = (ati_aiw_t *) priv;

    if (!aiw)
        return;
    timer_disable(&aiw->timer);
    vinput_src_activate(aiw->asrc, 0);
    sound_ain_remove(aiw->ain, aiw);
    vinput_set_source(aiw->vin, NULL);
    vinput_close(aiw->vin);
    vinput_src_close(aiw->snow);
    tv_chanlist_close(aiw->chans);
    if (!aiw->pro)
        i2c_removehandler(i2c_gpio_get_bus(aiw->mach64->i2c), AIW_LATCH_ADDR, 1, aiw_latch_start, aiw_latch_read, aiw_latch_write, NULL, aiw);
    tvtuner_close(aiw->tuner);
    bt829_close(aiw->dec);
    free(aiw->a_buf);
    free(aiw->field);
    free(aiw);
}

/* The All-in-Wonder Pro's BIOS (113-52307-100, not dumped) is stood in for
   by the Rage Pro PCI card's, given the board's multimedia table:
   revision 0, eight bytes, reached through the ROM table's word at +46h. */
void
ati_aiw_patch_bios(mach64_t *mach64)
{
    /* tuner 0Dh (Temic FN5AL.RF3X7595, PAL B/G-D/K-I, SECAM D/K: X.Org's
       list; the 4006 FN5 is that module), video in/out 8/10-pin and the CD
       audio pass-through as on the Rage II card (3Ah), decoder 3 (BT829A,
       the nearest the table names to the Bt829B) with NTSC and PAL crystals
       and the ImpacTV2's 29.498 MHz (83h), audio 1 (mono + the HC4052
       switch) on product 2, the All-in-Wonder Pro without MPEG (21h). */
    static const uint8_t table[8] = { 0x0d, 0x3a, 0x83, 0x21, 0x00, 0x00, 0x00, 0x00 };
    uint8_t *rom = mach64->bios_rom.rom;
    uint32_t len = mach64->bios_rom.sz;
    uint32_t rt;
    uint32_t pcir;
    uint32_t at = 0x7f00;
    uint8_t  sum = 0;

    if (!rom || (len < 0x8000) || (rom[0] != 0x55) || (rom[1] != 0xaa))
        return;
    len = rom[2] * 512;
    if ((len > mach64->bios_rom.sz) || (len < 0x8000))
        return;
    rt = rom[0x48] | (rom[0x49] << 8);
    if ((rt < 2) || ((rt + 0x48) > len) || ((rom[rt - 2] | (rom[rt - 1] << 8)) < 0x48))
        return;
    for (uint32_t i = at; i < at + 16; i++) {
        if (rom[i] != 0xff)
            return; /* not the image this was made for */
    }

    memcpy(rom + at, "MMEDIA", 6);
    rom[at + 6] = 0x00; /* revision */
    rom[at + 7] = 0x08; /* size */
    memcpy(rom + at + 8, table, sizeof(table));
    rom[rt + 0x46] = (at + 8) & 0xff;
    rom[rt + 0x47] = (at + 8) >> 8;

    /* The "$ATI" hardware table (ROM table +48h): its byte 6 is the I2C
       type, 0 on the plain card (GP_IO lines). ATI2VXAE.VXD (Rage Pro
       4.12.2632) gives its WDM I2C interface (the capture, tuner and
       crossbar drivers') transfers only for type 2, the Rage Pro's own I2C
       engine (I2C_CNTL_0/1 with SEL clear, the bus the decoder and tuner
       are on here); for type 0 every transfer fails and ATIVBTXX.SYS's
       start stops with Code 10. */
    at = rom[rt + 0x48] | (rom[rt + 0x49] << 8);
    if ((at + 8 <= len) && !memcmp(rom + at, "$ATI", 4) && (rom[at + 5] >= 7))
        rom[at + 6] = 0x02;

    pcir = rom[0x18] | (rom[0x19] << 8);
    if ((pcir + 8 <= len) && !memcmp(rom + pcir, "PCIR", 4)) {
        rom[pcir + 6] = mach64->pci_id & 0xff;
        rom[pcir + 7] = mach64->pci_id >> 8;
    }

    rom[len - 1] = 0;
    for (uint32_t i = 0; i < len; i++)
        sum += rom[i];
    rom[len - 1] = -sum;
}
