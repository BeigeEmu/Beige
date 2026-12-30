/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Brooktree Bt848/848A/849A and Conexant Fusion 878A PCI video
 *          capture chips (Hauppauge WinTV, ATI TV Wonder, PixelView...),
 *          from Brooktree's Bt848/848A/849A data sheet (L848A_A, 1997) and
 *          Conexant's Fusion 878A data sheet (100600B, 1999-12-03).
 *
 *          The picture comes from the video input source (vid_vinput.c:
 *          colour bars or a raw YUYV file), or the chip's own colour bars
 *          (COLOR_CTL bit 6); an untuned RF input delivers snow with
 *          a drifting hum bar, an unconnected Composite/S-Video black, and
 *          retuning or switching inputs disturbs the picture for 18 fields
 *          as it locks in. Each field is cropped and scaled as HDELAY,
 *          HACTIVE, HSCALE, VDELAY, VACTIVE and VSCALE say, given the
 *          brightness, contrast, saturation and hue, converted to the
 *          field's colour format (RGB32/24/16/15, YUY2, BtYUV, Y8, RGB8,
 *          planar 4:2:2 / 4:1:1, raw 8x), byte/word swapped, and put into
 *          the FIFO as lines bounded by the FIFO status codes (FM1/FM3 at
 *          the start, SOL..EOL per line) -- a whole field at a time, at
 *          the end of its active video; VRO/VRE follow a vertical blanking
 *          interval later, as FIELD changes. VBI line capture
 *          gives blank raw lines. Temporal decimation drops fields or
 *          frames.
 *
 *          The DMA controller is the RISC engine of the data sheets: the
 *          program in host memory (WRITE, WRITEC, SKIP, WRITE123,
 *          WRITE1S23, SKIP123, SYNC, JUMP) moves the FIFO's lines into
 *          memory, with the resynchronization rules of the data sheet
 *          (early or late EOL, early or late end of field: FDSR), RISC
 *          status bits and RISCI interrupts, RIPERR on a bad opcode or
 *          SYNC code. It runs as far as the FIFO's data lets it and waits
 *          there for the next field.
 *
 *          The I2C master works in both its software (SCL/SDA) and
 *          hardware modes (the 878A's NOSTART/NOSTOP too); on the bus is
 *          a blank 256-byte 24C02 at A0h, as the boards' ID EEPROM, which
 *          the 878A reads its subsystem IDs from at reset (a TV board fills
 *          it as its maker did). The bare chip has no tuner and no audio
 *          decoder, and nothing on its 24-bit GPIO port (inputs read 0);
 *          the TV boards wire them as below.
 *
 *          The 878A's function 1 is its audio DMA: the A/D path packets
 *          (ALP_LEN bytes per line, AFP_LEN lines per field) arrive at the
 *          rate DA_SDR/DA_ES2 give, carrying on a TV board what its
 *          audio-out carries (mono, A_GAIN/A_G2X applied; every A_SEL input
 *          is taken to carry it) and silence on the bare chip; the digital
 *          audio input has nothing connected and delivers nothing.
 *
 *          The TV boards' audio-out jack (option "tv_audio_out"): the MSP's
 *          loudspeaker output -- tuner sound or its SCART input, the board's
 *          audio-in, which carries the composite/S-Video channel's sound --
 *          with its volume and matrix; on the miro PCTV (no MSP) a 4052 on
 *          GPIO 3:0 (2 tuner, mono; 0 audio-in; 10 mute); on the PCTV Pro
 *          Pinnacle's switch on GPIO 1:0 (1 the MSP, 2 the tuner's mono
 *          sound, 0 audio-in) with GPIO 3 a mute; on the WinTV-PCI GPIO 2
 *          (its 4052's inhibit) mutes; on the PixelView PlayTV Pro a
 *          HEF4052 on GPIO 1:0 (0 the tuner's FM, 1 its TV sound, 2 the
 *          stereo decoder, 3 audio-in) inhibited by GPIO 3; on the boards
 *          from [6] on (ATI, AVerMedia, WinCast, FlyVideo, VHX, PixelView)
 *          a generic GPIO switch from the board table (amask/amux/amute,
 *          aflags: a TDA9850 at B4h, a TEA5757 radio, stereo/SAP pins).
 *          It is a sound
 *          source cabled to the sound card's line input (default: the boards
 *          shipped with a cable to it; the card's line volume and filter) or
 *          CD input, straight to the host, or not connected.
 *
 *          Not emulated: the digital video input (SPI, DVSIF, timing
 *          generator), the PLL (always locked), luma/chroma filters and
 *          combs, error diffusion, the complex FIFO latency behaviour.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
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
#include <beige/i2c.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>
#include <beige/vid_capture.h>
#include <beige/vid_tv.h>
#include <beige/sound.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#define BT_BT848  0
#define BT_BT848A 1
#define BT_BT849A 2
#define BT_878A   3

/* FIFO status codes (Table 9) */
#define ST_PXV 0x0
#define ST_SOL 0x2
#define ST_VRE 0x4
#define ST_FM1 0x6
#define ST_VRO 0xc
#define ST_FM3 0xe

/* RISC opcodes (Table 11) */
#define OP_WRITE     0x1
#define OP_SKIP      0x2
#define OP_WRITEC    0x5
#define OP_JUMP      0x7
#define OP_SYNC      0x8
#define OP_WRITE123  0x9
#define OP_SKIP123   0xa
#define OP_WRITE1S23 0xb

/* INT_STAT */
#define INT_FMTCHG  (1u << 0)
#define INT_VSYNC   (1u << 1)
#define INT_HSYNC   (1u << 2)
#define INT_OFLOW   (1u << 3)
#define INT_HLOCK   (1u << 4)
#define INT_VPRES   (1u << 5)
#define INT_I2CDONE (1u << 8)
#define INT_GPINT   (1u << 9)
#define INT_RISCI   (1u << 11)
#define INT_FBUS    (1u << 12)
#define INT_FTRGT   (1u << 13)
#define INT_FDSR    (1u << 14)
#define INT_PPERR   (1u << 15)
#define INT_RIPERR  (1u << 16)
#define INT_PABORT  (1u << 17)
#define INT_OCERR   (1u << 18)
#define INT_SCERR   (1u << 19)
#define INT_FIELD   (1u << 24)
#define INT_RACK    (1u << 25)
#define INT_RISC_EN (1u << 27)

/* GPIO_DMA_CTL */
#define DMA_FIFO_ENABLE (1u << 0)
#define DMA_RISC_ENABLE (1u << 1)
#define DMA_ACAP_EN     (1u << 4) /* 878A function 1 */

#define BT_QUEUE      4096 /* tokens: a field of lines and its markers, with room */
#define BT_TAP_LEN    32768 /* the audio-out tap: about 0.7 s at 48 kHz */
#define BT_RISC_STEPS 65536

#define BT_EEPROM_ADDR 0x50 /* A0h */

typedef struct bt_tok_t {
    uint8_t  line; /* 1: a line of data; 0: a status marker */
    uint8_t  code; /* the marker's FIFO status code */
    uint16_t len[3];
    uint16_t pos[3];
    uint8_t *buf; /* the line's planes, one after another */
} bt_tok_t;

struct bt848_t;

/* A DMA controller: the video one (function 0) or the 878A's audio one. */
typedef struct bt_risc_t {
    struct bt848_t *dev;
    int             func;

    uint32_t int_stat;
    uint32_t int_mask;
    uint32_t dma_ctl;
    uint32_t start;
    uint32_t pc;
    uint32_t target; /* the target address counter (WRITEC) */
    uint8_t  riscs;
    int      halted;

    int line_open;  /* a line taken by SOL, not yet ended by EOL */
    int line_short; /* the line ran out: instructions skipped up to its EOL */
    int abort_sync; /* the field ended early: instructions skipped up to a SYNC */
    int field_open; /* a field is in the FIFO, without its VRO/VRE yet */

    bt_tok_t q[BT_QUEUE];
    int      qhead;
    int      qcount;
} bt_risc_t;

typedef struct bt848_t {
    int     type;
    uint8_t pci_slot;
    uint8_t irq_state;
    uint8_t pci[2][256];

    mem_mapping_t mmio[2];

    uint8_t  r8[0x40]; /* the decoder/scaler registers, 000h-0FCh */
    uint32_t gpio_out;
    uint32_t gpio_oe;
    uint32_t gpio_inp;
    uint32_t i2c;
    uint8_t  i2c_rw;   /* 878A: the R/W bit kept for NOSTART transactions */
    uint8_t  i2c_addr; /* the slave last addressed */
    int      i2c_ack;
    int      i2c_busy;

    void   *i2c_gpio;
    void   *eeprom;
    uint8_t eeprom_data[256];

    bt_risc_t video;
    bt_risc_t audio;

    vinput_t  *vin;
    int        field;    /* 0 odd, 1 even: the field now being decoded */
    int        blanking; /* in the vertical blanking after the field */
    int        dec_acc;
    int        dec_drop;
    pc_timer_t field_timer;
    pc_timer_t i2c_timer;
    pc_timer_t audio_timer;

    /* 878A audio packetizer */
    uint32_t audio_lens;  /* ALP_LEN, AFP_LEN */
    double   audio_bytes; /* bytes due, fractional */
    uint32_t audio_pkt;   /* lines of the current audio field sent */
    int      audio_running;

    uint8_t bars[720 * 2];
    uint8_t black[720 * 2];
    uint8_t gamma[2][256];

    /* the TV board around the chip (NULL: the bare chip) */
    const struct bt_board_t *board;
    tvtuner_t               *tuner;
    msp34xx_t               *msp;
    tv_chanlist_t           *chans;
    vinput_src_t            *snow;
    int                      plan;
    int                      signal; /* the decoder sees sync */
    tv_chan_t               *tuned;  /* what the source now is */

    /* the board's audio-out (bt_aout_*) */
    int           aout;     /* BT_AOUT_* */
    void         *snd;      /* its sound source */
    void         *ain;      /* Beige: the signal for the sound card's ADC */
    vinput_src_t *asrc;     /* what it plays, activated */
    uint64_t      a_pos;    /* 48 kHz frames: the time asked of asrc */
    double        a_frac;   /* resampling phase */
    int16_t       a_last[2];
    int16_t      *a_buf;
    int           a_buf_len;

    /* what the audio-out carries, mono, for the 878A's audio A/D */
    int16_t  tap[BT_TAP_LEN];
    uint64_t tap_w;    /* samples written */
    int      tap_rate; /* their rate: the sound output's */
    double   adc_pos;  /* the A/D's read position, in tap samples */

    /* Beige: the board's TDA9850 (BTA_TDA9850) */
    uint8_t tda_regs[16];
    uint8_t tda_sub;
    int     tda_sub_pending;
    int     tda_on;
    int     tda_written; /* a register written since reset */
    /* the board's TEA5757 (BTA_TEA5757): the 25-bit shift register */
    uint32_t tea_shift;
    uint32_t tea_reg;  /* the last word written: bits 14:0 the PLL */
    uint32_t tea_out;  /* what a read shifts out */
    uint32_t tea_pins; /* GPIO as last seen */

    /* the picture locking in after a retune or another input */
    const vinput_src_t *lock_src;       /* the source shown last */
    int                 trouble_fields; /* fields left of BT_TROUBLE_FIELDS */
    uint32_t            noise_rng;
    unsigned            snow_bar_y;     /* the hum bar over an empty channel */
} bt848_t;

#define BT_AOUT_NONE 0 /* the audio-out jack has no cable */
#define BT_AOUT_CD   1 /* cabled to the sound card's CD input */
#define BT_AOUT_HOST 2 /* straight to the host's speakers */
#define BT_AOUT_LINE 3 /* cabled to the sound card's line input */

#ifdef ENABLE_BT848_LOG
int bt848_do_log = ENABLE_BT848_LOG;

static void
bt848_log(const char *fmt, ...)
{
    va_list ap;

    if (bt848_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define bt848_log(fmt, ...)
#endif

#define R8(a) dev->r8[((a) >> 2) & 0x3f]

static void bt_risc_run(bt_risc_t *r);
static int  bt_tv_log_on(void);
static int  bt_tea_tuned(const struct bt848_t *dev);
static int  bt_tea_stereo(const struct bt848_t *dev);

static int
bt_is878(const bt848_t *dev)
{
    return dev->type == BT_878A;
}

/* --- Interrupts ---------------------------------------------------------- */

static void
bt_update_irq(bt848_t *dev)
{
    int level = (dev->video.int_stat & dev->video.int_mask & 0x00ffffff) != 0;

    if (bt_is878(dev))
        level |= (dev->audio.int_stat & dev->audio.int_mask & 0x00ffffff) != 0;

    if (level)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

/* --- The FIFO: lines and status markers --------------------------------- */

static bt_tok_t *
bt_q_head(bt_risc_t *r)
{
    return r->qcount ? &r->q[r->qhead] : NULL;
}

static void
bt_q_pop(bt_risc_t *r)
{
    bt_tok_t *t = bt_q_head(r);

    if (!t)
        return;
    free(t->buf);
    t->buf   = NULL;
    r->qhead = (r->qhead + 1) % BT_QUEUE;
    r->qcount--;
}

static void
bt_q_flush(bt_risc_t *r)
{
    while (r->qcount)
        bt_q_pop(r);
    r->line_open  = 0;
    r->line_short = 0;
    r->field_open = 0;
}

static void
bt_q_mark(bt_risc_t *r, uint8_t code)
{
    bt_tok_t *t;

    if (r->qcount >= BT_QUEUE)
        return;
    t       = &r->q[(r->qhead + r->qcount) % BT_QUEUE];
    t->line = 0;
    t->code = code;
    t->buf  = NULL;
    r->qcount++;
}

/* Queues a line of up to three planes; returns its buffer to fill, NULL if
   the FIFO overflowed. */
static uint8_t *
bt_q_line(bt_risc_t *r, int len0, int len1, int len2)
{
    bt_tok_t *t;

    if (r->qcount >= BT_QUEUE)
        return NULL;
    t         = &r->q[(r->qhead + r->qcount) % BT_QUEUE];
    t->line   = 1;
    t->code   = ST_PXV;
    t->len[0] = len0;
    t->len[1] = len1;
    t->len[2] = len2;
    t->pos[0] = t->pos[1] = t->pos[2] = 0;
    t->buf    = calloc(1, len0 + len1 + len2 + 4);
    r->qcount++;
    return t->buf;
}

static int
bt_tok_left(const bt_tok_t *t)
{
    return (t->len[0] - t->pos[0]) + (t->len[1] - t->pos[1]) + (t->len[2] - t->pos[2]);
}

/* --- The RISC engine ------------------------------------------------------ */

static int
bt_risc_active(bt_risc_t *r)
{
    const bt848_t *dev = r->dev;

    return (r->dma_ctl & DMA_RISC_ENABLE) && !r->halted && (dev->pci[r->func][0x04] & 0x04);
}

/* What the FIFO now holds goes to the program, or is lost. */
static void
bt_risc_feed(bt_risc_t *r)
{
    if (bt_risc_active(r))
        bt_risc_run(r);
    else
        bt_q_flush(r);
}

static void
bt_risc_status(bt_risc_t *r, uint32_t ins)
{
    const uint8_t rst = (ins >> 20) & 0x0f;
    const uint8_t set = (ins >> 16) & 0x0f;

    /* Beige: a bit both reset and set counts instead: RISCS goes up by one.
       Brooktree's own WDM driver (BT848.SYS, BtPisces::AssignIntNumbers and
       GetPassed) numbers its interrupting programs this way -- the first one
       resets all four bits (reset Fh, set 0), every later one has reset Fh and
       set Fh -- and takes RISCS minus the last value it saw, modulo the number
       of programs, as the programs that have run since. With "set wins" RISCS
       went 0, Fh, 0... and the driver saw no program finish: it never queued a
       buffer (AVerTV Stereo, AMCap: a black window). [I: the data sheets only
       say "Reset/Set RISC_STATUS"] */
    if (rst & set)
        r->riscs = ((r->riscs & ~(rst & ~set)) + 1) & 0x0f;
    else
        r->riscs = (r->riscs & ~rst) | set;
    if (ins & (1u << 24))
        r->int_stat |= INT_RISCI;
}

/* Moves up to count bytes of plane p of the line to addr (or drops them);
   returns 1 if the line had fewer. */
static int
bt_risc_xfer(bt_tok_t *t, int p, uint32_t count, uint32_t addr, int write)
{
    const uint32_t avail = t->len[p] - t->pos[p];
    const uint32_t n     = (count < avail) ? count : avail;
    uint32_t       off   = t->pos[p];

    for (int i = 0; i < p; i++)
        off += t->len[i];
    if (write && n)
        dma_bm_write(addr, t->buf + off, n, 4);
    t->pos[p] += n;

    return count > avail;
}

static int
bt_op_dwords(int op)
{
    switch (op) {
        case OP_WRITE:
        case OP_JUMP:
        case OP_SYNC:
        case OP_SKIP123:
            return 2;
        case OP_WRITE123:
            return 5;
        case OP_WRITE1S23:
            return 3;
        case OP_WRITEC:
        case OP_SKIP:
            return 1;
        default:
            return 1;
    }
}

static void
bt_risc_error(bt_risc_t *r)
{
    bt848_log("Bt848: RISC %i: bad instruction at %08X\n", r->func, r->pc);
    r->int_stat |= INT_RIPERR;
    r->halted = 1;
}

static void
bt_risc_run(bt_risc_t *r)
{
    uint32_t ins[5];

    for (int steps = 0; steps < BT_RISC_STEPS; steps++) {
        bt_tok_t *t;
        int       op;
        int       n;

        ins[0] = mem_readl_phys(r->pc);
        op     = ins[0] >> 28;
        n      = bt_op_dwords(op);
        for (int i = 1; i < n; i++)
            ins[i] = mem_readl_phys(r->pc + (i << 2));
        bt848_log("Bt848: RISC %i %08X: %08X %08X %08X (q %i, line %i)\n", r->func, r->pc, ins[0], (n > 1) ? ins[1] : 0,
                  (n > 2) ? ins[2] : 0, r->qcount, r->line_open);
        if (bt_tv_log_on() >= 4) {
            /* BEIGE_TV_LOG=4: 600 instructions once the program first writes into PCI space */
            static int trace_left = -1;

            static uint32_t trace_pc = 0xffffffff;

            if (trace_pc == 0xffffffff) {
                const char *e = getenv("BEIGE_TV_TRACE_PC"); /* start at this PC instead */

                trace_pc = e ? strtoul(e, NULL, 16) : 0;
            }
            static int seen_pci = 0;

            if ((op == OP_WRITE) && (ins[1] >= 0x10000000))
                seen_pci = 1;
            if ((trace_left < 0) && (trace_pc ? (r->pc == trace_pc) : seen_pci))
                trace_left = 1500;
            if (trace_left > 0) {
                const bt_tok_t *h = bt_q_head(r);

                trace_left--;
                pclog("Bt848: RISC %i %08X: %08X %08X %08X (q %i, head %s %X)\n", r->func, r->pc, ins[0],
                      (n > 1) ? ins[1] : 0, (n > 2) ? ins[2] : 0, r->qcount,
                      h ? (h->line ? "line" : "code") : "-", h ? (h->line ? h->len[0] : h->code) : 0);
            }
        }

        switch (op) {
            case OP_JUMP:
                bt_risc_status(r, ins[0]);
                r->pc = ins[1] & ~3;
                continue;

            case OP_SYNC: {
                const uint8_t status = ins[0] & 0x0f;
                const int     resync = (ins[0] >> 15) & 1;

                if ((status != ST_FM1) && (status != ST_FM3) && (status != ST_VRE) && (status != ST_VRO)) {
                    bt_risc_error(r);
                    return;
                }
                r->abort_sync = 0;
                if (r->line_open) {
                    bt_q_pop(r);
                    r->line_open  = 0;
                    r->line_short = 0;
                    if (!resync)
                        r->int_stat |= INT_FDSR;
                }
                /* everything up to the code it waits for is skipped */
                for (;;) {
                    t = bt_q_head(r);
                    if (!t)
                        return;
                    if (!t->line && (t->code == status))
                        break;
                    /* a mode code between fields is no loss */
                    if (!resync && (t->line || ((t->code != ST_FM1) && (t->code != ST_FM3))))
                        r->int_stat |= INT_FDSR;
                    bt_q_pop(r);
                }
                bt_q_pop(r);
                bt_risc_status(r, ins[0]);
                r->pc += 8;
                continue;
            }

            case OP_WRITE:
            case OP_WRITEC:
            case OP_SKIP:
            case OP_WRITE123:
            case OP_WRITE1S23:
            case OP_SKIP123: {
                const int      sol = (ins[0] >> 27) & 1;
                const int      eol = (ins[0] >> 26) & 1;
                const uint32_t c1  = ins[0] & 0xfff;
                const uint32_t c2  = ins[1] & 0xfff;
                const uint32_t c3  = (ins[1] >> 16) & 0xfff;
                int            shrt = 0;

                if (r->abort_sync) {
                    r->pc += n << 2;
                    continue;
                }
                if (sol || !r->line_open) {
                    if (r->line_open) {
                        bt_q_pop(r);
                        r->line_open = 0;
                        r->int_stat |= INT_FDSR;
                    }
                    r->line_short = 0;
                    /* mode codes between lines (VBI, then the picture) */
                    while ((t = bt_q_head(r)) && !t->line && ((t->code == ST_FM1) || (t->code == ST_FM3)))
                        bt_q_pop(r);
                    if (!t)
                        return; /* waits for the data */
                    if (!t->line) {
                        /* the field ended before the program: on to its SYNC */
                        r->int_stat |= INT_FDSR;
                        r->abort_sync = 1;
                        r->pc += n << 2;
                        continue;
                    }
                    r->line_open = 1;
                    if (!sol)
                        r->int_stat |= INT_FDSR;
                }
                t = bt_q_head(r);
                if (r->line_short) {
                    if (eol) {
                        bt_q_pop(r);
                        r->line_open  = 0;
                        r->line_short = 0;
                    }
                    r->pc += n << 2;
                    continue;
                }

                if (bt_tv_log_on() >= 3) {
                    /* BEIGE_TV_LOG=3: the first 2000 data instructions' targets */
                    static int logged = 0;

                    if (((op != OP_WRITE) || (ins[1] >= 0x10000000)) && (logged++ < 2000))
                        pclog("Bt848: RISC %i op %X %08X %08X%s%s line %u/%u\n", r->func, op, ins[0], ins[1],
                              sol ? " SOL" : "", eol ? " EOL" : "", t ? t->pos[0] : 0, t ? t->len[0] : 0);
                }
                switch (op) {
                    case OP_WRITE:
                        shrt |= bt_risc_xfer(t, 0, c1, ins[1], 1);
                        r->target = ins[1] + c1;
                        break;
                    case OP_WRITEC:
                        shrt |= bt_risc_xfer(t, 0, c1, r->target, 1);
                        r->target += c1;
                        break;
                    case OP_SKIP:
                        shrt |= bt_risc_xfer(t, 0, c1, 0, 0);
                        r->target += c1;
                        break;
                    case OP_WRITE123:
                        shrt |= bt_risc_xfer(t, 0, c1, ins[2], 1);
                        shrt |= bt_risc_xfer(t, 1, c2, ins[3], 1);
                        shrt |= bt_risc_xfer(t, 2, c3, ins[4], 1);
                        r->target = ins[2] + c1;
                        break;
                    case OP_WRITE1S23:
                        shrt |= bt_risc_xfer(t, 0, c1, ins[2], 1);
                        shrt |= bt_risc_xfer(t, 1, c2, 0, 0);
                        shrt |= bt_risc_xfer(t, 2, c3, 0, 0);
                        r->target = ins[2] + c1;
                        break;
                    case OP_SKIP123:
                        shrt |= bt_risc_xfer(t, 0, c1, 0, 0);
                        shrt |= bt_risc_xfer(t, 1, c2, 0, 0);
                        shrt |= bt_risc_xfer(t, 2, c3, 0, 0);
                        r->target += c1;
                        break;
                    default:
                        break;
                }
                bt_risc_status(r, ins[0]);

                if (eol) {
                    /* a line longer than the program's is cut */
                    if (shrt || bt_tok_left(t))
                        r->int_stat |= INT_FDSR;
                    bt_q_pop(r);
                    r->line_open = 0;
                } else if (shrt) {
                    r->line_short = 1;
                    r->int_stat |= INT_FDSR;
                }
                r->pc += n << 2;
                continue;
            }

            default:
                bt_risc_error(r);
                return;
        }
    }
}

static void
bt_risc_dma_ctl(bt_risc_t *r, uint32_t val)
{
    const uint32_t old = r->dma_ctl;

    r->dma_ctl = val;
    if (!(val & DMA_FIFO_ENABLE))
        bt_q_flush(r);
    if ((val & DMA_RISC_ENABLE) && !(old & DMA_RISC_ENABLE)) {
        /* the program counter is loaded at the rising edge */
        r->pc         = r->start & ~3;
        r->halted     = 0;
        r->abort_sync = 0;
        bt_q_flush(r);
        bt848_log("Bt848: RISC %i started at %08X\n", r->func, r->pc);
        if (bt_risc_active(r))
            bt_risc_run(r);
    } else if (!(val & DMA_RISC_ENABLE) && (old & DMA_RISC_ENABLE))
        bt_q_flush(r);
}

static uint32_t
bt_risc_int_stat(const bt_risc_t *r)
{
    uint32_t ret = r->int_stat & 0x00ffffff;

    ret |= (uint32_t) r->riscs << 28;
    if ((r->dma_ctl & DMA_RISC_ENABLE) && !r->halted)
        ret |= INT_RISC_EN;

    return ret;
}

/* --- The decoder and scaler ---------------------------------------------- */

static const uint8_t bt_reg_defaults[0x40] = {
    /* 000 */ 0x00, 0x58, 0x00, 0x12, 0x16, 0xe0, 0x78, 0x80,
    /* 020 */ 0x02, 0xac, 0x00, 0x20, 0xd8, 0xfe, 0xb4, 0x00,
    /* 040 */ 0x00, 0xcf, 0x00, 0x60, 0x00, 0x01, 0x00, 0x00,
    /* 060 */ 0x68, 0x5d, 0x82, 0x00, 0x00, 0x00, 0x7f, 0x00,
    /* 080 */ 0x00, 0x00, 0x00, 0x12, 0x16, 0xe0, 0x78, 0x80,
    /* 0A0 */ 0x02, 0xac, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00,
    /* 0C0 */ 0x00, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00,
    /* 0E0 */ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static void
bt_decoder_reset(bt848_t *dev)
{
    memcpy(dev->r8, bt_reg_defaults, sizeof(dev->r8));
    dev->dec_acc  = 0;
    dev->dec_drop = 0;
}

/* The standard the decoder runs: the source's, or as IFORM chooses. */
static int
bt_is_pal(const bt848_t *dev)
{
    const int fmt = R8(0x004) & 0x07;

    if (fmt == 0)
        return dev->vin ? vinput_is_pal(dev->vin) : 0;

    return (fmt == 3) || (fmt == 5) || (fmt == 6) || (fmt == 7);
}

static double
bt_field_period(const bt848_t *dev)
{
    if (dev->vin)
        return vinput_field_period(dev->vin);

    return bt_is_pal(dev) ? 20000.0 : (1001000.0 / 60.0);
}

typedef struct bt_geo_t {
    int hactive;
    int hdelay;
    int hscale;
    int vactive;
    int vdelay;
    int vscale;
    int control;
    int fmt;
} bt_geo_t;

static void
bt_geometry(const bt848_t *dev, int odd, bt_geo_t *g)
{
    const int o    = odd ? 0x80 : 0x00;
    const int crop = R8(0x00c + o);

    g->hactive = R8(0x01c + o) | ((crop & 0x03) << 8);
    g->hdelay  = R8(0x018 + o) | ((crop & 0x0c) << 6);
    g->vactive = R8(0x014 + o) | ((crop & 0x30) << 4);
    /* VDELAY's addresses are the other field's (the data sheets' note) */
    g->vdelay  = R8(0x090 - o) | ((R8(0x08c - o) & 0xc0) << 2);
    g->hscale  = (R8(0x020 + o) << 8) | R8(0x024 + o);
    g->vscale  = ((R8(0x04c + o) & 0x1f) << 8) | R8(0x050 + o);
    g->control = R8(0x02c + o);
    g->fmt     = odd ? (R8(0x0d4) >> 4) : (R8(0x0d4) & 0x0f);
}

static int
bt_fmt_planar(int fmt)
{
    return (fmt == 0x8) || (fmt == 0x9);
}

/* Bytes per line of plane p in format fmt. */
static int
bt_fmt_len(int fmt, int w, int p)
{
    switch (fmt) {
        case 0x0: /* RGB32 */
            return p ? 0 : (w * 4);
        case 0x1: /* RGB24 */
            return p ? 0 : (w * 3);
        case 0x2: /* RGB16 */
        case 0x3: /* RGB15 */
        case 0x4: /* YUY2 */
            return p ? 0 : (w * 2);
        case 0x5: /* BtYUV 4:1:1, 12 bytes per 8 pixels */
            return p ? 0 : ((w * 3) / 2);
        case 0x6: /* Y8 */
        case 0x7: /* RGB8 */
            return p ? 0 : w;
        case 0x8: /* YCrCb 4:2:2 planar */
            return p ? (w / 2) : w;
        case 0x9: /* YCrCb 4:1:1 planar */
            return p ? (w / 4) : w;
        case 0xe: /* raw 8x data */
            return p ? 0 : (w * 2);
        default:
            return p ? 0 : (w * 2);
    }
}

typedef struct bt_pix_t {
    int contrast; /* 216 = 100% */
    int bright;
    int sat_u;    /* 254 = 100% */
    int sat_v;    /* 180 = 100% */
    int hue_cos;  /* 1.14 */
    int hue_sin;
    int full;     /* OFORM RANGE */
    int core;
    int gamma;    /* gamma removal: 0 off, 1 NTSC (2.2), 2 PAL (2.8) */
    int cbsense;
} bt_pix_t;

static inline int
bt_clamp(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* One pixel through the decoder's adjustments: luma in 0-219 steps above
   black (yl), chroma about 0. */
static inline void
bt_adjust(const bt_pix_t *p, int y, int u, int v, int *yl, int *cb, int *cr)
{
    int l = ((y - 16) * p->contrast) / 216 + p->bright;
    int a = u - 128;
    int b = v - 128;

    if ((p->core > 0) && (l < p->core))
        l = 0;
    *yl = l;
    a   = (a * p->sat_u) / 254;
    b   = (b * p->sat_v) / 180;
    *cb = (a * p->hue_cos - b * p->hue_sin) >> 14;
    *cr = (a * p->hue_sin + b * p->hue_cos) >> 14;
}

static inline void
bt_rgb(const bt848_t *dev, const bt_pix_t *p, int yl, int cb, int cr, int *r, int *g, int *b)
{
    const int y = yl * 1192;

    *r = bt_clamp((y + cr * 1634 + 512) >> 10, 0, 255);
    *g = bt_clamp((y - cb * 401 - cr * 833 + 512) >> 10, 0, 255);
    *b = bt_clamp((y + cb * 2065 + 512) >> 10, 0, 255);
    if (p->gamma) {
        *r = dev->gamma[p->gamma - 1][*r];
        *g = dev->gamma[p->gamma - 1][*g];
        *b = dev->gamma[p->gamma - 1][*b];
    }
}

static inline uint8_t
bt_out_y(const bt_pix_t *p, int yl)
{
    return p->full ? bt_clamp((yl * 255) / 219, 0, 255) : bt_clamp(yl + 16, 16, 253);
}

static inline uint8_t
bt_out_c(int c)
{
    return bt_clamp(c + 128, 2, 253);
}

/* Converts one source line (720 YUYV pixels) into the field's format. */
static void
bt_convert_line(bt848_t *dev, const bt_pix_t *p, const int *xmap, int w, int fmt,
                const uint8_t *src, uint8_t *out0, uint8_t *out1, uint8_t *out2)
{
    for (int k = 0; k < w; k++) {
        const int x = xmap[k];
        int       yl;
        int       cb;
        int       cr;
        int       r;
        int       g;
        int       b;
        uint16_t  v16;

        if (x < 0)
            bt_adjust(p, 16, 128, 128, &yl, &cb, &cr);
        else
            bt_adjust(p, src[x * 2], src[(x & ~1) * 2 + 1], src[(x & ~1) * 2 + 3], &yl, &cb, &cr);
        if (p->cbsense) {
            const int t = cb;
            cb          = cr;
            cr          = t;
        }

        switch (fmt) {
            case 0x0:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                out0[k * 4]     = b;
                out0[k * 4 + 1] = g;
                out0[k * 4 + 2] = r;
                out0[k * 4 + 3] = 0;
                break;
            case 0x1:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                out0[k * 3]     = b;
                out0[k * 3 + 1] = g;
                out0[k * 3 + 2] = r;
                break;
            case 0x2:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                v16             = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                out0[k * 2]     = v16 & 0xff;
                out0[k * 2 + 1] = v16 >> 8;
                break;
            case 0x3:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                v16             = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
                out0[k * 2]     = v16 & 0xff;
                out0[k * 2 + 1] = v16 >> 8;
                break;
            case 0x5:
                /* BtYUV: U0 Y0 V0 Y1 U4 Y2 V4 Y3 Y4 Y5 Y6 Y7 */
                {
                    uint8_t  *o = out0 + (k / 8) * 12;
                    const int i = k & 7;

                    if (i < 4)
                        o[i * 2 + 1] = bt_out_y(p, yl);
                    else
                        o[8 + (i - 4)] = bt_out_y(p, yl);
                    if (i == 0) {
                        o[0] = bt_out_c(cb);
                        o[2] = bt_out_c(cr);
                    } else if (i == 4) {
                        o[4] = bt_out_c(cb);
                        o[6] = bt_out_c(cr);
                    }
                }
                break;
            case 0x6:
                out0[k] = bt_out_y(p, yl);
                break;
            case 0x7:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                out0[k] = (r & 0xe0) | ((g >> 3) & 0x1c) | (b >> 6);
                break;
            case 0x8:
                out0[k] = bt_out_y(p, yl);
                if (!(k & 1)) {
                    out1[k >> 1] = bt_out_c(cb);
                    out2[k >> 1] = bt_out_c(cr);
                }
                break;
            case 0x9:
                out0[k] = bt_out_y(p, yl);
                if (!(k & 3)) {
                    out1[k >> 2] = bt_out_c(cb);
                    out2[k >> 2] = bt_out_c(cr);
                }
                break;
            case 0xe:
                /* raw samples, two per pixel: the luma */
                out0[k * 2] = out0[k * 2 + 1] = bt_clamp(yl + 60, 0, 255);
                break;
            case 0x4:
            default:
                out0[k * 2] = bt_out_y(p, yl);
                out0[k * 2 + 1] = bt_out_c((k & 1) ? cr : cb);
                break;
        }
    }
}

static void
bt_swap(uint8_t *buf, int len, int bswap, int wswap)
{
    for (int i = 0; (i + 3) < len; i += 4) {
        uint8_t t;

        if (bswap) {
            t          = buf[i];
            buf[i]     = buf[i + 1];
            buf[i + 1] = t;
            t          = buf[i + 2];
            buf[i + 2] = buf[i + 3];
            buf[i + 3] = t;
        }
        if (wswap) {
            t          = buf[i];
            buf[i]     = buf[i + 2];
            buf[i + 2] = t;
            t          = buf[i + 1];
            buf[i + 1] = buf[i + 3];
            buf[i + 3] = t;
        }
    }
}

/* Decimation (TDEC): is this field dropped? */
static int
bt_decimate(bt848_t *dev, int odd)
{
    const uint8_t tdec = R8(0x008);
    const int     rat  = tdec & 0x3f;
    const int     base = bt_is_pal(dev) ? 50 : 60;

    if (!rat)
        return 0;

    if (tdec & 0x80) {
        /* fields */
        dev->dec_acc += rat;
        if (dev->dec_acc >= base) {
            dev->dec_acc -= base;
            return 1;
        }
        return 0;
    }

    /* frames: decided at the frame's first (odd) field */
    if (odd) {
        dev->dec_acc += rat;
        dev->dec_drop = 0;
        if (dev->dec_acc >= base) {
            dev->dec_acc -= base;
            dev->dec_drop = 1;
        }
    }
    return dev->dec_drop;
}

static uint32_t
bt_noise_rng(bt848_t *dev)
{
    uint32_t x = dev->noise_rng;

    if (!x)
        x = 0x13579bdfu;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    dev->noise_rng = x;
    return x;
}

/* Fields the picture takes to lock in after a retune or an input change. */
#define BT_TROUBLE_FIELDS 18
#define BT_SRC_WIDTH      720 /* pixels of vinput_line() */

/* Lock-in disturbance on a live YUYV line: sync bar, horizontal AFC jitter,
   chroma pull-in, and decaying snow (matching the Voodoo3 TV decoder). */
static void
bt_apply_trouble_line(bt848_t *dev, uint8_t *line, unsigned sev_q8, int sync_band)
{
    const unsigned pairs = BT_SRC_WIDTH / 2u;

    if (sync_band) {
        for (unsigned p = 0; p < pairs; p++) {
            const uint32_t r = bt_noise_rng(dev);

            line[p * 4u + 0] = (uint8_t) (18u + (r & 0x0fu));
            line[p * 4u + 1] = 0x80u;
            line[p * 4u + 2] = (uint8_t) (18u + ((r >> 8) & 0x0fu));
            line[p * 4u + 3] = 0x80u;
        }
        return;
    }

    const unsigned snow_q8    = (sev_q8 * sev_q8) >> 8;
    const unsigned chroma_q8  = (sev_q8 > 100u) ? (256u - ((sev_q8 - 100u) * 256u) / 156u) : 256u;
    const int      max_jitter = (int) ((sev_q8 * 8u) >> 8);
    int            x_shift    = 0;
    uint8_t        orig[BT_SRC_WIDTH * 2];

    if (max_jitter > 0) {
        const uint32_t r = bt_noise_rng(dev);

        x_shift = (int) (r % (unsigned) (max_jitter * 2 + 1)) - max_jitter;
    }
    const uint8_t *base = x_shift ? orig : line;
    if (x_shift)
        memcpy(orig, line, sizeof(orig));

    for (unsigned p = 0; p < pairs; p++) {
        int src_p = (int) p + x_shift;
        if (src_p < 0)
            src_p += (int) pairs;
        else if (src_p >= (int) pairs)
            src_p -= (int) pairs;

        const uint8_t *sp = base + (size_t) src_p * 4u;
        int            y0 = sp[0];
        int            u  = 128 + ((((int) sp[1] - 128) * (int) chroma_q8) >> 8);
        int            y1 = sp[2];
        int            v  = 128 + ((((int) sp[3] - 128) * (int) chroma_q8) >> 8);

        if (snow_q8 > 8u) {
            const uint32_t r = bt_noise_rng(dev);

            if ((r & 0xffu) < snow_q8) {
                const int n0 = 36 + (int) ((r >> 8) & 0xbfu);
                const int n1 = 36 + (int) ((r >> 16) & 0xbfu);

                y0 = ((y0 * (int) (256u - snow_q8)) + (n0 * (int) snow_q8)) >> 8;
                y1 = ((y1 * (int) (256u - snow_q8)) + (n1 * (int) snow_q8)) >> 8;
                u  = ((u * (int) (256u - snow_q8)) + (128 * (int) snow_q8)) >> 8;
                v  = ((v * (int) (256u - snow_q8)) + (128 * (int) snow_q8)) >> 8;
            }
        }

        line[p * 4u + 0] = (uint8_t) y0;
        line[p * 4u + 1] = (uint8_t) u;
        line[p * 4u + 2] = (uint8_t) y1;
        line[p * 4u + 3] = (uint8_t) v;
    }
}

/* The field just decoded goes into the FIFO and to the program. */
static void
bt_capture_field(bt848_t *dev, int odd)
{
    bt_risc_t     *r     = &dev->video;
    const uint8_t  cap   = R8(0x0dc);
    const int      img   = cap & (odd ? 0x02 : 0x01);
    const int      vbi   = cap & (odd ? 0x08 : 0x04);
    const int      pal   = bt_is_pal(dev);
    const uint8_t  cctl  = R8(0x0d8);
    const int      bswap = cctl & (odd ? 0x02 : 0x01);
    const int      wswap = cctl & (odd ? 0x08 : 0x04);
    bt_geo_t       g;
    bt_pix_t       p;
    int           *xmap;
    double         hue;
    int            n_in;
    int            n_out;
    int            sr;
    int            src_lines;

    if (!(r->dma_ctl & DMA_FIFO_ENABLE) || (!img && !vbi))
        return;
    if (bt_decimate(dev, odd))
        return;

    bt_geometry(dev, odd, &g);

    /* VBI line capture: raw samples of the lines before the picture */
    if (vbi) {
        const int pkt   = R8(0x0e0) | ((R8(0x0e4) & 0x01) << 8);
        /* the lines from the one after VRESET up to the first VDELAY counts:
           VDELAY 22h gives 18 (Pinnacle's VBI programs write 18; with 17 the
           picture program met the next field) */
        const int lines = (g.vdelay + 2) >> 1;

        /* 8 x Fsc samples (data sheet: VBI data output interface) from
           VBI_HDELAY CLKx1s after HRESET, the first at 244 samples from 0H
           with VBI_HDELAY 0 (bttv's VBI offset); the first line is line 7
           (625) or 10 (525) of the field, as bttv numbers them. The
           source's teletext or captions (vid_vbi.c), blanking at 3Ch. */
        const double rate = pal ? 35468950.0 : 28636363.0;
        const double t0   = (244.0 + (double) ((R8(0x0e4) >> 2) * 2)) * 1.0e6 / rate;

        bt_q_mark(r, ST_FM1);
        for (int l = 0; (l < lines) && pkt; l++) {
            uint8_t *b = bt_q_line(r, pkt * 4, 0, 0);

            if (b) {
                if (dev->vin)
                    vinput_vbi_raw(dev->vin, 0, (pal ? 7 : 10) + l, b, pkt * 4, rate, t0, 0x3c, 0xc8);
                else
                    memset(b, 0x3c, pkt * 4);
            }
        }
    }

    if (img && g.hactive) {
        const int planar = bt_fmt_planar(g.fmt);
        const int hd_nom = pal ? 186 : 135;
        const int ha_nom = pal ? 922 : 754;
        const int vd_nom = pal ? 0x20 : 0x1a; /* the drivers' usual VDELAY */

        p.contrast = R8(0x030) | ((g.control & 0x04) << 6);
        p.sat_u    = R8(0x034) | ((g.control & 0x02) << 7);
        p.sat_v    = R8(0x038) | ((g.control & 0x01) << 8);
        p.bright   = (int8_t) R8(0x028);
        hue        = -((int8_t) R8(0x03c)) * (90.0 / 128.0) * (M_PI / 180.0);
        p.hue_cos  = (int) (cos(hue) * 16384.0);
        p.hue_sin  = (int) (sin(hue) * 16384.0);
        p.full     = !!(R8(0x048) & 0x80);
        p.core     = (R8(0x048) & 0x60) ? (4 << ((R8(0x048) >> 5) & 3)) : 0;
        p.gamma    = (cctl & 0x10) ? 0 : (pal ? 2 : 1);
        p.cbsense  = !!(g.control & 0x10);
        if ((g.fmt >= 0x4) && (g.fmt != 0x7))
            p.gamma = 0; /* gamma removal is for the RGB formats */

        xmap = malloc(sizeof(int) * g.hactive);
        for (int k = 0; k < g.hactive; k++) {
            const int64_t clk = ((int64_t) (g.hdelay + k) * (4096 + g.hscale)) / 4096;
            const int     x   = (int) (((clk - hd_nom) * 720) / ha_nom);

            xmap[k] = ((x < 0) || (x >= 720)) ? -1 : x;
        }

        /* VACTIVE lines per frame, half of them per field, VSCALE's ratio */
        sr    = (0x2000 - g.vscale) & 0x1fff;
        n_in  = g.vactive >> 1;
        n_out = (n_in * 512 + (512 + sr) - 1) / (512 + sr);
        src_lines = dev->vin ? vinput_field_lines(dev->vin) : (pal ? 288 : 240);

        /* Beige: from 86Box PR 10107, on this driver's own sources */
        const unsigned field_h = (unsigned) src_lines;
        const unsigned rem     = (dev->vin && dev->signal) ? (unsigned) dev->trouble_fields : 0u;
        const unsigned sev_q8  = (rem * 256u) / BT_TROUBLE_FIELDS;
        const unsigned roll_y  = (sev_q8 > 24u) ? ((field_h * sev_q8) / 512u) : 0u;
        const int      hum     = dev->vin && dev->snow && (dev->lock_src == dev->snow);
        uint8_t        line_buf[BT_SRC_WIDTH * 2];

        bt_q_mark(r, planar ? ST_FM3 : ST_FM1);
        for (int j = 0; j < n_out; j++) {
            const int      l0     = bt_fmt_len(g.fmt, g.hactive, 0);
            const int      l1     = bt_fmt_len(g.fmt, g.hactive, 1);
            const int      sl     = ((g.vdelay - vd_nom) >> 1) + (j * (512 + sr)) / 512;
            const uint8_t *src    = dev->black;
            uint8_t       *b;

            if (cctl & 0x40) {
                src = dev->bars;
            } else if (dev->vin && (sl >= 0) && (sl < src_lines)) {
                if (rem) {
                    const unsigned rolled_y = ((unsigned) sl + roll_y) % field_h;

                    memcpy(line_buf, vinput_line(dev->vin, (int) rolled_y), sizeof(line_buf));
                    bt_apply_trouble_line(dev, line_buf, sev_q8, (sev_q8 > 64u) && (rolled_y < 5u));
                    src = line_buf;
                } else {
                    src = vinput_line(dev->vin, sl);
                    if (hum && ((((unsigned) sl + field_h - dev->snow_bar_y) % field_h) < 9u)) {
                        for (unsigned p = 0; p < BT_SRC_WIDTH; p++) {
                            line_buf[p * 2u]      = (uint8_t) bt_clamp((int) src[p * 2u] - 28, 16, 235);
                            line_buf[p * 2u + 1u] = src[p * 2u + 1u];
                        }
                        src = line_buf;
                    }
                }
            }

            b = bt_q_line(r, l0, l1, l1);
            if (!b)
                break;
            bt_convert_line(dev, &p, xmap, g.hactive, g.fmt, src, b, b + l0, b + l0 + l1);
            if (bswap || wswap) {
                bt_swap(b, l0, bswap, wswap);
                bt_swap(b + l0, l1, bswap, wswap);
                bt_swap(b + l0 + l1, l1, bswap, wswap);
            }
        }
        free(xmap);
    }

    r->field_open = 1;
    bt_risc_feed(r);
}

/* Vertical blanking: the lines after a field's active video before FIELD
   changes (and the next field's VRESET). */
static double
bt_vblank_period(const bt848_t *dev)
{
    return bt_is_pal(dev) ? (25 * 64.0) : (21 * 63.556);
}

/* --- TV boards ---------------------------------------------------------- */

#define EE_BLANK     0
#define EE_HAUPPAUGE 1
#define EE_SUBSYS    2 /* only the 878's subsystem IDs at FCh-FFh */

typedef struct bt_board_t {
    int      chip;
    int      eeprom;
    uint16_t subvendor; /* 878A: in the EEPROM */
    uint16_t subdevice;
    int      tuner;      /* TUNER_*, -1 none */
    uint8_t  tuner_addr; /* 7-bit */
    int      msp;        /* MSP_*, -1 none */
    int      plan;       /* the tuner's channel plan */
    uint32_t gpio_in;    /* what the board's straps put on the inputs */
    uint8_t  mux_tuner;  /* IFORM MUXSEL of each socket */
    uint8_t  mux_composite;
    uint8_t  mux_svideo;
    uint32_t hcw_model;   /* Hauppauge EEPROM: model, revision, tuner, formats, audio chip */
    uint32_t hcw_rev;
    uint8_t  hcw_tuner;
    uint8_t  hcw_fmt;
    uint8_t  hcw_audio;
    uint8_t  hcw_vfmt;
    /* Beige: the boards without code of their own (bt_aout_route()'s generic
       switch): bttv's gpiomask / gpiomux[tuner, radio, external, internal] /
       gpiomute, the GPIO stereo mode bits, the audio chips */
    uint32_t amask;
    uint32_t amux[4];
    uint32_t amute;
    uint32_t aflags;    /* BTA_* */
    uint32_t stmask;    /* GPIO stereo mode bits (AVerMedia): */
    uint32_t st_stereo; /* the value for stereo */
    uint32_t st_lang2;  /* the value for the second language (SAP) */
    uint8_t  ee41;      /* AVerMedia EEPROM bytes 41h/42h: tuner make, format */
    uint8_t  ee42;
} bt_board_t;

#define BTA_MUTE    0x01 /* amute is a value of its own */
#define BTA_DRIVEN  0x02 /* undriven (GPOE clear in amask) is muted */
#define BTA_TDA9850 0x04 /* a TDA9850 BTSC decoder at B4h */
#define BTA_TEA5757 0x08 /* a TEA5757 FM receiver on GPIO 3-6 (bttv's VHX pins) */
#define BTA_FM_ST   0x10 /* the radio path is stereo */
#define BTA_INTERN  0x20 /* amux[3] is a path of its own (silent) */
#define BTA_AFC4    0x40 /* the tuner's ADC reads 4 with no station (else 0): AVerMedia's
                            WDM AVerTV 4.x scan reads the status byte twice per channel
                            (BTTUNER.SYS: PLLOffset = ADC - 2) and keeps every channel
                            whose ADC is not 4 -- with 0 it kept all of them */
#define BTA_TDA_INT 0x80 /* the TDA9850's outputs are amux[3]'s path (not the tuner path,
                            which is the tuner's own mono sound) */

/* Hauppauge's revision string: four 6-bit characters, each less 32 */
#define HCW_REV(a, b, c, d) \
    ((((a) - 32) << 18) | (((b) - 32) << 12) | (((c) - 32) << 6) | ((d) - 32))

static const bt_board_t bt_boards[] = {
    [0] = { 0 },
    /* Hauppauge WinTV-PCI 60124 Rev A2V, PAL B/G: Bt848, Philips FI1216,
       MSP 3400C, the tagged EEPROM at A0h */
    [1] = { BT_BT848, EE_HAUPPAUGE, 0, 0, TUNER_PHILIPS_FI1216, 0x61, MSP_3400C, TV_PLAN_PAL_BG,
            0x000000, 2, 3, 1, 60124, HCW_REV('A', '2', 'V', ' '), 3, 0x04, 4, 0x02 },
    /* miro PCTV: Bt848, Temic 4002 FH5, no MSP; the tuner code on GPIO 15:10
       (1: Temic PAL, 4002 FH5), GPIO 5 high: no radio */
    [2] = { BT_BT848, EE_BLANK, 0, 0, TUNER_TEMIC_4002FH5, 0x61, -1, TV_PLAN_PAL_BG,
            (1u << 10) | 0x20, 2, 3, 1, 0, 0, 0, 0, 0 },
    /* Pinnacle PCTV Pro, board 4.0: Fusion 878A, Philips FM1216/I (the photographed
       board's, PAL I and FM), MSP 3451G. miro/Pinnacle tuner code on GPIO 15:10
       (pctvReadTunerCode: (GPIO >> 10) & 3Fh): 16, Linux's miro_tunermap PAL I
       with FM; GPIO 5 low: a radio */
    [3] = { BT_878A, EE_SUBSYS, 0x11bd, 0x0012, TUNER_PHILIPS_FM1216, 0x61, MSP_3451G, TV_PLAN_PAL_I,
            16u << 10, 2, 3, 1, 0, 0, 0, 0, 0 },
    /* Pinnacle PCTV Pro, board 2.1: Fusion 878A, Pinnacle's TSA5523M tuner (PAL
       B/G here: code 6, Philips PAL), MSP 3451G, FM radio. Pinnacle's driver
       addresses tuner code 6 at C0h */
    [4] = { BT_878A, EE_SUBSYS, 0x11bd, 0x0012, TUNER_PINNACLE_TSA5523, 0x60, MSP_3451G, TV_PLAN_PAL_BG,
            6u << 10, 2, 3, 1, 0, 0, 0, 0, 0 },
    /* Prolink PixelView PlayTV Pro, PV-BT878P+ rev. 9B-9D (Prolink's
       driver 4.1.8.8, module PV878P+9X): Fusion 878A, Philips FM1216 at C2h
       (AVTTUNER.INI), no MSP; a HEF4052 on GPIO 1:0 with its inhibit on
       GPIO 3 (TSCTVFM.INI: GPOE 3Fh, FM data 0, FM mute 8; bttv's
       PV_BT878P_9B: 1 TV, 0 radio, 3 audio-in, 9 mute); the remote's
       decoder on GPIO 15:8, idle at 3Fh (GRAPPLER.DLL polls it: 3Fh or bit
       15 set is no key; read as 0 it sees key 0 every 50 ms and the TV
       application cycles its sources). bttv knows the board by 1554:4011 */
    [5] = { BT_878A, EE_SUBSYS, 0x1554, 0x4011, TUNER_PHILIPS_FM1216, 0x61, -1, TV_PLAN_PAL_BG,
            0x3f00, 2, 3, 1, 0, 0, 0, 0, 0 },

    /* Beige: the boards below run on the generic GPIO audio switch. MUXSEL 2
       tuner, 3 composite, 1 S-Video unless said. [C] = from a driver on disk,
       [I] = inferred, (bttv) = Linux bttv-cards.c's table. */

    /* ATI TV Wonder (NTSC): Fusion 878A, subsystem 1002:0001 [C: ATI's
       BT848.INF -> BT848.Philips, ATIVTUTW.INF: Philips at C0h, TunerType 1
       NTSC]. Audio: GPIO 0 low the tuner, high the audio-in (bttv: gpiomask
       F03Fh, BFFEh / BFFFh); the stereo decoder a TDA9850 [I: ATI's crossbar
       ATIVXSTW.SYS knows TDA9850 and ITT34XX; no photo] */
    [6] = { .chip = BT_878A, .eeprom = EE_SUBSYS, .subvendor = 0x1002, .subdevice = 0x0001,
            .tuner = TUNER_PHILIPS_FI1236, .tuner_addr = 0x60, .msp = -1, .plan = TV_PLAN_NTSC_CABLE,
            .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
            .amask = 0x01, .amux = { 0, 0, 1, 1 }, .aflags = BTA_TDA9850 },
    /* ATI TV Wonder VE (PAL B/G): 878A, 1002:0003 [C: BT848.PhilipsPalBG,
       Philips PAL B/G at C0h]; mono, no stereo decoder (bttv: no MSP, GPIO 0
       0 tuner / 1 audio-in, no S-Video) */
    [7] = { .chip = BT_878A, .eeprom = EE_SUBSYS, .subvendor = 0x1002, .subdevice = 0x0003,
            .tuner = TUNER_PHILIPS_FI1216, .tuner_addr = 0x60, .msp = -1, .plan = TV_PLAN_PAL_BG,
            .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 0xff,
            .amask = 0x01, .amux = { 0, 0, 1, 1 } },
    /* AVerMedia AVerTV98 (Bt848, "AVerMedia TV98 Capture Device", the
       AVerTV98 CD's VfW driver: no subsystem ID [C]); Philips PAL B/G at C2h
       [I: AVerMedia's later INFs give C2h]. Audio as bttv's TVCapture 98:
       GPIO 3:2 11 TV, 10 audio-in, 01 internal; the tuner's sound mono.
       AVerMedia's EEPROM bytes 41h/42h (bttv avermedia_eeprom: make Philips,
       format PAL B/G, remote) */
    [8] = { .chip = BT_BT848, .eeprom = EE_BLANK, .tuner = TUNER_PHILIPS_FI1216, .tuner_addr = 0x61,
            .msp = -1, .plan = TV_PLAN_PAL_BG, .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
            .amask = 0x0c, .amux = { 0x0c, 0x0c, 0x08, 0x04 }, .aflags = BTA_INTERN | BTA_AFC4,
            .ee41 = 0x0a, .ee42 = 0x11 },
    /* AVerMedia AVerTV Stereo / TVCapture 98: 878A, 1461:0004 [C: AVerMedia's
       Bt878.inf 5.3.7.0 and 7.0.3.3 list 0001-0004; bttv: 0002 and 0004 the
       TVCapture 98. The AVerTV 4.x setups (Stereo and Studio alike) read EEPROM
       byte FDh, the subsystem ID's low byte, through AVER.DLL and stop with
       "You choose the wrong application!" unless it is 3 or 4 (3: the FM
       board), so the boards those setups are for are 0003/0004]; FI1216 at C2h [C:
       TunerI2CAddress C2h]; GPIO 3:2 as the AVerTV98, GPIO 1:0 the stereo
       decoder's mode (bttv avermedia_tv_stereo_audio: 2 stereo, 1 SAP, 0 mono) */
    [9] = { .chip = BT_878A, .eeprom = EE_SUBSYS, .subvendor = 0x1461, .subdevice = 0x0004,
            .tuner = TUNER_PHILIPS_FI1216, .tuner_addr = 0x61, .msp = -1, .plan = TV_PLAN_PAL_BG,
            .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
            .amask = 0x0c, .amux = { 0x0c, 0x0c, 0x08, 0x04 }, .aflags = BTA_INTERN | BTA_AFC4,
            .stmask = 0x03, .st_stereo = 0x02, .st_lang2 = 0x01, .ee41 = 0x0a, .ee42 = 0x11 },
    /* AVerMedia AVerTV Studio / TVPhone 98: 878A, 1461:0003 [C: INFs, the
       4.x setup (3: radio); bttv: 0001 and 0003 the TVPhone 98, has_radio]; FM1216 at C2h; GPIO 3:2 11 TV, 01 radio, 10
       audio-in (gpiomux 13/4/11); GPIO 1:0 stereo 1, SAP 2
       (avermedia_tvphone_audio) */
    [10] = { .chip = BT_878A, .eeprom = EE_SUBSYS, .subvendor = 0x1461, .subdevice = 0x0003,
             .tuner = TUNER_PHILIPS_FM1216, .tuner_addr = 0x61, .msp = -1, .plan = TV_PLAN_PAL_BG,
             .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
             .amask = 0x0c, .amux = { 0x0c, 0x04, 0x08, 0x08 }, .aflags = BTA_FM_ST | BTA_AFC4,
             .stmask = 0x03, .st_stereo = 0x01, .st_lang2 = 0x02, .ee41 = 0x12, .ee42 = 0x11 },
    /* Hauppauge WinCast/TV: Bt848, Hauppauge's tagged EEPROM (HCWPNP), NTSC
       FI1236, no audio decoder: a 4052 on GPIO 1:0 (0 tuner, 1 radio, 2
       audio-in, 3 internal), GPIO 2 its inhibit (bttv HAUPPAUGE) */
    [11] = { .chip = BT_BT848, .eeprom = EE_HAUPPAUGE, .tuner = TUNER_PHILIPS_FI1236, .tuner_addr = 0x61,
             .msp = -1, .plan = TV_PLAN_NTSC_CABLE, .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
             .hcw_model = 44354, .hcw_rev = HCW_REV('B', '1', ' ', ' '), .hcw_tuner = 5, .hcw_fmt = 0x08,
             .hcw_audio = 0, .hcw_vfmt = 0x01,
             .amask = 0x07, .amux = { 0, 1, 2, 3 }, .amute = 4, .aflags = BTA_MUTE | BTA_INTERN | BTA_DRIVEN },
    /* LifeView FlyVideo EZ / FlyVideo II (LR25/LR26): Bt848, no ID [C:
       FLYVIDEO.INF], PAL B/G tuner at C2h [I]; GPIO 11:10 (bttv FLYVIDEO:
       0 tuner, 2 audio-in, 1 internal, 3 mute) */
    [12] = { .chip = BT_BT848, .eeprom = EE_BLANK, .tuner = TUNER_PHILIPS_FI1216, .tuner_addr = 0x61,
             .msp = -1, .plan = TV_PLAN_PAL_BG, .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
             .amask = 0xc00, .amux = { 0, 0, 0x800, 0x400 }, .amute = 0xc00, .aflags = BTA_MUTE | BTA_INTERN },
    /* LifeView FlyVideo 98FM (LR50): 878A, 1852:1852 (bttv TYPHOON_TVIEW),
       FM1216 at C2h and a TDA9821 [C: photo]; GPIO 12:11 (bttv: 0 tuner,
       01 radio, 10 audio-in, 11 mute) */
    [13] = { .chip = BT_878A, .eeprom = EE_SUBSYS, .subvendor = 0x1852, .subdevice = 0x1852,
             .tuner = TUNER_PHILIPS_FM1216, .tuner_addr = 0x61, .msp = -1, .plan = TV_PLAN_PAL_BG,
             .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
             .amask = 0x1800, .amux = { 0, 0x800, 0x1000, 0x1000 }, .amute = 0x1800, .aflags = BTA_MUTE },
    /* AIMS Lab Video Highway Xtreme: Bt848, NTSC tuner at C0h [C: AIMS' TVX
       2.20 addresses only C0h], TDA9850T, TEA5757 radio, CD4052, GAL16V8
       [C: photo]; GPIO 2:0 (bttv VHX, and TVX/RadioX 2.20 drive 0 tuner,
       1 audio-in, 2 radio, 4 mute); the TEA5757 on GPIO 3 clock, 4 data, 5
       write enable, 6 MO/ST (bttv). Straps [C: TVX/RadioX 2.20 read them
       with their outputs off]: GPIO 15:14 read 0 or "hardware missing";
       GPIO 12 the tuner, 1 Philips (TVX's band bytes A0h/90h/30h and its
       AFC; 0 a Samsung, 01h/02h/08h, NTSC tables only); GPIO 13 the radio,
       1 a TEA5757 (RadioX puts the oscillator 10.7 MHz above the station),
       0 a TEA5759 (below). Neither AIMS' programs nor Brooktree's VfW driver
       (the board's driver) ever address the TDA9850, which comes out of
       reset with its outputs muted (LMU), yet TVX's TV sound on GPIO 0
       works: so the tuner path is the tuner's own mono sound, and the
       TDA9850's outputs are taken to be the 4052's fourth input, 3 [I] */
    [14] = { .chip = BT_BT848, .eeprom = EE_BLANK, .tuner = TUNER_PHILIPS_FI1236, .tuner_addr = 0x60,
             .msp = -1, .plan = TV_PLAN_NTSC_CABLE, .gpio_in = 0x3000, .mux_tuner = 2, .mux_composite = 3,
             .mux_svideo = 1, .amask = 0x07, .amux = { 0, 2, 1, 3 }, .amute = 4,
             .aflags = BTA_MUTE | BTA_INTERN | BTA_TDA9850 | BTA_TDA_INT | BTA_TEA5757 | BTA_FM_ST },
    /* Prolink PixelView PV-BT878P+ rev. 4C/8E: 878A, no ID, LG PAL I FM [I:
       FM1216 here]; GPIO 3:0 (bttv PV_BT878P_PLUS: 0 tuner/radio, 11
       audio-in, 7 internal, 13 mute); remote idle on GPIO 15:8 */
    [15] = { .chip = BT_878A, .eeprom = EE_BLANK, .tuner = TUNER_PHILIPS_FM1216, .tuner_addr = 0x61,
             .msp = -1, .plan = TV_PLAN_PAL_I, .gpio_in = 0x3f00, .mux_tuner = 2, .mux_composite = 3,
             .mux_svideo = 1, .amask = 0x0f, .amux = { 0, 0, 11, 7 }, .amute = 13, .aflags = BTA_MUTE | BTA_INTERN },
    /* Prolink PixelView PV-BT878P+ rev. 4E / PlayTV PAK: 878A, no ID, Philips
       PAL I; GPIO 23:16 (bttv PXELVWPLTVPAK: 20000h tuner, 80000h audio-in,
       A8000h mute); S-Video on MUXSEL 1 */
    [16] = { .chip = BT_878A, .eeprom = EE_BLANK, .tuner = TUNER_PHILIPS_FI1216, .tuner_addr = 0x61,
             .msp = -1, .plan = TV_PLAN_PAL_I, .gpio_in = 0x3f00, .mux_tuner = 2, .mux_composite = 3,
             .mux_svideo = 1, .amask = 0xaa0000, .amux = { 0x20000, 0x20000, 0x80000, 0x80000 }, .amute = 0xa8000,
             .aflags = BTA_MUTE },
    /* Prolink PixelView PV-BT878P+ rev. 2E/2F: 878A, no ID, LG PAL FM [I:
       FM1216]; GPIO 16:9 (bttv PV_BT878P_2E: 400h tuner, 10400h radio,
       4400h audio-in, 12400h mute; Prolink's TSCTVFM.INI: GPOE 1FE00h) */
    [17] = { .chip = BT_878A, .eeprom = EE_BLANK, .tuner = TUNER_PHILIPS_FM1216, .tuner_addr = 0x61,
             .msp = -1, .plan = TV_PLAN_PAL_BG, .gpio_in = 0x3f00, .mux_tuner = 2, .mux_composite = 3,
             .mux_svideo = 1, .amask = 0x1fe00, .amux = { 0x400, 0x10400, 0x4400, 0x80000 }, .amute = 0x12400,
             .aflags = BTA_MUTE },
    /* Prolink PixelView PlayTV Pro PV-BT848P+: Bt848, no ID, Philips PAL
       B/G with FM [I]; GPIO 7:0 (bttv PXELVWPLTVPRO: 21h tuner, 20h radio,
       24h audio-in, 2Ch internal, 29h mute) */
    [18] = { .chip = BT_BT848, .eeprom = EE_BLANK, .tuner = TUNER_PHILIPS_FM1216, .tuner_addr = 0x61,
             .msp = -1, .plan = TV_PLAN_PAL_BG, .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1,
             .amask = 0xff, .amux = { 0x21, 0x20, 0x24, 0x2c }, .amute = 0x29, .aflags = BTA_MUTE | BTA_INTERN },
    /* AIMS Lab Video Highway Xtreme with a Samsung tuner: [14] with GPIO 12
       low. TVX 2.20 then tunes with its Samsung table [C: tvx_e.exe
       0x4091fc]: NTSC only, IF 45.75 MHz, 62.5 kHz steps (control 8Eh),
       band bytes 01h below 130 MHz, 02h below 364 MHz, 08h above, at C0h --
       the band limits and bytes of the Samsung TCPN 2121P30A (Linux
       tuner-simple) [I: the module's name] */
    [19] = { .chip = BT_BT848, .eeprom = EE_BLANK, .tuner = TUNER_SAMSUNG_TCPN2121, .tuner_addr = 0x60,
             .msp = -1, .plan = TV_PLAN_NTSC_CABLE, .gpio_in = 0x2000, .mux_tuner = 2, .mux_composite = 3,
             .mux_svideo = 1, .amask = 0x07, .amux = { 0, 2, 1, 3 }, .amute = 4,
             .aflags = BTA_MUTE | BTA_INTERN | BTA_TDA9850 | BTA_TDA_INT | BTA_TEA5757 | BTA_FM_ST },
    /* AVerMedia AVerTV GO (upstream PR 9548): 878A, 1461:0007 with FM, an FM1236 MK2 at C2h,
       or 1461:0008 without, an FI1236 MK2. The tuner is in the EEPROM, not strapped: 41h the
       brand (bits 2:0, 0 Philips), version (bits 4:3, 1 the FM model) and family (bits 6:5, 2
       MK2), 42h bits 7:4 the system (0 NTSC); averapi.dll reads 48h as the FM1236 MK2 and
       tunes its radio in FM mode. Nothing on the GPIO port (no audio multiplexer modelled). */
    [20] = { .chip = BT_878A, .eeprom = EE_SUBSYS, .subvendor = 0x1461, .subdevice = 0x0007,
             .tuner = TUNER_PHILIPS_FM1236, .tuner_addr = 0x61, .msp = -1, .plan = TV_PLAN_NTSC_CABLE,
             .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1, .ee41 = 0x48, .ee42 = 0x00 },
    [21] = { .chip = BT_878A, .eeprom = EE_SUBSYS, .subvendor = 0x1461, .subdevice = 0x0008,
             .tuner = TUNER_PHILIPS_FI1236, .tuner_addr = 0x61, .msp = -1, .plan = TV_PLAN_NTSC_CABLE,
             .mux_tuner = 2, .mux_composite = 3, .mux_svideo = 1, .ee41 = 0x40, .ee42 = 0x00 },
};

#define BT_BOARD_WINTV_PCI 1
#define BT_BOARD_MIRO_PCTV 2
#define BT_BOARD_PCTV_PRO4 3
#define BT_BOARD_PCTV_PRO2 4
#define BT_BOARD_PLAYTV_PRO 5
#define BT_BOARD_TVWONDER    6
#define BT_BOARD_TVWONDER_VE 7
#define BT_BOARD_AVERTV98    8
#define BT_BOARD_AVER_STEREO 9
#define BT_BOARD_AVER_STUDIO 10
#define BT_BOARD_WINCAST     11
#define BT_BOARD_FLYVIDEO_EZ 12
#define BT_BOARD_FLYVIDEO_98 13
#define BT_BOARD_VHX         14
#define BT_BOARD_PV_4C       15
#define BT_BOARD_PV_4E       16
#define BT_BOARD_PV_2E       17
#define BT_BOARD_PV_848      18
#define BT_BOARD_VHX_SAMSUNG 19
#define BT_BOARD_AVERTV_GO_FM 20
#define BT_BOARD_AVERTV_GO   21

/* BEIGE_TV_LOG=1: register writes and the board's events in the log */
static int
bt_tv_log_on(void)
{
    static int on = -1;

    if (on < 0) {
        const char *e = getenv("BEIGE_TV_LOG");

        on = e ? atoi(e) : 0;
    }
    return on;
}

static uint32_t
bt_gpio_pins(const bt848_t *dev)
{
    uint32_t pins;

    if (!dev->board)
        return 0;
    pins = dev->board->gpio_in;
    if ((dev->board == &bt_boards[BT_BOARD_PCTV_PRO4]) || (dev->board == &bt_boards[BT_BOARD_PCTV_PRO2])) {
        /* The FM detector (io_PCTV.dll's IO_Radio_IsTuned/IsStereo): GPIO 8
           selects tuned (1) or stereo (0), GPIO 7 reads it, low = yes. Only
           in the radio band, on a station of the channel list. */
        int yes = 0;

        if (dev->tuner && dev->chans && (tvtuner_band(dev->tuner) == TV_BAND_FM)) {
            int        off;
            tv_chan_t *ch = tv_chanlist_find(dev->chans, TV_BAND_FM, tvtuner_freq(dev->tuner), &off);

            if (ch && (off >= -50) && (off <= 50)) {
                if (dev->gpio_out & 0x100)
                    yes = 1;
                else {
                    int stereo    = 0;
                    int bilingual = 0;

                    vinput_src_audio_info(tv_chan_source(dev->chans, ch), &stereo, &bilingual);
                    yes = stereo;
                }
            }
        }
        pins = (pins & ~0x80u) | (yes ? 0 : 0x80);
    }
    if (dev->board->aflags & BTA_TEA5757) {
        /* Beige: the TEA5757's DATA (GPIO 4) while it is read (write enable,
           GPIO 5, low); MO/ST (GPIO 6, the data sheet's Table 2): with the
           bus clock (GPIO 3) high low = tuned, with it low low = stereo (a
           tuned stereo station, not forced mono by bit 22) */
        pins &= ~0x50u;
        if (!(dev->tea_pins & 0x20) && (dev->tea_out & (1u << 24)))
            pins |= 0x10;
        if (dev->tea_pins & 0x08) {
            if (!bt_tea_tuned(dev))
                pins |= 0x40;
        } else if (!bt_tea_stereo(dev))
            pins |= 0x40;
    }
    return pins;
}

/* Beige: the TEA5757 self-tuned radio (BTA_TEA5757, Philips' data sheet): a
   25-bit register written MSB first on CLK's rising edges while WREN is high,
   taken when WREN falls; with WREN low each rising edge shifts the register
   out on DATA. Bits 14:0 are the PLL word in 12.5 kHz steps, the oscillator
   10.7 MHz above the station (a TEA5757; the TEA5759 has it below). AIMS'
   RadioX 2.20 reads the board's GPIO 13 strap for which chip is fitted
   (set: (f + 10.7 MHz) / 12.5 kHz, clear: (f - 10.7 MHz) / 12.5 kHz), and
   bttv's VHX code adds 10.7 MHz too. Bit 22 (M) set forces mono, clear
   allows stereo (RadioX's Stereo/Mono button). A word with bit 24 set
   starts a search (bit 23 set: up) that ends at once: bit 24 is cleared
   (DATA low, "search ready") and bits 14:0 hold the next station of the
   channel list within 87.5-108 MHz, or 0 when there is none. */
#define BT_TEA_KHZ(pll) (((pll) * 125) / 10 - 10700)

static int
bt_tea_freq(const bt848_t *dev)
{
    const int pll = (int) (dev->tea_reg & 0x7fff);

    return (pll && (BT_TEA_KHZ(pll) > 0)) ? BT_TEA_KHZ(pll) : 0; /* kHz */
}

static int
bt_tea_stereo(const bt848_t *dev)
{
    int        off;
    tv_chan_t *ch;
    int        stereo    = 0;
    int        bilingual = 0;

    if ((dev->tea_reg & (1u << 22)) || !bt_tea_tuned(dev))
        return 0;
    ch = tv_chanlist_find(dev->chans, TV_BAND_FM, bt_tea_freq(dev), &off);
    if (ch)
        vinput_src_audio_info(tv_chan_source(dev->chans, ch), &stereo, &bilingual);
    return stereo;
}

static int
bt_tea_tuned(const bt848_t *dev)
{
    int off;

    if (!dev->chans || !bt_tea_freq(dev))
        return 0;
    return tv_chanlist_find(dev->chans, TV_BAND_FM, bt_tea_freq(dev), &off) && (off >= -50) && (off <= 50);
}

static void
bt_tea_search(bt848_t *dev)
{
    const int up  = !!(dev->tea_reg & (1u << 23));
    int       pll = (int) (dev->tea_reg & 0x7fff);
    int       found = 0;

    for (int n = 0; dev->chans && (n < 2000); n++) {
        int khz;
        int off;

        pll += up ? 1 : -1;
        khz = BT_TEA_KHZ(pll);
        if (up ? (khz < 87500) : (khz > 108000))
            continue; /* not in the band yet */
        if ((khz < 87500) || (khz > 108000))
            break;
        if (tv_chanlist_find(dev->chans, TV_BAND_FM, khz, &off) && (off >= -6) && (off <= 6)) {
            found = pll;
            break;
        }
    }
    dev->tea_reg = (dev->tea_reg & 0xff8000u & ~(1u << 24)) | (uint32_t) found;
}

static void
bt_tea_gpio(bt848_t *dev, uint32_t g)
{
    const uint32_t old = dev->tea_pins;

    dev->tea_pins = g;
    if ((g & 0x08) && !(old & 0x08)) { /* CLK rises */
        if (g & 0x20)
            dev->tea_shift = ((dev->tea_shift << 1) | ((g >> 4) & 1)) & 0x1ffffff;
        else
            dev->tea_out = (dev->tea_out << 1) & 0x1ffffff;
    }
    if (!(g & 0x20) && (old & 0x20)) { /* WREN falls: the word is taken */
        const uint32_t was = dev->tea_reg;

        dev->tea_reg = dev->tea_shift;
        if (dev->tea_reg & (1u << 24))
            bt_tea_search(dev);
        dev->tea_out = dev->tea_reg;
        if (bt_tv_log_on() && (dev->tea_reg != was))
            pclog("TV board: TEA5757 %07X, %i kHz\n", dev->tea_reg, bt_tea_freq(dev));
    } else if ((g & 0x20) && !(old & 0x20)) /* one register: a WREN pulse without clocks keeps it [I: RadioX pulses it before reading] */
        dev->tea_shift = dev->tea_reg;
}

/* Beige: a Philips TDA9850 BTSC stereo/SAP decoder (B4h, as ATI's
   ATIVXSTW.SYS and Linux tvaudio address it): a subaddress, then
   registers 04h-0Bh auto-incrementing; a read gives the status: bit 5 stereo
   pilot, bit 6 SAP pilot (the data sheet's ALR1, Table 2). Register 06h
   (CON3) bit 7 SAP, bit 6 STEREO (00 mono, 01 stereo, 10 mono left / SAP
   right, 11 SAP; SAP chosen with no SAP received is muted), bit 4 SMU, bit 3
   LMU (OUTL/OUTR muted). A power-on reset sets SMU and LMU (data sheet note
   5), so its outputs stay silent until software programs it. */
#define BT_TDA9850_ADDR 0x5a

static uint8_t
bt_tda_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    if (!read)
        dev->tda_sub_pending = 1;
    return 1;
}

static uint8_t
bt_tda_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    bt848_t   *dev = (bt848_t *) priv;
    uint8_t    ret = 0;
    tv_chan_t *ch;
    int        off;

    if (dev->tuner && dev->chans && (tvtuner_band(dev->tuner) == TV_BAND_TV)) {
        ch = tv_chanlist_find(dev->chans, TV_BAND_TV, tvtuner_freq(dev->tuner), &off);
        if (ch) {
            int stereo    = 0;
            int bilingual = 0;

            vinput_src_audio_info(tv_chan_source(dev->chans, ch), &stereo, &bilingual);
            if (stereo)
                ret |= 0x20;
            if (bilingual)
                ret |= 0x60;
        }
    }
    return ret;
}

static uint8_t
bt_tda_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    if (dev->tda_sub_pending) {
        dev->tda_sub         = data;
        dev->tda_sub_pending = 0;
        return 1;
    }
    if (bt_tv_log_on() && (dev->tda_regs[dev->tda_sub & 0x0f] != data))
        pclog("TV board: TDA9850 %02X = %02X\n", dev->tda_sub & 0x0f, data);
    dev->tda_regs[dev->tda_sub & 0x0f] = data;
    dev->tda_written = 1;
    dev->tda_sub++;
    return 1;
}

static void
bt_tda_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    dev->tda_sub_pending = 0;
}

/* Beige: what the board's GPIO now drives into its parts */
static void
bt_board_gpio(bt848_t *dev)
{
    if (dev->board && (dev->board->aflags & BTA_TEA5757))
        bt_tea_gpio(dev, (dev->gpio_out & dev->gpio_oe) | (dev->board->gpio_in & ~dev->gpio_oe));
}

/* Hauppauge's tagged EEPROM (the layout Linux's tveeprom.c reads): a
   "comprehensive" block (tag 00h: formats, tuner, model, revision, radio),
   the serial number (01h), the audio chip (02h), the end marker. */
static void
bt_hcw_eeprom(uint8_t *ee, const bt_board_t *b)
{
    int i = 0;

    memset(ee, 0, 256);
    /* 84h, 15 bytes: tag 00h as HCWPNP.DLL 4.8 reads it (version 1):
       [1] version, [2] features (bit 3 S-Video), [3], [4], [5] video formats,
       [6] tuner, [7] composite inputs (bits 1:0), [8-9] model, [10-12] revision, [13], [14] radio */
    ee[i++] = 0x84;
    ee[i++] = 15;
    ee[i++] = 0;
    ee[i + 0]  = 0x00;
    ee[i + 1]  = 0x01; /* every tag's version byte: Hauppauge's HCWPNP.DLL wants 1 */
    ee[i + 2]  = 0x28; /* bit 3 S-Video, bit 5 (tried: tuner?) */
    ee[i + 7]  = 0x01; /* bits 1:0: the composite inputs present (one) */
    ee[i + 3]  = 9;    /* the decoder: HCWPNP's list (Reserved, BT815 ... BT848 = 9) */
    ee[i + 4]  = b->hcw_vfmt; /* the decoder's video formats (HCWPNP: bit 1 PAL, bit 2 SECAM, bit 0 NTSC) */
    ee[i + 5]  = b->hcw_fmt;
    ee[i + 6]  = b->hcw_tuner;
    ee[i + 8]  = b->hcw_model & 0xff;
    ee[i + 9]  = (b->hcw_model >> 8) & 0xff;
    ee[i + 10] = b->hcw_rev & 0xff;
    ee[i + 11] = (b->hcw_rev >> 8) & 0xff;
    ee[i + 12] = (b->hcw_rev >> 16) & 0xff;
    ee[i + 14] = tvtuner_has_fm(b->tuner);
    i += 15;
    /* 84h, 10 bytes: the serial number (tag, version, two 32-bit words;
       Linux reads [6-8]) */
    ee[i++] = 0x84;
    ee[i++] = 10;
    ee[i++] = 0;
    ee[i + 0] = 0x01;
    ee[i + 1] = 0x01;
    ee[i + 6] = 0x38; /* 1234488 */
    ee[i + 7] = 0xd6;
    ee[i + 8] = 0x12;
    i += 10;
    /* 77h: 7 bytes, the audio chip (tag, version, chip, flags and three
       bytes HCWPNP reads for some boards) */
    ee[i++] = 0x77;
    ee[i + 0] = 0x02;
    ee[i + 1] = 0x01;
    ee[i + 2] = b->hcw_audio;
    i += 7;
    /* end of data (bit 3), one byte: the checksum, making the sum of the
       bytes up to it zero */
    ee[i++] = 0x79;
    {
        uint8_t sum = 0;

        for (int j = 0; j < i; j++)
            sum += ee[j];
        ee[i] = (uint8_t) -sum;
    }
}

/* Beige: the tuner's AFC and FM stereo detector for what it is tuned to;
   also run as the tuner's retune hook, right after a write that moved its
   divider, so a status read straight after the write sees the new
   frequency (PIXELFM's FM seek reads it before the next field) */
static tv_chan_t *
bt_tuner_afc(bt848_t *dev, int *offp)
{
    const int  band   = tvtuner_band(dev->tuner);
    int        off    = 0;
    int        stereo = 0;
    int        bilingual = 0;
    tv_chan_t *tch    = tv_chanlist_find(dev->chans, band, tvtuner_freq(dev->tuner), &off);

    tvtuner_set_afc(dev->tuner, off, tch != NULL);
    /* the pilot is detected within 50 kHz of the station (the field
       strength's top level): PIXELFM's seek takes a step with the bit and
       ADC 3 or 1 as half a station, so a wider window would stop it 50 kHz
       short */
    if ((band == TV_BAND_FM) && tch && (off >= -50) && (off <= 50))
        vinput_src_audio_info(tv_chan_source(dev->chans, tch), &stereo, &bilingual);
    tvtuner_set_stereo(dev->tuner, stereo);
    if (offp)
        *offp = off;
    return tch;
}

static void
bt_tuner_retuned(void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    if (dev->board && dev->chans)
        bt_tuner_afc(dev, NULL);
}

/* The source the decoder now sees, the tuner's AFC and the MSP's detection,
   from what IFORM's MUXSEL picks and what the tuner is tuned to. */
static void
bt_tv_update(bt848_t *dev)
{
    const bt_board_t *b   = dev->board;
    const int         mux = (R8(0x004) >> 5) & 0x03;
    tv_chan_t        *ch  = NULL;
    tv_chan_t        *tch = NULL; /* what the tuner receives, whatever MUXSEL picks */
    vinput_src_t     *src;
    int               off = 0;
    int               fm  = 0;
    int               sig;

    if (!b || !dev->vin)
        return;

    /* The tuner's IF goes to the MSP (and its AFC to the tuner) whichever
       input the decoder shows: the tuner's sound stays with a composite
       picture, as on the board */
    if (dev->tuner) {
        fm  = (tvtuner_band(dev->tuner) == TV_BAND_FM);
        tch = bt_tuner_afc(dev, &off);
    }

    if (mux == b->mux_tuner)
        ch = tch;
    else if (mux == b->mux_composite)
        ch = tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);
    else if (mux == b->mux_svideo)
        ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);

    if (ch && fm && (mux == b->mux_tuner))
        src = dev->snow; /* a radio station has no picture */
    else if (ch)
        src = tv_chan_source(dev->chans, ch);
    else
        src = (mux == b->mux_tuner) ? dev->snow : NULL;

    if (ch != dev->tuned) {
        if (ch)
            pclog("TV board: %s (%s)\n", ch->name, ch->url);
        dev->tuned = ch;
    }
    vinput_set_source(dev->vin, src);
    if (src != dev->lock_src) {
        if (dev->lock_src)
            dev->trouble_fields = BT_TROUBLE_FIELDS;
        dev->lock_src = src;
    }

    sig = vinput_has_signal(dev->vin);
    if (sig != dev->signal) {
        dev->signal = sig;
        dev->video.int_stat |= INT_HLOCK | INT_VPRES;
    }

    if (dev->msp) {
        int stereo    = 0;
        int bilingual = 0;
        int std;

        if (tch && tch->src)
            vinput_src_audio_info(tch->src, &stereo, &bilingual);
        switch (dev->plan) {
            case TV_PLAN_PAL_I:
                std = 0x000a;
                break;
            case TV_PLAN_PAL_DK:
            case TV_PLAN_PAL_DK_CN:
                std = 0x0004;
                break;
            case TV_PLAN_NTSC_AIR:
            case TV_PLAN_NTSC_CABLE:
                std = 0x0020;
                break;
            default:
                std = 0x0003;
                break;
        }
        if (fm)
            std = 0x0040;
        msp34xx_set_signal(dev->msp, tch != NULL, stereo, bilingual, std);
    }
}

/* Two phases a field: at the end of its active video the field goes into the
   FIFO and to the program (FIELD still says this field, as the ISR reading
   it then would see); a blanking interval later the next field begins, and
   VRO/VRE go into the FIFO with FIELD's edge. Until then the program waits at
   its SYNC: Linux's bttv takes the interrupt at the end of a frame and links
   the next buffer in that time, and drops the frame if the program is already
   in a buffer again. */
static void
bt_field_timer(void *priv)
{
    bt848_t  *dev = (bt848_t *) priv;
    const int odd = !dev->field;

    if (!dev->blanking) {
        /* the field's active video ends */
        dev->blanking = 1;
        timer_on_auto(&dev->field_timer, bt_vblank_period(dev));
        if (!(R8(0x068) & 0x08)) /* CLK_SLEEP stops the decoder */
            bt_capture_field(dev, odd);
        bt_update_irq(dev);
        return;
    }

    /* the next one */
    dev->blanking = 0;
    timer_on_auto(&dev->field_timer, bt_field_period(dev) - bt_vblank_period(dev));
    if (dev->vin) {
        if (dev->board) {
            if (dev->trouble_fields > 0)
                dev->trouble_fields--;
            dev->snow_bar_y = (dev->snow_bar_y + 4u) % (unsigned) vinput_field_lines(dev->vin);
            bt_tv_update(dev);
        }
        vinput_next_field(dev->vin);
        dev->field = vinput_field(dev->vin);
    } else
        dev->field = !dev->field;
    if (dev->video.field_open) {
        dev->video.field_open = 0;
        bt_q_mark(&dev->video, odd ? ST_VRO : ST_VRE);
        bt_risc_feed(&dev->video);
    }
    if (R8(0x0dc) & 0x0f)
        R8(0x0e8)++;
    dev->video.int_stat |= INT_VSYNC | INT_HSYNC;
    bt_update_irq(dev);
}

/* --- I2C ---------------------------------------------------------------- */

static int
bt_i2c_hw_mode(const bt848_t *dev, uint32_t val)
{
    if (bt_is878(dev))
        return !!(val & 0x80);

    return (val & 0xf0) != 0; /* I2CDIV: 0 is software mode */
}

static void
bt_i2c_done(void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    dev->i2c_busy = 0;
    dev->video.int_stat |= INT_I2CDONE;
    bt_update_irq(dev);
}

static void
bt_i2c_write(bt848_t *dev, uint32_t val)
{
    void     *bus = i2c_gpio_get_bus(dev->i2c_gpio);
    const int nostart = bt_is878(dev) && (val & 0x10);
    const int nostop  = bt_is878(dev) && (val & 0x20);
    int       bytes   = 0;
    int       ack     = 1;
    uint8_t   db0     = val >> 24;
    uint8_t   db1     = (val >> 16) & 0xff;
    uint8_t   db2     = (val >> 8) & 0xff;
    int       rw;

    dev->i2c = val;

    if (!bt_i2c_hw_mode(dev, val)) {
        i2c_gpio_set(dev->i2c_gpio, !!(val & 0x02), !!(val & 0x01));
        return;
    }

    /* hardware mode: the transaction, then I2CDONE (and RACK) */
    if (nostart)
        rw = dev->i2c_rw;
    else {
        rw            = db0 & 1;
        dev->i2c_rw   = rw;
        dev->i2c_addr = db0 >> 1;
        ack           = i2c_start(bus, dev->i2c_addr, rw);
        bytes++;
    }
    if (rw) {
        if (ack) {
            db2 = i2c_read(bus, dev->i2c_addr);
            bytes++;
        }
    } else if (nostart) {
        ack = i2c_write(bus, dev->i2c_addr, db0);
        bytes++;
    } else {
        if (ack) {
            ack = i2c_write(bus, dev->i2c_addr, db1);
            bytes++;
        }
        if (ack && (val & 0x04)) {
            ack = i2c_write(bus, dev->i2c_addr, db2);
            bytes++;
        }
    }
    if (!nostop)
        i2c_stop(bus, dev->i2c_addr);

    dev->i2c     = (dev->i2c & ~0x0000ff00) | ((uint32_t) db2 << 8);
    dev->i2c_ack = ack;
    dev->video.int_stat &= ~INT_I2CDONE;
    dev->i2c_busy = 1;
    /* 9 bits a byte, at 99.2 or 396.8 kHz */
    timer_on_auto(&dev->i2c_timer, (bytes * 9 + 2) * ((bt_is878(dev) && (val & 0x40)) ? 2.52 : 10.08));
    bt848_log("Bt848: I2C %s %02X %02X %02X ack %i\n", rw ? "read" : "write", db0, db1, db2, ack);
}

static uint32_t
bt_i2c_read(bt848_t *dev)
{
    uint32_t ret = dev->i2c & 0xfffffffc;

    ret |= i2c_gpio_get_scl(dev->i2c_gpio) ? 0x02 : 0x00;
    ret |= i2c_gpio_get_sda(dev->i2c_gpio) ? 0x01 : 0x00;

    return ret;
}

/* --- The board's audio-out ----------------------------------------------- */

/* What the audio-out jack carries now: the source, its gain and how the
   channels are mixed. The MSP's loudspeaker output picks the tuner's sound
   or its SCART input (the board's audio-in, which carries the composite or
   S-Video channel's sound); the miro PCTV has no MSP, and a 4052 on GPIO 3:0
   switches the tuner's mono sound (2), the audio-in (0) or nothing (10:
   bttv's gpiomux/gpiomute for the board). */
static vinput_src_t *
bt_aout_route(bt848_t *dev, double *gain, int *matrix)
{
    const bt_board_t *b    = dev->board;
    int               from = -1; /* 0 tuner, 1 audio-in */
    tv_chan_t        *ch   = NULL;
    const uint32_t    g    = (dev->gpio_out & dev->gpio_oe) | (bt_gpio_pins(dev) & ~dev->gpio_oe);
    int               msp  = (dev->msp != NULL);
    int               radio = 0; /* the PCTV Pro's own FM path */
    int               tea   = 0; /* Beige: the board's TEA5757 radio */
    int               tda   = 0; /* Beige: through the board's TDA9850 */

    *gain   = 0.0;
    *matrix = MSP_MATRIX_STEREO;
    if (b && ((b == &bt_boards[BT_BOARD_PCTV_PRO4]) || (b == &bt_boards[BT_BOARD_PCTV_PRO2]))) {
        /* Pinnacle's audio switch (PCTVHW's pctvSetAudioChannel): GPIO 1:0
           the source, bit 3 a mute held while it changes. PCTV Vision ends on
           1 for TV; 2 is taken as the tuner's own mono sound, 0 the audio-in
           (inferred, no schematic) */
        if ((g & 0x08) || ((g & 0x03) == 3))
            return NULL;
        if (((g & 0x03) == 1) && (((g >> 16) & 0x03) == 1)) {
            /* io_PCTV.dll's source table: 10001h radio, 20001h TV (the
               MSP). The radio's sound comes from the board's own FM IF and
               TDA7040T stereo decoder, not the MSP (PCTV Radio never
               programs the MSP) */
            msp     = 0;
            radio   = 1;
            from    = 0;
            *gain   = 1.0;
            *matrix = MSP_MATRIX_STEREO;
        } else if ((g & 0x03) == 2) {
            msp     = 0;
            from    = 0;
            *gain   = 1.0;
            *matrix = MSP_MATRIX_MONO;
        } else if ((g & 0x03) == 0) {
            msp   = 0;
            from  = 1;
            *gain = 1.0;
        }
    }
    /* WinTV-PCI: a 4052 on GPIO 2:0 (bttv's Hauppauge gpiomux 0-3); WinTV2000
       drives 0 while playing and sets bit 2, the inhibit (bttv's mute, 4),
       while it switches. The MSP decides the rest. */
    if (b && (b == &bt_boards[BT_BOARD_WINTV_PCI]) && ((dev->gpio_oe & 0x07) == 0x07) && (g & 0x04))
        return NULL;
    if (b && (b == &bt_boards[BT_BOARD_PLAYTV_PRO])) {
        /* The PlayTV Pro's HEF4052 (GPIO 1:0, inhibit GPIO 3): 0 the
           tuner's FM output (Prolink's FM GpioControlData), 1 the tuner's
           TV sound, 2 the stereo decoder (TDA9874A, fitted on the NICAM
           boards only: taken as the tuner's sound in stereo), 3 the
           audio-in. Undriven (GPOE clear) the switch is left inhibited */
        if (((dev->gpio_oe & 0x0f) != 0x0f) || (g & 0x08))
            return NULL;
        from  = ((g & 0x03) == 3) ? 1 : 0;
        *gain = 1.0;
        if ((g & 0x03) == 1)
            *matrix = MSP_MATRIX_MONO;
        radio = ((g & 0x03) != 1); /* the stereo paths keep their stereo */
    } else if (b && b->amask) {
        /* Beige: the generic switch (bttv's gpiomux): the value under amask
           picks the tuner, the radio, the audio-in or the internal input
           (silent); the mute value, or the switch undriven, gives nothing */
        const uint32_t v = g & b->amask;

        if ((b->aflags & BTA_DRIVEN) && ((dev->gpio_oe & b->amask) != b->amask))
            return NULL;
        if ((b->aflags & BTA_MUTE) && (v == b->amute))
            return NULL;
        *gain = 1.0;
        if (v == b->amux[0]) {
            from = 0;
        } else if (v == b->amux[1]) {
            from = 0;
            if (b->aflags & BTA_TEA5757)
                tea = 1;
        } else if (v == b->amux[2])
            from = 1;
        else if ((b->aflags & BTA_TDA_INT) && (v == b->amux[3])) {
            from = 0;
            tda  = 1; /* the TDA9850's outputs */
        } else
            return NULL; /* the internal input, or no input */
        if (from == 0) {
            const int fmband = tea || (!tda && dev->tuner && (tvtuner_band(dev->tuner) == TV_BAND_FM));

            /* a board whose TDA9850 is on the tuner path (not BTA_TDA_INT):
               taken out of the path until software programs it, as ATI's
               programs never do and the board has TV sound [I] */
            if ((b->aflags & BTA_TDA9850) && !(b->aflags & BTA_TDA_INT) && dev->tda_written && !fmband
                && !b->stmask)
                tda = 1;
            *matrix = MSP_MATRIX_MONO;
            if (tea) {
                /* the TEA5757's bit 22 set forces mono */
                if ((b->aflags & BTA_FM_ST) && !(dev->tea_reg & (1u << 22)))
                    *matrix = MSP_MATRIX_STEREO;
            } else if (fmband) {
                /* the FM12x6's radio output is stereo unless the program
                   forces mono (ports bits 1:0 = 10); a board may also say
                   so itself (BTA_FM_ST) */
                if (!tvtuner_fm_mono(dev->tuner) && ((b->aflags & BTA_FM_ST) || tvtuner_fm_stereo_out(dev->tuner)))
                    *matrix = MSP_MATRIX_STEREO;
            } else if (tda) {
                const uint8_t c6 = dev->tda_regs[6];

                if (c6 & 0x08)
                    return NULL; /* LMU */
                switch (c6 & 0xc0) {
                    case 0x40:
                        *matrix = MSP_MATRIX_STEREO;
                        break;
                    case 0xc0:
                        if (!(bt_tda_read(NULL, 0, dev) & 0x40))
                            return NULL; /* SAP with no SAP received: muted */
                        *matrix = MSP_MATRIX_B;
                        break;
                    default: /* mono; 10 has SAP on OUTR only: taken as mono */
                        *matrix = MSP_MATRIX_A;
                        break;
                }
            } else if (b->stmask) {
                const uint32_t s = g & b->stmask;

                *matrix = (s == b->st_stereo) ? MSP_MATRIX_STEREO : ((s == b->st_lang2) ? MSP_MATRIX_B : MSP_MATRIX_A);
            }
            radio = 1; /* the matrix is set */
        }
    } else if (msp && (from < 0)) {
        int sel;

        *gain = msp34xx_output(dev->msp, &sel, matrix);
        from  = (sel == MSP_SRC_SCART) ? 1 : 0;
    } else if (b && !dev->msp) {
        *matrix = MSP_MATRIX_MONO;
        *gain   = 1.0;
        if ((g & 0x0f) == 2)
            from = 0;
        else if ((g & 0x0f) == 0)
            from = 1;
    }
    if ((from < 0) || (*gain <= 0.0) || !dev->chans)
        return NULL;

    if (from == 0) {
        int off;

        if (tea)
            ch = bt_tea_tuned(dev) ? tv_chanlist_find(dev->chans, TV_BAND_FM, bt_tea_freq(dev), &off) : NULL;
        else if (!dev->tuner)
            return NULL;
        else
            ch = tv_chanlist_find(dev->chans, tvtuner_band(dev->tuner), tvtuner_freq(dev->tuner), &off);
        if (!msp && !radio)
            *matrix = MSP_MATRIX_MONO; /* the tuner's own sound output is mono */
    } else {
        ch = tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);
        if (!ch)
            ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);
    }
    return ch ? tv_chan_source(dev->chans, ch) : NULL;
}

static void
bt_tap_put(bt848_t *dev, double v)
{
    if (v > 32767.0)
        v = 32767.0;
    else if (v < -32768.0)
        v = -32768.0;
    dev->tap[dev->tap_w % BT_TAP_LEN] = (int16_t) v;
    dev->tap_w++;
}

static void
bt_aout_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    bt848_t      *dev  = (bt848_t *) priv;
    const int     rate = (sound_sample_rate > 0) ? sound_sample_rate : 48000;
    const double  step = 48000.0 / (double) rate;
    double        gain;
    int           matrix;
    vinput_src_t *src;
    int           n;
    int           cd;
    int           stereo;
    int           bilingual;
    int64_t       now;

    if (!dev->board)
        return;
    dev->tap_rate = rate;

    src = bt_aout_route(dev, &gain, &matrix);
    if (bt_tv_log_on()) {
        static double        lg = -1.0;
        static int           lm = -1;
        static vinput_src_t *ls = NULL;

        if ((gain != lg) || (matrix != lm) || (src != ls))
            pclog("TV board: audio-out %s, gain %.3f, matrix %i, GPIO %06X\n", src ? "a source" : "nothing", gain, matrix,
                  ((dev->gpio_out & dev->gpio_oe) | (bt_gpio_pins(dev) & ~dev->gpio_oe)) & 0xffffff);
        lg = gain;
        lm = matrix;
        ls = src;
    }
    if (src != dev->asrc) {
        vinput_src_activate(src, 1);
        vinput_src_activate(dev->asrc, 0);
        dev->asrc = src;
    }
    if (!src) {
        for (int i = 0; i < len; i++)
            bt_tap_put(dev, 0.0);
        return;
    }

    /* the sound follows the picture's clock; resynchronised when they part */
    now = (int64_t) (vinput_time_us(dev->vin) * 48 / 1000);
    if (((int64_t) dev->a_pos < now - 9600) || ((int64_t) dev->a_pos > now + 9600))
        dev->a_pos = (uint64_t) now;

    n = (int) (dev->a_frac + (double) len * step);
    if (n + 1 > dev->a_buf_len) {
        dev->a_buf_len = n + 64;
        dev->a_buf     = realloc(dev->a_buf, (size_t) dev->a_buf_len * 4);
    }
    dev->a_buf[0] = dev->a_last[0];
    dev->a_buf[1] = dev->a_last[1];
    if (n > 0) {
        vinput_src_audio(src, dev->a_buf + 2, n, dev->a_pos * 1000 / 48);
        dev->a_pos += n;
    }

    cd = dev->aout;
    vinput_src_audio_info(src, &stereo, &bilingual);
    for (int i = 0; i < len; i++) {
        const double pos = dev->a_frac + (double) i * step;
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
        l = dev->a_buf[k * 2] * (1.0 - f) + dev->a_buf[k1 * 2] * f;
        r = dev->a_buf[k * 2 + 1] * (1.0 - f) + dev->a_buf[k1 * 2 + 1] * f;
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
        out[1] *= gain;
        bt_tap_put(dev, (out[0] + out[1]) * 0.5);
        if (dev->aout == BT_AOUT_NONE)
            continue;
        if ((cd == BT_AOUT_CD) || (cd == BT_AOUT_LINE))
            sound_ain_write(dev->ain, (cd == BT_AOUT_CD) ? SOUND_AIN_CD : SOUND_AIN_LINE, out[0], out[1]);
        for (int c = 0; c < 2; c++) {
            if (cd == BT_AOUT_CD)
                sound_cd_audio_filter_apply(c, &out[c]);
            else if (cd == BT_AOUT_LINE)
                sound_line_in_filter_apply(c, &out[c]);
            if (out[c] > 32767.0)
                out[c] = 32767.0;
            else if (out[c] < -32768.0)
                out[c] = -32768.0;
            buffer[i * 2 + c] += (int32_t) out[c];
        }
    }
    sound_ain_commit(dev->ain);
    dev->a_frac = dev->a_frac + (double) len * step - (double) n;
    dev->a_last[0] = dev->a_buf[n * 2];
    dev->a_last[1] = dev->a_buf[n * 2 + 1];
}

/* --- The 878A's audio packetizer (function 1) --------------------------- */

static double
bt_audio_rate(const bt848_t *dev)
{
    const uint32_t ctl = dev->audio.dma_ctl;
    int            sdr = (ctl >> 8) & 0x0f;
    double         rate;

    /* only the A/D path: the digital audio input has no clock */
    if (((ctl >> 6) & 0x03) != 0x00)
        return 0.0;
    if (sdr < 4)
        sdr = 4;
    rate = 1792000.0 / sdr;
    if (ctl & (1u << 13)) /* DA_ES2 */
        rate /= 2.0;

    return rate * ((ctl & (1u << 14)) ? 1.0 : 2.0); /* DA_SBR: 8-bit */
}

/* The A/D path's samples: what the board's audio-out carries (mono, from the
   tap), through A_GAIN (0.5 + n/6, 1.0 at 3) and A_G2X (+6 dB). The inputs
   A_SEL picks (tuner, FM, line, SMXC) are all taken to carry that sound: how
   the boards wire the 878A's audio pins is not known. A_PWRDN gives silence.
   16-bit samples, or rounded 8-bit ones with DA_SBR; DA_LMT keeps 8000h/80h
   out. The A/D reads 50 ms behind the tap, resynchronised when it drifts. */
static void
bt_adc_fill(bt848_t *dev, uint8_t *buf, int len, double rate)
{
    const uint32_t ctl  = dev->audio.dma_ctl;
    const int      b8   = !!(ctl & (1u << 14));
    const double   sps  = rate / (b8 ? 1.0 : 2.0);
    const double   g    = (0.5 + (double) ((ctl >> 28) & 0x0f) / 6.0) * ((ctl & (1u << 27)) ? 2.0 : 1.0);
    const double   step = (dev->tap_rate > 0) ? ((double) dev->tap_rate / sps) : 0.0;
    const double   w    = (double) dev->tap_w;
    const int      n    = b8 ? len : (len / 2);

    memset(buf, 0, len);
    if ((step <= 0.0) || (ctl & (1u << 26)))
        return;
    if ((dev->adc_pos > w) || (dev->adc_pos + (BT_TAP_LEN / 2) < w)) {
        dev->adc_pos = w - dev->tap_rate * 0.05;
        if (dev->adc_pos < 0.0)
            dev->adc_pos = 0.0;
    }
    for (int i = 0; i < n; i++) {
        const uint64_t k = (uint64_t) dev->adc_pos;
        double         v = 0.0;
        int            s;

        if (k < dev->tap_w) {
            v = dev->tap[k % BT_TAP_LEN] * g;
            dev->adc_pos += step;
        }
        s = (v > 32767.0) ? 32767 : ((v < -32768.0) ? -32768 : (int) v);
        if (b8) {
            int b = (s + 128) >> 8;

            if (b > 127)
                b = 127;
            if ((ctl & (1u << 12)) && (b == -128))
                b = -127;
            buf[i] = (uint8_t) b;
        } else {
            if ((ctl & (1u << 12)) && (s == -32768))
                s = -32767;
            buf[i * 2]     = s & 0xff;
            buf[i * 2 + 1] = (s >> 8) & 0xff;
        }
    }
}

static void
bt_audio_timer(void *priv)
{
    bt848_t       *dev = (bt848_t *) priv;
    bt_risc_t     *r   = &dev->audio;
    const uint32_t alp = dev->audio_lens & 0xfff;
    const uint32_t afp = (dev->audio_lens >> 16) & 0xff;
    double         rate;

    timer_on_auto(&dev->audio_timer, 1000.0);

    if (!dev->audio_running || !alp || !afp)
        return;
    rate = bt_audio_rate(dev);
    if (rate <= 0.0)
        return;

    /* a field: FM1, AFP_LEN lines of ALP_LEN bytes, VRO */
    dev->audio_bytes += rate / 1000.0;
    while ((dev->audio_bytes >= alp) && (r->qcount < (BT_QUEUE - 4))) {
        uint8_t *buf;

        if (!dev->audio_pkt)
            bt_q_mark(r, ST_FM1);
        buf = bt_q_line(r, alp, 0, 0);
        if (buf)
            bt_adc_fill(dev, buf, alp, rate);
        dev->audio_bytes -= alp;
        if (++dev->audio_pkt >= afp) {
            bt_q_mark(r, ST_VRO);
            dev->audio_pkt = 0;
        }
    }
    if (dev->audio_bytes >= alp)
        dev->audio_bytes = 0.0; /* the FIFO overflowed */
    bt_risc_feed(r);
}

/* --- Registers ----------------------------------------------------------- */

static uint32_t
bt_video_read(bt848_t *dev, uint32_t addr)
{
    addr &= 0xffc;

    if (addr < 0x100) {
        switch (addr) {
            case 0x000:
                {
                    uint8_t ret = R8(0x000) & 0x03;

                    if (dev->vin && (!dev->board || dev->signal))
                        ret |= 0xc0 | (vinput_is_pal(dev->vin) ? 0x10 : 0x00);
                    if (dev->field)
                        ret |= 0x20;
                    if (((R8(0x004) >> 3) & 0x03) == 0x02)
                        ret |= 0x08;
                    return ret;
                }
            case 0x054:
                return 0x01;
            case 0x07c:
                return 0x00;
            default:
                return R8(addr);
        }
    }

    switch (addr) {
        case 0x100:
            {
                uint32_t ret = bt_risc_int_stat(&dev->video);

                if (dev->field)
                    ret |= INT_FIELD;
                if (dev->i2c_ack)
                    ret |= INT_RACK;
                return ret;
            }
        case 0x104:
            return dev->video.int_mask;
        case 0x10c:
            return dev->video.dma_ctl;
        case 0x110:
            return bt_i2c_read(dev);
        case 0x114:
            return dev->video.start;
        case 0x118:
            return dev->gpio_oe;
        case 0x11c:
            return dev->gpio_inp;
        case 0x120:
            return dev->video.pc;
        default:
            break;
    }
    if ((addr >= 0x200) && (addr < 0x300))
        return ((dev->gpio_out & dev->gpio_oe) | (bt_gpio_pins(dev) & ~dev->gpio_oe)) & 0x00ffffff;

    return 0;
}

static void
bt_video_write(bt848_t *dev, uint32_t addr, uint32_t val, uint32_t mask)
{
    addr &= 0xffc;

    if (bt_tv_log_on() && (addr != 0x110) && ((addr < 0x200) || (addr >= 0x300)))
        pclog("Bt848: write %03X = %08X & %08X\n", addr, val, mask);
    else if ((bt_tv_log_on() >= 2) && (addr == 0x110) && !bt_i2c_hw_mode(dev, val))
        pclog("Bt848: I2C %08X (SCL %i SDA %i)\n", val, !!(val & 2), !!(val & 1)); /* BEIGE_TV_LOG=2 */
    else if (bt_tv_log_on() && (addr == 0x110) && !bt_i2c_hw_mode(dev, val))
        ; /* the bit-banged I2C: BEIGE_I2C_TRACE shows it */
    else if (bt_tv_log_on() && (addr == 0x110))
        pclog("Bt848: I2C hardware write %08X\n", val);
    else if (bt_tv_log_on() && (addr >= 0x200) && (addr < 0x300))
        pclog("Bt848: GPIO data = %06X & %06X (OE %06X)\n", val & 0xffffff, mask & 0xffffff, dev->gpio_oe);

    if (addr < 0x100) {
        if (!(mask & 0xff))
            return;
        val &= 0xff;
        switch (addr) {
            case 0x000:
                /* COF and LOF clear when written */
                R8(0x000) = 0;
                break;
            case 0x008:
                R8(0x008)    = val;
                dev->dec_acc = 0;
                break;
            case 0x054:
                break;
            case 0x07c:
                bt_decoder_reset(dev);
                break;
            case 0x0e8:
                R8(0x0e8) = 0;
                break;
            default:
                R8(addr) = val;
                break;
        }
        return;
    }

    switch (addr) {
        case 0x100:
            dev->video.int_stat &= ~(val & mask & 0x00ffffff);
            break;
        case 0x104:
            dev->video.int_mask = ((dev->video.int_mask & ~mask) | (val & mask)) & 0x00ffffff;
            break;
        case 0x10c:
            bt_risc_dma_ctl(&dev->video, ((dev->video.dma_ctl & ~mask) | (val & mask)) & 0xffff);
            break;
        case 0x110:
            bt_i2c_write(dev, (dev->i2c & ~mask) | (val & mask));
            break;
        case 0x114:
            dev->video.start = (dev->video.start & ~mask) | (val & mask);
            break;
        case 0x118:
            dev->gpio_oe = ((dev->gpio_oe & ~mask) | (val & mask)) & 0x00ffffff;
            bt_board_gpio(dev);
            break;
        case 0x11c:
            dev->gpio_inp = ((dev->gpio_inp & ~mask) | (val & mask)) & 0x00ffffff;
            break;
        default:
            if ((addr >= 0x200) && (addr < 0x300)) {
                dev->gpio_out = ((dev->gpio_out & ~mask) | (val & mask)) & 0x00ffffff;
                bt_board_gpio(dev);
            }
            break;
    }
    bt_update_irq(dev);
}

static uint32_t
bt_audio_read(bt848_t *dev, uint32_t addr)
{
    switch (addr & 0xffc) {
        case 0x100:
            return bt_risc_int_stat(&dev->audio);
        case 0x104:
            return dev->audio.int_mask;
        case 0x10c:
            return dev->audio.dma_ctl;
        case 0x110:
            return dev->audio_lens;
        case 0x114:
            return dev->audio.start;
        case 0x120:
            return dev->audio.pc;
        default:
            return 0;
    }
}

static void
bt_audio_write(bt848_t *dev, uint32_t addr, uint32_t val, uint32_t mask)
{
    switch (addr & 0xffc) {
        case 0x100:
            dev->audio.int_stat &= ~(val & mask & 0x00ffffff);
            break;
        case 0x104:
            dev->audio.int_mask = ((dev->audio.int_mask & ~mask) | (val & mask)) & 0x00ffffff;
            break;
        case 0x10c:
            {
                const uint32_t nv  = (dev->audio.dma_ctl & ~mask) | (val & mask);
                const int      run = (nv & DMA_ACAP_EN) && (nv & DMA_FIFO_ENABLE);

                bt_risc_dma_ctl(&dev->audio, nv);
                if (run && !dev->audio_running) {
                    /* capture starts with a field */
                    dev->audio_bytes = 0.0;
                    dev->audio_pkt   = 0;
                }
                dev->audio_running = run;
            }
            break;
        case 0x110:
            dev->audio_lens = ((dev->audio_lens & ~mask) | (val & mask)) & 0x00ff0fff;
            break;
        case 0x114:
            dev->audio.start = (dev->audio.start & ~mask) | (val & mask);
            break;
        default:
            break;
    }
    bt_update_irq(dev);
}

static uint32_t
bt_mmio_readl_f(bt848_t *dev, int func, uint32_t addr)
{
    const uint32_t ret = func ? bt_audio_read(dev, addr) : bt_video_read(dev, addr);

    bt848_log("Bt848: %i read  %03X = %08X\n", func, addr & 0xfff, ret);
    if (!func && bt_tv_log_on() && ((addr & 0xffc) != 0x110) && ((addr & 0xffc) != 0x100))
        pclog("Bt848: read %03X = %08X\n", addr & 0xffc, ret);
    return ret;
}

static void
bt_mmio_write_f(bt848_t *dev, int func, uint32_t addr, uint32_t val, uint32_t mask)
{
    bt848_log("Bt848: %i write %03X = %08X (%08X)\n", func, addr & 0xfff, val, mask);
    if (func && bt_tv_log_on() && ((addr & 0xffc) != 0x100))
        pclog("Bt878 audio: write %03X = %08X & %08X\n", addr & 0xffc, val, mask);
    if (func)
        bt_audio_write(dev, addr, val, mask);
    else
        bt_video_write(dev, addr, val, mask);
}

#define BT_MMIO_HANDLERS(f)                                                        \
    static uint8_t bt_mmio##f##_readb(uint32_t addr, void *priv)                   \
    {                                                                              \
        return bt_mmio_readl_f((bt848_t *) priv, f, addr) >> ((addr & 3) << 3);    \
    }                                                                              \
    static uint16_t bt_mmio##f##_readw(uint32_t addr, void *priv)                  \
    {                                                                              \
        return bt_mmio_readl_f((bt848_t *) priv, f, addr) >> ((addr & 2) << 3);    \
    }                                                                              \
    static uint32_t bt_mmio##f##_readl(uint32_t addr, void *priv)                  \
    {                                                                              \
        return bt_mmio_readl_f((bt848_t *) priv, f, addr);                         \
    }                                                                              \
    static void bt_mmio##f##_writeb(uint32_t addr, uint8_t val, void *priv)        \
    {                                                                              \
        const int s = (addr & 3) << 3;                                             \
        bt_mmio_write_f((bt848_t *) priv, f, addr, (uint32_t) val << s, 0xffu << s); \
    }                                                                              \
    static void bt_mmio##f##_writew(uint32_t addr, uint16_t val, void *priv)       \
    {                                                                              \
        const int s = (addr & 2) << 3;                                             \
        bt_mmio_write_f((bt848_t *) priv, f, addr, (uint32_t) val << s, 0xffffu << s); \
    }                                                                              \
    static void bt_mmio##f##_writel(uint32_t addr, uint32_t val, void *priv)       \
    {                                                                              \
        bt_mmio_write_f((bt848_t *) priv, f, addr, val, 0xffffffffu);              \
    }

BT_MMIO_HANDLERS(0)
BT_MMIO_HANDLERS(1)

/* --- PCI configuration --------------------------------------------------- */

static void
bt_remap(bt848_t *dev, int func)
{
    const uint32_t base = ((uint32_t) dev->pci[func][0x11] << 8) | ((uint32_t) dev->pci[func][0x12] << 16) |
                          ((uint32_t) dev->pci[func][0x13] << 24);

    mem_mapping_disable(&dev->mmio[func]);
    if ((dev->pci[func][0x04] & 0x02) && (base & 0xfffff000))
        mem_mapping_set_addr(&dev->mmio[func], base & 0xfffff000, 0x1000);
}

static int
bt_funcs(const bt848_t *dev)
{
    return bt_is878(dev) ? 2 : 1;
}

static uint8_t
bt_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    if (func >= bt_funcs(dev))
        return 0xff;

    /* the 878A's VPD data: the EEPROM, a byte at a time */
    if (bt_is878(dev) && (addr >= 0x48) && (addr < 0x4c))
        return dev->eeprom_data[(dev->pci[0][0x46] + (addr & 3)) & 0xff];

    return dev->pci[func][addr & 0xff];
}

static void
bt_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    bt848_t *dev = (bt848_t *) priv;
    uint8_t *p;

    if (func >= bt_funcs(dev))
        return;
    p = dev->pci[func];
    bt848_log("Bt848: PCI %i write %02X = %02X\n", func, addr, val);

    switch (addr) {
        case 0x04:
            p[0x04] = val & 0x46;
            bt_remap(dev, func);
            break;
        case 0x05:
            p[0x05] = val & 0x01;
            break;
        case 0x07:
            /* the status bits clear when written with 1 */
            p[0x07] &= ~(val & 0xf9);
            break;
        case 0x0d:
            p[0x0d] = val;
            break;
        case 0x11:
            p[0x11] = val & 0xf0;
            bt_remap(dev, func);
            break;
        case 0x12:
        case 0x13:
            p[addr] = val;
            bt_remap(dev, func);
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* the 878A's subsystem IDs, writable while SVIDS_EN is set */
            if (bt_is878(dev) && (dev->pci[0][0x40] & 0x01))
                p[addr] = val;
            break;
        case 0x3c:
            p[0x3c] = val;
            break;
        case 0x40:
            if (bt_is878(dev)) {
                dev->pci[0][0x40] = val & 0x07;
                dev->pci[1][0x40] = val & 0x07;
            }
            break;
        case 0x46:
            if (bt_is878(dev))
                dev->pci[0][0x46] = dev->pci[1][0x46] = val;
            break;
        case 0x47:
            if (bt_is878(dev)) {
                /* VPD: the transfer is done at once; a write flags itself done (0) */
                if (val & 0x80) {
                    for (int i = 0; i < 4; i++)
                        dev->eeprom_data[(p[0x46] + i) & 0xff] = p[0x48 + i];
                    val &= 0x7f;
                } else
                    val |= 0x80;
                dev->pci[0][0x47] = dev->pci[1][0x47] = val;
            }
            break;
        case 0x48:
        case 0x49:
        case 0x4a:
        case 0x4b:
            if (bt_is878(dev))
                dev->pci[0][addr] = dev->pci[1][addr] = val;
            break;
        case 0x50:
            if (bt_is878(dev) && (((val & 0x03) == 0x00) || ((val & 0x03) == 0x03)))
                p[0x50] = val & 0x03;
            break;
        default:
            break;
    }
}

static void
bt_pci_init(bt848_t *dev)
{
    static const uint16_t ids[] = { 0x0350, 0x0350, 0x0351, 0x036e };
    static const uint8_t  revs[] = { 0x11, 0x12, 0x12, 0x11 };

    for (int f = 0; f < bt_funcs(dev); f++) {
        uint8_t *p = dev->pci[f];

        memset(p, 0, 256);
        p[0x00] = 0x9e;
        p[0x01] = 0x10;
        p[0x02] = (f ? 0x0878 : ids[dev->type]) & 0xff;
        p[0x03] = (f ? 0x0878 : ids[dev->type]) >> 8;
        p[0x06] = 0x80;          /* fast back-to-back capable */
        p[0x07] = 0x02;          /* medium DEVSEL */
        p[0x08] = revs[dev->type];
        p[0x0a] = f ? 0x80 : 0x00; /* multimedia video / other */
        p[0x0b] = 0x04;
        p[0x10] = 0x08;          /* 4 KB memory, prefetchable */
        p[0x3d] = 0x01;          /* INTA */
        p[0x3e] = f ? 0x04 : 0x10;
        p[0x3f] = f ? 0xff : 0x28;

        if (bt_is878(dev)) {
            p[0x06] |= 0x10;     /* capabilities list */
            p[0x0e] = 0x80;      /* multi-function */
            p[0x34] = 0x44;
            p[0x44] = 0x03;      /* VPD */
            p[0x45] = 0x4c;
            p[0x4c] = 0x01;      /* power management, version 1.1 */
            p[0x4e] = 0x02;
            /* the subsystem IDs uploaded from the EEPROM (FCh-FFh) */
            p[0x2c] = dev->eeprom_data[0xff];
            p[0x2d] = dev->eeprom_data[0xfe];
            p[0x2e] = dev->eeprom_data[0xfd];
            p[0x2f] = dev->eeprom_data[0xfc];
        }
    }
}

/* --- The device ---------------------------------------------------------- */

static void
bt_reset(void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    bt_q_flush(&dev->video);
    bt_q_flush(&dev->audio);
    memset(&dev->video.int_stat, 0, offsetof(bt_risc_t, q) - offsetof(bt_risc_t, int_stat));
    memset(&dev->audio.int_stat, 0, offsetof(bt_risc_t, q) - offsetof(bt_risc_t, int_stat));
    dev->video.qhead = dev->video.qcount = 0;
    dev->audio.qhead = dev->audio.qcount = 0;

    bt_decoder_reset(dev);
    dev->lock_src       = NULL;
    dev->trouble_fields = 0;
    dev->noise_rng      = 0x13579bdfu;
    dev->snow_bar_y     = 0;
    dev->gpio_out       = 0;
    dev->gpio_oe       = 0;
    dev->gpio_inp      = 0;
    dev->i2c           = 0x00000003;
    dev->i2c_ack       = 0;
    dev->i2c_busy      = 0;
    dev->audio_lens    = 0;
    dev->audio_pkt     = 0;
    dev->audio_running = 0;
    dev->audio_bytes   = 0.0;

    if (dev->tuner)
        tvtuner_reset(dev->tuner);
    if (dev->msp)
        msp34xx_reset(dev->msp);
    dev->tuned  = NULL;
    dev->signal = 0;
    memset(dev->tda_regs, 0, sizeof(dev->tda_regs));
    dev->tda_regs[6]   = 0x18; /* CON3: a power-on reset sets SMU and LMU */
    dev->tda_written   = 0;
    dev->tda_sub_pending = 0;
    dev->tea_shift = dev->tea_reg = dev->tea_out = dev->tea_pins = 0;

    bt_pci_init(dev);
    mem_mapping_disable(&dev->mmio[0]);
    mem_mapping_disable(&dev->mmio[1]);
    bt_update_irq(dev);
}

static void
bt_make_bars(bt848_t *dev)
{
    /* 100% bars: white, yellow, cyan, green, magenta, red, blue, black */
    static const uint8_t yuv[8][3] = {
        { 235, 128, 128 }, { 210, 16, 146 }, { 170, 166, 16 }, { 145, 54, 34 },
        { 106, 202, 222 }, { 81, 90, 240 },  { 41, 240, 110 }, { 16, 128, 128 }
    };

    for (int x = 0; x < 720; x += 2) {
        const int b = (x * 8) / 720;

        dev->bars[x * 2]     = yuv[b][0];
        dev->bars[x * 2 + 1] = yuv[b][1];
        dev->bars[x * 2 + 2] = yuv[b][0];
        dev->bars[x * 2 + 3] = yuv[b][2];
        dev->black[x * 2]     = 16;
        dev->black[x * 2 + 1] = 128;
        dev->black[x * 2 + 2] = 16;
        dev->black[x * 2 + 3] = 128;
    }
}

static void *
bt_init(const device_t *info)
{
    bt848_t *dev = calloc(1, sizeof(bt848_t));

    dev->type       = info->local & 0xff;
    dev->video.dev  = dev;
    dev->video.func = 0;
    dev->audio.dev  = dev;
    dev->audio.func = 1;
    if (info->local >> 8) {
        const int plan = device_get_config_int("tv_plan");
        int       pal;

        dev->board = &bt_boards[info->local >> 8];
        dev->plan  = (plan > 0) ? (plan - 1) : dev->board->plan;
        pal        = (dev->plan != TV_PLAN_NTSC_AIR) && (dev->plan != TV_PLAN_NTSC_CABLE);
        dev->vin   = vinput_init_port(pal);
        dev->snow  = vinput_src_open("snow:", pal);
        dev->chans = tv_chanlist_load(device_get_config_string("tv_channels"), dev->plan, pal);
        dev->aout  = device_get_config_int("tv_audio_out");
        /* also with no cable: the 878A's audio A/D hears the board's sound */
        dev->snd = sound_source_add_stream(I_NORMAL, bt_aout_get_buffer, dev);
        dev->ain = sound_ain_add(dev, sound_source_get_rate(dev->snd));
    } else
        dev->vin = vinput_init();

    for (int i = 0; i < 256; i++) {
        dev->gamma[0][i] = (uint8_t) (pow(i / 255.0, 2.2) * 255.0 + 0.5);
        dev->gamma[1][i] = (uint8_t) (pow(i / 255.0, 2.8) * 255.0 + 0.5);
    }
    bt_make_bars(dev);

    /* the board's ID EEPROM, blank */
    dev->i2c_gpio = i2c_gpio_init("bt848_i2c");
    memset(dev->eeprom_data, 0x00, sizeof(dev->eeprom_data));
    if (dev->board && (dev->board->eeprom == EE_HAUPPAUGE))
        bt_hcw_eeprom(dev->eeprom_data, dev->board);
    else if (dev->board && (dev->board->eeprom == EE_SUBSYS)) {
        dev->eeprom_data[0xfc] = dev->board->subdevice >> 8;
        dev->eeprom_data[0xfd] = dev->board->subdevice & 0xff;
        dev->eeprom_data[0xfe] = dev->board->subvendor >> 8;
        dev->eeprom_data[0xff] = dev->board->subvendor & 0xff;
    }
    if (dev->board && (dev->board->eeprom == EE_SUBSYS) && (dev->board->subvendor == 0x1002)) {
        /* Beige: ATI's board record, as ATIVTUTW.SYS/ATIVXSTW.SYS read it
           (disassembled; no dump of a real card): 0Eh points at the record,
           the byte before it is its length, then [0] tuner type & 1Fh (1
           NTSC M, 3 PAL B/G, 4 PAL I: the driver's standards table),
           [1] bit 4 "board described here", 3:0 Fh no audio processor,
           [2] forced to 7 by the drivers (Bt8xx board).
           ATIVXSTW: with 3:0 Fh the crossbar drops its last video pin
           (S-Video) and the audio goes through the GPIO switch; 7/8 mean an
           MSP at 80h; any other value keeps S-Video but no GPIO audio
           switch. Fh is the VE as bttv knows it; for the TV Wonder no dump
           says which, and Fh keeps its sound switch. ATI's CIM
           (atiicdxx.dll, MMC setup and the TV control panel's check) reads
           the same record and names the tuner from [0] (1 = Philips FI1236
           MK1 NTSC); with no record it sees no tuner and MMC installs
           "Video In" in place of "TV" */
        dev->eeprom_data[0x0e] = 0x10;
        dev->eeprom_data[0x0f] = 0x0c;
        dev->eeprom_data[0x10] = (dev->board->plan == TV_PLAN_PAL_BG) ? 0x03 : 0x01;
        dev->eeprom_data[0x11] = 0x1f;
        dev->eeprom_data[0x12] = 0x07;
        const char *ee = getenv("BEIGE_BT_EE"); /* testing: "off=hh hh ...", hex */
        if (ee) {
            char *e;
            unsigned off = strtoul(ee, &e, 16);
            if (*e == '=')
                e++;
            while (*e && (off < sizeof(dev->eeprom_data))) {
                char *n;
                unsigned v = strtoul(e, &n, 16);
                if (n == e)
                    break;
                dev->eeprom_data[off++] = v;
                e = n;
            }
        }
    }
    if (dev->board && (dev->board->ee41 || dev->board->ee42)) {
        /* Beige: AVerMedia's tuner bytes */
        dev->eeprom_data[0x41] = dev->board->ee41;
        dev->eeprom_data[0x42] = dev->board->ee42;
    }
    dev->eeprom = i2c_eeprom_init(i2c_gpio_get_bus(dev->i2c_gpio), BT_EEPROM_ADDR, dev->eeprom_data,
                                  sizeof(dev->eeprom_data), 1);

    if (dev->board) {
        void *bus = i2c_gpio_get_bus(dev->i2c_gpio);

        if (dev->board->tuner >= 0) {
            dev->tuner = tvtuner_init(bus, dev->board->tuner_addr, dev->board->tuner);
            if (dev->board->aflags & BTA_AFC4)
                tvtuner_set_afc_idle(dev->tuner, 4);
            tvtuner_set_retune_hook(dev->tuner, bt_tuner_retuned, dev);
        }
        if (dev->board->msp >= 0)
            dev->msp = msp34xx_init(bus, 0x40, dev->board->msp);
        if (dev->board->aflags & BTA_TDA9850) {
            i2c_sethandler(bus, BT_TDA9850_ADDR, 1, bt_tda_start, bt_tda_read, bt_tda_write, bt_tda_stop, dev);
            dev->tda_on = 1;
        }
    }

    mem_mapping_add(&dev->mmio[0], 0, 0, bt_mmio0_readb, bt_mmio0_readw, bt_mmio0_readl,
                    bt_mmio0_writeb, bt_mmio0_writew, bt_mmio0_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio[1], 0, 0, bt_mmio1_readb, bt_mmio1_readw, bt_mmio1_readl,
                    bt_mmio1_writeb, bt_mmio1_writew, bt_mmio1_writel, NULL, MEM_MAPPING_EXTERNAL, dev);

    pci_add_card(PCI_ADD_NORMAL, bt_pci_read, bt_pci_write, dev, &dev->pci_slot);

    timer_add(&dev->field_timer, bt_field_timer, dev, 0);
    timer_add(&dev->i2c_timer, bt_i2c_done, dev, 0);
    timer_add(&dev->audio_timer, bt_audio_timer, dev, 0);

    bt_reset(dev);

    timer_on_auto(&dev->field_timer, bt_field_period(dev) - bt_vblank_period(dev));
    if (bt_is878(dev))
        timer_on_auto(&dev->audio_timer, 1000.0);

    return dev;
}

static void
bt_close(void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    bt_q_flush(&dev->video);
    bt_q_flush(&dev->audio);
    if (dev->snd)
        sound_source_remove(dev->snd);
    sound_ain_remove(dev->ain, dev);
    vinput_src_activate(dev->asrc, 0);
    free(dev->a_buf);
    if (dev->vin && dev->board)
        vinput_set_source(dev->vin, NULL);
    if (dev->tda_on)
        i2c_removehandler(i2c_gpio_get_bus(dev->i2c_gpio), BT_TDA9850_ADDR, 1, bt_tda_start, bt_tda_read, bt_tda_write,
                          bt_tda_stop, dev);
    tvtuner_close(dev->tuner);
    msp34xx_close(dev->msp);
    tv_chanlist_close(dev->chans);
    vinput_src_close(dev->snow);
    i2c_eeprom_close(dev->eeprom);
    i2c_gpio_close(dev->i2c_gpio);
    vinput_close(dev->vin);
    free(dev);
}

static const device_config_t bt848_config[] = {
    // clang-format off
    {
        .name           = "vin_source",
        .description    = "Video input",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = VINPUT_BARS,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None (no signal)",              .value = VINPUT_NONE },
            { .description = "Test pattern (colour bars)",    .value = VINPUT_BARS },
            { .description = "Raw YUYV 4:2:2 file (looped)", .value = VINPUT_FILE },
            { .description = ""                                                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "vin_standard",
        .description    = "Video input standard",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "NTSC (720x480, 59.94 fields/s)", .value = 0 },
            { .description = "PAL (720x576, 50 fields/s)",     .value = 1 },
            { .description = ""                                          }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "vin_file",
        .description    = "Video input file",
        .type           = CONFIG_FNAME,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = VINPUT_FILE_FILTER,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t bt_tv_config[] = {
    // clang-format off
    {
        .name           = "tv_channels",
        .description    = "Channel list (M3U)",
        .type           = CONFIG_FNAME,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = "Channel lists (*.m3u *.m3u8)|*.m3u,*.m3u8",
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_plan",
        .description    = "Channel plan",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The tuner's own",                         .value = 0 },
            { .description = "PAL B/G (Western Europe: E2-E69, S1-S41)", .value = TV_PLAN_PAL_BG + 1 },
            { .description = "PAL I (UK, Ireland: 21-69)",              .value = TV_PLAN_PAL_I + 1 },
            { .description = "PAL D/K (Eastern Europe: R1-R12, 21-69)", .value = TV_PLAN_PAL_DK + 1 },
            { .description = "PAL D/K (China: DS-1 to DS-68)",          .value = TV_PLAN_PAL_DK_CN + 1 },
            { .description = "NTSC broadcast (2-69)",                   .value = TV_PLAN_NTSC_AIR + 1 },
            { .description = "NTSC cable (1-125)",                      .value = TV_PLAN_NTSC_CABLE + 1 },
            { .description = ""                                                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_audio_out",
        .description    = "Audio out cable",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = BT_AOUT_LINE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "To the sound card's line input", .value = BT_AOUT_LINE },
            { .description = "To the sound card's CD input", .value = BT_AOUT_CD   },
            { .description = "Straight to the host",         .value = BT_AOUT_HOST },
            { .description = "Not connected",                .value = BT_AOUT_NONE },
            { .description = ""                                                    }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

#define BT_TV_DEVICE(dev_name, full_name, int_name, chip, board) \
    const device_t dev_name = {                                 \
        .name          = full_name,                             \
        .internal_name = int_name,                              \
        .flags         = DEVICE_PCI,                            \
        .local         = ((board) << 8) | (chip),               \
        .init          = bt_init,                               \
        .close         = bt_close,                              \
        .reset         = bt_reset,                              \
        .available     = NULL,                                  \
        .speed_changed = NULL,                                  \
        .force_redraw  = NULL,                                  \
        .config        = bt_tv_config                           \
    }

BT_TV_DEVICE(wintv_pci_device, "Hauppauge WinTV-PCI (60124, PAL B/G)", "wintv_pci", BT_BT848, BT_BOARD_WINTV_PCI);
BT_TV_DEVICE(miro_pctv_device, "miro PCTV (Bt848, PAL B/G)", "miro_pctv", BT_BT848, BT_BOARD_MIRO_PCTV);
BT_TV_DEVICE(pctv_pro_device, "Pinnacle PCTV Pro (board 4.0, FM1216/I)", "pctv_pro", BT_878A, BT_BOARD_PCTV_PRO4);
BT_TV_DEVICE(pctv_pro_21_device, "Pinnacle PCTV Pro (board 2.1, TSA5523)", "pctv_pro_21", BT_878A, BT_BOARD_PCTV_PRO2);
BT_TV_DEVICE(playtv_pro_device, "Prolink PixelView PlayTV Pro (PV-BT878P+ rev. 9B-9D, FM1216)", "playtv_pro", BT_878A, BT_BOARD_PLAYTV_PRO);
BT_TV_DEVICE(ati_tvwonder_device, "ATI TV Wonder (878A, NTSC)", "ati_tvwonder", BT_878A, BT_BOARD_TVWONDER);
BT_TV_DEVICE(ati_tvwonder_ve_device, "ATI TV Wonder VE (878A, PAL B/G)", "ati_tvwonder_ve", BT_878A, BT_BOARD_TVWONDER_VE);
BT_TV_DEVICE(avertv98_device, "AVerMedia AVerTV98 (Bt848, PAL B/G)", "avertv98", BT_BT848, BT_BOARD_AVERTV98);
BT_TV_DEVICE(avertv_stereo_device, "AVerMedia AVerTV Stereo / TVCapture 98 (878A, PAL B/G)", "avertv_stereo", BT_878A, BT_BOARD_AVER_STEREO);
BT_TV_DEVICE(avertv_studio_device, "AVerMedia AVerTV Studio / TVPhone 98 (878A, FM1216)", "avertv_studio", BT_878A, BT_BOARD_AVER_STUDIO);
BT_TV_DEVICE(wincast_tv_device, "Hauppauge WinCast/TV (Bt848, NTSC)", "wincast_tv", BT_BT848, BT_BOARD_WINCAST);
BT_TV_DEVICE(flyvideo_ez_device, "LifeView FlyVideo EZ / II (Bt848, PAL B/G)", "flyvideo_ez", BT_BT848, BT_BOARD_FLYVIDEO_EZ);
BT_TV_DEVICE(flyvideo98_device, "LifeView FlyVideo 98FM (LR50, 878A, FM1216)", "flyvideo98", BT_878A, BT_BOARD_FLYVIDEO_98);
BT_TV_DEVICE(vhx_device, "AIMS Lab Video Highway Xtreme (Bt848, NTSC, TEA5757 FM)", "vhx", BT_BT848, BT_BOARD_VHX);
BT_TV_DEVICE(vhx_samsung_device, "AIMS Lab Video Highway Xtreme (Bt848, NTSC, Samsung tuner, TEA5757 FM)", "vhx_samsung", BT_BT848, BT_BOARD_VHX_SAMSUNG);
BT_TV_DEVICE(pv_bt878p_4c_device, "Prolink PixelView PV-BT878P+ rev. 4C/8E (878A, PAL I, FM)", "pv_bt878p_4c", BT_878A, BT_BOARD_PV_4C);
BT_TV_DEVICE(pv_bt878p_4e_device, "Prolink PixelView PV-BT878P+ rev. 4E / PlayTV PAK (878A, PAL I)", "pv_bt878p_4e", BT_878A, BT_BOARD_PV_4E);
BT_TV_DEVICE(pv_bt878p_2e_device, "Prolink PixelView PV-BT878P+ rev. 2E/2F (878A, FM)", "pv_bt878p_2e", BT_878A, BT_BOARD_PV_2E);
BT_TV_DEVICE(pv_bt848p_device, "Prolink PixelView PlayTV Pro PV-BT848P+ (Bt848, FM)", "pv_bt848p", BT_BT848, BT_BOARD_PV_848);
BT_TV_DEVICE(avertv_go_fm_device, "AVerMedia AVerTV GO with FM (878A, NTSC, FM1236 MK2)", "avertv_go_fm", BT_878A, BT_BOARD_AVERTV_GO_FM);
BT_TV_DEVICE(avertv_go_device, "AVerMedia AVerTV GO (878A, NTSC, FI1236 MK2)", "avertv_go", BT_878A, BT_BOARD_AVERTV_GO);

#define BT_DEVICE(dev_name, full_name, int_name, loc)     \
    const device_t dev_name = {                          \
        .name          = full_name,                      \
        .internal_name = int_name,                       \
        .flags         = DEVICE_PCI,                     \
        .local         = (loc),                          \
        .init          = bt_init,                        \
        .close         = bt_close,                       \
        .reset         = bt_reset,                       \
        .available     = NULL,                           \
        .speed_changed = NULL,                           \
        .force_redraw  = NULL,                           \
        .config        = bt848_config                    \
    }

BT_DEVICE(bt848_device, "Brooktree Bt848", "bt848", BT_BT848);
BT_DEVICE(bt848a_device, "Brooktree Bt848A", "bt848a", BT_BT848A);
BT_DEVICE(bt849a_device, "Brooktree Bt849A", "bt849a", BT_BT849A);
BT_DEVICE(cx878a_device, "Conexant Fusion 878A", "cx878a", BT_878A);
