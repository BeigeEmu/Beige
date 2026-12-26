/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Intel ICH AC'97 audio and modem controllers, as the ICH2 has
 *          them (82801BA device 31, functions 5 and 6).
 *
 *          From Intel's "I/O Controller Hub 6 (ICH6) High Definition Audio /
 *          AC '97 Programmer's Reference Manual" (May 2005), chapters 1-3,
 *          whose AC '97 part is unchanged since the ICH0 but for what the
 *          later hubs added (20-bit samples, S/PDIF, the second PCM in and
 *          mic channels, MMBAR/MBBAR, SDATA_IN map: none of them on the
 *          ICH2). The audio function: the mixer (NAMBAR, 256 bytes: the
 *          primary codec's registers, the secondary's at 80h) and the bus
 *          master (NABMBAR, 64 bytes) with PCM in, PCM out (2, 4 or 6
 *          channels) and mic in, each walking a 32-entry buffer descriptor
 *          list. The modem function has no modem codec on these boards: its
 *          registers answer, its codec space reaches the same codecs (the
 *          audio codec's extended modem ID reads 0), and a BIOS finding no
 *          modem codec turns it off.
 *
 *          The codec is a machine's (snd_ac97_codec.c), attached as the
 *          primary codec on ACZ_SDIN0. PCM out plays its front channels;
 *          PCM in and mic in record the host's input through the codec's
 *          record select, as snd_ac97_via.c does.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2021 RichardG.
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/dma.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/pic.h>
#include <beige/snd_ac97.h>
#include <beige/sound.h>
#include <beige/timer.h>
#include <beige/plat_unused.h>
#include <beige/nvr.h>
#include <beige/apm.h>
#include <beige/acpi.h>
#include "cpu.h"

#define ICH_IN_RING 16384 /* host input frames held for the record channels */

enum {
    ICH_PI = 0, /* PCM in */
    ICH_PO,     /* PCM out */
    ICH_MC,     /* mic in */
    ICH_MI,     /* modem in */
    ICH_MO,     /* modem out */
    ICH_CHANS
};

/* x_SR */
#define SR_DCH   0x0001
#define SR_CELV  0x0002
#define SR_LVBCI 0x0004
#define SR_BCIS  0x0008
#define SR_FIFOE 0x0010
/* x_CR */
#define CR_RPBM  0x01
#define CR_RR    0x02
#define CR_LVBIE 0x04
#define CR_FEIE  0x08
#define CR_IOCE  0x10

typedef struct ac97_ich_chan_t {
    struct ac97_ich_t *dev;
    int                id;

    uint32_t bdbar;
    uint8_t  civ;
    uint8_t  lvi;
    uint8_t  piv;
    uint8_t  cr;
    uint16_t sr;
    uint16_t picb;

    uint32_t addr;    /* the next sample's address in the current buffer */
    uint32_t bd_ctl;  /* the current descriptor's control word */
    int      loaded;  /* the descriptor at CIV is fetched */

    int16_t  out[2];
    int      vol_l;
    int      vol_r;
    int      pos;
    int32_t  buffer[SOUNDBUFLEN * 2];

    uint64_t   timer_latch;
    pc_timer_t timer;
} ac97_ich_chan_t;

typedef struct ac97_ich_t {
    uint8_t   pci_regs[2][256]; /* the audio (0) and modem (1) functions */
    uint8_t  *slotp;
    int       irq_pin;
    uint16_t  ids[2];  /* Beige: audio and modem device IDs */
    uint8_t   rev;
    int       six_ch;  /* the ICH2's 4/6-channel PCM out; not the ICH/ICH0's */
    uint8_t   irq_state;
    uint8_t   disabled[2];

    uint16_t  nambar;
    uint16_t  nabmbar;
    uint16_t  mmbar;
    uint16_t  mbar;

    uint32_t  glob_cnt;
    uint32_t  glob_sta; /* the read/write-clear and read/write bits */
    uint8_t   cas;
    uint32_t  mglob_cnt;

    ac97_codec_t   *codec[2];
    ac97_ich_chan_t ch[ICH_CHANS];

    int master_vol_l;
    int master_vol_r;
    int cd_vol_l;
    int cd_vol_r;
    int cd_filter;
    int line_vol_l; /* Beige: Line In volume (10h) */
    int line_vol_r;
    int line_filter;

    /* The host's input frames (at in_rate), waiting for the record
       channels' ADC ticks (snd_ac97_via.c's scheme). */
    int16_t  in_ring[ICH_IN_RING * AC97_IN_CH];
    uint32_t in_wr;
    uint32_t in_rd;
    double   in_frac;
    int      in_rate;
    int      in_started;
    int      in_primed;

    void      *src_snd; /* the output's sound source, at the host rate */
    const int *clock;
} ac97_ich_t;

#ifdef ENABLE_AC97_ICH_LOG
int ac97_ich_do_log = ENABLE_AC97_ICH_LOG;

static void
ac97_ich_log(const char *fmt, ...)
{
    va_list ap;

    if (ac97_ich_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ac97_ich_log(fmt, ...)
#endif

static void ac97_ich_speed_changed(void *priv);

/* ---------------------------------------------------------- interrupts --- */

/* A channel's status bits that interrupt, with their enables. */
static int
ac97_ich_chan_irq(const ac97_ich_chan_t *ch)
{
    return ((ch->sr & SR_BCIS) && (ch->cr & CR_IOCE)) || ((ch->sr & SR_LVBCI) && (ch->cr & CR_LVBIE)) ||
           ((ch->sr & SR_FIFOE) && (ch->cr & CR_FEIE));
}

static void
ac97_ich_update_irq(ac97_ich_t *dev)
{
    int level = 0;

    for (int i = 0; i < ICH_CHANS; i++)
        level |= ac97_ich_chan_irq(&dev->ch[i]);

    /* GSCI with GIE; the resume interrupts with their enables. */
    if ((dev->glob_sta & 0x00000001) && (dev->glob_cnt & 0x00000001))
        level = 1;
    if ((dev->glob_sta & 0x00000400) && (dev->glob_cnt & 0x00000010))
        level = 1;
    if ((dev->glob_sta & 0x00000800) && (dev->glob_cnt & 0x00000020))
        level = 1;

    if (dev->slotp == NULL)
        return;
    if (level)
        pci_set_irq(*dev->slotp, dev->irq_pin, &dev->irq_state);
    else
        pci_clear_irq(*dev->slotp, dev->irq_pin, &dev->irq_state);
}

/* GLOB_STA (2.2.9): the channel interrupt summaries, codec ready, the
   ICH2's 4- and 6-channel capability. */
static uint32_t
ac97_ich_glob_sta(const ac97_ich_t *dev)
{
    uint32_t ret = dev->glob_sta & 0x00038c01;

    if (dev->ch[ICH_MI].sr & (SR_BCIS | SR_LVBCI | SR_FIFOE))
        ret |= 0x00000002;
    if (dev->ch[ICH_MO].sr & (SR_BCIS | SR_LVBCI | SR_FIFOE))
        ret |= 0x00000004;
    if (dev->ch[ICH_PI].sr & (SR_BCIS | SR_LVBCI | SR_FIFOE))
        ret |= 0x00000020;
    if (dev->ch[ICH_PO].sr & (SR_BCIS | SR_LVBCI | SR_FIFOE))
        ret |= 0x00000040;
    if (dev->ch[ICH_MC].sr & (SR_BCIS | SR_LVBCI | SR_FIFOE))
        ret |= 0x00000080;

    /* The codecs are ready once the link is out of cold reset. */
    if (dev->glob_cnt & 0x00000002) {
        if (dev->codec[0])
            ret |= 0x00000100;
        if (dev->codec[1])
            ret |= 0x00000200;
    }

    /* 6CH_CAP, 4CH_CAP: the ICH2's alone (290687 13.2.9; the ICH's GLOB_STA
       defaults to 0, 290655 12.2.9). */
    if (dev->six_ch)
        ret |= 0x00300000;

    return ret;
}

/* ---------------------------------------------------------- bus master --- */

static int
ac97_ich_chan_running(const ac97_ich_chan_t *ch)
{
    return (ch->cr & CR_RPBM) && !(ch->sr & (SR_DCH | SR_CELV));
}

/* Fetches the descriptor at CIV (1.2.2.1): the buffer's address (bit 0
   ignored), its length in samples (0-65535), IOC (bit 31), BUP (bit 30). */
static void
ac97_ich_fetch(ac97_ich_chan_t *ch)
{
    uint32_t bd[2];

    dma_bm_read(ch->bdbar + (ch->civ << 3), (uint8_t *) bd, 8, 4);
    ch->addr   = bd[0] & 0xfffffffe;
    ch->bd_ctl = bd[1];
    ch->picb   = bd[1] & 0xffff;
    ch->piv    = (ch->civ + 1) & 0x1f;
    ch->loaded = 1;

    ac97_ich_log("AC97 ICH: channel %d descriptor %d: %08X, %d samples%s\n", ch->id, ch->civ,
                 ch->addr, ch->picb, (ch->bd_ctl & 0x80000000) ? ", IOC" : "");
}

/* The current buffer is done: BCIS with IOC; the last valid buffer leaves the
   channel halted with CELV until a new LVI; else the next descriptor. */
static void
ac97_ich_buffer_done(ac97_ich_chan_t *ch)
{
    ac97_ich_t *dev = ch->dev;

    if (ch->bd_ctl & 0x80000000)
        ch->sr |= SR_BCIS;

    if (ch->civ == ch->lvi) {
        ch->sr |= SR_LVBCI | SR_CELV | SR_DCH;
        ch->loaded = 0;
    } else {
        ch->civ = ch->piv;
        ac97_ich_fetch(ch);
    }

    ac97_ich_update_irq(dev);
}

/* Moves a buffer's worth of empty descriptors along. */
static int
ac97_ich_ready(ac97_ich_chan_t *ch)
{
    int guard = 32;

    if (!ac97_ich_chan_running(ch))
        return 0;
    if (!ch->loaded)
        ac97_ich_fetch(ch);
    while (ch->loaded && !ch->picb && guard--) {
        ac97_ich_buffer_done(ch);
        if (!ac97_ich_chan_running(ch))
            return 0;
    }

    return ch->loaded && ch->picb;
}

static void
ac97_ich_chan_reset(ac97_ich_chan_t *ch)
{
    ch->bdbar  = 0;
    ch->civ    = ch->lvi = ch->piv = 0;
    ch->sr     = SR_DCH;
    ch->picb   = 0;
    ch->cr    &= (CR_IOCE | CR_FEIE | CR_LVBIE);
    ch->loaded = 0;
    ch->addr   = 0;
    ch->bd_ctl = 0;
}

/* --------------------------------------------------------- the output --- */

static void
ac97_ich_update_out(ac97_ich_t *dev, ac97_ich_chan_t *ch)
{
    int32_t l = (((ch->out[0] * ch->vol_l) / 208925) * dev->master_vol_l) >> 15;
    int32_t r = (((ch->out[1] * ch->vol_r) / 208925) * dev->master_vol_r) >> 15;

    l = (l < -32768) ? -32768 : ((l > 32767) ? 32767 : l);
    r = (r < -32768) ? -32768 : ((r > 32767) ? 32767 : r);

    for (; ch->pos < SOUND_CLOCK(dev->clock, sound_pos_global); ch->pos++) {
        ch->buffer[ch->pos * 2]     = l;
        ch->buffer[ch->pos * 2 + 1] = r;
    }
}

/* PCM out, one frame per tick of the codec's front DAC rate: 2, 4 or 6
   16-bit samples (GLOB_CNT bits 21:20), the first two the front pair. */
static void
ac97_ich_poll_out(void *priv)
{
    ac97_ich_chan_t *ch  = (ac97_ich_chan_t *) priv;
    ac97_ich_t      *dev = ch->dev;
    int16_t          frame[6];
    int              n;

    ac97_ich_update_out(dev, ch);

    /* The channel's clock runs while Run/Pause says run. */
    if (!(ch->cr & CR_RPBM)) {
        ch->out[0] = ch->out[1] = 0;
        return;
    }
    timer_advance_u64(&ch->timer, ch->timer_latch);

    if (!ac97_ich_ready(ch) || !(dev->glob_cnt & 0x00000002)) {
        ch->out[0] = ch->out[1] = 0;
        return;
    }

    switch ((dev->glob_cnt >> 20) & 0x03) {
        case 0x01:
            n = 4;
            break;
        case 0x02:
            n = 6;
            break;
        default:
            n = 2;
            break;
    }
    if (n > ch->picb)
        n = ch->picb;

    dma_bm_read(ch->addr, (uint8_t *) frame, n << 1, 2);
    ch->out[0] = frame[0];
    ch->out[1] = (n > 1) ? frame[1] : frame[0];
    ch->addr += n << 1;
    ch->picb -= n;

    if (!ch->picb)
        ac97_ich_buffer_done(ch);
}

/* The modem's channels have no codec: they run at 8 kHz, moving silence. */
static void
ac97_ich_poll_modem(void *priv)
{
    ac97_ich_chan_t *ch    = (ac97_ich_chan_t *) priv;
    static const uint16_t zero = 0;

    if (!(ch->cr & CR_RPBM))
        return;
    timer_advance_u64(&ch->timer, ch->timer_latch);

    if (!ac97_ich_ready(ch))
        return;

    if (ch->id == ICH_MI)
        dma_bm_write(ch->addr, (const uint8_t *) &zero, 2, 2);
    ch->addr += 2;
    ch->picb--;

    if (!ch->picb)
        ac97_ich_buffer_done(ch);
}

/* -------------------------------------------------------- the recording --- */

static void
ac97_ich_record_input(ac97_ich_t *dev)
{
    const int on = ac97_ich_chan_running(&dev->ch[ICH_PI]) || ac97_ich_chan_running(&dev->ch[ICH_MC]);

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

/* One frame of the ADC's inputs (AC97_IN_*) at the ADC's rate (linear
   interpolation; silence until 40 ms are in hand). */
static void
ac97_ich_record_in_frame(ac97_ich_t *dev, double rate, int *in)
{
    const uint32_t i0    = dev->in_rd % ICH_IN_RING;
    const uint32_t i1    = (dev->in_rd + 1) % ICH_IN_RING;
    const uint32_t avail = dev->in_wr - dev->in_rd;
    double         frac;

    if (!dev->in_primed && dev->in_rate && (avail >= (uint32_t) (dev->in_rate / 25)))
        dev->in_primed = 1;
    if (!dev->in_primed || (avail < 2)) {
        dev->in_primed = 0;
        memset(in, 0, AC97_IN_CH * sizeof(int));
        return;
    }

    frac = dev->in_frac;
    for (int ch = 0; ch < AC97_IN_CH; ch++)
        in[ch] = (int) (dev->in_ring[i0 * AC97_IN_CH + ch] + ((dev->in_ring[i1 * AC97_IN_CH + ch] - dev->in_ring[i0 * AC97_IN_CH + ch]) * frac));

    dev->in_frac += (double) dev->in_rate / rate;
    while ((dev->in_frac >= 1.0) && ((dev->in_wr - dev->in_rd) > 1)) {
        dev->in_frac -= 1.0;
        dev->in_rd++;
    }
    if (dev->in_frac >= 1.0)
        dev->in_frac = 0.0;
}

/* One ADC frame as the codec makes it; the mixes take the PCM out channel at
   its volume. The mic channel takes the microphone whatever the select says
   (the AC '97 mic ADC, slot 6). */
static void
ac97_ich_record_frame(ac97_ich_t *dev, int mic, double rate, int *l, int *r)
{
    const ac97_ich_chan_t *po = &dev->ch[ICH_PO];
    int                    in[AC97_IN_CH];
    int                    pcm[2];

    ac97_ich_record_in_frame(dev, rate, in);

    if (mic) {
        *l = *r = ac97_codec_record_mic(dev->codec[0], in);
        return;
    }

    pcm[0] = (int) (((double) po->out[0] * po->vol_l) / 32767.0);
    pcm[1] = (int) (((double) po->out[1] * po->vol_r) / 32767.0);
    ac97_codec_record_frame(dev->codec[0], in, pcm, l, r);
}

/* PCM in (16-bit stereo) and mic in (16-bit mono), one frame per tick of
   their ADC rates, written to memory. */
static void
ac97_ich_poll_in(void *priv)
{
    ac97_ich_chan_t *ch  = (ac97_ich_chan_t *) priv;
    ac97_ich_t      *dev = ch->dev;
    int16_t          frame[2];
    int              n   = (ch->id == ICH_MC) ? 1 : 2;
    int              l;
    int              r;

    ac97_ich_record_input(dev);

    if (!(ch->cr & CR_RPBM))
        return;
    timer_advance_u64(&ch->timer, ch->timer_latch);

    if (!ac97_ich_ready(ch) || !(dev->glob_cnt & 0x00000002))
        return;

    ac97_ich_record_frame(dev, ch->id == ICH_MC, (double) TIMER_USEC * 1000000.0 / (double) ch->timer_latch, &l, &r);
    frame[0] = l;
    frame[1] = r;
    if (n > ch->picb)
        n = ch->picb;

    dma_bm_write(ch->addr, (uint8_t *) frame, n << 1, 2);
    ch->addr += n << 1;
    ch->picb -= n;

    if (!ch->picb)
        ac97_ich_buffer_done(ch);
}

static void
ac97_ich_put_buffer(int16_t *buffer, int len, void *priv)
{
    ac97_ich_t *dev      = (ac97_ich_t *) priv;
    const int   cap_rate = sound_backend_input_get_rate();
    uint32_t    keep;

    if (!dev->in_started)
        return;

    dev->in_rate = (cap_rate > 0) ? cap_rate : SOUND_FREQ;

    for (int c = 0; c < len; c++) {
        ac97_codec_record_input(&dev->in_ring[(dev->in_wr % ICH_IN_RING) * AC97_IN_CH], buffer, c);
        dev->in_wr++;
    }

    keep = (uint32_t) (dev->in_rate / 4);
    if (keep > (ICH_IN_RING / 2))
        keep = ICH_IN_RING / 2;
    if ((dev->in_wr - dev->in_rd) > keep) {
        dev->in_rd   = dev->in_wr - (keep / 2);
        dev->in_frac = 0.0;
    }
}

static void
ac97_ich_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    ac97_ich_t      *dev = (ac97_ich_t *) priv;
    ac97_ich_chan_t *po  = &dev->ch[ICH_PO];

    ac97_ich_update_out(dev, po);

    for (uint16_t c = 0; c < len * 2; c++)
        buffer[c] += po->buffer[c] / 2;

    po->pos = 0;
}

/* Beige: the CD input: the codec's CD volume (12h), then the master volume (02h):
   in the AC'97 mixer every analog input is summed ahead of the master. */
static void
ac97_ich_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const ac97_ich_t *dev    = (ac97_ich_t *) priv;
    const double      volume = channel ? dev->cd_vol_r : dev->cd_vol_l;
    const double      master = channel ? dev->master_vol_r : dev->master_vol_l;

    *buffer = (((*buffer) * volume) / 65536.0) * (master / 32767.0);
}

/* Beige: the line input, as the CD input: the codec's Line In volume (10h),
   then the master volume. */
static void
ac97_ich_filter_line_in(int channel, double *buffer, void *priv)
{
    const ac97_ich_t *dev    = (ac97_ich_t *) priv;
    const double      volume = channel ? dev->line_vol_r : dev->line_vol_l;
    const double      master = channel ? dev->master_vol_r : dev->master_vol_l;

    *buffer = (((*buffer) * volume) / 65536.0) * (master / 32767.0);
}

/* Volumes and rates from the codec's registers. */
static void
ac97_ich_update_codec(ac97_ich_t *dev)
{
    if (dev->codec[0]) {
        ac97_codec_getattn(dev->codec[0], 0x02, &dev->master_vol_l, &dev->master_vol_r);
        ac97_codec_getattn(dev->codec[0], 0x18, &dev->ch[ICH_PO].vol_l, &dev->ch[ICH_PO].vol_r);
        ac97_codec_getattn(dev->codec[0], 0x12, &dev->cd_vol_l, &dev->cd_vol_r);
        ac97_codec_getattn(dev->codec[0], 0x10, &dev->line_vol_l, &dev->line_vol_r);
    }

    ac97_ich_speed_changed(dev);
}

/* -------------------------------------------------------------- mixer --- */

/* NAMBAR and MMBAR alike: the primary codec's registers at 00h-7Fh, the
   secondary's at 80h-FFh (the modem function reaches the same codecs: its
   00h-7Fh are the primary codec's too), 16 bits wide; a read of a missing
   codec times out (RCS) and returns FFFFh. Any access completes at once, so
   CAS clears. */
static uint16_t
ac97_ich_codec_readw(ac97_ich_t *dev, uint16_t addr)
{
    ac97_codec_t *codec = dev->codec[(addr >> 7) & 1];
    uint16_t      ret   = 0xffff;

    dev->cas = 0;

    if (codec && (dev->glob_cnt & 0x00000002))
        ret = ac97_codec_readw(codec, addr & 0x7e);
    else
        dev->glob_sta |= 0x00008000;

    return ret;
}

static void
ac97_ich_codec_writew(ac97_ich_t *dev, uint16_t addr, uint16_t val)
{
    ac97_codec_t *codec = dev->codec[(addr >> 7) & 1];

    dev->cas = 0;

    if (!codec || !(dev->glob_cnt & 0x00000002))
        return;

    ac97_codec_writew(codec, addr & 0x7e, val);
    ac97_ich_update_codec(dev);

    /* The CD volume: from its first write on, CD audio follows it (it is
       muted at reset, so setting the filter earlier would only silence CD
       audio on other cards). */
    if ((codec == dev->codec[0]) && ((addr & 0x7e) == 0x12) && !dev->cd_filter) {
        sound_set_cd_audio_filter(ac97_ich_filter_cd_audio, dev);
        dev->cd_filter = 1;
    }
    /* Beige: the line input likewise, from the first Line In volume write. */
    if ((codec == dev->codec[0]) && ((addr & 0x7e) == 0x10) && !dev->line_filter) {
        sound_set_line_in_filter(ac97_ich_filter_line_in, dev);
        dev->line_filter = 1;
    }
}

static uint8_t
ac97_ich_mixer_read(uint16_t addr, void *priv)
{
    ac97_ich_t    *dev   = (ac97_ich_t *) priv;
    const uint16_t reg   = addr - dev->nambar;
    const uint16_t val   = ac97_ich_codec_readw(dev, reg & 0xfe);

    return (reg & 1) ? (val >> 8) : (val & 0xff);
}

static uint16_t
ac97_ich_mixer_readw(uint16_t addr, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    return ac97_ich_codec_readw(dev, (addr - dev->nambar) & 0xfe);
}

static uint32_t
ac97_ich_mixer_readl(uint16_t addr, void *priv)
{
    return ac97_ich_mixer_readw(addr, priv) | (ac97_ich_mixer_readw(addr + 2, priv) << 16);
}

static void
ac97_ich_mixer_writew(uint16_t addr, uint16_t val, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    ac97_ich_codec_writew(dev, (addr - dev->nambar) & 0xfe, val);
}

/* A byte write completes a word with the register's other half. */
static void
ac97_ich_mixer_write(uint16_t addr, uint8_t val, void *priv)
{
    ac97_ich_t    *dev = (ac97_ich_t *) priv;
    const uint16_t reg = (addr - dev->nambar) & 0xfe;
    uint16_t       old = 0x0000;

    if (dev->codec[(reg >> 7) & 1])
        old = ac97_codec_readw(dev->codec[(reg >> 7) & 1], reg & 0x7e);

    if ((addr - dev->nambar) & 1)
        ac97_ich_codec_writew(dev, reg, (old & 0x00ff) | (val << 8));
    else
        ac97_ich_codec_writew(dev, reg, (old & 0xff00) | val);
}

static void
ac97_ich_mixer_writel(uint16_t addr, uint32_t val, void *priv)
{
    ac97_ich_mixer_writew(addr, val & 0xffff, priv);
    ac97_ich_mixer_writew(addr + 2, val >> 16, priv);
}

/* The modem function's codec space (MMBAR). */
static uint8_t
ac97_ich_mmixer_read(uint16_t addr, void *priv)
{
    ac97_ich_t    *dev = (ac97_ich_t *) priv;
    const uint16_t reg = addr - dev->mmbar;
    const uint16_t val = ac97_ich_codec_readw(dev, reg & 0xfe);

    return (reg & 1) ? (val >> 8) : (val & 0xff);
}

static uint16_t
ac97_ich_mmixer_readw(uint16_t addr, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    return ac97_ich_codec_readw(dev, (addr - dev->mmbar) & 0xfe);
}

static void
ac97_ich_mmixer_writew(uint16_t addr, uint16_t val, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    ac97_ich_codec_writew(dev, (addr - dev->mmbar) & 0xfe, val);
}

static void
ac97_ich_mmixer_write(uint16_t addr, uint8_t val, void *priv)
{
    ac97_ich_mmixer_writew(addr & ~1, val, priv);
}

/* -------------------------------------------------- bus master registers --- */

/* A channel's registers (2.2.1-2.2.7): BDBAR 00h, CIV 04h, LVI 05h, SR 06h,
   PICB 08h, PIV 0Ah, CR 0Bh, relative to the channel's base. */
static uint8_t
ac97_ich_chan_read(const ac97_ich_chan_t *ch, int reg)
{
    switch (reg) {
        case 0x00 ... 0x03:
            return (ch->bdbar >> ((reg & 3) << 3)) & 0xff;
        case 0x04:
            return ch->civ;
        case 0x05:
            return ch->lvi;
        case 0x06:
            return ch->sr & 0xff;
        case 0x07:
            return ch->sr >> 8;
        case 0x08:
            return ch->picb & 0xff;
        case 0x09:
            return ch->picb >> 8;
        case 0x0a:
            return ch->piv;
        case 0x0b:
            return ch->cr;
        default:
            return 0x00;
    }
}

static void
ac97_ich_chan_write(ac97_ich_chan_t *ch, int reg, uint8_t val)
{
    ac97_ich_t *dev = ch->dev;

    switch (reg) {
        case 0x00 ... 0x03:
            ch->bdbar = (ch->bdbar & ~(0xff << ((reg & 3) << 3))) | (val << ((reg & 3) << 3));
            ch->bdbar &= 0xfffffff8;
            break;
        case 0x05:
            ch->lvi = val & 0x1f;
            /* A new last valid index lets a channel halted at the old one go
               on to the next buffer. */
            if ((ch->sr & SR_CELV) && (ch->lvi != ch->civ)) {
                ch->sr &= ~(SR_CELV | SR_DCH);
                ch->civ = (ch->civ + 1) & 0x1f;
                ch->loaded = 0;
                if (!(ch->cr & CR_RPBM))
                    ch->sr |= SR_DCH;
            }
            break;
        case 0x06:
            ch->sr &= ~(val & (SR_LVBCI | SR_BCIS | SR_FIFOE));
            ac97_ich_update_irq(dev);
            break;
        case 0x0b:
            if (val & CR_RR) {
                ac97_ich_chan_reset(ch);
                ch->cr = val & (CR_IOCE | CR_FEIE | CR_LVBIE);
                ac97_ich_update_irq(dev);
                break;
            }
            ch->cr = val & (CR_IOCE | CR_FEIE | CR_LVBIE | CR_RPBM);
            if (ch->cr & CR_RPBM) {
                /* Run: out of the halted state, unless the last valid
                   buffer is already done; the channel's clock starts. */
                if (!(ch->sr & SR_CELV))
                    ch->sr &= ~SR_DCH;
                if (!timer_is_enabled(&ch->timer))
                    timer_set_delay_u64(&ch->timer, ch->timer_latch);
            } else
                ch->sr |= SR_DCH;
            ac97_ich_update_irq(dev);
            if ((ch->id == ICH_PI) || (ch->id == ICH_MC))
                ac97_ich_record_input(dev);
            break;
        default:
            break;
    }
}

static uint8_t
ac97_ich_bm_read(uint16_t addr, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;
    const int   reg = (addr - dev->nabmbar) & 0x3f;
    uint8_t     ret = 0x00;

    switch (reg) {
        case 0x00 ... 0x2b:
            ret = ac97_ich_chan_read(&dev->ch[reg >> 4], reg & 0x0f);
            break;
        case 0x2c ... 0x2f:
            ret = (dev->glob_cnt >> ((reg & 3) << 3)) & 0xff;
            break;
        case 0x30 ... 0x33:
            ret = (ac97_ich_glob_sta(dev) >> ((reg & 3) << 3)) & 0xff;
            break;
        case 0x34:
            /* CAS: reads set it; the codec access clears it. */
            ret      = dev->cas;
            dev->cas = 1;
            break;
        default:
            break;
    }

    ac97_ich_log("AC97 ICH: bm read %02X = %02X\n", reg, ret);

    return ret;
}

static void
ac97_ich_glob_cnt_write(ac97_ich_t *dev, uint32_t val)
{
    const uint32_t old = dev->glob_cnt;

    /* GIE, cold reset#, warm reset (self-clearing), LSO, the resume interrupt
       enables, PCM 4/6. */
    /* PCM 4/6 enable (21:20): the ICH2's alone. */
    dev->glob_cnt = val & (dev->six_ch ? 0x0030003b : 0x0000003b);
    dev->glob_cnt &= ~0x00000004;

    /* Cold reset: everything on the link, the codecs included, is reset. */
    if (!(dev->glob_cnt & 0x00000002) && (old & 0x00000002)) {
        for (int i = 0; i < 2; i++) {
            if (dev->codec[i])
                ac97_codec_reset(dev->codec[i]);
        }
        ac97_ich_update_codec(dev);
    }

    ac97_ich_update_irq(dev);
}

static void
ac97_ich_bm_write(uint16_t addr, uint8_t val, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;
    const int   reg = (addr - dev->nabmbar) & 0x3f;
    int         shift;

    ac97_ich_log("AC97 ICH: bm write %02X = %02X\n", reg, val);

    switch (reg) {
        case 0x00 ... 0x2b:
            ac97_ich_chan_write(&dev->ch[reg >> 4], reg & 0x0f, val);
            break;
        case 0x2c ... 0x2f:
            shift = (reg & 3) << 3;
            ac97_ich_glob_cnt_write(dev, (dev->glob_cnt & ~(0xff << shift)) | (val << shift));
            break;
        case 0x30 ... 0x33:
            /* GLOB_STA: GSCI, the resume interrupts and RCS are write-1-to-
               clear; AD3/MD3 read/write. */
            shift = (reg & 3) << 3;
            dev->glob_sta &= ~((val << shift) & 0x00008c01);
            dev->glob_sta = (dev->glob_sta & ~(0x00030000 & (0xff << shift))) | ((val << shift) & 0x00030000);
            ac97_ich_update_irq(dev);
            break;
        default:
            break;
    }
}

static uint16_t
ac97_ich_bm_readw(uint16_t addr, void *priv)
{
    return ac97_ich_bm_read(addr, priv) | (ac97_ich_bm_read(addr + 1, priv) << 8);
}

static uint32_t
ac97_ich_bm_readl(uint16_t addr, void *priv)
{
    return ac97_ich_bm_readw(addr, priv) | (ac97_ich_bm_readw(addr + 2, priv) << 16);
}

static void
ac97_ich_bm_writew(uint16_t addr, uint16_t val, void *priv)
{
    ac97_ich_bm_write(addr, val & 0xff, priv);
    ac97_ich_bm_write(addr + 1, val >> 8, priv);
}

static void
ac97_ich_bm_writel(uint16_t addr, uint32_t val, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;
    const int   reg = (addr - dev->nabmbar) & 0x3f;

    /* GLOB_CNT as a whole, so a cold reset sees the new value at once. */
    if (reg == 0x2c) {
        ac97_ich_glob_cnt_write(dev, val);
        return;
    }

    ac97_ich_bm_writew(addr, val & 0xffff, priv);
    ac97_ich_bm_writew(addr + 2, val >> 16, priv);
}

/* The modem function's bus master (3.2): MI 00h, MO 10h, GLOB_CNT 3Ch,
   GLOB_STA 40h (the same register as the audio function's), CAS 44h. */
static uint8_t
ac97_ich_mbm_read(uint16_t addr, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;
    const int   reg = (addr - dev->mbar) & 0x7f;
    uint8_t     ret = 0x00;

    switch (reg) {
        case 0x00 ... 0x1b:
            ret = ac97_ich_chan_read(&dev->ch[ICH_MI + (reg >> 4)], reg & 0x0f);
            break;
        case 0x3c ... 0x3f:
            /* Beige: Cold Reset# (bit 1) is the AC_RST# pin, shared with the
               audio function's GLOB_CNT (14.2.8: it reflects the pin). */
            ret = (((dev->mglob_cnt & ~0x00000002) | (dev->glob_cnt & 0x00000002)) >> ((reg & 3) << 3)) & 0xff;
            break;
        case 0x40 ... 0x43:
            ret = (ac97_ich_glob_sta(dev) >> ((reg & 3) << 3)) & 0xff;
            break;
        case 0x44:
            ret      = dev->cas;
            dev->cas = 1;
            break;
        default:
            break;
    }

    return ret;
}

static void
ac97_ich_mbm_write(uint16_t addr, uint8_t val, void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;
    const int   reg = (addr - dev->mbar) & 0x7f;
    const int   shift = (reg & 3) << 3;

    switch (reg) {
        case 0x00 ... 0x1b:
            ac97_ich_chan_write(&dev->ch[ICH_MI + (reg >> 4)], reg & 0x0f, val);
            break;
        case 0x3c ... 0x3f: {
            /* Beige: GIE, LSO and the resume interrupt enables are the
               modem function's own; Cold Reset# drives the one AC_RST# pin
               of the link both functions share (14.2.8, 5.18.5), so a cold
               reset from here resets the codecs as the audio function's
               does; warm reset is self-clearing (immediate here). */
            const uint32_t cur = (dev->mglob_cnt & ~0x00000002) | (dev->glob_cnt & 0x00000002);
            const uint32_t nv  = (cur & ~(0xff << shift)) | (val << shift);

            dev->mglob_cnt = nv & 0x00000039;
            ac97_ich_glob_cnt_write(dev, (dev->glob_cnt & ~0x00000002) | (nv & 0x00000002));
            break;
        }
        case 0x40 ... 0x43:
            dev->glob_sta &= ~((val << shift) & 0x00008c01);
            dev->glob_sta = (dev->glob_sta & ~(0x00030000 & (0xff << shift))) | ((val << shift) & 0x00030000);
            ac97_ich_update_irq(dev);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------ PCI space --- */

static void
ac97_ich_remap(ac97_ich_t *dev)
{
    const uint8_t *a  = dev->pci_regs[0];
    const uint8_t *m  = dev->pci_regs[1];
    const int      ao = (a[0x04] & 0x01) && !dev->disabled[0];
    const int      mo = (m[0x04] & 0x01) && !dev->disabled[1];

    if (dev->nambar)
        io_removehandler(dev->nambar, 256, ac97_ich_mixer_read, ac97_ich_mixer_readw, ac97_ich_mixer_readl,
                         ac97_ich_mixer_write, ac97_ich_mixer_writew, ac97_ich_mixer_writel, dev);
    if (dev->nabmbar)
        io_removehandler(dev->nabmbar, 64, ac97_ich_bm_read, ac97_ich_bm_readw, ac97_ich_bm_readl,
                         ac97_ich_bm_write, ac97_ich_bm_writew, ac97_ich_bm_writel, dev);
    if (dev->mmbar)
        io_removehandler(dev->mmbar, 256, ac97_ich_mmixer_read, ac97_ich_mmixer_readw, NULL,
                         ac97_ich_mmixer_write, ac97_ich_mmixer_writew, NULL, dev);
    if (dev->mbar)
        io_removehandler(dev->mbar, 128, ac97_ich_mbm_read, NULL, NULL, ac97_ich_mbm_write, NULL, NULL, dev);

    dev->nambar  = a[0x11] << 8;
    dev->nabmbar = (a[0x14] & 0xc0) | (a[0x15] << 8);
    dev->mmbar   = (m[0x11] << 8);
    dev->mbar    = (m[0x14] & 0x80) | (m[0x15] << 8);

    if (ao && dev->nambar)
        io_sethandler(dev->nambar, 256, ac97_ich_mixer_read, ac97_ich_mixer_readw, ac97_ich_mixer_readl,
                      ac97_ich_mixer_write, ac97_ich_mixer_writew, ac97_ich_mixer_writel, dev);
    if (ao && dev->nabmbar)
        io_sethandler(dev->nabmbar, 64, ac97_ich_bm_read, ac97_ich_bm_readw, ac97_ich_bm_readl,
                      ac97_ich_bm_write, ac97_ich_bm_writew, ac97_ich_bm_writel, dev);
    if (mo && dev->mmbar)
        io_sethandler(dev->mmbar, 256, ac97_ich_mmixer_read, ac97_ich_mmixer_readw, NULL,
                      ac97_ich_mmixer_write, ac97_ich_mmixer_writew, NULL, dev);
    if (mo && dev->mbar)
        io_sethandler(dev->mbar, 128, ac97_ich_mbm_read, NULL, NULL, ac97_ich_mbm_write, NULL, NULL, dev);

    if (!ao) {
        for (int i = ICH_PI; i <= ICH_MC; i++)
            dev->ch[i].cr &= ~CR_RPBM;
    }
}

uint8_t
ac97_ich_pci_read(void *priv, int func, int addr)
{
    const ac97_ich_t *dev = (ac97_ich_t *) priv;

    /* Beige: FFh is reserved and reads 0 (13.1, 14.1: 3Eh-FFh); it only
       holds the subsystem IDs' write-once flag here. */
    if ((addr & 0xff) == 0xff)
        return 0x00;
    return dev->pci_regs[func & 1][addr & 0xff];
}

/* Configuration (2.1, 3.1): PCICMD (I/O space, bus master), NAMBAR/MMBAR
   (10h, 256 bytes), NABMBAR (14h, 64 bytes) / MBAR (14h, 128 bytes), the
   subsystem IDs (write once), the interrupt line. */
void
ac97_ich_pci_write(void *priv, int func, int addr, uint8_t val)
{
    ac97_ich_t *dev   = (ac97_ich_t *) priv;
    uint8_t    *fregs = dev->pci_regs[func & 1];

    switch (addr) {
        case 0x04:
            fregs[0x04] = val & 0x05;
            ac97_ich_remap(dev);
            break;
        case 0x07:
            /* Beige: only MAS (bit 13) is R/WC (13.1.4, 14.1.4); STA is
               hardwired to 0. */
            fregs[0x07] &= ~(val & 0x20);
            break;
        case 0x10:
            fregs[0x10] = 0x01;
            break;
        case 0x11:
            fregs[0x11] = val;
            ac97_ich_remap(dev);
            break;
        case 0x14:
            fregs[0x14] = (val & (func ? 0x80 : 0xc0)) | 0x01;
            ac97_ich_remap(dev);
            break;
        case 0x15:
            fregs[0x15] = val;
            ac97_ich_remap(dev);
            break;
        case 0x2c ... 0x2f:
            if (!(fregs[0xff] & 0x01))
                fregs[addr] = val;
            if (addr == 0x2f)
                fregs[0xff] |= 0x01;
            break;
        case 0x3c:
            fregs[0x3c] = val;
            break;
        default:
            break;
    }
}

void
ac97_ich_set_slot(void *priv, uint8_t *slotp, int pin)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    dev->slotp   = slotp;
    dev->irq_pin = pin;
    dev->pci_regs[0][0x3d] = dev->pci_regs[1][0x3d] = pin;
}

static void ac97_ich_pci_reset(ac97_ich_t *dev);

/* Beige: the ICH (2415h/2416h) and ICH0 (2425h/2426h): two-channel PCM out
   only (290655 12-13). */
void
ac97_ich_set_variant(void *priv, uint16_t audio_id, uint16_t modem_id, uint8_t rev, int six_ch)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    dev->ids[0] = audio_id;
    dev->ids[1] = modem_id;
    dev->rev    = rev;
    dev->six_ch = six_ch;
    ac97_ich_pci_reset(dev);
}

/* FUNC_DIS bits 5 and 6. */
void
ac97_ich_set_disabled(void *priv, int audio, int modem)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    dev->disabled[0] = audio;
    dev->disabled[1] = modem;
    ac97_ich_remap(dev);
}

static void
ac97_ich_pci_reset(ac97_ich_t *dev)
{
    for (int i = 0; i < 2; i++) {
        uint8_t *fregs = dev->pci_regs[i];

        memset(fregs, 0x00, 256);
        fregs[0x00] = 0x86;
        fregs[0x01] = 0x80;
        fregs[0x02] = dev->ids[i] & 0xff;
        fregs[0x03] = dev->ids[i] >> 8;
        fregs[0x06] = 0x80;
        fregs[0x07] = 0x02;
        fregs[0x08] = dev->rev;
        fregs[0x0a] = i ? 0x03 : 0x01; /* modem / audio */
        fregs[0x0b] = i ? 0x07 : 0x04; /* simple communications / multimedia */
        fregs[0x10] = 0x01;
        fregs[0x14] = 0x01;
        fregs[0x3d] = dev->irq_pin;
    }
}

static void
ac97_ich_reset(void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;
    /* A wake from S3 resets the core well only: GLOB_STA's AD3/MD3 power-down
       semaphores (bits 16-17) and GLOB_CNT's Cold Reset# (bit 1) are in the
       resume well and keep their values (13.2.8-9). */
    const int      wake     = !!acpi_wake_resetting;
    const uint32_t keep_sta = wake ? (dev->glob_sta & 0x00030000) : 0;
    const uint32_t keep_cnt = wake ? (dev->glob_cnt & 0x00000002) : 0;
    const uint32_t keep_mcn = wake ? (dev->mglob_cnt & 0x00000002) : 0;

    ac97_ich_pci_reset(dev);
    for (int i = 0; i < ICH_CHANS; i++) {
        dev->ch[i].cr = 0;
        ac97_ich_chan_reset(&dev->ch[i]);
    }
    dev->glob_cnt  = keep_cnt;
    dev->mglob_cnt = keep_mcn;
    dev->glob_sta  = keep_sta;
    dev->cas       = 0;
    dev->disabled[0] = dev->disabled[1] = 0;
    ac97_ich_remap(dev);
    ac97_ich_update_irq(dev);
}

static void
ac97_ich_speed_changed(void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;
    double      freq[3];

    /* PCM front DAC (2Ch), PCM L/R ADC (32h), mic ADC (34h): variable only
       with the codec's VRA/VRM on (ac97_codec_getrate() says 48 kHz else). */
    freq[ICH_PI] = dev->codec[0] ? ac97_codec_getrate(dev->codec[0], 0x32) : SOUND_FREQ;
    freq[ICH_PO] = dev->codec[0] ? ac97_codec_getrate(dev->codec[0], 0x2c) : SOUND_FREQ;
    freq[ICH_MC] = dev->codec[0] ? ac97_codec_getrate(dev->codec[0], 0x34) : SOUND_FREQ;

    for (int i = 0; i < 3; i++) {
        if (freq[i] < 4000.0)
            freq[i] = SOUND_FREQ;
        dev->ch[i].timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / freq[i]));
    }
    dev->ch[ICH_MI].timer_latch = dev->ch[ICH_MO].timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / 8000.0));
}

static void *
ac97_ich_init(UNUSED(const device_t *info))
{
    ac97_ich_t *dev = calloc(1, sizeof(ac97_ich_t));

    /* The codecs a machine adds after us are ours. */
    ac97_codec       = &dev->codec[0];
    ac97_codec_count = sizeof(dev->codec) / sizeof(dev->codec[0]);
    ac97_codec_id    = 0;

    for (int i = 0; i < ICH_CHANS; i++) {
        dev->ch[i].dev = dev;
        dev->ch[i].id  = i;
    }
    dev->irq_pin = PCI_INTB;
    dev->ids[0]  = 0x2445;
    dev->ids[1]  = 0x2446;
    dev->rev     = 0x05;
    dev->six_ch  = 1;

    timer_add(&dev->ch[ICH_PI].timer, ac97_ich_poll_in, &dev->ch[ICH_PI], 0);
    timer_add(&dev->ch[ICH_PO].timer, ac97_ich_poll_out, &dev->ch[ICH_PO], 0);
    timer_add(&dev->ch[ICH_MC].timer, ac97_ich_poll_in, &dev->ch[ICH_MC], 0);
    timer_add(&dev->ch[ICH_MI].timer, ac97_ich_poll_modem, &dev->ch[ICH_MI], 0);
    timer_add(&dev->ch[ICH_MO].timer, ac97_ich_poll_modem, &dev->ch[ICH_MO], 0);
    ac97_ich_speed_changed(dev);

    dev->src_snd = sound_source_add_stream(I_NORMAL, ac97_ich_get_buffer, dev);
    dev->clock   = sound_source_get_pos_ptr(dev->src_snd);
    sound_in_add_handler_ex(ac97_ich_put_buffer, dev, SOUND_IN_OWN_INPUTS);

    ac97_ich_reset(dev);

    return dev;
}

static void
ac97_ich_close(void *priv)
{
    ac97_ich_t *dev = (ac97_ich_t *) priv;

    sound_source_remove(dev->src_snd);
    if (dev->in_started)
        sound_in_stop_input();

    if (ac97_codec == &dev->codec[0] || ac97_codec == &dev->codec[1]) {
        ac97_codec       = NULL;
        ac97_codec_count = 0;
    }

    free(dev);
}

const device_t ac97_ich_device = {
    .name          = "Intel ICH2 AC'97 Controller",
    .internal_name = "ac97_ich",
    .flags         = DEVICE_PCI | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = ac97_ich_init,
    .close         = ac97_ich_close,
    .reset         = ac97_ich_reset,
    .available     = NULL,
    .speed_changed = ac97_ich_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
