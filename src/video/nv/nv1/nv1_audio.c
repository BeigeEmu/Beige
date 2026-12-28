/*
 * Beige: NVIDIA NV1 / SGS-Thomson STG2000 -- PAUDIO, the audio engine.
 *
 * No document describes it (envytools' nv1-paudio is all "todo"); this is
 * what NVRM.VXD expects of it, read from the NVRM on Diamond's Edge 3D CD
 * 2.00 (\NV\NVRM.VXD, which carries Watcom symbols: auInitXferOut_,
 * auStartXferOut_, auServicePlayLists_, auInitXferNote_, stateAu_...).
 *
 * The engine walks three linked lists of objects in RAMIN, every codec
 * frame: PAUDIO 800h heads the capture ("in") list, 804h the wave-out list,
 * 808h the wavetable-note list (0: empty). An object is a run of 16-byte
 * instances; instance n is RAMIN n << 4 (BAR0 700000h + n * 16). Wave-out
 * and capture objects are 64 bytes, notes 128.
 *
 * Wave out (NVRM's offsets):
 *   00h  status, the engine's (NVRM writes 70000000h at start)
 *   04h  the frame being played (NVRM's GetPosition reads it, in frames)
 *   0Ch  15:0 the next object's instance; 31:16 NVRM's event acknowledges
 *   10h  master gain, 31:16 left, 15:0 right (1000h = unity)
 *   14h  frame step, 16.16 (sample rate / codec rate x adjust)
 *   18h  gain, 31:16 left, 15:0 right (1000h = unity)
 *   1Ch  control: 29:28 format (0 16-bit signed, 3 8-bit unsigned: what
 *        NVMM.DRV sends for 16- and 8-bit PCM; 1 and 2, also a byte a sample
 *        to NVRM, taken as mu-law and A-law), 30 stereo, 24/25 buffer 0/1 handed over (toggled by NVRM),
 *        26/27 buffer 0/1 valid, 17:16 / 19:18 the start's misalignment
 *   24h  buffer 0: 15:0 the data's DMA object instance, 31:16 another (the
 *        notify object?); 28h start frame; 2Ch end frame (exclusive)
 *   30h-38h buffer 1, the same
 * A buffer is the engine's while bit 24+n of 00h differs from that of 1Ch;
 * once played the engine toggles its 00h bit back, toggles event bit 20+n
 * of 00h (pending while it differs from 0Ch's; NVRM acknowledges by
 * toggling 0Ch's) and raises PAUDIO INTR_0 bit 0. NVRM's handler
 * (auServicePlayLists) then calls the buffer's completion.
 *
 * Notes (wavetable voices, used for MIDI): 00h status (E0000000h at start),
 * 04h the engine's current level (NVRM kills the quietest note, the lowest
 * 04h, when out of voices), 0Ch the step, 20h link + acknowledges, 24h master
 * gain, 28h control (as 1Ch above; bit 24 "playing", toggled by the engine
 * when the note ends), 2Ch DMA object, 4Ch start, 5Ch end, 54h/58h the loop's
 * start/end, 48h gain, 30h-38h start and stop-looping times (PTIMER's
 * bits 63:16: 30h 15:0 / 31:16 the start's / stop-looping's bits 31:16, 34h /
 * 38h their bits 63:32), 3Ch 31:16 + 44h the release time, 60h attack
 * (15:0) / decay (31:16) rates, 64h release (15:0) / sustain (31:16) rates,
 * 68h 15:0 sustain level, 31:16 portamento, 50h the step asked for (0Ch
 * glides to it), 6Ch-74h vibrato and tremolo, 3Ch 15:0 / 40h their start.
 *
 * Interrupts: INTR_0 (300100h) bit 0 buffer events; INTR_1 (300104h) bit 0
 * once per pass over the lists (NVRM enables it while it has objects to
 * reclaim, then frees them: they are off the lists by then), bits 8/12 the
 * engine behind its budget / a frame lost (au_frame).
 *
 * The engine feeds the codec (the AD1848-class part at 300500h, run by the
 * driver in PIO mode); here the mix goes to the host at the codec's rate
 * (its I8 clock and format), converted to 48 kHz.
 *
 * BEIGE_NV1_AUDIO_MIPS=<n> sets the engine's speed (350; for tests of the budget).
 * BEIGE_NV1_AUDIO_WAV=<file> writes the engine's output (16-bit stereo at
 * the codec's rate, only while it has objects) to a WAV file, debug_cmd
 * "dev audio wav <file>" starts a new one; "dev audio" dumps the lists,
 * "dev audio log N" logs the next N buffers and notes started.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/plat.h>
#include <beige/rom.h>
#include <beige/sound.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>

#include "cpu.h"

#include "nv1.h"

#define PAUDIO_INTR_0  0x300100
#define PAUDIO_INTR_1  0x300104
#define PAUDIO_HEAD_IN   0x800
#define PAUDIO_HEAD_OUT  0x804
#define PAUDIO_HEAD_NOTE 0x808

#define AU_RING   16384 /* frames at the codec's rate */
#define AU_IN_RING 16384 /* host input frames */
#define AU_TICK_US 1000 /* the engine runs in 1 ms steps */

/* The engine's budget (datasheet 3.4: "Hardware 350MIPS Audio Engine
   supporting 32 channels of 16-bit wavetable sound", "up to 50 channels of
   digital audio"): instructions a frame, and what a note or a wave stream
   costs, taken so that 32 notes or 50 streams fill a 22.05 kHz frame. */
#define AU_MIPS      350000000.0
#define AU_COST_NOTE (AU_MIPS / (32.0 * 22050.0))
#define AU_COST_PCM  (AU_MIPS / (50.0 * 22050.0))
/* Only objects with work cost anything: a wave stream with a buffer handed
   over, a note not yet given back (control/status bits 24/25 differ). */
#define AU_BUSY(inst, ctl_off, mask) (((OW(inst, 0x00) ^ OW(inst, ctl_off)) >> 24) & (mask))

/* A note's LFO state, the engine's own (NVRM zeroes nothing it could hold). */
typedef struct au_note_state_t {
    uint32_t vph, tph; /* vibrato, tremolo phase: a cycle is 2^22 */
    uint32_t ramp;     /* their attack, 0..10000h */
} au_note_state_t;

typedef struct nv1_audio_t {
    nv1_t     *nv1;
    pc_timer_t timer;
    double     acc;     /* codec frames owed */
    int        rate;    /* codec frame rate */

    int16_t  ring[AU_RING * 2];
    uint32_t wr, rd;    /* frames */
    double   rd_frac;
    int16_t  last[2];

    /* Recording: host input frames, read at the codec's rate. */
    int      in_started;
    int16_t  in_ring[AU_IN_RING * 2];
    uint32_t in_wr, in_rd;
    double   in_frac;
    int      in_rate;
    int      in_primed;

    double   debt;      /* budget: instructions the engine is behind */
    double   mips;      /* its speed (BEIGE_NV1_AUDIO_MIPS, for tests) */
    /* Budget statistics since the last "dev audio" (frames, over budget,
       lost; peaks of busy streams, notes started, notes waiting to start,
       objects on the note list; the highest cost a frame). */
    uint32_t st_frames, st_over, st_lost;
    int      st_streams, st_started, st_waiting, st_listed;
    double   st_cost;

    au_note_state_t *ns; /* by instance */

    int      log_left;  /* "dev audio log N" */
    FILE    *wav;
    uint32_t wav_frames;
    void *src_snd; /* its sound source, at the host rate */
} nv1_audio_t;

static nv1_audio_t *au_of(nv1_t *nv1) { return (nv1_audio_t *) nv1->audio; }

#define PA(off) (nv1->r_paudio[(off) >> 2])

static void
au_log(nv1_audio_t *au, const char *fmt, ...)
{
    if (au->log_left <= 0)
        return;
    au->log_left--;
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    pclog("%s", buf);
}

/* RAMIN words (the instance window at BAR0 700000h). */
static uint32_t
ri_rd(nv1_t *nv1, uint32_t addr)
{
    uint32_t v = nv1_ramin_to_vram(nv1, addr) & ~3u;
    nv1_batch_touch(nv1, v, 4);
    return *(uint32_t *) &nv1->svga.vram[v];
}

static void
ri_wr(nv1_t *nv1, uint32_t addr, uint32_t val)
{
    uint32_t v = nv1_ramin_to_vram(nv1, addr) & ~3u;
    nv1_batch_touch(nv1, v, 4);
    *(uint32_t *) &nv1->svga.vram[v]   = val;
}

#define OW(inst, off)      ri_rd(nv1, ((inst) << 4) + (off))
#define OWW(inst, off, v)  ri_wr(nv1, ((inst) << 4) + (off), (v))

/* A DMA object as PDMA reads it (rnndb nv1_pdma): FLAGS (11:0 the offset
   into the first page, bit 16 present), LIMIT, then a word per page. Out of
   reach while BUS_MASTER in the PCI command is clear. */
static int
au_dma_xlat(nv1_t *nv1, uint32_t inst, uint32_t off, uint32_t *phys)
{
    uint32_t base  = (inst & 0xffff) << 4;
    uint32_t flags = ri_rd(nv1, base);
    if (!nv1_bus_master(nv1) || !(flags & 0x10000) || off > ri_rd(nv1, base + 4))
        return 0;
    off += flags & 0xfff;
    uint32_t pte = ri_rd(nv1, base + 8 + (off >> 12) * 4);
    if (!(pte & 1))
        return 0;
    *phys = (pte & ~0xfffu) | (off & 0xfff);
    return 1;
}

static uint8_t
au_dma_rd8(nv1_t *nv1, uint32_t inst, uint32_t off)
{
    uint32_t p;
    return au_dma_xlat(nv1, inst, off, &p) ? mem_readb_phys(p) : 0;
}

static void
au_dma_wr8(nv1_t *nv1, uint32_t inst, uint32_t off, uint8_t v)
{
    uint32_t p;
    if (au_dma_xlat(nv1, inst, off, &p))
        mem_writeb_phys(p, v);
}

static int16_t
au_ulaw(uint8_t b)
{
    b        = ~b;
    int t    = (((b & 0x0f) << 3) + 0x84) << ((b & 0x70) >> 4);
    return (int16_t) ((b & 0x80) ? (0x84 - t) : (t - 0x84));
}

static int16_t
au_alaw(uint8_t b)
{
    b ^= 0x55;
    int t = (b & 0x0f) << 4;
    int s = (b & 0x70) >> 4;
    if (s == 0)
        t += 8;
    else
        t = (t + 0x108) << (s - 1);
    return (int16_t) ((b & 0x80) ? t : -t);
}

/* A sample byte: from the DMA object, or with control bit 31 from the frame
   buffer at that offset (Diamond's DOS support loads its MIDI bank into the
   frame buffer of a card with more than 1 MB and gives its notes bit 31 and
   no DMA object: inferred from the bank's samples found there). */
static uint8_t
au_src_rd8(nv1_t *nv1, uint32_t ctl, uint32_t dma, uint32_t off)
{
    if (ctl & 0x80000000) {
        nv1_batch_touch(nv1, off & (nv1->vram_size - 1), 1);
        return nv1->svga.vram[off & (nv1->vram_size - 1)];
    }
    return au_dma_rd8(nv1, dma, off);
}

/* One frame (left, right) of a buffer: format 29:28 / stereo bit 30 of the
   control word, frame index in the DMA object (or the frame buffer). */
static void
au_fetch(nv1_t *nv1, uint32_t ctl, uint32_t dma, uint32_t frame, int *l, int *r)
{
    int fmt    = (ctl >> 28) & 3;
    int stereo = (ctl >> 30) & 1;
    int bps    = fmt ? 1 : 2;
    uint32_t a = frame * bps * (stereo + 1);
    int s[2];
    for (int c = 0; c <= stereo; c++, a += bps) {
        if (fmt == 0)
            s[c] = (int16_t) (au_src_rd8(nv1, ctl, dma, a) | (au_src_rd8(nv1, ctl, dma, a + 1) << 8));
        else if (fmt == 3)
            s[c] = (int8_t) (au_src_rd8(nv1, ctl, dma, a) ^ 0x80) * 256;
        else if (fmt == 1)
            s[c] = au_ulaw(au_src_rd8(nv1, ctl, dma, a));
        else
            s[c] = au_alaw(au_src_rd8(nv1, ctl, dma, a));
    }
    *l = s[0];
    *r = stereo ? s[1] : s[0];
}

/* ------------------------------------------------------------------------ */
/* Wave out                                                                 */
/* ------------------------------------------------------------------------ */

/* The engine's own state in status bits NVRM never looks at (it compares
   only 25:16 and, for notes, 30:29 and 19): bit 0 the buffer being played,
   bit 1 its start loaded; 08h the frame's 16-bit fraction. */
static void
au_out_frame(nv1_t *nv1, uint32_t inst, int *mix_l, int *mix_r, int *irq)
{
    uint32_t w0  = OW(inst, 0x00);
    uint32_t ctl = OW(inst, 0x1c);
    int      cur = w0 & 1;

    if (!(((w0 ^ ctl) >> (24 + cur)) & 1)) {
        if (!(((w0 ^ ctl) >> (25 - cur)) & 1))
            return; /* nothing handed over: silence */
        cur = !cur;
        w0  = (w0 & ~3u) | cur;
    }
    uint32_t bo  = cur ? 0x30 : 0x24;
    uint32_t pos = OW(inst, 0x04);
    uint32_t frc = OW(inst, 0x08);
    if (!(w0 & 2)) {
        pos = OW(inst, bo + 4);
        frc = 0;
        w0 |= 2;
        au_log(au_of(nv1), "NV1 audio: out %04X buffer %d dma %04X frames %X-%X ctl %08X step %08X gain %08X/%08X\n",
               inst, cur, OW(inst, bo) & 0xffff, pos, OW(inst, bo + 8), ctl, OW(inst, 0x14), OW(inst, 0x18), OW(inst, 0x10));
    }

    int l, r;
    au_fetch(nv1, ctl, OW(inst, bo) & 0xffff, pos, &l, &r);
    uint32_t g  = OW(inst, 0x18);
    uint32_t m  = OW(inst, 0x10);
    *mix_l += (int) (((int64_t) l * (g >> 16) * (m >> 16)) >> 24);
    *mix_r += (int) (((int64_t) r * (g & 0xffff) * (m & 0xffff)) >> 24);

    frc += OW(inst, 0x14);
    pos += frc >> 16;
    frc &= 0xffff;
    if (pos >= OW(inst, bo + 8)) {
        /* Played: give the buffer back and flag its event. */
        uint32_t ack = OW(inst, 0x0c);
        w0 ^= 1u << (24 + cur);
        if (!(((w0 ^ ack) >> (20 + cur)) & 1))
            w0 ^= 1u << (20 + cur);
        w0 = (w0 & ~3u) | (cur ^ 1);
        *irq |= 1;
    }
    OWW(inst, 0x00, w0);
    OWW(inst, 0x04, pos);
    OWW(inst, 0x08, frc);
}

/* ------------------------------------------------------------------------ */
/* Capture                                                                  */
/* ------------------------------------------------------------------------ */

static uint8_t
au_to_ulaw(int s)
{
    int sign = (s < 0) ? 0x80 : 0;
    if (s < 0)
        s = -s;
    if (s > 32635)
        s = 32635;
    s += 0x84;
    int e = 7;
    for (int m = 0x4000; e > 0 && !(s & m); m >>= 1)
        e--;
    return (uint8_t) ~(sign | (e << 4) | ((s >> (e + 3)) & 0x0f));
}

static uint8_t
au_to_alaw(int s)
{
    int sign = (s >= 0) ? 0x80 : 0;
    if (s < 0)
        s = -s - 1;
    if (s > 32767)
        s = 32767;
    int e = 7;
    for (int m = 0x4000; e > 0 && !(s & m); m >>= 1)
        e--;
    int mant = (e ? (s >> (e + 3)) : (s >> 4)) & 0x0f;
    return (uint8_t) ((sign | (e << 4) | mant) ^ 0x55);
}

/* The host's input, one frame at the codec's rate (the AudioPCI's scheme:
   40 ms in hand before reading, silence while short). The codec's input
   control I0/I1 applies: gain 3:0 in 1.5 dB steps, bit 5 the microphone's
   +20 dB when the source (7:6) is the microphone. */
static void
au_in_sample(nv1_t *nv1, nv1_audio_t *au, int *l, int *r)
{
    *l = *r = 0;
    if (!au->in_started)
        return;
    uint32_t avail = au->in_wr - au->in_rd;
    if (!au->in_primed && avail >= (uint32_t) (au->in_rate / 25))
        au->in_primed = 1;
    if (!au->in_primed || avail < 2) {
        au->in_primed = 0;
        return;
    }
    uint32_t i0 = au->in_rd % AU_IN_RING, i1 = (au->in_rd + 1) % AU_IN_RING;
    double   f  = au->in_frac;
    double   s[2];
    s[0] = au->in_ring[i0 * 2] * (1.0 - f) + au->in_ring[i1 * 2] * f;
    s[1] = au->in_ring[i0 * 2 + 1] * (1.0 - f) + au->in_ring[i1 * 2 + 1] * f;
    au->in_frac += (double) au->in_rate / (double) au->rate;
    while (au->in_frac >= 1.0 && (au->in_wr - au->in_rd) > 1) {
        au->in_frac -= 1.0;
        au->in_rd++;
    }
    if (au->in_frac >= 1.0)
        au->in_frac = 0.0;
    for (int c = 0; c < 2; c++) {
        uint8_t ic = nv1->codec_regs[c];
        double  db = (ic & 0x0f) * 1.5 + ((((ic >> 6) & 3) == 2 && (ic & 0x20)) ? 20.0 : 0.0);
        double  v  = s[c] * pow(10.0, db / 20.0);
        if (v > 32767.0)
            v = 32767.0;
        else if (v < -32768.0)
            v = -32768.0;
        *(c ? r : l) = (int) v;
    }
}

static void
au_put_buffer(int16_t *buffer, int len, void *priv)
{
    nv1_audio_t *au      = priv;
    const int    cap_rate = sound_backend_input_get_rate();
    if (!au->in_started)
        return;
    au->in_rate = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    for (int c = 0; c < len; c++) {
        uint32_t i            = au->in_wr % AU_IN_RING;
        au->in_ring[i * 2]     = buffer[c * 2];
        au->in_ring[i * 2 + 1] = buffer[c * 2 + 1];
        au->in_wr++;
    }
    uint32_t keep = (uint32_t) (au->in_rate / 4);
    if (keep > AU_IN_RING / 2)
        keep = AU_IN_RING / 2;
    if (au->in_wr - au->in_rd > keep) {
        au->in_rd   = au->in_wr - keep / 2;
        au->in_frac = 0.0;
    }
}

/* The host's input is open only while the capture list has objects. */
static void
au_in_input(nv1_audio_t *au, int on)
{
    if (on && !au->in_started) {
        au->in_wr = au->in_rd = 0;
        au->in_frac           = 0.0;
        au->in_primed         = 0;
        sound_in_start_input();
        au->in_started = 1;
    } else if (!on && au->in_started) {
        sound_in_stop_input();
        au->in_started = 0;
    }
}

/* Capture objects (auInitXferIn/auStartXferIn): as wave out but for the
   control word at 10h, the step at 18h (auLoadSampleRateIn) and the buffers
   at 1Ch-24h / 28h-30h. Each frame stores the codec's input (in_l, in_r)
   in the object's format. */
static void
au_in_frame(nv1_t *nv1, uint32_t inst, int in_l, int in_r, int *irq)
{
    uint32_t w0  = OW(inst, 0x00);
    uint32_t ctl = OW(inst, 0x10);
    int      cur = w0 & 1;

    if (!(((w0 ^ ctl) >> (24 + cur)) & 1)) {
        if (!(((w0 ^ ctl) >> (25 - cur)) & 1))
            return;
        cur = !cur;
        w0  = (w0 & ~3u) | cur;
    }
    uint32_t bo  = cur ? 0x28 : 0x1c;
    uint32_t pos = OW(inst, 0x04);
    uint32_t frc = OW(inst, 0x08);
    if (!(w0 & 2)) {
        pos = OW(inst, bo + 4);
        frc = 0;
        w0 |= 2;
        au_log(au_of(nv1), "NV1 audio: in %04X buffer %d dma %04X frames %X-%X ctl %08X w0 %08X step %08X words %08X %08X %08X %08X\n",
               inst, cur, OW(inst, bo) & 0xffff, pos, OW(inst, bo + 8), ctl, w0, OW(inst, 0x18), OW(inst, 0x0c), OW(inst, 0x14),
               OW(inst, 0x34), OW(inst, 0x38));
    }
    int      fmt    = (ctl >> 28) & 3;
    int      stereo = (ctl >> 30) & 1;
    int      bps    = fmt ? 1 : 2;
    uint32_t bpf    = bps * (stereo + 1);
    uint32_t dma    = OW(inst, bo) & 0xffff;
    for (int c = 0; c <= stereo; c++) {
        int      s = stereo ? (c ? in_r : in_l) : (in_l + in_r) / 2;
        uint32_t a = pos * bpf + c * bps;
        if (fmt == 0) {
            au_dma_wr8(nv1, dma, a, s & 0xff);
            au_dma_wr8(nv1, dma, a + 1, (s >> 8) & 0xff);
        } else if (fmt == 3)
            au_dma_wr8(nv1, dma, a, (uint8_t) ((s >> 8) ^ 0x80));
        else if (fmt == 1)
            au_dma_wr8(nv1, dma, a, au_to_ulaw(s));
        else
            au_dma_wr8(nv1, dma, a, au_to_alaw(s));
    }

    frc += OW(inst, 0x18) ? OW(inst, 0x18) : 0x10000; /* auLoadSampleRateIn */
    pos += frc >> 16;
    frc &= 0xffff;
    if (pos >= OW(inst, bo + 8)) {
        uint32_t ack = OW(inst, 0x0c);
        w0 ^= 1u << (24 + cur);
        if (!(((w0 ^ ack) >> (20 + cur)) & 1))
            w0 ^= 1u << (20 + cur);
        w0 = (w0 & ~3u) | (cur ^ 1);
        *irq |= 1;
    }
    OWW(inst, 0x00, w0);
    OWW(inst, 0x04, pos);
    OWW(inst, 0x08, frc);
}

/* ------------------------------------------------------------------------ */
/* Notes                                                                    */
/* ------------------------------------------------------------------------ */

/* A note's times are PTIMER's bits 63:16: a word with bits 63:32 and a
   half word with 31:16 (NVRM copies a time object's TIME_HIGH and the top
   of its TIME_LOW; MIDI notes come with start times a quarter second apart
   by 0EE3h there). All ones is "none": NVRM's default for a note with no
   time object (it then starts at once, is never released or stopped
   looping by time). */
#define AU_NO_TIME 0xffffffffffff0000ull

static uint64_t
au_time(uint32_t bits31_16, uint32_t bits63_32)
{
    return ((uint64_t) bits63_32 << 32) | ((uint64_t) (bits31_16 & 0xffff) << 16);
}

/* NVRM's auConvertAttackRate/RetreatRate inverted, with its 44.1 kHz
   tables: a code is 0FFFFh << k (k = 1..15) at time t[k], interpolated
   between, linear below 8000h; 0 is "never". The tables' unit is taken as
   100 ns (what makes the General MIDI bank's envelopes musical: a piano's
   decay of seconds, its release of half a second, a drum's of 0.3 s).
   At 22.05 kHz NVRM uses the tables a step slower: the engine counts
   frames, so a code lasts twice as long. Returns seconds, < 0 for never. */
static double
au_rate_s(uint16_t code, int attack, int rate44)
{
    static const uint32_t att44[16] = { 2029227392u, 1014613184u, 507306112u, 253652576u, 126825800u, 63412416u,
                                        31705726u, 15852379u, 7925705u, 3962369u, 1980700u, 989866u, 494448u,
                                        246739u, 122884u, 60954u };
    static const uint32_t ret44[16] = { 3431637504u, 1715817984u, 857908160u, 428953248u, 214475808u,
                                        107237088u, 53617724u, 26808044u, 13403204u, 6700784u, 3349573u,
                                        1673968u, 836165u, 417262u, 207810u, 103080u };
    const uint32_t *t = attack ? att44 : ret44;
    double          u;
    if (code == 0)
        return -1.0;
    if (code < 0x8000)
        u = (double) code * t[15] / 32768.0;
    else {
        int k = 15;
        while (k > 1 && code >= (uint16_t) (0xffff << (k - 1)))
            k--;
        uint32_t lo = (uint16_t) (0xffff << k), hi = (uint16_t) (0xffff << (k - 1));
        u = t[k] + (double) (code - lo) * ((double) t[k - 1] - t[k]) / (double) (hi - lo);
    }
    return u * 1e-7 * (rate44 ? 1.0 : 2.0);
}

/* A note frame. The envelope (inferred; see the report): attack linear
   from 0 to full, decay exponential (a retreat time is a 96 dB fall) down
   to the sustain level (68h), then the sustain rate's fall, and the release
   rate's once PTIMER passes the release time; the note ends below -96 dB or
   at the sample's end. Level in 04h (16.8), state in status bits 3:2 (0
   attack, 1 decay, 2 sustain, 3 release), bit 4 started; position in 08h,
   its fraction in 10h. */
static void
au_note_frame(nv1_t *nv1, nv1_audio_t *au, uint32_t inst, uint64_t now, int *mix_l, int *mix_r, int *irq)
{
    uint32_t w0  = OW(inst, 0x00);
    uint32_t ctl = OW(inst, 0x28);

    if (!(((w0 ^ ctl) >> 24) & 1))
        return; /* ended */

    if (!(w0 & 0x10)) {
        uint64_t start = au_time(OW(inst, 0x30), OW(inst, 0x34));
        if (start != AU_NO_TIME && (now & ~0xffffull) < start)
            return;
        w0 = (w0 & ~0x3cu) | 0x10;
        OWW(inst, 0x04, 0);
        OWW(inst, 0x08, OW(inst, 0x4c)); /* frame */
        OWW(inst, 0x10, 0);              /* fraction */
        memset(&au->ns[inst & 0xffff], 0, sizeof(au_note_state_t));
        au_log(au, "NV1 audio: note %04X dma %04X %X-%X loop %X-%X ctl %08X step %08X gain %08X/%08X/%08X env %08X %08X %08X start %04X:%08X rel %04X:%08X stop %04X:%08X vib %08X %08X %08X\n",
               inst, OW(inst, 0x2c) & 0xffff, OW(inst, 0x4c), OW(inst, 0x5c), OW(inst, 0x54), OW(inst, 0x58), ctl,
               OW(inst, 0x0c), OW(inst, 0x48), OW(inst, 0x24), OW(inst, 0x1c), OW(inst, 0x60), OW(inst, 0x64), OW(inst, 0x68),
               OW(inst, 0x30) & 0xffff, OW(inst, 0x34), OW(inst, 0x3c) >> 16, OW(inst, 0x44), OW(inst, 0x30) >> 16, OW(inst, 0x38),
               OW(inst, 0x6c), OW(inst, 0x70), OW(inst, 0x74));
    }

    int      rate44 = au->rate > 30000;
    uint32_t lvl    = OW(inst, 0x04);
    int      st     = (w0 >> 2) & 3;
    uint64_t rel    = au_time(OW(inst, 0x3c) >> 16, OW(inst, 0x44));
    uint32_t env60 = OW(inst, 0x60), env64 = OW(inst, 0x64);
    uint32_t sus   = (OW(inst, 0x68) & 0xffff) << 8;
    const uint32_t full = 0xffffu << 8;

    if (st != 3 && rel != AU_NO_TIME && (now & ~0xffffull) >= rel) {
        st = 3;
        au_log(au, "NV1 audio: note %04X released, level %06X, pos %X, stop %04X:%08X, now %llX\n", inst, lvl,
               OW(inst, 0x08), OW(inst, 0x30) >> 16, OW(inst, 0x38), (unsigned long long) now);
    }
    double fs = (double) au->rate;
    switch (st) {
        case 0: { /* attack: linear to full */
            double t = au_rate_s(env60 & 0xffff, 1, rate44);
            if (t < 0)
                break;
            double inc = full / (t * fs + 1.0);
            lvl        = (lvl + inc >= full) ? full : (uint32_t) (lvl + inc);
            if (lvl >= full)
                st = 1;
            break;
        }
        case 1:   /* decay: down to the sustain level */
        case 2:   /* sustain: down at the sustain rate */
        case 3: { /* release */
            uint16_t code = (st == 1) ? (env60 >> 16) : (st == 2) ? (env64 >> 16) : (env64 & 0xffff);
            double   t    = au_rate_s(code, 0, rate44);
            if (t >= 0)
                lvl = (uint32_t) (lvl * pow(10.0, -96.0 / 20.0 / (t * fs + 1.0)));
            if (st == 1 && lvl <= sus) {
                lvl = sus;
                st  = 2;
            }
            break;
        }
    }

    int ended = 0;
    if (st >= 1 && lvl < 0x100)
        ended = 1;

    /* Portamento: NVRM writes a pitch change to 50h (auLoadSampleRateNote);
       0Ch, the step played, moves to it at the rate in 68h 31:16, a retreat
       code (inferred: the step's distance falls as a level does, 96 dB in
       the code's time); 0 jumps. */
    uint32_t step = OW(inst, 0x0c), tgt = OW(inst, 0x50);
    if (tgt && step != tgt) {
        double t = au_rate_s(OW(inst, 0x68) >> 16, 0, rate44);
        if (t < 0)
            step = tgt;
        else {
            double d = ((double) step - (double) tgt) * pow(10.0, -96.0 / 20.0 / (t * fs + 1.0));
            step     = (fabs(d) < 1.0) ? tgt : (uint32_t) ((double) tgt + d);
        }
        OWW(inst, 0x0c, step);
    }

    /* Vibrato and tremolo (auLoadTremoloVibrato): 6Ch 15:0 the vibrato's
       depth, 31:16 the attack (auConvertLinearRate: 10000h / frames); 70h
       15:0 / 31:16 the vibrato's / tremolo's frequency (auConvertFrequency:
       Hz x 2^22 / codec rate, so a cycle is 2^22 of phase); 74h 15:0 the
       tremolo's depth, 31:16 FFFFh - depth / 2. Both start after the attack
       time (3Ch 15:0 / 40h, PTIMER bits 31:16 / 63:32; all ones at once) and
       grow over the attack. Inferred: triangle waves; the tremolo's gain
       swings from FFFFh - depth to FFFFh about 74h 31:16; the vibrato moves
       the step by +/- depth / 2 in 1/10000h of it. */
    au_note_state_t *ns   = &au->ns[inst & 0xffff];
    uint32_t         w6c  = OW(inst, 0x6c), w70 = OW(inst, 0x70), w74 = OW(inst, 0x74);
    double           vmul = 1.0, tmul = 1.0;
    if ((w6c & 0xffff) || (w74 & 0xffff)) {
        uint64_t at = au_time(OW(inst, 0x3c), OW(inst, 0x40));
        if ((OW(inst, 0x3c) & 0xffff) == 0xffff && OW(inst, 0x40) == 0xffffffff)
            at = AU_NO_TIME;
        if (at == AU_NO_TIME || (now & ~0xffffull) >= at) {
            uint32_t inc = w6c >> 16;
            ns->ramp     = (!inc || ns->ramp + inc >= 0x10000) ? 0x10000 : ns->ramp + inc;
        }
        double ramp = ns->ramp / 65536.0;
        ns->vph += (w70 & 0xffff) << 10;
        ns->tph += (w70 >> 16) << 10;
        /* Triangles from -1 (phase 0) to 1 (half way). */
        double tv = 1.0 - 4.0 * fabs((ns->vph / 4294967296.0) - 0.5);
        double tt = 1.0 - 4.0 * fabs((ns->tph / 4294967296.0) - 0.5);
        vmul      = 1.0 + ramp * ((w6c & 0xffff) / 2.0 / 65536.0) * tv;
        if (w74 & 0xffff) {
            double m = ((w74 >> 16) + (w74 & 0xffff) / 2.0 * tt) / 65535.0;
            if (m > 1.0)
                m = 1.0;
            tmul = 1.0 - ramp * (1.0 - m);
        }
    }

    uint32_t pos = OW(inst, 0x08);
    uint32_t frc = OW(inst, 0x10);
    int      l = 0, r = 0;
    if (!ended) {
        au_fetch(nv1, ctl, OW(inst, 0x2c) & 0xffff, pos, &l, &r);
        uint32_t g = OW(inst, 0x48);
        uint32_t m = OW(inst, 0x24);
        int64_t  e = (int64_t) ((lvl >> 8) * tmul);
        *mix_l += (int) (((((int64_t) l * (g >> 16) * (m >> 16)) >> 24) * e) >> 16);
        *mix_r += (int) (((((int64_t) r * (g & 0xffff) * (m & 0xffff)) >> 24) * e) >> 16);

        frc += (vmul == 1.0) ? step : (uint32_t) (step * vmul);
        pos += frc >> 16;
        frc &= 0xffff;
        uint32_t ls = OW(inst, 0x54), le = OW(inst, 0x58);
        uint64_t stop = au_time(OW(inst, 0x30) >> 16, OW(inst, 0x38));
        int      looping = le > ls && !(stop != AU_NO_TIME && (now & ~0xffffull) >= stop);
        if (looping && pos >= le)
            pos = ls + (pos - le) % (le - ls);
        else if (pos >= OW(inst, 0x5c))
            ended = 1;
    }

    if (ended) {
        au_log(au, "NV1 audio: note %04X ended (%s)\n", inst, lvl < 0x100 ? "silent" : "sample end");
        /* The note is over: give it back (bit 24) and raise the event. */
        w0 ^= 1u << 24;
        lvl = 0;
        *irq |= 1;
    }
    w0 = (w0 & ~0x0cu) | (st << 2);
    OWW(inst, 0x00, w0);
    OWW(inst, 0x04, lvl);
    OWW(inst, 0x08, pos);
    OWW(inst, 0x10, frc);
}

/* ------------------------------------------------------------------------ */
/* The engine                                                               */
/* ------------------------------------------------------------------------ */

/* The codec's rate (I8: bit 0 the crystal, 3:1 the divider). */
static int
au_codec_rate(nv1_t *nv1)
{
    static const int x1[8] = { 8000, 16000, 27429, 32000, 0, 0, 48000, 9600 };
    static const int x2[8] = { 5513, 11025, 18900, 22050, 37800, 44100, 33075, 6615 };
    uint8_t i8 = nv1->codec_regs[8];
    int     r  = (i8 & 1) ? x2[(i8 >> 1) & 7] : x1[(i8 >> 1) & 7];
    return r ? r : 22050;
}

static void
au_wav_header(nv1_audio_t *au)
{
    uint8_t h[44];
    uint32_t data = au->wav_frames * 4;
    memcpy(h, "RIFF", 4);
    *(uint32_t *) (h + 4) = 36 + data;
    memcpy(h + 8, "WAVEfmt ", 8);
    *(uint32_t *) (h + 16) = 16;
    *(uint16_t *) (h + 20) = 1;
    *(uint16_t *) (h + 22) = 2;
    *(uint32_t *) (h + 24) = au->rate;
    *(uint32_t *) (h + 28) = au->rate * 4;
    *(uint16_t *) (h + 32) = 4;
    *(uint16_t *) (h + 34) = 16;
    memcpy(h + 36, "data", 4);
    *(uint32_t *) (h + 40) = data;
    fseek(au->wav, 0, SEEK_SET);
    fwrite(h, 1, 44, au->wav);
    fseek(au->wav, 0, SEEK_END);
}

static void
au_frame(nv1_t *nv1, nv1_audio_t *au, uint64_t now)
{
    int    mix_l = 0, mix_r = 0, irq = 0;
    double cost  = 0.0;

    uint32_t inst = PA(PAUDIO_HEAD_IN) & 0xffff;
    au_in_input(au, inst != 0);
    if (inst) {
        int in_l, in_r;
        au_in_sample(nv1, au, &in_l, &in_r);
        for (int n = 0; inst && n < 64; n++) {
            if (AU_BUSY(inst, 0x10, 3))
                cost += AU_COST_PCM;
            au_in_frame(nv1, inst, in_l, in_r, &irq);
            inst = OW(inst, 0x0c) & 0xffff;
        }
    }
    int streams = 0, started = 0, waiting = 0, listed = 0;
    inst = PA(PAUDIO_HEAD_OUT) & 0xffff;
    for (int n = 0; inst && n < 64; n++) {
        if (AU_BUSY(inst, 0x1c, 3)) {
            cost += AU_COST_PCM;
            streams++;
        }
        au_out_frame(nv1, inst, &mix_l, &mix_r, &irq);
        inst = OW(inst, 0x0c) & 0xffff;
    }
    inst = PA(PAUDIO_HEAD_NOTE) & 0xffff;
    for (int n = 0; inst && n < 64; n++) {
        listed++;
        if (AU_BUSY(inst, 0x28, 1)) {
            cost += AU_COST_NOTE;
            if (OW(inst, 0x00) & 0x10)
                started++;
            else
                waiting++;
        }
        au_note_frame(nv1, au, inst, now, &mix_l, &mix_r, &irq);
        inst = OW(inst, 0x20) & 0xffff;
    }
    au->st_frames++;
    if (streams > au->st_streams)
        au->st_streams = streams;
    if (started > au->st_started)
        au->st_started = started;
    if (waiting > au->st_waiting)
        au->st_waiting = waiting;
    if (listed > au->st_listed)
        au->st_listed = listed;
    if (cost > au->st_cost)
        au->st_cost = cost;

    if (irq && !(PA(0x100) & 1))
        nv1_raise(nv1, PAUDIO_INTR_0, 1);
    /* A pass over the lists is done (INTR_1 bit 0): NVRM enables it only
       while it waits to reclaim objects it took off the lists. */
    if ((nv1->r_paudio[0x144 >> 2] & 1) && !(PA(0x104) & 1))
        nv1_raise(nv1, PAUDIO_INTR_1, 1);

    /* The budget (inferred from NVRM's auService): a frame whose objects
       cost more than the engine has falls behind; the codec's FIFO covers
       400h frames of that (NVRM's lead, 10h-80h). Behind but covered raises
       INTR_1 bit 8, past the lead bit 12 and the frame is lost (silence).
       NVRM answers both by killing its quietest note (or the last stream),
       and moves 400h: +10h after a loss, -1 otherwise. */
    double cap = au->mips / (double) au->rate;
    int    lost = 0;
    if (cost > cap)
        au->st_over++;
    if (cost > cap)
        au->debt += cost - cap;
    else
        au->debt = (au->debt > cap - cost) ? au->debt - (cap - cost) : 0.0;
    if (cost > cap) {
        uint32_t lead = PA(0x400) & 0xff;
        if (au->debt > lead * cap) {
            lost     = 1;
            au->debt = 0.0;
            au->st_lost++;
            if (!(PA(0x104) & 0x1000))
                nv1_raise(nv1, PAUDIO_INTR_1, 0x1000);
        } else if (!(PA(0x104) & 0x100))
            nv1_raise(nv1, PAUDIO_INTR_1, 0x100);
    }
    if (lost)
        mix_l = mix_r = 0;

    /* The codec's DAC output control (AD1848 data sheet: I6 left, I7 right;
       5:0 attenuation in 1.5 dB steps, bit 7 mute). Its PIO data path and the
       playback enable (I9) are not followed: the engine's mix is the output. */
    for (int c = 0; c < 2; c++) {
        uint8_t i6 = nv1->codec_regs[6 + c];
        int    *m  = c ? &mix_r : &mix_l;
        if (i6 & 0x80)
            *m = 0;
        else if (i6 & 0x3f)
            *m = (int) (*m * pow(10.0, -1.5 * (i6 & 0x3f) / 20.0));
    }

    if (mix_l > 32767)
        mix_l = 32767;
    else if (mix_l < -32768)
        mix_l = -32768;
    if (mix_r > 32767)
        mix_r = 32767;
    else if (mix_r < -32768)
        mix_r = -32768;
    if (((au->wr - au->rd) & 0xffffffffu) < AU_RING) {
        au->ring[(au->wr % AU_RING) * 2]     = mix_l;
        au->ring[(au->wr % AU_RING) * 2 + 1] = mix_r;
        au->wr++;
    }
    if (au->wav) {
        int16_t f[2] = { (int16_t) mix_l, (int16_t) mix_r };
        fwrite(f, 2, 2, au->wav);
        if ((++au->wav_frames & 0x3fff) == 0)
            au_wav_header(au);
    }
}

static void
au_tick(void *priv)
{
    nv1_audio_t *au  = priv;
    nv1_t       *nv1 = au->nv1;

    timer_advance_u64(&au->timer, AU_TICK_US * TIMER_USEC);

    /* The engine runs while PAUDIO is enabled (PMC ENABLE bit 0), at the
       codec's frame rate. */
    int rate = au_codec_rate(nv1);
    if (rate != au->rate) {
        au->rate = rate;
        if (au->wav)
            au_wav_header(au);
    }
    au->acc += rate * (AU_TICK_US / 1000000.0);
    int n = (int) au->acc;
    au->acc -= n;
    if (!(nv1->pmc_enable & 1) || (!PA(PAUDIO_HEAD_IN) && !PA(PAUDIO_HEAD_OUT) && !PA(PAUDIO_HEAD_NOTE) && !(nv1->r_paudio[0x144 >> 2] & 1))) {
        /* Idle: keep the output flowing as silence. */
        au_in_input(au, 0);
        for (int i = 0; i < n && ((au->wr - au->rd) & 0xffffffffu) < AU_RING; i++) {
            au->ring[(au->wr % AU_RING) * 2] = au->ring[(au->wr % AU_RING) * 2 + 1] = 0;
            au->wr++;
        }
        return;
    }
    uint64_t now = nv1_ptimer_ns(nv1);
    for (int i = 0; i < n; i++)
        au_frame(nv1, au, now + (uint64_t) i * 1000000000ull / rate);
}

static void
au_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    nv1_audio_t *au   = priv;
    double       step = (double) (au->rate ? au->rate : 22050) / (double) sound_source_get_rate(au->src_snd);

    for (uint16_t i = 0; i < len; i++) {
        if (((au->wr - au->rd) & 0xffffffffu) >= 2) {
            uint32_t a  = au->rd % AU_RING, b = (au->rd + 1) % AU_RING;
            double   f  = au->rd_frac;
            au->last[0] = (int16_t) (au->ring[a * 2] * (1.0 - f) + au->ring[b * 2] * f);
            au->last[1] = (int16_t) (au->ring[a * 2 + 1] * (1.0 - f) + au->ring[b * 2 + 1] * f);
            au->rd_frac += step;
            while (au->rd_frac >= 1.0 && ((au->wr - au->rd) & 0xffffffffu) >= 2) {
                au->rd_frac -= 1.0;
                au->rd++;
            }
        }
        buffer[i * 2] += au->last[0];
        buffer[i * 2 + 1] += au->last[1];
    }
    /* Keep the latency bounded: drop what piled up beyond ~100 ms. */
    uint32_t have = au->wr - au->rd, keep = (au->rate ? au->rate : 22050) / 10;
    if (have > keep * 2)
        au->rd = au->wr - keep;
}

/* ------------------------------------------------------------------------ */

void
nv1_audio_debug(nv1_t *nv1, const char *args)
{
    nv1_audio_t *au = au_of(nv1);
    int          n;
    if (!au)
        return;
    char path[512];
    if (sscanf(args, " wav %511[^\n]", path) == 1) {
        if (au->wav) {
            au_wav_header(au);
            fclose(au->wav);
        }
        au->wav_frames = 0;
        au->wav        = plat_fopen(path, "wb");
        if (au->wav)
            au_wav_header(au);
        pclog("debug_cmd: NV1 audio wav %s\n", path);
        return;
    }
    if (sscanf(args, " log %d", &n) == 1) {
        au->log_left = n;
        pclog("debug_cmd: NV1 audio log %d\n", n);
        return;
    }
    pclog("NV1 audio: rate %d, heads in %04X out %04X note %04X, INTR %08X/%08X EN %08X/%08X, 400h %08X, ring %u\n",
          au->rate, PA(PAUDIO_HEAD_IN), PA(PAUDIO_HEAD_OUT), PA(PAUDIO_HEAD_NOTE), PA(0x100), PA(0x104), PA(0x140),
          PA(0x144), PA(0x400), au->wr - au->rd);
    pclog("NV1 audio: budget %.0f a frame; since the last dump %u frames, %u over, %u lost; peaks: cost %.0f, streams %d, notes started %d, waiting %d, listed %d\n",
          au->mips / au->rate, au->st_frames, au->st_over, au->st_lost, au->st_cost, au->st_streams, au->st_started,
          au->st_waiting, au->st_listed);
    au->st_frames = au->st_over = au->st_lost = 0;
    au->st_streams = au->st_started = au->st_waiting = au->st_listed = 0;
    au->st_cost                                                         = 0.0;
    pclog("NV1 audio: codec I0-I15 %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
          nv1->codec_regs[0], nv1->codec_regs[1], nv1->codec_regs[2], nv1->codec_regs[3], nv1->codec_regs[4],
          nv1->codec_regs[5], nv1->codec_regs[6], nv1->codec_regs[7], nv1->codec_regs[8], nv1->codec_regs[9],
          nv1->codec_regs[10], nv1->codec_regs[11], nv1->codec_regs[12], nv1->codec_regs[13], nv1->codec_regs[14],
          nv1->codec_regs[15]);
    for (int list = 0; list < 2; list++) {
        uint32_t inst = PA(list ? PAUDIO_HEAD_NOTE : PAUDIO_HEAD_OUT) & 0xffff;
        for (int k = 0; inst && k < 64; k++) {
            pclog("  %s %04X:", list ? "note" : "out", inst);
            for (int w = 0; w < (list ? 0x80 : 0x40); w += 4)
                pclog(" %08X", OW(inst, w));
            pclog("\n");
            inst = OW(inst, list ? 0x20 : 0x0c) & 0xffff;
        }
    }
}

void
nv1_audio_init(nv1_t *nv1)
{
    nv1_audio_t *au = calloc(1, sizeof(nv1_audio_t));
    au->nv1         = nv1;
    au->rate        = 22050;
    au->in_rate     = SOUND_FREQ;
    au->mips        = AU_MIPS;
    const char *mips = getenv("BEIGE_NV1_AUDIO_MIPS");
    if (mips && atof(mips) > 0.0)
        au->mips = atof(mips) * 1000000.0;
    au->ns          = calloc(0x10000, sizeof(au_note_state_t));
    nv1->audio      = au;
    const char *fn  = getenv("BEIGE_NV1_AUDIO_WAV");
    if (fn && *fn) {
        au->wav = plat_fopen(fn, "wb");
        if (au->wav)
            au_wav_header(au);
    }
    timer_add(&au->timer, au_tick, au, 1);
    au->src_snd = sound_source_add_stream(I_NORMAL, au_get_buffer, au);
    sound_in_add_handler(au_put_buffer, au);
}

void
nv1_audio_close(nv1_t *nv1)
{
    nv1_audio_t *au = au_of(nv1);
    if (!au)
        return;
    timer_disable(&au->timer);
    sound_source_remove(au->src_snd);
    au_in_input(au, 0);
    if (au->wav) {
        au_wav_header(au);
        fclose(au->wav);
    }
    free(au->ns);
    free(au);
    nv1->audio = NULL;
}
