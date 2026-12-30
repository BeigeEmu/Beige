/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 SonicVibes (86C617) PCI audio accelerator: the enhanced codec
 *          with its two bus master channels, the mixer, the Sound Blaster Pro
 *          and FM compatible part, the MIDI UART and the game port.
 *
 *          The wavetable synthesizer runs the chip's own program on an
 *          interpreter of its processor (snd_sonicvibes_synth.c), which needs
 *          a dump of the program. Without one, what the guest sends to the
 *          MIDI UART goes to Beige's MIDI output.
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
#include "cpu.h"
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/dma.h>
#include <beige/ddma.h>
#include <beige/gameport.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/midi.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/sound.h>
#include <beige/snd_mpu401.h>
#include <beige/snd_opl.h>
#include <beige/snd_sb.h>
#include <beige/snd_sonicvibes_synth.h>
#include <beige/snd_worker.h>
#include <beige/plat_unused.h>

/* Direct registers (enhanced base + n). */
#define CM_CONTROL      0x00
#define CM_IRQMASK      0x01
#define CM_STATUS       0x02
#define CM_INDEX        0x04
#define CM_DATA         0x05

#define CTRL_ENHANCED   0x01
#define CTRL_REVERB     0x04
#define CTRL_WAVETABLE  0x08 /* the synthesizer plays wavetable, not FM */
#define CTRL_INTA       0x20
#define CTRL_RESET      0x80

#define IRQ_DMA_A       0x01 /* the same bits in the mask and the status */
#define IRQ_DMA_C       0x04
#define IRQ_MIDI        0x80

#define INDEX_MCE       0x40
#define INDEX_TRD       0x80

/* Indexed registers. */
#define CX_ADC          0x00
#define CX_AUX1         0x02
#define CX_CD           0x04
#define CX_LINE         0x06
#define CX_MIC          0x08
#define CX_GAME         0x09
#define CX_SYNTH        0x0a
#define CX_AUX2         0x0c
#define CX_MASTER       0x0e
#define CX_PCM          0x10
#define CX_FORMAT       0x12
#define CX_ENABLE       0x13
#define CX_BUTTONS      0x14
#define CX_REVISION     0x15
#define CX_LOOPBACK     0x16
#define CX_COUNT_A_HI   0x18
#define CX_COUNT_A_LO   0x19
#define CX_COUNT_C_HI   0x1c
#define CX_COUNT_C_LO   0x1d
#define CX_PCM_RATE_LO  0x1e
#define CX_PCM_RATE_HI  0x1f
#define CX_SYN_RATE_LO  0x20
#define CX_SYN_RATE_HI  0x21
#define CX_ADC_CLOCK    0x22
#define CX_ADC_ALT      0x23
#define CX_ADC_PLL_M    0x24
#define CX_ADC_PLL_N    0x25
#define CX_SYN_PLL_M    0x26
#define CX_SYN_PLL_N    0x27
#define CX_UART         0x2a
#define CX_DRIVE        0x2b
#define CX_SRS_SPACE    0x2c
#define CX_SRS_CENTER   0x2d
#define CX_WAVE_SOURCE  0x2e
#define CX_POWER_ANALOG 0x30
#define CX_POWER_DIGIT  0x31

#define EN_PLAY         0x01
#define EN_RECORD       0x02
#define EN_PAUSE        0x04

#define SV_REVISION     0x03
#define SV_XTAL         24576000.0

#define UART_TO_SYNTH   0x01 /* the switches on the MIDI UART's lines */
#define UART_RXD_SYNTH  0x02
#define UART_TO_TXD     0x04

#define SV_ROM_SYNTH    "roms/sound/s3/sonicvibes_86c617.bin"

/* The synthesizer, on the sound worker: what is sent to it. */
#define WT_RESET        0
#define WT_STATE        1 /* bit 0 running, bit 1 the reverb's memory fitted */
#define WT_BASE         2 /* of the samples, in 4 KB pages */
#define WT_RATE         3
#define WT_MIDI         4
#define WT_CLOCK        5 /* of its processor */
#define WT_NO_SAMPLES   0xffffffff
#define WT_ADVANCE_US   1000.0
#define WT_BYTE_US      320 /* 8N1 at 31,250 baud */
#define WT_FIFO         16
#define SV_WT_FREQ      32000
#define SV_WT_RING      4096 /* frames kept for the ADC */

#define SV_MIDI_AUTO    0
#define SV_MIDI_ALWAYS  1

#define SV_SB_DMA_ALWAYS 0
#define SV_SB_DMA_WIRED  1

/* Input ring values: host L/R, line L/R, CD L/R. */
#define SV_IN_RING      16384
#define SV_IN_HOST      0
#define SV_IN_LINE      2
#define SV_IN_CD        4
#define SV_IN_CH        6

/* A bus master channel: an 8237 channel of its own with 32-bit addresses,
   and the codec's counter beside it, which raises the interrupts. */
typedef struct sv_dma_t {
    uint32_t base_addr;
    uint32_t cur_addr;
    uint32_t base_count;
    uint32_t cur_count;
    uint8_t  mode;
    uint8_t  mask;
    uint8_t  tc;       /* the count ran out, for the status register */
    uint8_t  done;     /* stopped there (no auto-initialize) */
    uint8_t  own;      /* programmed at its own registers in games mode */
    uint8_t  running;
    uint32_t irq_left; /* units until the next interrupt */
    uint16_t io_base;  /* mapped here */
} sv_dma_t;

/* The worker's side of the synthesizer. */
typedef struct sv_wt_t {
    svs_t   *synth;
    uint32_t state;
    uint32_t base;
    int      rate;
    int32_t  buffer[(SOUNDBUFLEN + SOUND_BLOCK_SLACK) * 2];
} sv_wt_t;

typedef struct sonicvibes_t {
    uint8_t pci_regs[256];
    uint8_t pci_slot;
    uint8_t irq_state;

    uint16_t sb_base;
    uint16_t enh_base;
    uint16_t fm_base;
    uint16_t midi_base;
    uint16_t joy_base;

    uint8_t control;
    uint8_t irq_mask;
    uint8_t status;    /* as CM02 reads */
    uint8_t irq_latch; /* DMA interrupts, until CM02 is read */
    uint8_t index;
    uint8_t regs[0x40];
    uint8_t pcm_set;   /* somebody has set the PCM level since the reset */
    uint8_t sb_irq;
    uint8_t midi_irq;
    uint8_t sb_dma_path;
    uint8_t sb_input;  /* the DSP has the host's input open */

    sv_dma_t dma_a;
    sv_dma_t dma_c;

    sb_t  *sb;
    mpu_t *mpu;
    void  *gameport;

    /* Playback: a DAC on a timer at the sample rate, each frame held until
       the next; the source runs at the same rate. */
    void      *src_pcm;
    const int *pcm_clock;
    pc_timer_t play_timer;
    uint64_t   play_latch;
    uint8_t    play_rephase;
    int16_t    play_l;
    int16_t    play_r;
    int        pcm_pos;
    int32_t    pcm_buffer[(SOUNDBUFLEN + SOUND_BLOCK_SLACK) * 2];

    /* Recording. */
    pc_timer_t rec_timer;
    uint8_t    rec_input;
    uint8_t    rec_half; /* a byte waits for its word */
    uint8_t    rec_byte;
    int16_t    loop_l;   /* the ADC's last frame, for the loopback */
    int16_t    loop_r;
    int16_t    in_ring[SV_IN_RING * SV_IN_CH];
    int        in_line;
    uint32_t   in_wr;
    uint32_t   in_rd;
    double     in_frac;
    int        in_rate;
    int        in_primed;

    /* The synthesizer; wt_worker is NULL without its program. */
    sv_wt_t       wt;
    snd_worker_t *wt_worker;
    void         *src_wt;
    const int    *wt_clock;
    pc_timer_t    wt_advance;
    int           wt_on;
    pc_timer_t    wt_tx; /* the UART's line to it */
    uint8_t       wt_fifo[WT_FIFO];
    uint8_t       wt_head;
    uint8_t       wt_count;
    uint8_t       midi_out;
    uint8_t       reverb_ram;
    uint8_t       tx_sysex; /* for the log */
    uint8_t       wt_failed;

    /* Its output for the ADC, a few ms late: the worker is waited for once a
       millisecond, not for every frame. Only while the ADC runs. */
    int32_t  wt_ring[SV_WT_RING * 2];
    uint32_t wt_ring_wr;
    uint32_t wt_ring_rd;
    double   wt_ring_frac;
    int      wt_ring_from; /* the block's frames up to here are in it */
    uint8_t  wt_ring_primed;
} sonicvibes_t;

/* BEIGE_SONICVIBES_LOG=1 logs what the guest programs. */
static int sv_do_log;

static void
sv_log(const char *fmt, ...)
{
    va_list ap;

    if (sv_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

/* --- Interrupts ----------------------------------------------------------- */

/* One pin for everything. The DMA channels' requests go away when the status
   register is read, the MIDI UART's when its data is, the Sound Blaster's when
   the DSP's status is. */
static void
sv_update_irq(sonicvibes_t *dev)
{
    const int active = (dev->irq_latch & ~dev->irq_mask & (IRQ_DMA_A | IRQ_DMA_C)) ||
                       (dev->midi_irq && !(dev->irq_mask & IRQ_MIDI)) || dev->sb_irq;

    if (active && (dev->control & CTRL_INTA))
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static void
sv_sb_irq_update(void *priv, int set)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    dev->sb_irq = !!set;
    sv_update_irq(dev);
}

static void
sv_midi_irq_update(void *priv, int set)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    dev->midi_irq = !!set;
    if (set)
        dev->status |= IRQ_MIDI;
    sv_update_irq(dev);
}

static int
sv_midi_irq_pending(void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;

    return dev->midi_irq;
}

/* --- The synthesizer ------------------------------------------------------ */

/* On the worker: the samples are in the guest's memory, which the drivers fill
   once. A read past it floats, which is silence in the samples' format. */
static uint8_t
sv_wt_read(uint32_t addr, void *priv)
{
    const sv_wt_t *wt = (sv_wt_t *) priv;
    uint64_t       a;

    if (wt->base == WT_NO_SAMPLES)
        return 0xff;

    a = ((uint64_t) wt->base << 12) + (addr & 0xffffff);

    return (a < ((uint64_t) mem_size << 10)) ? ram[a] : 0xff;
}

static void
sv_wt_render(void *priv, int from, int to)
{
    sv_wt_t *wt = (sv_wt_t *) priv;

    for (int c = from; c < to; c++) {
        int16_t l = 0;
        int16_t r = 0;

        if (wt->state & 0x01)
            svs_sample(wt->synth, wt->rate, &l, &r);
        wt->buffer[c * 2]     = l;
        wt->buffer[c * 2 + 1] = r;
    }
}

static void
sv_wt_apply(void *priv, uint32_t addr, uint8_t val)
{
    sv_wt_t *wt = (sv_wt_t *) priv;

    switch (val) {
        case WT_RESET:
            svs_reset(wt->synth);
            break;
        case WT_STATE:
            wt->state = addr;
            svs_set_reverb(wt->synth, addr & 0x02);
            break;
        case WT_BASE:
            wt->base = addr;
            break;
        case WT_RATE:
            wt->rate = (int) addr;
            break;
        case WT_MIDI:
            svs_midi(wt->synth, addr);
            break;
        case WT_CLOCK:
            svs_set_clock(wt->synth, (int) addr);
            break;
        default:
            break;
    }
}

static int
sv_wt_pos(const sonicvibes_t *dev)
{
    const int clk = sound_clock_pos(dev->wt_clock);

    return MIN(clk, SOUNDBUFLEN + SOUND_BLOCK_SLACK);
}

static void
sv_wt_send(sonicvibes_t *dev, uint8_t what, uint32_t val)
{
    snd_worker_write(dev->wt_worker, sv_wt_pos(dev), val, what);
}

static uint32_t
sv_wt_base(const sonicvibes_t *dev)
{
    /* No board has the samples in a ROM here. */
    if (!(dev->regs[CX_WAVE_SOURCE] & 0x03))
        return WT_NO_SAMPLES;

    return dev->pci_regs[0x60] | (dev->pci_regs[0x61] << 8) | ((dev->pci_regs[0x62] & 0x0f) << 16);
}

/* A PLL of the card, from its M register and the N register after it. */
static double
sv_pll(const sonicvibes_t *dev, int reg)
{
    const uint8_t n = dev->regs[reg + 1];

    return (SV_XTAL * (dev->regs[reg] + 2)) / (((n & 0x1f) + 2) * (double) (1 << (n >> 5)));
}

/* It stands still while the synthesizer is on FM: Beige's OPL plays that. The
   program looks at the FM/wavetable choice and at the samples' directory only
   while it starts, so the choice restarts it: that is how it finds the samples
   a driver has put into memory. */
static void
sv_wt_update(sonicvibes_t *dev)
{
    const int      on  = !!(dev->control & CTRL_WAVETABLE);
    const uint32_t syn = dev->regs[CX_SYN_RATE_LO] | (dev->regs[CX_SYN_RATE_HI] << 8);
    int            rate;

    if (dev->wt_worker == NULL)
        return;

    rate = MAX((int) (((uint64_t) SOUND_FREQ * syn + 32768) >> 16), SOUND_MIN_RATE);
    if (rate != sound_source_get_rate(dev->src_wt))
        sound_source_set_rate(dev->src_wt, rate);

    sv_wt_send(dev, WT_RATE, rate);
    /* Beige: 100 MHz at the most, twice what the chip is made for. */
    sv_wt_send(dev, WT_CLOCK, (uint32_t) MIN(sv_pll(dev, CX_SYN_PLL_M), 100000000.0));
    sv_wt_send(dev, WT_BASE, sv_wt_base(dev));
    if (on && !dev->wt_on) {
        sv_log("SonicVibes: the synthesizer starts, sample page %X\n", sv_wt_base(dev));
        sv_wt_send(dev, WT_RESET, 0);
    }
    dev->wt_on = on;
    sv_wt_send(dev, WT_STATE, ((dev->control & CTRL_WAVETABLE) ? 0x01 : 0x00) |
                              ((dev->reverb_ram && (dev->control & CTRL_REVERB)) ? 0x02 : 0x00));
}

/* The worker has rendered up to pos: the ADC's share of it. */
static void
sv_wt_collect(sonicvibes_t *dev, int pos)
{
    for (; dev->wt_ring_from < pos; dev->wt_ring_from++) {
        const uint32_t i = (dev->wt_ring_wr++ % SV_WT_RING) * 2;

        dev->wt_ring[i]     = dev->wt.buffer[dev->wt_ring_from * 2];
        dev->wt_ring[i + 1] = dev->wt.buffer[dev->wt_ring_from * 2 + 1];
    }
}

static void
sv_wt_ring_flush(sonicvibes_t *dev)
{
    dev->wt_ring_wr = dev->wt_ring_rd = 0;
    dev->wt_ring_frac                 = 0.0;
    dev->wt_ring_primed               = 0;
    dev->wt_ring_from                 = (dev->wt_worker != NULL) ? sv_wt_pos(dev) : 0;
}

/* One frame of the synthesizer at the ADC's rate, before its level. */
static void
sv_wt_frame(sonicvibes_t *dev, double rate, double *out)
{
    const double   from  = (dev->wt_worker != NULL) ? sound_source_get_rate(dev->src_wt) : 0.0;
    const uint32_t delay = (uint32_t) (from * 3.0 / 1000.0) + 2;
    uint32_t       avail = dev->wt_ring_wr - dev->wt_ring_rd;

    out[0] = out[1] = 0.0;
    if (dev->wt_worker == NULL)
        return;

    if (!dev->wt_ring_primed || (avail > (SV_WT_RING / 2))) {
        if (avail < delay)
            return;
        dev->wt_ring_rd     = dev->wt_ring_wr - delay;
        dev->wt_ring_primed = 1;
        avail               = delay;
    }
    if (avail < 2) {
        dev->wt_ring_primed = 0;
        return;
    }

    for (int ch = 0; ch < 2; ch++) {
        const double a = dev->wt_ring[(dev->wt_ring_rd % SV_WT_RING) * 2 + ch];
        const double b = dev->wt_ring[((dev->wt_ring_rd + 1) % SV_WT_RING) * 2 + ch];

        out[ch] = a + ((b - a) * dev->wt_ring_frac);
    }

    dev->wt_ring_frac += from / rate;
    while ((dev->wt_ring_frac >= 1.0) && (dev->wt_ring_rd != dev->wt_ring_wr)) {
        dev->wt_ring_frac -= 1.0;
        dev->wt_ring_rd++;
    }
}

static void
sv_wt_advance(void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;
    const int     pos = sv_wt_pos(dev);

    if (dev->rec_input) {
        snd_worker_sync(dev->wt_worker, pos);
        sv_wt_collect(dev, pos);
    } else
        snd_worker_advance(dev->wt_worker, pos);
    timer_on_auto(&dev->wt_advance, WT_ADVANCE_US);
}

static int
sv_wt_queue(sonicvibes_t *dev, uint8_t val)
{
    if (dev->wt_count >= WT_FIFO)
        return 0;

    dev->wt_fifo[(dev->wt_head + dev->wt_count) % WT_FIFO] = val;
    if (++dev->wt_count == 1)
        timer_set_delay_u64(&dev->wt_tx, WT_BYTE_US * TIMER_USEC);

    return 1;
}

static void
sv_wt_tx(void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (!dev->wt_count)
        return;

    sv_wt_send(dev, WT_MIDI, dev->wt_fifo[dev->wt_head]);
    dev->wt_head = (dev->wt_head + 1) % WT_FIFO;
    if (--dev->wt_count)
        timer_advance_u64(&dev->wt_tx, WT_BYTE_US * TIMER_USEC);
}

/* The UART's TXD pin. On the card it always carries the guest's bytes; by
   default Beige's MIDI output gets them only while the card's own synthesizer
   can't play them, so the music is not heard twice. */
static int
sv_midi_to_txd(const sonicvibes_t *dev)
{
    if (!(dev->regs[CX_UART] & UART_TO_TXD))
        return 0;

    return (dev->midi_out == SV_MIDI_ALWAYS) || !(dev->regs[CX_UART] & UART_TO_SYNTH) ||
           (sv_wt_base(dev) == WT_NO_SAMPLES) || !sv_wt_base(dev);
}

static int
sv_midi_tx_ready(void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;

    return (dev->wt_count < WT_FIFO) && (!sv_midi_to_txd(dev) || (dev->mpu->tx.count < dev->mpu->tx_limit));
}

static void
sv_midi_tx(void *priv, uint8_t val)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (!sv_midi_tx_ready(dev))
        return;
    if ((val >= 0xf0) || (dev->tx_sysex && (val < 0x80))) {
        sv_log("SonicVibes: MIDI %02X\n", val);
        dev->tx_sysex = (val == 0xf0) || (dev->tx_sysex && (val != 0xf7));
    }
    if (sv_midi_to_txd(dev))
        midi_tx_write(&dev->mpu->tx, val);
    if (dev->regs[CX_UART] & UART_TO_SYNTH)
        sv_wt_queue(dev, val);
}

/* A keyboard on the MIDI input can play the synthesizer too. */
static void
sv_midi_in(void *priv, uint8_t *msg, uint32_t len)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (dev->regs[CX_UART] & UART_RXD_SYNTH) {
        for (uint32_t i = 0; i < len; i++)
            sv_wt_queue(dev, msg[i]);
    }
}

static int
sv_midi_in_sysex(void *priv, uint8_t *buffer, uint32_t len, UNUSED(int abort))
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (dev->regs[CX_UART] & UART_RXD_SYNTH) {
        for (uint32_t i = 0; i < len; i++) {
            if (!sv_wt_queue(dev, buffer[i]))
                return (int) (len - i);
        }
    }

    return 0;
}

static int
sv_midi_in_room(void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;

    return WT_FIFO - dev->wt_count;
}

/* The program: 16,384 words, low byte first. */
static svs_t *
sv_wt_load(sv_wt_t *wt)
{
    static uint16_t program[SVS_PROGRAM_WORDS];
    uint8_t         word[2];
    FILE           *f = rom_fopen(SV_ROM_SYNTH, "rb");
    int             n = 0;

    if (f != NULL) {
        while ((n < SVS_PROGRAM_WORDS) && (fread(word, 1, 2, f) == 2))
            program[n++] = word[0] | (word[1] << 8);
        fclose(f);
    }
    if (n != SVS_PROGRAM_WORDS) {
        pclog("SonicVibes: no synthesizer program (%s), MIDI goes to the MIDI output\n", SV_ROM_SYNTH);
        return NULL;
    }

    return svs_init(program, sv_wt_read, wt);
}

/* --- The bus master channels ---------------------------------------------- */

static int
sv_dma_enabled(const sonicvibes_t *dev, const sv_dma_t *dma)
{
    return dev->pci_regs[(dma == &dev->dma_a) ? 0x40 : 0x48] & 0x01;
}

/* Without extended addressing channel A is an ISA one: 24 address bits, 16
   count bits. Channel C has nothing to choose. */
static int
sv_dma_extended(const sonicvibes_t *dev, const sv_dma_t *dma)
{
    return (dma == &dev->dma_c) || (dev->pci_regs[0x40] & 0x08);
}

static uint32_t
sv_dma_addr(const sonicvibes_t *dev, const sv_dma_t *dma)
{
    return sv_dma_extended(dev, dma) ? dma->cur_addr : (dma->cur_addr & 0x00ffffff);
}

static int
sv_dma_ready(const sonicvibes_t *dev, const sv_dma_t *dma, int to_memory)
{
    return sv_dma_enabled(dev, dma) && !(dma->mask & 0x01) && !dma->done &&
           ((dma->mode & 0x0c) == (to_memory ? 0x04 : 0x08));
}

/* One byte (channel A) or word (channel C) went through. */
static void
sv_dma_advance(const sonicvibes_t *dev, sv_dma_t *dma, uint32_t bytes)
{
    const uint32_t mask = sv_dma_extended(dev, dma) ? 0x00ffffff : 0x0000ffff;

    if (dma->cur_count & mask) {
        dma->cur_addr += bytes;
        dma->cur_count--;
        return;
    }

    dma->tc = 1;
    if (dma->mode & 0x10) {
        dma->cur_addr  = dma->base_addr;
        dma->cur_count = dma->base_count;
    } else
        dma->done = 1;
}

static uint32_t
sv_irq_reload(const sonicvibes_t *dev, const sv_dma_t *dma)
{
    const uint8_t hi = (dma == &dev->dma_a) ? CX_COUNT_A_HI : CX_COUNT_C_HI;

    return (((uint32_t) dev->regs[hi] << 8) | dev->regs[hi + 1]) + 1;
}

/* The codec's counter, in the same units. */
static void
sv_dma_count(sonicvibes_t *dev, sv_dma_t *dma, uint8_t irq)
{
    if (dma->irq_left > 1) {
        dma->irq_left--;
        return;
    }

    dma->irq_left = sv_irq_reload(dev, dma);
    dev->status |= irq;
    dev->irq_latch |= irq;
    sv_update_irq(dev);
}

static void
sv_dma_reset(sv_dma_t *dma)
{
    dma->base_addr = dma->cur_addr = 0;
    dma->base_count = dma->cur_count = 0;
    /* Unmasked: the drivers that are not S3's never write the mask. */
    dma->mode = dma->mask = dma->tc = dma->done = dma->own = 0;
}

/* The 8237 channel the chipset sends to channel A's registers (distributed
   DMA), or -1. */
static int
sv_isa_channel(const sonicvibes_t *dev)
{
    const uint16_t base = (dev->pci_regs[0x40] | (dev->pci_regs[0x41] << 8)) & 0xfff0;

    if (!sv_dma_enabled(dev, &dev->dma_a))
        return -1;

    for (uint8_t ch = 0; ch < 4; ch++) {
        if ((ch != 2) && ddma_channel_is_mapped(ch, base))
            return ch;
    }

    return -1;
}

static uint8_t
sv_dma_read(uint16_t addr, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;
    sv_dma_t     *dma = ((addr & 0xfff0) == dev->dma_a.io_base) ? &dev->dma_a : &dev->dma_c;
    const uint8_t off = addr & 0x0f;
    uint8_t       ret = 0x00;

    /* What was written to the 8237 is in these registers on the real card. */
    if ((dma == &dev->dma_a) && !(dev->control & CTRL_ENHANCED) && !dma->own) {
        const int ch = sv_isa_channel(dev);

        if (ch >= 0)
            return ddma_slave_read(ch, addr);
    }

    switch (off) {
        case 0x00:
        case 0x01:
        case 0x02:
            ret = dma->cur_addr >> (off * 8);
            break;
        case 0x03:
            ret = sv_dma_extended(dev, dma) ? (dma->cur_addr >> 24) : 0x00;
            break;
        case 0x04:
        case 0x05:
            ret = dma->cur_count >> ((off - 4) * 8);
            break;
        case 0x06:
            ret = sv_dma_extended(dev, dma) ? (dma->cur_count >> 16) : 0x00;
            break;
        case 0x08:
            ret     = (dma->tc ? 0x0f : 0x00) | (dma->running ? 0xf0 : 0x00);
            dma->tc = 0;
            break;
        case 0x0b:
            ret = dma->mode;
            break;
        case 0x0f:
            ret = dma->mask;
            break;
        default:
            break;
    }

    return ret;
}

static void
sv_dma_write(uint16_t addr, uint8_t val, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;
    sv_dma_t     *dma = ((addr & 0xfff0) == dev->dma_a.io_base) ? &dev->dma_a : &dev->dma_c;
    const uint8_t off = addr & 0x0f;
    unsigned      shift;

    sv_log("SonicVibes: DMA %c [W] %X = %02X\n", (dma == &dev->dma_a) ? 'A' : 'C', off, val);

    switch (off) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
            shift          = off * 8;
            dma->base_addr = (dma->base_addr & ~(0xffU << shift)) | ((uint32_t) val << shift);
            dma->cur_addr  = dma->base_addr;
            break;
        case 0x04:
        case 0x05:
        case 0x06:
            shift           = (off - 4) * 8;
            dma->base_count = (dma->base_count & ~(0xffU << shift)) | ((uint32_t) val << shift);
            dma->cur_count  = dma->base_count;
            break;
        case 0x0b:
            dma->mode = val;
            break;
        case 0x0d:
            /* Beige: a real 8237 comes out of this masked; whether this one
               does is not known, and a driver that expects it writes the
               mask anyway. */
            dma->mode = dma->mask = dma->tc = 0;
            break;
        case 0x0f:
            dma->mask = val & 0x01;
            break;
        default:
            return;
    }

    dma->done = 0;
    if (dma == &dev->dma_a)
        dma->own = !(dev->control & CTRL_ENHANCED);
}

/* --- Levels --------------------------------------------------------------- */

static double
sv_db(double db)
{
    return pow(10.0, db / 20.0);
}

/* An input of the analog mixer, or the synthesizer: +12 to -34.5 dB. */
static double
sv_input_gain(const sonicvibes_t *dev, int reg)
{
    const uint8_t v = dev->regs[reg];

    return (v & 0x80) ? 0.0 : sv_db(12.0 - (1.5 * (v & 0x1f)));
}

static double
sv_master_gain(const sonicvibes_t *dev, int ch)
{
    const uint8_t v = dev->regs[CX_MASTER + ch];

    if ((v & 0x80) || (dev->regs[CX_POWER_ANALOG] & 0x10))
        return 0.0;

    return sv_db(-1.5 * (v & 0x1f));
}

/* The DAC is silent while the mode change bit is set or it has no power. */
static int
sv_dac_on(const sonicvibes_t *dev)
{
    return !(dev->index & INDEX_MCE) && !(dev->regs[CX_POWER_ANALOG] & 0x01);
}

static double
sv_pcm_gain(const sonicvibes_t *dev, int ch)
{
    uint8_t v = dev->regs[CX_PCM + ch];

    if (!sv_dac_on(dev))
        return 0.0;

    /* The PCM input comes up muted, but a Sound Blaster plays without its
       mixer being touched: at the level its own reset value stands for. */
    if (!dev->pcm_set && !(dev->control & CTRL_ENHANCED))
        v = 0x07;

    return (v & 0x80) ? 0.0 : sv_db(-1.5 * (v & 0x3f));
}

static double
sv_loop_gain(const sonicvibes_t *dev)
{
    const uint8_t v = dev->regs[CX_LOOPBACK];

    return ((v & 0x01) && sv_dac_on(dev)) ? sv_db(-1.5 * (v >> 2)) : 0.0;
}

static double
sv_wt_gain(const sonicvibes_t *dev, int ch)
{
    if (!(dev->control & CTRL_WAVETABLE) || !sv_dac_on(dev) || (dev->regs[CX_POWER_DIGIT] & 0x01))
        return 0.0;

    return sv_input_gain(dev, CX_SYNTH + ch);
}

/* The FM: heard while the synthesizer is on FM, which its last access picks. */
static double
sv_fm_gain(const sonicvibes_t *dev, int ch)
{
    if ((dev->control & CTRL_WAVETABLE) || !sv_dac_on(dev) || (dev->regs[CX_POWER_DIGIT] & 0x01))
        return 0.0;

    return sv_input_gain(dev, CX_SYNTH + ch);
}

/* --- Playback ------------------------------------------------------------- */

static double
sv_play_rate(const sonicvibes_t *dev)
{
    const uint32_t r = dev->regs[CX_PCM_RATE_LO] | (dev->regs[CX_PCM_RATE_HI] << 8);

    /* Beige: 1 kHz at the least, for a source that can be made. */
    return (r < 1366) ? 1000.0 : ((48000.0 * r) / 65536.0);
}

static int
sv_playing(const sonicvibes_t *dev)
{
    return (dev->control & CTRL_ENHANCED) && ((dev->regs[CX_ENABLE] & (EN_PLAY | EN_PAUSE)) == EN_PLAY);
}

static void
sv_play_update(sonicvibes_t *dev)
{
    const int clk = SOUND_CLOCK(dev->pcm_clock, sound_pos_global);

    for (; dev->pcm_pos < clk; dev->pcm_pos++) {
        dev->pcm_buffer[dev->pcm_pos * 2]     = dev->play_l;
        dev->pcm_buffer[dev->pcm_pos * 2 + 1] = dev->play_r;
    }
}

static uint8_t
sv_play_byte(sonicvibes_t *dev)
{
    const uint8_t val = mem_readb_phys(sv_dma_addr(dev, &dev->dma_a));

    sv_dma_advance(dev, &dev->dma_a, 1);
    sv_dma_count(dev, &dev->dma_a, IRQ_DMA_A);

    return val;
}

static int16_t
sv_play_sample(sonicvibes_t *dev)
{
    const uint8_t lo = sv_play_byte(dev);

    if (dev->regs[CX_FORMAT] & 0x02)
        return (int16_t) (lo | (sv_play_byte(dev) << 8));

    return (int16_t) ((lo ^ 0x80) << 8);
}

static void
sv_play_timer(void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    sv_play_update(dev);

    if (!sv_playing(dev)) {
        dev->play_l = dev->play_r = 0;
        return;
    }

    /* Off the source's own ticks after a start or a rate change, or the two
       would change order at every one. */
    if (dev->play_rephase) {
        dev->play_rephase = 0;
        timer_advance_u64(&dev->play_timer, sound_source_phase_delay(dev->src_pcm, &dev->play_timer, dev->play_latch));
    } else
        timer_advance_u64(&dev->play_timer, dev->play_latch);

    if ((dev->index & INDEX_TRD) || !sv_dma_ready(dev, &dev->dma_a, 0)) {
        dev->play_l = dev->play_r = 0;
        return;
    }

    dev->play_l = sv_play_sample(dev);
    dev->play_r = (dev->regs[CX_FORMAT] & 0x01) ? sv_play_sample(dev) : dev->play_l;
}

static void
sv_play_set_rate(sonicvibes_t *dev)
{
    const double rate = sv_play_rate(dev);

    sv_play_update(dev);
    dev->play_latch   = (uint64_t) ((double) TIMER_USEC * (1000000.0 / rate));
    dev->play_rephase = 1;
    sound_source_set_rate(dev->src_pcm, rate);
}

/* --- Recording ------------------------------------------------------------ */

static double
sv_rec_rate(const sonicvibes_t *dev)
{
    double rate;

    if (dev->regs[CX_ADC_CLOCK] & 0x10)
        rate = 48000.0 / ((dev->regs[CX_ADC_ALT] >> 4) + 1);
    else
        rate = sv_pll(dev, CX_ADC_PLL_M) / 512.0;

    if (rate < 1000.0)
        return 1000.0;
    return (rate > 96000.0) ? 96000.0 : rate;
}

/* The ADC runs for recording and for the loopback. */
static int
sv_adc_on(const sonicvibes_t *dev)
{
    return (dev->control & CTRL_ENHANCED) && !(dev->regs[CX_POWER_ANALOG] & 0x08) &&
           ((dev->regs[CX_ENABLE] & EN_RECORD) || (dev->regs[CX_LOOPBACK] & 0x01));
}

static void
sv_in_flush(sonicvibes_t *dev)
{
    dev->in_wr = dev->in_rd = 0;
    dev->in_frac            = 0.0;
    dev->in_primed          = 0;
}

/* One frame of the inputs at the ADC's rate. */
static void
sv_in_frame(sonicvibes_t *dev, double rate, double *in)
{
    const uint32_t i0    = (dev->in_rd % SV_IN_RING) * SV_IN_CH;
    const uint32_t i1    = ((dev->in_rd + 1) % SV_IN_RING) * SV_IN_CH;
    const uint32_t avail = dev->in_wr - dev->in_rd;

    /* The host's input comes in 20 ms blocks: 40 ms in hand. */
    if (!dev->in_primed && (avail >= (uint32_t) (dev->in_rate / 25)))
        dev->in_primed = 1;
    if (!dev->in_primed || (avail < 2)) {
        dev->in_primed = 0;
        for (int ch = 0; ch < SV_IN_CH; ch++)
            in[ch] = 0.0;
        return;
    }

    for (int ch = 0; ch < SV_IN_CH; ch++)
        in[ch] = dev->in_ring[i0 + ch] + ((dev->in_ring[i1 + ch] - dev->in_ring[i0 + ch]) * dev->in_frac);

    dev->in_frac += (double) dev->in_rate / rate;
    while ((dev->in_frac >= 1.0) && ((dev->in_wr - dev->in_rd) > 1)) {
        dev->in_frac -= 1.0;
        dev->in_rd++;
    }
    if (dev->in_frac >= 1.0)
        dev->in_frac = 0.0;
}

/* What the DAC puts out now: the PCM and the synthesizer, on wavetable (wt) or
   on FM, at their levels. */
static double
sv_dac_out(sonicvibes_t *dev, const double *wt, int ch)
{
    const double fm  = sv_fm_gain(dev, ch);
    double       out = ((ch ? dev->play_r : dev->play_l) * sv_pcm_gain(dev, ch)) + (wt[ch] * sv_wt_gain(dev, ch));

    if (fm > 0.0) {
        const int32_t *buf = dev->sb->opl.update(dev->sb->opl.priv);
        const int      clk = SOUND_CLOCK(sound_source_get_pos_ptr(dev->sb->src_music), 0);

        if ((buf != NULL) && (clk > 0))
            out += buf[(clk - 1) * 2 + ch] * 0.7171630859375 * fm;
    }

    return out;
}

static int16_t
sv_adc_channel(sonicvibes_t *dev, const double *in, const double *wt, int ch)
{
    const uint8_t reg  = dev->regs[CX_ADC + ch];
    const double  mic  = (in[SV_IN_HOST] + in[SV_IN_HOST + 1]) / 2.0;
    const double  line = dev->in_line ? in[SV_IN_LINE + ch] : in[SV_IN_HOST + ch];
    const double  cd   = in[SV_IN_CD + ch];
    double        val  = 0.0;

    switch (reg >> 5) {
        case 1:
            val = cd;
            break;
        case 2:
            val = sv_dac_out(dev, wt, ch);
            break;
        case 4:
            val = line;
            break;
        case 6:
            /* One switch for both channels: the microphone is mono. */
            val = (dev->regs[CX_ADC] & 0x10) ? (mic * 10.0) : mic;
            break;
        case 7:
            val = (sv_dac_out(dev, wt, ch) + (cd * sv_input_gain(dev, CX_CD + ch)) +
                   (line * sv_input_gain(dev, CX_LINE + ch)) +
                   (((dev->regs[CX_MIC] & 0x80) ? 0.0 : sv_db(12.0 - (1.5 * (dev->regs[CX_MIC] & 0x0f)))) * mic)) *
                  sv_master_gain(dev, ch);
            break;
        default: /* AUX1 and AUX2: nothing is cabled to them */
            break;
    }

    val *= sv_db(1.5 * (reg & 0x0f));

    if (val > 32767.0)
        return 32767;
    return (val < -32768.0) ? -32768 : (int16_t) lrint(val);
}

/* Channel C moves words. */
static void
sv_rec_word(sonicvibes_t *dev, uint16_t val)
{
    if ((dev->index & INDEX_TRD) || !sv_dma_ready(dev, &dev->dma_c, 1))
        return;

    mem_writew_phys(sv_dma_addr(dev, &dev->dma_c), val);
    sv_dma_advance(dev, &dev->dma_c, 2);
    sv_dma_count(dev, &dev->dma_c, IRQ_DMA_C);
}

static void
sv_rec_sample(sonicvibes_t *dev, int16_t val)
{
    if (dev->regs[CX_FORMAT] & 0x20) {
        sv_rec_word(dev, (uint16_t) val);
        return;
    }

    const uint8_t b = (uint8_t) ((val >> 8) ^ 0x80);

    if (dev->rec_half)
        sv_rec_word(dev, dev->rec_byte | (b << 8));
    else
        dev->rec_byte = b;
    dev->rec_half ^= 1;
}

static void
sv_rec_timer(void *priv)
{
    sonicvibes_t *dev  = (sonicvibes_t *) priv;
    const double  rate = sv_rec_rate(dev);
    double        in[SV_IN_CH];
    double        wt[2];

    if (!sv_adc_on(dev)) {
        dev->loop_l = dev->loop_r = 0;
        return;
    }

    sv_in_frame(dev, rate, in);
    sv_wt_frame(dev, rate, wt);
    dev->loop_l = sv_adc_channel(dev, in, wt, 0);
    dev->loop_r = sv_adc_channel(dev, in, wt, 1);

    if (dev->regs[CX_ENABLE] & EN_RECORD) {
        sv_rec_sample(dev, dev->loop_l);
        if (dev->regs[CX_FORMAT] & 0x10)
            sv_rec_sample(dev, dev->loop_r);
    }

    timer_advance_u64(&dev->rec_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / rate)));
}

/* --- Start and stop ------------------------------------------------------- */

/* After anything that starts or stops a channel. */
static void
sv_update_channels(sonicvibes_t *dev)
{
    const int play = (dev->control & CTRL_ENHANCED) && (dev->regs[CX_ENABLE] & EN_PLAY);
    const int rec  = (dev->control & CTRL_ENHANCED) && (dev->regs[CX_ENABLE] & EN_RECORD);
    const int adc  = sv_adc_on(dev);

    if (play && !dev->dma_a.running)
        dev->dma_a.irq_left = sv_irq_reload(dev, &dev->dma_a);
    if (rec && !dev->dma_c.running) {
        dev->dma_c.irq_left = sv_irq_reload(dev, &dev->dma_c);
        dev->rec_half       = 0;
    }
    dev->dma_a.running = play;
    dev->dma_c.running = rec;

    if (sv_playing(dev) && !timer_is_enabled(&dev->play_timer)) {
        sv_log("SonicVibes: play %.0f Hz format %02X addr %08X count %06X mode %02X, interrupt every %u bytes\n",
               sv_play_rate(dev), dev->regs[CX_FORMAT], dev->dma_a.base_addr, dev->dma_a.base_count,
               dev->dma_a.mode, sv_irq_reload(dev, &dev->dma_a));
        dev->play_rephase = 1;
        timer_set_delay_u64(&dev->play_timer, dev->play_latch);
    }

    if (adc && !dev->rec_input) {
        sv_log("SonicVibes: ADC %.0f Hz format %02X input %02X addr %08X count %06X mode %02X, interrupt every %u words\n",
               sv_rec_rate(dev), dev->regs[CX_FORMAT], dev->regs[CX_ADC], dev->dma_c.base_addr,
               dev->dma_c.base_count, dev->dma_c.mode, sv_irq_reload(dev, &dev->dma_c));
        sv_in_flush(dev);
        sv_wt_ring_flush(dev);
        sound_in_start_input();
        dev->rec_input = 1;
        timer_set_delay_u64(&dev->rec_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 / sv_rec_rate(dev))));
    } else if (!adc && dev->rec_input) {
        sound_in_stop_input();
        dev->rec_input = 0;
        timer_disable(&dev->rec_timer);
        dev->loop_l = dev->loop_r = 0;
    }
}

/* --- The enhanced registers ----------------------------------------------- */

static void
sv_regs_reset(sonicvibes_t *dev)
{
    static const uint8_t defaults[0x40] = {
        [0x00] = 0xc0, [0x01] = 0xc0, [0x02] = 0x80, [0x03] = 0x80, [0x04] = 0x80, [0x05] = 0x80,
        [0x06] = 0x80, [0x07] = 0x80, [0x08] = 0x88, [0x09] = 0x10, [0x0a] = 0x0f, [0x0b] = 0x0f,
        [0x0c] = 0x80, [0x0d] = 0x80, [0x0e] = 0x07, [0x0f] = 0x07, [0x10] = 0x80, [0x11] = 0x80,
        [0x15] = SV_REVISION, [0x1e] = 0x99, [0x1f] = 0x75, [0x20] = 0xaa, [0x21] = 0xaa,
        [0x23] = 0x40, [0x24] = 0x09, [0x25] = 0x61, [0x26] = 0x0a, [0x27] = 0x21, [0x2a] = 0x05
    };

    memcpy(dev->regs, defaults, sizeof(dev->regs));
    dev->control   = CTRL_INTA | (dev->reverb_ram ? CTRL_REVERB : 0x00); /* a strap */
    dev->irq_mask  = 0x48;
    dev->status    = 0x00;
    dev->irq_latch = 0x00;
    dev->index     = 0x40;
    dev->pcm_set   = 0;
    dev->rec_half  = 0;
    sv_dma_reset(&dev->dma_a);
    sv_dma_reset(&dev->dma_c);
}

static void
sv_chip_reset(sonicvibes_t *dev)
{
    sv_regs_reset(dev);
    sb_ct1345_mixer_reset(dev->sb);
    sv_update_channels(dev);
    sv_play_set_rate(dev);
    if (dev->wt_worker != NULL) {
        timer_disable(&dev->wt_tx);
        dev->wt_count = 0;
        sv_wt_send(dev, WT_RESET, 0);
        sv_wt_update(dev);
    }
    sv_update_irq(dev);
}

static uint8_t
sv_reg_mask(uint8_t index)
{
    static const uint8_t masks[0x40] = {
        [0x00] = 0xff, [0x01] = 0xef, [0x02] = 0x9f, [0x03] = 0x9f, [0x04] = 0x9f, [0x05] = 0x9f,
        [0x06] = 0x9f, [0x07] = 0x9f, [0x08] = 0x8f, [0x09] = 0x1e, [0x0a] = 0x9f, [0x0b] = 0x9f,
        [0x0c] = 0x9f, [0x0d] = 0x9f, [0x0e] = 0x9f, [0x0f] = 0x9f, [0x10] = 0xbf, [0x11] = 0xbf,
        [0x12] = 0x33, [0x13] = 0x07, [0x16] = 0xfd, [0x18] = 0xff, [0x19] = 0xff, [0x1c] = 0xff,
        [0x1d] = 0xff, [0x1e] = 0xff, [0x1f] = 0xff, [0x20] = 0xff, [0x21] = 0xff, [0x22] = 0x10,
        [0x23] = 0xf0, [0x24] = 0xff, [0x25] = 0xff, [0x26] = 0xff, [0x27] = 0xff, [0x2a] = 0xc7,
        [0x2b] = 0x7f, [0x2c] = 0x87, [0x2d] = 0x07, [0x2e] = 0x03, [0x30] = 0xf9, [0x31] = 0x0f
    };

    return masks[index];
}

static void
sv_reg_write(sonicvibes_t *dev, uint8_t index, uint8_t val)
{
    const uint8_t mask = sv_reg_mask(index);

    if (!mask)
        return;

    /* The format takes a new value only under the mode change bit. */
    if ((index == CX_FORMAT) && !(dev->index & INDEX_MCE))
        return;

    if ((index == CX_PCM) || (index == (CX_PCM + 1)))
        dev->pcm_set = 1;

    dev->regs[index] = val & mask;

    switch (index) {
        case CX_ENABLE:
        case CX_LOOPBACK:
        case CX_POWER_ANALOG:
            sv_update_channels(dev);
            break;

        case CX_PCM_RATE_LO:
        case CX_PCM_RATE_HI:
            sv_play_set_rate(dev);
            break;

        case CX_SYN_RATE_LO:
        case CX_SYN_RATE_HI:
        case CX_SYN_PLL_M:
        case CX_SYN_PLL_N:
            sv_wt_update(dev);
            break;

        /* Beige: inferred. S3's drivers write this last, with the output muted,
           after they have loaded the samples, and the NT one then does nothing
           else that could start the synthesizer again. */
        case CX_WAVE_SOURCE:
            dev->wt_on = 0;
            sv_wt_update(dev);
            break;

        /* A stopped counter takes its value at once. */
        case CX_COUNT_A_HI:
        case CX_COUNT_A_LO:
            if (!dev->dma_a.running)
                dev->dma_a.irq_left = sv_irq_reload(dev, &dev->dma_a);
            break;
        case CX_COUNT_C_HI:
        case CX_COUNT_C_LO:
            if (!dev->dma_c.running)
                dev->dma_c.irq_left = sv_irq_reload(dev, &dev->dma_c);
            break;

        default:
            break;
    }
}

static uint8_t
sv_enh_read(uint16_t addr, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;
    uint8_t       ret = 0x00;

    switch (addr & 0x0f) {
        case CM_CONTROL:
            ret = dev->control;
            break;
        case CM_IRQMASK:
            ret = dev->irq_mask;
            break;
        case CM_STATUS:
            ret            = dev->status;
            dev->status    = 0x00;
            dev->irq_latch = 0x00;
            sv_update_irq(dev);
            break;
        case CM_INDEX:
            ret = dev->index;
            break;
        case CM_DATA:
            ret = dev->regs[dev->index & 0x3f];
            if ((dev->index & 0x3f) == CX_BUTTONS)
                dev->regs[CX_BUTTONS] = 0x00;
            break;
        default:
            break;
    }

    return ret;
}

static void
sv_enh_write(uint16_t addr, uint8_t val, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    switch (addr & 0x0f) {
        case CM_CONTROL:
            sv_log("SonicVibes: control %02X -> %02X\n", dev->control, val);
            if (val & CTRL_RESET) {
                sv_chip_reset(dev);
                break;
            }
            dev->control = val & 0x2f;
            sv_update_channels(dev);
            sv_wt_update(dev);
            sv_update_irq(dev);
            break;
        case CM_IRQMASK:
            sv_log("SonicVibes: interrupt mask %02X\n", val);
            dev->irq_mask = val;
            sv_update_irq(dev);
            break;
        case CM_INDEX:
            dev->index = val;
            break;
        case CM_DATA:
            if (dev->regs[dev->index & 0x3f] != val)
                sv_log("SonicVibes: [W] %02X = %02X\n", dev->index, val);
            sv_reg_write(dev, dev->index & 0x3f, val);
            break;
        default:
            break;
    }
}

/* --- Sound Blaster Pro and FM --------------------------------------------- */

/* The mixer the games see sets the levels of the chip's own, for the inputs
   the two have in common (its "line" is AUX1 here). The steps are the Sound
   Blaster Pro's in the chip's 1.5 dB units; level 4 is the 7 the master comes
   up with. */
static void
sv_sb_mixer_map(sonicvibes_t *dev, uint8_t index, uint8_t val)
{
    static const uint8_t steps[8] = { 31, 16, 13, 11, 7, 5, 3, 0 };
    static const uint8_t mics[4]  = { 15, 12, 10, 8 };
    const uint8_t        l        = steps[(val >> 5) & 7];
    const uint8_t        r        = steps[(val >> 1) & 7];
    int                  reg;
    int                  gain = 8; /* 0 dB in the inputs' scale */

    switch (index) {
        case 0x02: /* the older mixer's names for the same */
        case 0x22:
            reg  = CX_MASTER;
            gain = 0;
            break;
        case 0x04:
            reg          = CX_PCM;
            gain         = 0;
            dev->pcm_set = 1;
            break;
        case 0x06:
        case 0x26:
            reg = CX_SYNTH;
            break;
        case 0x08:
        case 0x28:
            reg = CX_CD;
            break;
        case 0x2e:
            reg = CX_AUX1;
            break;
        case 0x0a:
            dev->regs[CX_MIC] = mics[(val >> 1) & 3];
            return;
        default:
            return;
    }

    if (index < 0x10 && index != 0x04) {
        dev->regs[reg] = dev->regs[reg + 1] = MIN(r + gain, 31);
        return;
    }
    dev->regs[reg]     = MIN(l + gain, 31);
    dev->regs[reg + 1] = MIN(r + gain, 31);
}

static uint8_t
sv_sb_mixer_read(uint16_t addr, void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;
    uint8_t             ret = sb_ct1345_mixer_read(addr, dev->sb);

    if (addr & 1) {
        switch (dev->sb->mixer_sbpro.index) {
            case 0x04:
            case 0x0a:
            case 0x0c:
            case 0x0e:
            case 0x22:
            case 0x26:
            case 0x28:
            case 0x2e:
                ret |= 0x11; /* unused bits */
                break;
            default:
                break;
        }
    }

    return ret;
}

static void
sv_sb_mixer_write(uint16_t addr, uint8_t val, void *priv)
{
    sonicvibes_t *dev   = (sonicvibes_t *) priv;
    const uint8_t index = dev->sb->mixer_sbpro.index;

    sb_ct1345_mixer_write(addr, val, dev->sb);

    if (!(addr & 1))
        return;

    if (index == 0x00) {
        static const uint8_t reset[6][2] = {
            { 0x04, 0x99 }, { 0x22, 0x99 }, { 0x26, 0x99 }, { 0x28, 0x11 }, { 0x2e, 0x11 }, { 0x0a, 0x11 }
        };

        for (int i = 0; i < 6; i++)
            sv_sb_mixer_map(dev, reset[i][0], reset[i][1]);
    } else
        sv_sb_mixer_map(dev, index, val);
}

/* The synthesizer is FM from the last FM access on, wavetable from the last
   MIDI one. */
static uint8_t
sv_fm_read(uint16_t addr, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    return dev->sb->opl.read(addr, dev->sb->opl.priv);
}

static void
sv_fm_write(uint16_t addr, uint8_t val, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (dev->control & CTRL_WAVETABLE) {
        dev->control &= ~CTRL_WAVETABLE;
        sv_wt_update(dev);
    }
    dev->sb->opl.write(addr, val, dev->sb->opl.priv);
}

static void
sv_midi_write(UNUSED(uint16_t addr), UNUSED(uint8_t val), void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    /* The UART's own handler, on the same ports, has the byte. */
    if (!(dev->control & CTRL_WAVETABLE)) {
        dev->control |= CTRL_WAVETABLE;
        sv_wt_update(dev);
    }
}

/* The DSP's data goes through channel A: programmed at its own registers, or
   through the 8237 channel the chipset sends there. A board without
   distributed DMA leaves the DSP waiting on the real card; the default option
   takes 8237 channel 1 there, so that DOS programs work on any board. */
static int
sv_sb_isa_channel(const sonicvibes_t *dev)
{
    const int ch = sv_isa_channel(dev);

    if (ch >= 0)
        return ch;

    return (dev->sb_dma_path == SV_SB_DMA_ALWAYS) ? dev->sb->dsp.sb_8_dmanum : -1;
}

static int
sv_sb_dma_own(const sonicvibes_t *dev)
{
    return dev->dma_a.own && sv_dma_enabled(dev, &dev->dma_a);
}

static int
sv_sb_dma_readb(void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (dev->control & CTRL_ENHANCED)
        return DMA_NODATA;

    if (sv_sb_dma_own(dev)) {
        uint8_t val;

        if (!sv_dma_ready(dev, &dev->dma_a, 0))
            return DMA_NODATA;
        val = mem_readb_phys(sv_dma_addr(dev, &dev->dma_a));
        sv_dma_advance(dev, &dev->dma_a, 1);
        return val;
    }

    const int ch = sv_sb_isa_channel(dev);

    return (ch < 0) ? DMA_NODATA : dma_channel_read(ch);
}

static int
sv_sb_dma_writeb(void *priv, uint8_t val)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (dev->control & CTRL_ENHANCED)
        return 1;

    if (!dev->sb_input) {
        sound_in_start_input();
        dev->sb_input = 1;
    }

    if (sv_sb_dma_own(dev)) {
        if (!sv_dma_ready(dev, &dev->dma_a, 1))
            return 1;
        mem_writeb_phys(sv_dma_addr(dev, &dev->dma_a), val);
        sv_dma_advance(dev, &dev->dma_a, 1);
        return 0;
    }

    const int ch = sv_sb_isa_channel(dev);

    return (ch < 0) ? 1 : (dma_channel_write(ch, val) == DMA_NODATA);
}

/* A Sound Blaster Pro has no 16-bit channel. */
static int
sv_sb_dma_readw(UNUSED(void *priv))
{
    return DMA_NODATA;
}

static int
sv_sb_dma_writew(UNUSED(void *priv), UNUSED(uint16_t val))
{
    return 1;
}

/* --- The sound sources ---------------------------------------------------- */

static void
sv_get_pcm_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    sonicvibes_t *dev  = (sonicvibes_t *) priv;
    const double  loop = sv_loop_gain(dev);

    sv_play_update(dev);

    for (int ch = 0; ch < 2; ch++) {
        const double master = sv_master_gain(dev, ch);
        const double pcm    = sv_pcm_gain(dev, ch) * master;
        const double back   = (ch ? dev->loop_r : dev->loop_l) * loop * master;

        for (int c = ch; c < len * 2; c += 2)
            buffer[c] += (int32_t) ((dev->pcm_buffer[c] * pcm) + back);
    }

    dev->pcm_pos = 0;
}

static void
sv_get_sb_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    sb_dsp_update(&dev->sb->dsp);

    if (!(dev->control & CTRL_ENHANCED)) {
        for (int ch = 0; ch < 2; ch++) {
            const double gain = sv_pcm_gain(dev, ch) * sv_master_gain(dev, ch);

            for (int c = ch; c < len * 2; c += 2)
                buffer[c] += (int32_t) (dev->sb->dsp.buffer[c] * gain);
        }
    }

    dev->sb->dsp.pos = 0;

    if (dev->sb_input && !timer_is_enabled(&dev->sb->dsp.input_timer)) {
        sound_in_stop_input();
        dev->sb_input = 0;
    }
}

static void
sv_get_fm_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;
    const int32_t      *opl = dev->sb->opl.update(dev->sb->opl.priv);

    for (int ch = 0; ch < 2; ch++) {
        const double gain = 0.7171630859375 * sv_fm_gain(dev, ch) * sv_master_gain(dev, ch);

        if (gain > 0.0) {
            for (int c = ch; c < len * 2; c += 2)
                buffer[c] += (int32_t) (opl[c] * gain);
        }
    }

    dev->sb->opl.reset_buffer(dev->sb->opl.priv);
}

static void
sv_get_wt_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;
    const char   *error;
    uint16_t      pc;

    snd_worker_sync(dev->wt_worker, len);
    if (dev->rec_input)
        sv_wt_collect(dev, len);
    dev->wt_ring_from = 0;

    for (int ch = 0; ch < 2; ch++) {
        const double gain = sv_wt_gain(dev, ch) * sv_master_gain(dev, ch);

        if (gain > 0.0) {
            for (int c = ch; c < len * 2; c += 2)
                buffer[c] += (int32_t) (dev->wt.buffer[c] * gain);
        }
    }

    error = svs_error(dev->wt.synth, &pc);
    if ((error != NULL) && !dev->wt_failed)
        pclog("SonicVibes: the synthesizer stopped at %04X: %s\n", pc, error);
    dev->wt_failed = (error != NULL);

    snd_worker_reset(dev->wt_worker);
}

static void
sv_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;

    *buffer *= sv_input_gain(dev, CX_CD + channel) * sv_master_gain(dev, channel);
}

static void
sv_filter_line_in(int channel, double *buffer, void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;

    *buffer *= sv_input_gain(dev, CX_LINE + channel) * sv_master_gain(dev, channel);
}

static void
sv_put_buffer(int16_t *buffer, int len, void *priv)
{
    sonicvibes_t  *dev      = (sonicvibes_t *) priv;
    const int      cap_rate = sound_backend_input_get_rate();
    const int16_t *line     = sound_in_get_ain(SOUND_AIN_LINE);
    const int16_t *cd       = sound_in_get_ain(SOUND_AIN_CD);
    uint32_t       keep;

    if (dev->sb_input)
        sb_put_buffer_sbpro(buffer, len, dev->sb);

    if (!dev->rec_input)
        return;

    dev->in_rate = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    dev->in_line = (line != NULL);

    for (int c = 0; c < len; c++) {
        int16_t *f = &dev->in_ring[(dev->in_wr % SV_IN_RING) * SV_IN_CH];

        for (int ch = 0; ch < 2; ch++) {
            f[SV_IN_HOST + ch] = buffer[c * 2 + ch];
            f[SV_IN_LINE + ch] = line ? line[c * 2 + ch] : 0;
            f[SV_IN_CD + ch]   = cd ? cd[c * 2 + ch] : 0;
        }
        dev->in_wr++;
    }

    /* Never more than a quarter second behind. */
    keep = MIN((uint32_t) (dev->in_rate / 4), SV_IN_RING / 2);
    if ((dev->in_wr - dev->in_rd) > keep) {
        dev->in_rd   = dev->in_wr - (keep / 2);
        dev->in_frac = 0.0;
    }
}

/* --- PCI ------------------------------------------------------------------ */

static uint16_t
sv_bar(const sonicvibes_t *dev, int reg, uint16_t mask)
{
    /* Beige: the ranges have 32 address bits; a PC has 16. */
    if (dev->pci_regs[reg + 2] || dev->pci_regs[reg + 3])
        return 0;

    return (dev->pci_regs[reg] | (dev->pci_regs[reg + 1] << 8)) & mask;
}

/* Every access is a cycle on the PCI bus. S3's MIDI driver counts on it: it
   asks 1,800 times whether the transmitter has room and then drops the byte,
   which has to last longer than a byte on the wire (320 us). */
static uint8_t
sv_bus_read(UNUSED(uint16_t addr), UNUSED(void *priv))
{
    cycles -= pci_nonburst_time + pci_burst_time;

    return 0xff;
}

static void
sv_bus_write(UNUSED(uint16_t addr), UNUSED(uint8_t val), UNUSED(void *priv))
{
    cycles -= pci_nonburst_time;
}

static void
sv_bus_wait(sonicvibes_t *dev, int set, uint16_t base, int size)
{
    if (!base)
        return;

    if (set)
        io_sethandler(base, size, sv_bus_read, NULL, NULL, sv_bus_write, NULL, NULL, dev);
    else
        io_removehandler(base, size, sv_bus_read, NULL, NULL, sv_bus_write, NULL, NULL, dev);
}

static void
sv_bus_waits(sonicvibes_t *dev, int set)
{
    sv_bus_wait(dev, set, dev->sb_base, 16);
    sv_bus_wait(dev, set, dev->enh_base, 16);
    sv_bus_wait(dev, set, dev->fm_base, 4);
    sv_bus_wait(dev, set, dev->midi_base, 2);
    sv_bus_wait(dev, set, dev->joy_base, 8);
    sv_bus_wait(dev, set, dev->dma_a.io_base, 16);
    sv_bus_wait(dev, set, dev->dma_c.io_base, 16);
}

static void
sv_unmap(sonicvibes_t *dev)
{
    sv_dma_t *dmas[2] = { &dev->dma_a, &dev->dma_c };

    sv_bus_waits(dev, 0);

    if (dev->sb_base) {
        sb_dsp_setaddr(&dev->sb->dsp, 0);
        io_removehandler(dev->sb_base, 4, sv_fm_read, NULL, NULL, sv_fm_write, NULL, NULL, dev);
        io_removehandler(dev->sb_base + 8, 2, sv_fm_read, NULL, NULL, sv_fm_write, NULL, NULL, dev);
        io_removehandler(dev->sb_base + 4, 2, sv_sb_mixer_read, NULL, NULL, sv_sb_mixer_write, NULL, NULL, dev);
        dev->sb_base = 0;
    }
    if (dev->enh_base) {
        io_removehandler(dev->enh_base, 16, sv_enh_read, NULL, NULL, sv_enh_write, NULL, NULL, dev);
        dev->enh_base = 0;
    }
    if (dev->fm_base) {
        io_removehandler(dev->fm_base, 4, sv_fm_read, NULL, NULL, sv_fm_write, NULL, NULL, dev);
        dev->fm_base = 0;
    }
    if (dev->midi_base) {
        mpu401_change_addr(dev->mpu, 0);
        io_removehandler(dev->midi_base, 2, NULL, NULL, NULL, sv_midi_write, NULL, NULL, dev);
        dev->midi_base = 0;
    }
    if (dev->joy_base) {
        gameport_remap(dev->gameport, 0);
        dev->joy_base = 0;
    }
    for (int i = 0; i < 2; i++) {
        if (dmas[i]->io_base) {
            io_removehandler(dmas[i]->io_base, 16, sv_dma_read, NULL, NULL, sv_dma_write, NULL, NULL, dev);
            ddma_claim_slave(dmas[i]->io_base, 0);
            dmas[i]->io_base = 0;
        }
    }
}

static void
sv_remap(sonicvibes_t *dev)
{
    sv_dma_t *dmas[2] = { &dev->dma_a, &dev->dma_c };

    sv_unmap(dev);

    if (!(dev->pci_regs[0x04] & 0x01))
        return;

    if ((dev->sb_base = sv_bar(dev, 0x10, 0xfff0)) != 0) {
        sb_dsp_setaddr(&dev->sb->dsp, dev->sb_base);
        io_sethandler(dev->sb_base, 4, sv_fm_read, NULL, NULL, sv_fm_write, NULL, NULL, dev);
        io_sethandler(dev->sb_base + 8, 2, sv_fm_read, NULL, NULL, sv_fm_write, NULL, NULL, dev);
        io_sethandler(dev->sb_base + 4, 2, sv_sb_mixer_read, NULL, NULL, sv_sb_mixer_write, NULL, NULL, dev);
    }
    if ((dev->enh_base = sv_bar(dev, 0x14, 0xfff0)) != 0)
        io_sethandler(dev->enh_base, 16, sv_enh_read, NULL, NULL, sv_enh_write, NULL, NULL, dev);
    if ((dev->fm_base = sv_bar(dev, 0x18, 0xfffc)) != 0)
        io_sethandler(dev->fm_base, 4, sv_fm_read, NULL, NULL, sv_fm_write, NULL, NULL, dev);
    if ((dev->midi_base = sv_bar(dev, 0x1c, 0xfffc)) != 0) {
        mpu401_change_addr(dev->mpu, dev->midi_base);
        io_sethandler(dev->midi_base, 2, NULL, NULL, NULL, sv_midi_write, NULL, NULL, dev);
    }
    if ((dev->joy_base = sv_bar(dev, 0x20, 0xfff8)) != 0)
        gameport_remap(dev->gameport, dev->joy_base);

    for (int i = 0; i < 2; i++) {
        const int      reg  = i ? 0x48 : 0x40;
        const uint16_t base = sv_bar(dev, reg, 0xfff0);

        if ((dev->pci_regs[reg] & 0x01) && base) {
            dmas[i]->io_base = base;
            io_sethandler(base, 16, sv_dma_read, NULL, NULL, sv_dma_write, NULL, NULL, dev);
            ddma_claim_slave(base, 1);
        }
    }

    sv_bus_waits(dev, 1);

    sv_log("SonicVibes: SB %04X enhanced %04X FM %04X MIDI %04X joystick %04X DMA %04X %04X\n",
           dev->sb_base, dev->enh_base, dev->fm_base, dev->midi_base, dev->joy_base,
           dev->dma_a.io_base, dev->dma_c.io_base);
}

static uint8_t
sv_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const sonicvibes_t *dev = (sonicvibes_t *) priv;

    return func ? 0xff : dev->pci_regs[addr & 0xff];
}

static void
sv_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    static const uint8_t bar_mask[5] = { 0xf0, 0xf0, 0xfc, 0xfc, 0xf8 };
    sonicvibes_t        *dev         = (sonicvibes_t *) priv;

    if (func)
        return;

    switch (addr) {
        case 0x04:
            val &= 0x45;
            break;
        case 0x0d:
            val &= 0xf8;
            break;
        case 0x10 ... 0x23:
            if (!(addr & 3))
                val = (val & bar_mask[(addr - 0x10) >> 2]) | 0x01;
            break;
        case 0x40:
            val &= 0xf9;
            break;
        case 0x48:
            val &= 0xf1;
            break;
        case 0x62:
            val &= 0x0f;
            break;
        /* The BIOS gives the subsystem IDs. */
        case 0x2c ... 0x2f:
        case 0x3c:
        case 0x41 ... 0x43:
        case 0x49 ... 0x4b:
        case 0x60 ... 0x61:
            break;
        default:
            return;
    }

    if (dev->pci_regs[addr] == val)
        return;
    dev->pci_regs[addr] = val;
    sv_log("SonicVibes: PCI %02X = %02X\n", addr, val);

    if ((addr == 0x04) || ((addr >= 0x10) && (addr <= 0x23)) || ((addr >= 0x40) && (addr <= 0x4b)))
        sv_remap(dev);
    else if ((addr >= 0x60) && (addr <= 0x62))
        sv_wt_update(dev);
}

/* --- The device ----------------------------------------------------------- */

static void
sv_reset(void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    sv_unmap(dev);

    memset(dev->pci_regs, 0x00, sizeof(dev->pci_regs));
    dev->pci_regs[0x00] = 0x33;
    dev->pci_regs[0x01] = 0x53;
    dev->pci_regs[0x02] = 0x00;
    dev->pci_regs[0x03] = 0xca;
    dev->pci_regs[0x06] = 0x40; /* user definable features */
    dev->pci_regs[0x07] = 0x02; /* medium DEVSEL */
    dev->pci_regs[0x08] = SV_REVISION;
    dev->pci_regs[0x0a] = 0x01; /* audio */
    dev->pci_regs[0x0b] = 0x04;
    for (int i = 0x10; i < 0x24; i += 4)
        dev->pci_regs[i] = 0x01;
    dev->pci_regs[0x3d] = PCI_INTA;
    dev->pci_regs[0x52] = 0x01;

    sv_chip_reset(dev);
}

static void *
sv_init(UNUSED(const device_t *info))
{
    sonicvibes_t *dev = calloc(1, sizeof(sonicvibes_t));

    sv_do_log = (getenv("BEIGE_SONICVIBES_LOG") != NULL);

    dev->sb_dma_path = device_get_config_int("sb_dma");
    dev->in_rate     = SOUND_FREQ;

    dev->sb              = calloc(1, sizeof(sb_t));
    dev->sb->opl_enabled = 1;
    dev->sb->creative_mixer = 1; /* the same reset values, 99h and 11h */
    sb_dsp_set_real_opl(&dev->sb->dsp, 1);
    sb_dsp_init(&dev->sb->dsp, SBPRO_DSP_301, SB_SUBTYPE_DEFAULT, dev);
    sb_dsp_setdma8(&dev->sb->dsp, 1);
    sb_dsp_irq_attach(&dev->sb->dsp, sv_sb_irq_update, dev);
    sb_dsp_dma_attach(&dev->sb->dsp, sv_sb_dma_readb, sv_sb_dma_readw, sv_sb_dma_writeb, sv_sb_dma_writew, dev);
    fm_driver_get_cs(FM_YMF262, &dev->sb->opl);

    dev->mpu = calloc(1, sizeof(mpu_t));
    mpu401_init(dev->mpu, 0, -1, M_UART, device_get_config_int("receive_input"));
    mpu401_irq_attach(dev->mpu, sv_midi_irq_update, sv_midi_irq_pending, dev);

    dev->midi_out   = device_get_config_int("midi_out");
    dev->reverb_ram = !!device_get_config_int("reverb_ram");
    dev->wt.synth = sv_wt_load(&dev->wt);
    if (dev->wt.synth != NULL) {
        mpu401_set_tx_cb(dev->mpu, sv_midi_tx, sv_midi_tx_ready, dev);
        if (device_get_config_int("receive_input"))
            midi_in_handler(1, sv_midi_in, sv_midi_in_sysex, sv_midi_in_room, dev);
        dev->src_wt   = sound_source_add(SV_WT_FREQ, SV_WT_FREQ / 50, sv_get_wt_buffer, dev);
        dev->wt_clock = sound_source_get_pos_ptr(dev->src_wt);
        sound_source_set_label(dev->src_wt, "Wavetable");
        dev->wt.rate   = SV_WT_FREQ;
        dev->wt.base   = WT_NO_SAMPLES;
        dev->wt_worker = snd_worker_create(&dev->wt, sv_wt_render, sv_wt_apply);
        timer_add(&dev->wt_tx, sv_wt_tx, dev, 0);
        timer_add(&dev->wt_advance, sv_wt_advance, dev, 0);
        timer_on_auto(&dev->wt_advance, WT_ADVANCE_US);
    }

    dev->gameport = gameport_add(&gameport_pnp_device);

    dev->src_pcm   = sound_source_add_stream(I_NORMAL, sv_get_pcm_buffer, dev);
    dev->pcm_clock = sound_source_get_pos_ptr(dev->src_pcm);
    sound_source_set_label(dev->src_pcm, "PCM");
    dev->sb->src_snd = sound_source_add_stream(I_NORMAL, sv_get_sb_buffer, dev);
    sound_source_set_label(dev->sb->src_snd, "Sound Blaster");
    dev->sb->dsp.clock = sound_source_get_pos_ptr(dev->sb->src_snd);
    dev->sb->src_music = sound_source_add_stream(I_MUSIC, sv_get_fm_buffer, dev);
    if (dev->sb->opl.set_clock != NULL)
        dev->sb->opl.set_clock(dev->sb->opl.priv, sound_source_get_pos_ptr(dev->sb->src_music));
    sound_set_cd_audio_filter(NULL, NULL);
    sound_set_cd_audio_filter(sv_filter_cd_audio, dev);
    sound_set_line_in_filter(NULL, NULL);
    sound_set_line_in_filter(sv_filter_line_in, dev);
    sound_in_add_handler_ex(sv_put_buffer, dev, SOUND_IN_OWN_INPUTS);

    timer_add(&dev->play_timer, sv_play_timer, dev, 0);
    timer_add(&dev->rec_timer, sv_rec_timer, dev, 0);

    pci_add_card(PCI_ADD_NORMAL, sv_pci_read, sv_pci_write, dev, &dev->pci_slot);

    sv_reset(dev);

    return dev;
}

static void
sv_close(void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    if (dev->rec_input)
        sound_in_stop_input();
    if (dev->sb_input)
        sound_in_stop_input();
    sound_in_remove_handler(sv_put_buffer, dev);
    timer_disable(&dev->play_timer);
    timer_disable(&dev->rec_timer);
    /* The game port is a device of its own, closed before this one. */
    dev->joy_base = 0;
    sv_unmap(dev);
    if (dev->wt_worker != NULL) {
        midi_in_handler(0, sv_midi_in, sv_midi_in_sysex, sv_midi_in_room, dev);
        timer_disable(&dev->wt_tx);
        timer_disable(&dev->wt_advance);
        sound_source_remove(dev->src_wt);
        snd_worker_close(dev->wt_worker);
        svs_close(dev->wt.synth);
    }
    sound_source_remove(dev->src_pcm);
    sound_source_remove(dev->sb->src_snd);
    sound_source_remove(dev->sb->src_music);
    sb_dsp_close(&dev->sb->dsp);
    free(dev->mpu);
    free(dev->sb);
    free(dev);
}

static void
sv_speed_changed(void *priv)
{
    sonicvibes_t *dev = (sonicvibes_t *) priv;

    sb_dsp_speed_changed(&dev->sb->dsp);
    sv_play_set_rate(dev);
}

static const device_config_t sonicvibes_config[] = {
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
    {
        .name           = "midi_out",
        .description    = "MIDI output",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = SV_MIDI_AUTO,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "While the card's synthesizer can't play", .value = SV_MIDI_AUTO   },
            { .description = "Always, as wired",                        .value = SV_MIDI_ALWAYS },
            { .description = ""                                                                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "reverb_ram",
        .description    = "Reverb memory (32 KB)",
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
        .default_int    = SV_SB_DMA_ALWAYS,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Works on every board",                       .value = SV_SB_DMA_ALWAYS },
            { .description = "As wired: boards with distributed DMA only", .value = SV_SB_DMA_WIRED  },
            { .description = ""                                                                       }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t sonicvibes_device = {
    .name          = "S3 SonicVibes (86C617)",
    .internal_name = "sonicvibes",
    .flags         = DEVICE_PCI | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = sv_init,
    .close         = sv_close,
    .reset         = sv_reset,
    .available     = NULL,
    .speed_changed = sv_speed_changed,
    .force_redraw  = NULL,
    .config        = sonicvibes_config
};
